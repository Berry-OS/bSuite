/*
 * bWord
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * main.c - bWord: the application.  Ribbon, menus and dialogs are luna-ui HTML/CSS; the pages, the
 * ruler and the caret are drawn here with OpenGL underneath them.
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
#define Style WcStyle                    /* the macOS headers have a Style of their own */
#include "word.h"
#include <math.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <direct.h>
#include <shellapi.h>
#else
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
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
#ifndef GL_STREAM_DRAW
#define GL_STREAM_DRAW 0x88E0             /* not in the Windows headers */
#endif
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define MM 56.6929f                       /* twips */
#define ACCENT 0x2F6B3Cu

/* ── state ─────────────────────────────────────────────────────────── */
typedef struct {
  float x, y, w, h;
} Box;
static Doc *D;
static char g_path[1024], g_arg[1024], g_shot[1024], g_script[2048], g_dir[1024];
static float g_zoom = 1, g_sx, g_sy, g_px = 1, g_goal = -1;
static Box g_view, g_rul, g_caret;
static double g_now, g_blink;
static int g_frames, g_script_end, g_quit, g_mods, g_marks, g_ruler = 1, g_follow = 1, g_ui = 1, g_fit = MOBILE, g_kbd, g_focus = 1;
static Frag *g_clip;
static char *g_clip_text;
enum { E_VIEW, E_RULER, E_RIBBON, E_TITLE, E_STAT, E_ZOOM, E_MENU, E_BACK, E_DLG, E_FIND, E_TOAST, E_CMT, E_COUNT };
static const char *const el_id[E_COUNT] = { "view", "ruler", "ribbon", "title", "stat", "zoomv", "menu", "back", "dlg", "find", "toast", "cmt" };
static int g_el[E_COUNT], g_cmt;                        /* g_cmt: comment shown in the card */

#include "../common/app.h"
static void touch(void) {
  g_ui = 1;  /* document or caret changed */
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

static char g_cmds[16][1100];
static int g_ncmd;                                /* clicks act after luna finished with the event */
static void post(const char *c) {
  if (g_ncmd < 16) snprintf(g_cmds[g_ncmd++], sizeof g_cmds[0], "%s", c);
  redraw();
}
static void on_cmd(LunaElement *e) {
  if (e && e->id[0]) post(e->id);
}
static char g_toast[300];
static double g_toast_end;
static void toast(const char *s) {
  Buf o = {0};
  snprintf(g_toast, sizeof g_toast, "%s", s);
  buf_str(&o, "<div class=\"tt\">");
  hesc(&o, g_toast);
  buf_str(&o, "</div>");
  html(E_TOAST, o.p);
  free(o.p);
  show(E_TOAST, 1);
  g_toast_end = luna_platform_time() + 3.5;
  redraw();
}

/* ── drawing ───────────────────────────────────────────────────────── */
typedef struct {
  float x, y, u, v;
  unsigned char c[4];
  float m;
} Vtx;          /* m: 0 solid, 1 coverage, 2 picture */
static Vtx *g_v;
static int g_nv, g_cv;
static unsigned g_prog, g_vao, g_vbo, g_atlas, g_bound;
static int g_ures, g_utex, g_fw, g_fh;
#define ATLAS 2048
typedef struct {
  int face, glyph, size;
  uint8_t sb, si, sub, used;
  float sx;
  float w, h, ox, oy;
  short ax, ay;
} AG;
static AG *g_ag;
static int g_nag, g_ax, g_ay, g_ah;
#define AGN 16384

static void gl_setup(void) {
  g_prog = create_shader_program(
             "layout(location=0) in vec2 p; layout(location=1) in vec2 t; layout(location=2) in vec4 c; layout(location=3) in float m; uniform vec2 uRes; out vec2 vt; out vec4 vc; out float vm;\n"
             "void main(){ vt = t; vc = c; vm = m; gl_Position = vec4(p.x / uRes.x * 2.0 - 1.0, 1.0 - p.y / uRes.y * 2.0, 0.0, 1.0); }\n",
             "in vec2 vt; in vec4 vc; in float vm; uniform sampler2D uTex; out vec4 o;\n"
             "void main(){ vec4 t = texture(uTex, vt); o = vm < 0.5 ? vc : vm < 1.5 ? vec4(vc.rgb, vc.a * t.r) : t; }\n", "bword");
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
  unsigned char *z = xalloc(ATLAS * ATLAS);
  if (glActiveTexture_) glActiveTexture_(GL_TEXTURE0);
  luna_p_glGenTextures(1, &g_atlas);
  luna_p_glBindTexture(GL_TEXTURE_2D, g_atlas);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  luna_p_glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, ATLAS, ATLAS, 0, GL_RED, GL_UNSIGNED_BYTE, z);
  free(z);
  g_ag = xalloc(sizeof *g_ag * AGN);
  g_bound = g_atlas;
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
  luna_p_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  luna_p_glDrawArrays(GL_TRIANGLES, 0, g_nv);
  luna_glBindVertexArray(0);
  g_nv = 0;
}
static void clip(Box b) {
  int x0 = CLAMP((int)floorf(b.x * g_px + .5f), 0, g_fw), y0 = CLAMP((int)floorf(b.y * g_px + .5f), 0, g_fh), x1 = CLAMP((int)floorf((b.x + b.w) * g_px + .5f), x0, g_fw), y1 = CLAMP((int)floorf((b.y + b.h) * g_px + .5f), y0, g_fh);
  flush();
  luna_p_glEnable(GL_SCISSOR_TEST);
  luna_p_glScissor(x0, g_fh - y1, x1 - x0, y1 - y0);
}
static Vtx *vtx(int n) {
  if (g_nv + n > g_cv) {
    g_cv = g_cv * 2 + 6144;
    g_v = xrealloc(g_v, sizeof *g_v * (size_t)g_cv);
  }
  g_nv += n;
  return g_v + g_nv - n;
}
static void quad(float x, float y, float w, float h, float u0, float v0, float u1, float v1, uint32_t c, float a, float m) {
  static const uint8_t k[6][2] = { {0,0}, {1,0}, {1,1}, {0,0}, {1,1}, {0,1} };
  Vtx *q = vtx(6);
  int i;
  for (i = 0; i < 6; i++) q[i] = (Vtx) {
    x + w * k[i][0], y + h * k[i][1], k[i][0] ? u1 : u0, k[i][1] ? v1 : v0, { (unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c, (unsigned char)(a * 255 + .5f) }, m
  };
}
static void rect(float x, float y, float w, float h, uint32_t c, float a) {
  float x0 = floorf(x + .5f), y0 = floorf(y + .5f), x1 = floorf(x + w + .5f), y1 = floorf(y + h + .5f);
  if (x1 <= x0) x1 = x0 + 1;
  if (y1 <= y0) y1 = y0 + 1;
  quad(x0, y0, x1 - x0, y1 - y0, 0, 0, 0, 0, c, a, 0);
}
static void frame(float x, float y, float w, float h, float t, uint32_t c, float a) {
  rect(x, y, w, t, c, a);
  rect(x, y + h - t, w, t, c, a);
  rect(x, y, t, h, c, a);
  rect(x + w - t, y, t, h, c, a);
}
static void tri(float ax, float ay, float bx, float by, float cx, float cy, uint32_t c) {
  Vtx *q = vtx(3);
  float p[6] = { ax, ay, bx, by, cx, cy };
  int i;
  for (i = 0; i < 3; i++) q[i] = (Vtx) {
    p[i * 2], p[i * 2 + 1], 0, 0, { (unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c, 255 }, 0
  };
}
static void texture(unsigned t) {
  if (g_bound != t) {
    flush();
    g_bound = t;
  }
}
static void glyph(const GRef *g, float px, float x, float y, uint32_t c) {
  float bp = px > 220 ? 220 : px, k = px / bp, fx = floorf(x + g->dx * px);
  int sub = k > 1 ? 0 : (int)((x + g->dx * px - fx) * 4), size = (int)(bp * 8 + .5f), f;
  unsigned h;
  if (!g->face || px < 1) return;
  f = face_id(g->face);
  if (g_nag * 2 > AGN) {
    flush();
    memset(g_ag, 0, sizeof *g_ag * AGN);
    g_nag = g_ax = g_ay = g_ah = 0;
  }
retry:
  for (h = ((unsigned)g->glyph * 2654435761u ^ (unsigned)f * 40503u ^ (unsigned)size * 9973u ^ (unsigned)sub * 31u ^ g->sb * 7u ^ g->si * 13u) % AGN; g_ag[h].used; h = (h + 1) % AGN) if (g_ag[h].glyph == g->glyph && g_ag[h].face == f && g_ag[h].size == size && g_ag[h].sub == sub && g_ag[h].sb == g->sb && g_ag[h].si == g->si && g_ag[h].sx == g->sx) break;
  AG *a = &g_ag[h];
  if (!a->used) {
    int w, ht, ox, oy, pw, r;
    unsigned char *b = glyph_bitmap(g, size / 8.f, sub / 4.f, &w, &ht, &ox, &oy), *t;
    if (b && w > 0 && ht > 0 && w < 1000 && ht < 1000) {
      pw = (w + 2 + 3) & ~3;                                              /* rows are 4-byte aligned for the upload */
      if (g_ax + pw > ATLAS) {
        g_ax = 0;
        g_ay += g_ah;
        g_ah = 0;
      }
      if (g_ay + ht + 2 > ATLAS) {
        flush();
        memset(g_ag, 0, sizeof *g_ag * AGN);
        g_nag = g_ax = g_ay = g_ah = 0;
        glyph_bitmap_free(b);
        goto retry;
      }
      t = xalloc((size_t)pw * (size_t)(ht + 2));
      for (r = 0; r < ht; r++) memcpy(t + (r + 1) * pw + 1, b + r * w, (size_t)w);
      flush();
      luna_p_glBindTexture(GL_TEXTURE_2D, g_atlas);
      luna_p_glTexSubImage2D(GL_TEXTURE_2D, 0, g_ax, g_ay, pw, ht + 2, GL_RED, GL_UNSIGNED_BYTE, t);
      free(t);
      a->ax = (short)(g_ax + 1);
      a->ay = (short)(g_ay + 1);
      a->w = (float)w;
      a->h = (float)ht;
      a->ox = (float)ox;
      a->oy = (float)oy;
      g_ax += pw;
      if (ht + 2 > g_ah) g_ah = ht + 2;
    } else a->w = 0;
    if (b) glyph_bitmap_free(b);
    a->face = f;
    a->glyph = g->glyph;
    a->size = size;
    a->sb = g->sb;
    a->sx = g->sx;
    a->si = g->si;
    a->sub = (uint8_t)sub;
    a->used = 1;
    g_nag++;
  }
  if (a->w > 0) {
    texture(g_atlas);
    quad(fx + a->ox * k, floorf(y + .6f) + a->oy * k, a->w * k, a->h * k, (float)a->ax / ATLAS, (float)a->ay / ATLAS, (a->ax + a->w) / ATLAS, (a->ay + a->h) / ATLAS, c, 1, 1);
  }
}
static unsigned img_tex(Image *im) {
  Image *o = image_get(im->src);
  int w, h, k, x, y, i, j, c, W, H;
  unsigned char *p;
  if (o->tex) return o->tex == ~0u ? 0 : o->tex;
  if (!(p = img_rgba(o->data, o->len, &w, &h))) {
    o->tex = ~0u;
    return 0;
  }
  for (k = 1; (w > h ? w : h) / k > 2048; k++) {}
  if (k > 1) {
    W = w / k;
    H = h / k;
    for (y = 0; y < H; y++) for (x = 0; x < W; x++) for (c = 0; c < 4; c++) {
          int s = 0;
          for (j = 0; j < k; j++) for (i = 0; i < k; i++) s += p[((y * k + j) * w + x * k + i) * 4 + c];
          p[(y * W + x) * 4 + c] = (unsigned char)(s / (k * k));
        }
    w = W;
    h = H;
  }
  flush();
  luna_p_glGenTextures(1, &o->tex);
  luna_p_glBindTexture(GL_TEXTURE_2D, o->tex);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  luna_p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
  free(p);
  return o->tex;
}

/* ── pages on the screen ───────────────────────────────────────────── */
#define GAP 18.f
static float K(void) {
  return g_zoom * 96 / 72;  /* logical pixels per point */
}
static float page_x(const Layout *L) {
  float w = L->pw * K();
  return w + GAP * 2 < g_view.w ? g_view.x + (g_view.w - w) / 2 : g_view.x + GAP - g_sx;
}
static float page_y(const Layout *L, int p) {
  return g_view.y + GAP + (float)p * (L->ph * K() + GAP) - g_sy;
}
static float doc_h(const Layout *L) {
  return (float)L->npages * (L->ph * K() + GAP) + GAP;
}
static void clamp_scroll(void) {
  Layout *L = doc_layout(D);
  g_sy = CLAMP(g_sy, 0, fmaxf(doc_h(L) - g_view.h, 0));
  g_sx = CLAMP(g_sx, 0, fmaxf(L->pw * K() + GAP * 2 - g_view.w, 0));
}
static Pos at_point(double x, double y, int *aff) {
  Layout *L = doc_layout(D);
  float h = L->ph * K() + GAP;
  int p = CLAMP((int)floorf(((float)y - g_view.y + g_sy - GAP / 2) / h), 0, L->npages - 1);
  return hit_test(D, p, ((float)x - page_x(L)) / K(), ((float)y - page_y(L, p)) / K(), aff);
}
static void set_zoom(float z, float ax, float ay) {                             /* keep the point under (ax, ay) where it is */
  float old = g_zoom;
  g_zoom = CLAMP(z, .25f, 5);
  g_sy = (g_sy + ay - g_view.y) * g_zoom / old - ay + g_view.y;
  g_sx = (g_sx + ax - g_view.x) * g_zoom / old - ax + g_view.x;
  clamp_scroll();
  touch();
}
static float g_ox, g_oy, g_s;                                                   /* page origin and scale in device pixels */
static uint32_t ink(uint32_t c) {
  return c == NO_COLOR ? 0 : c;
}
static float draw_str(const char *s, const CharFmt *f, float pt, float x, float y, uint32_t c) {
  int u;
  while ((u = u8_get(&s))) {
    GRef g = font_glyph(f->font, f->b, f->i, (uint32_t)u);
    glyph(&g, pt * g_s, g_ox + x * g_s, g_oy + y * g_s, c);
    x += g.adv * pt;
  }
  return x;
}
static void draw_line(const Para *q, const PLine *l, float x, float y, const char *label) {
  float *t = line_xs(q, l), *xs;
  int i, j, k, n = l->b - l->a, chg = 0;
  float base = y + l->asc;
  xs = xalloc(sizeof(float) * (size_t)(n + 1));
  memcpy(xs, t, sizeof(float) * (size_t)(n + 1));
#define X(v) (g_ox + (v) * g_s)
#define Y(v) (g_oy + (v) * g_s)
  if (label && *label) {
    CharFmt f = label_fmt(q);
    float lx = x + (float)(q->pf.left + q->pf.first) / 20;
    draw_str(label, &f, f.hps / 2.f, lx < x ? x : lx, base, ink(f.color));
  }
  for (i = 0; i < n; i = k) {
    CharFmt look;
    const CharFmt *f = chg_look(fmt_get(q->t[l->a + i].f), &look);
    float pt = f->hps / 2.f, by = base, x0 = x + xs[i], x1;
    uint32_t c = ink(f->color);
    for (k = i + 1; k < n && q->t[l->a + k].f == q->t[l->a + i].f; k++) {}
    x1 = x + xs[k];
    chg |= f->chg;
    if (f->hilite != NO_COLOR) rect(X(x0), Y(y), (x1 - x0) * g_s, l->h * g_s, f->hilite, 1);
    if (f->cmt) {
      rect(X(x0), Y(y), (x1 - x0) * g_s, l->h * g_s, 0xF2A93B, f->cmt == g_cmt ? .38f : .18f);
      rect(X(x0), Y(y + l->h) - g_px, (x1 - x0) * g_s, g_px, 0xD98A12, 1);
    }
    if (f->kind == K_IMAGE) {
      Image *im = image_get(f->obj);
      unsigned tx = im ? img_tex(im) : 0;
      for (j = i; im && j < k; j++) {
        float w = im->w < xs[j + 1] - xs[j] ? im->w : xs[j + 1] - xs[j], h = im->h * w / im->w;
        if (tx) {
          texture(tx);
          quad(X(x + xs[j]), Y(base - h), w * g_s, h * g_s, 0, 0, 1, 1, 0xFFFFFF, 1, 2);
        }
        else frame(X(x + xs[j]), Y(base - h), w * g_s, h * g_s, 1, 0xC05050, 1);
        if (f->chg) frame(X(x + xs[j]), Y(base - h), w * g_s, h * g_s, 2 * g_px, f->color, 1);
      }
      continue;
    }
    if (f->kind == K_NOTE) {
      for (j = i; j < k; j++) {
        char s[16];
        Note *nt = note_get(f->obj);
        snprintf(s, sizeof s, "%d", nt ? nt->no : 1);
        draw_str(s, f, pt * .62f, x + xs[j], base - pt * .35f, c);
      }
      continue;
    }
    if (f->va) {
      by += f->va == VA_SUPER ? -pt * .35f : pt * .12f;
      pt *= .62f;
    }
    for (j = i; j < k; j++) {
      uint32_t u = q->t[l->a + j].c;
      GRef g;
      if (u == '\t') {
        for (int m = 0; m < q->pf.ntab; m++) if (q->pf.tab[m].leader) {
            g = font_glyph(f->font, 0, 0, '.');
            float dx = g.adv * pt * 1.6f, e;
            for (e = floorf((x + xs[j]) / dx + 1.5f) * dx; e + dx < x + xs[j + 1]; e += dx) glyph(&g, pt * g_s, X(e), Y(by), c);
            break;
          }
        if (g_marks) {
          g = font_glyph(f->font, 0, 0, 0x2192);
          glyph(&g, pt * g_s, X(x + xs[j]), Y(by), 0x7FA0C0);
        }
        continue;
      }
      if (g_marks && (u == ' ' || u == 0x3000)) {
        float m = (xs[j] + xs[j + 1]) / 2;
        if (u == ' ') rect(X(x + m) - g_px / 2, Y(by - pt * .3f), g_px * 1.5f, g_px * 1.5f, 0x7FA0C0, 1);
        else frame(X(x + xs[j] + pt * .2f), Y(by - pt * .65f), pt * .6f * g_s, pt * .6f * g_s, g_px, 0xA9C3DC, 1);
        continue;
      }
      if (u <= 32) continue;
      g = font_glyph(f->font, f->b, f->i, u);
      if (f->sc) g.sx *= (float)f->sc / 100;
      glyph(&g, pt * g_s, X(x + xs[j]), Y(by), c);
    }
    { float th = fmaxf(pt * .05f, .45f) * g_s, e = x1, uy = Y(by + pt * .12f);
      int z = k;
      while (z > i && k == n && q->t[l->a + z - 1].c == ' ') e = x + xs[--z];
      if (f->u == U_DOTTED) {
        float d;
        for (d = X(x0); d < X(e); d += th * 3) rect(d, uy, th * 1.5f, th, c, 1);
      }
      else if (f->u) {
        rect(X(x0), uy, (e - x0) * g_s, th, c, 1);
        if (f->u == U_DOUBLE) rect(X(x0), uy + th * 2, (e - x0) * g_s, th, c, 1);
      }
      if (f->s) rect(X(x0), Y(by - pt * .3f), (e - x0) * g_s, th, c, 1);
    }
  }
  if (l->b == q->n && q->mark) {
    CharFmt f = *fmt_get(q->ef);
    GRef g = font_glyph(f.font, 0, 0, 0xB6);
    chg = 1;
    glyph(&g, f.hps / 2.f * g_s, X(x + xs[n] + 1), Y(base), chg_kind(q->mark) == 'D' ? 0xC62828 : 0x1F63C6);
  }
  if (chg && !q->tbl) rect(X(x - 10), Y(y), fmaxf(1.2f * g_s, 1), l->h * g_s, 0xC62828, 1);
  if (g_marks && l->b == q->n && !q->mark) {
    CharFmt f = *fmt_get(q->ef);
    GRef g = font_glyph(f.font, 0, 0, 0xB6);
    glyph(&g, f.hps / 2.f * g_s, X(x + xs[n] + 1), Y(base), 0x7FA0C0);
  }
  else if (g_marks && l->brk == 2) rect(X(x + xs[n] + 4), Y(base - 3), 60 * g_s, g_px, 0x7FA0C0, 1);
  free(xs);
}
static void stroke(float ax, float ay, float bx, float by, float t, uint32_t c) {
  float dx = bx - ax, dy = by - ay, n = hypotf(dx, dy), u, v;
  if (n < .01f) return;
  u = -dy / n * t / 2;
  v = dx / n * t / 2;
  tri(ax + u, ay + v, bx + u, by + v, bx - u, by - v, c);
  tri(ax + u, ay + v, bx - u, by - v, ax - u, ay - v, c);
}
static float g_dx, g_dy;                          /* where the borders and shaded areas being drawn count from, points */
static void deco_rc(void *u, float x, float y, float w, float h, uint32_t rgb) {
  float a = roundf(X(g_dx + x)), b = roundf(Y(g_dy + y));
  if (!u) rect(a, b, fmaxf(roundf(w * g_s), 1), fmaxf(roundf(h * g_s), 1), rgb, 1);                   /* lines are never thinner than a pixel */
  else rect(X(g_dx + x), Y(g_dy + y), w * g_s, h * g_s, rgb, 1);
}
static void decos(const Layout *L, int page, float x, float y, int fill) {
  int i;
  g_dx = x;
  g_dy = y;
  for (i = 0; i < L->ndc; i++) if (L->dc[i].page == page && (L->dc[i].edge == 0) == fill) deco_rects(&L->dc[i], deco_rc, fill ? &fill : NULL);
}
static void draw_doc(const Doc *d, float x, float y);
static void draw_shape(const VShape *v) {
  const Shape *s = shape_get(v->id);
  float x = X(v->x), y = Y(v->y), w = s->w * g_s, h = s->h * g_s, lw = fmaxf(s->lw * g_s, 1);
  int i;
  Image *im = s->image ? image_get(s->image) : NULL;
  unsigned tx = im ? img_tex(im) : 0;
  if (tx) {
    texture(tx);
    quad(x, y, w, h, 0, 0, 1, 1, 0xFFFFFF, 1, 2);
  }
  if (s->kind == SH_LINE) {
    if (s->line == NO_COLOR) {}
    else if (h < 1 || w < 1) rect(x - (w < 1 ? lw / 2 : 0), y - (h < 1 ? lw / 2 : 0), w < 1 ? lw : w, h < 1 ? lw : h, s->line, 1);
    else stroke(x, s->up ? y + h : y, x + w, s->up ? y : y + h, lw, s->line);
  }
  else if (s->kind == SH_RECT) {
    if (s->fill != NO_COLOR) rect(x, y, w, h, s->fill, 1);
    if (s->line != NO_COLOR) frame(x - lw / 2, y - lw / 2, w + lw, h + lw, lw, s->line, 1);
  }
  else if (s->kind != SH_PLAIN) {
    enum { N = 64 };
    float rx = s->kind == SH_OVAL ? w / 2 : fminf(w, h) / 6, ry = s->kind == SH_OVAL ? h / 2 : rx, p[N][2];
    for (i = 0; i < N; i++) {
      float a = (float)(i - i / 16) * (3.14159265f / 30);                      /* 16 points for each quarter, both ends included */
      p[i][0] = x + (i < 16 || i >= 48 ? w - rx : rx) + rx * cosf(a);
      p[i][1] = y + (i < 32 ? h - ry : ry) + ry * sinf(a);
    }
    if (s->fill != NO_COLOR) for (i = 1; i + 1 < N; i++) tri(p[0][0], p[0][1], p[i][0], p[i][1], p[i + 1][0], p[i + 1][1], s->fill);
    if (s->line != NO_COLOR) for (i = 0; i < N; i++) stroke(p[i][0], p[i][1], p[(i + 1) % N][0], p[(i + 1) % N][1], lw, s->line);
  }
  if (!s->text) return;
  draw_doc(s->text, v->x, v->y + shape_top(s));
}
static void draw_doc(const Doc *d, float x, float y) {                      /* a text box, header or footer */
  const Layout *T = d->L;
  int i, k;
  for (k = 0; k < 2; k++) {
    for (i = 0; i < T->nsh; i++) if (!T->sh[i].page && (shape_get(T->sh[i].id)->below == 0) == k) {
        VShape v = T->sh[i];
        v.x += x;
        v.y += y;
        draw_shape(&v);
      }
    if (k) return;
    for (i = 0; i < T->nb; i++) if (!T->b[i].page && T->b[i].shade != NO_COLOR) rect(X(x + T->b[i].x), Y(y + T->b[i].y), T->b[i].w * g_s, T->b[i].h * g_s, T->b[i].shade, 1);
    decos(T, 0, x, y, 1);
    for (i = 0; i < T->nv; i++) if (!T->v[i].page) draw_line(d->s.p[T->v[i].p], vline(d, &T->v[i]), x + T->v[i].x, y + T->v[i].y, T->v[i].li ? NULL : T->label[T->v[i].p]);
    decos(T, 0, x, y, 0);
  }
}
static Pos g_img = { -1, 0 };
static Box g_img_box;                              /* the picture that is selected */
static struct {
  int kind, moved, tbl, col, mark;
  double x, y, x0, y0;
  float v0;
  Pos a, b;
  int clicks;
  double t;
} M;
enum { M_NONE, M_SEL, M_VBAR, M_HBAR, M_IMG, M_COL, M_RULER };
static void draw_hf(const Layout *L, int foot, int page) {
  char s[512];
  CharFmt f;
  float pt, x, y;
  const Doc *t = hf_doc(D, foot, page);
  if (t) draw_doc(t, 0, 0);
  else if (hf_place(D, L, foot, page, s, sizeof s, &f, &pt, &x, &y)) draw_str(s, &f, pt, x, y, ink(f.color));
}
static void draw_pages(void) {
  Layout *L = doc_layout(D);
  int pg, i, k, j, r0, c0, r1, c1, cells, sel = has_sel(D);
  Pos a, b;
  float ph = L->ph * K();
  sel_range(D, &a, &b);
  cells = sel ? sel_cells(D, &r0, &c0, &r1, &c1) : 0;
  if (cells && r0 == r1 && c0 == c1) cells = 0;
  if (cells) {
    const Cell *e = &CELL(tbl_find(D, D->s.p[a.p]->tbl), r0, c0);
    if (r0 + e->rs - 1 >= r1 && c0 + e->cs - 1 >= c1) cells = 0;
  }
  g_img.p = -1;
  if (sel && a.p == b.p && b.o == a.o + 1 && fmt_get(D->s.p[a.p]->t[a.o].f)->kind == K_IMAGE) g_img = a;
  g_s = K() * g_px;
  clip(g_view);
  for (pg = 0; pg < L->npages; pg++) {
    float x = page_x(L), y = page_y(L, pg);
    if (y > g_view.y + g_view.h || y + ph < g_view.y) continue;
    g_ox = floorf(x * g_px + .5f);
    g_oy = floorf(y * g_px + .5f);
    for (i = 4; i > 0; i--) rect(g_ox - (float)i * g_px, g_oy - (float)(i - 2) * g_px, L->pw * g_s + 2 * (float)i * g_px, L->ph * g_s + 2 * (float)i * g_px, 0x20302A, .035f);
    rect(g_ox, g_oy, L->pw * g_s, L->ph * g_s, 0xFFFFFF, 1);
    for (i = 0; i < L->nsh; i++) if (L->sh[i].page == pg && shape_get(L->sh[i].id)->below) draw_shape(&L->sh[i]);
    for (i = 0; i < L->nb; i++) if (L->b[i].page == pg && L->b[i].shade != NO_COLOR) rect(X(L->b[i].x), Y(L->b[i].y), L->b[i].w * g_s, L->b[i].h * g_s, L->b[i].shade, 1);
    decos(L, pg, 0, 0, 1);
    for (i = L->pv[pg]; i < L->nv && L->v[i].page <= pg + 1; i++) {
      const VLine *v = &L->v[i];
      const PLine *l = vline(D, v);
      const Para *q = D->s.p[v->p];
      if (v->page != pg || y + (v->y + l->h + 40) * K() < g_view.y || y + (v->y - 40) * K() > g_view.y + g_view.h) continue;
      draw_line(q, l, v->x, v->y, v->li ? NULL : L->label[v->p]);
      if (sel && !cells && !v->rep && v->p >= a.p && v->p <= b.p) {
        int s = v->p == a.p && a.o > l->a ? a.o : l->a, e = v->p == b.p && b.o < l->b ? b.o : l->b, tail = v->p < b.p && l->b == q->n;
        if (s <= e && (s < e || tail) && s <= l->b) {
          float *xs = line_xs(q, l), w = xs[e - l->a] - xs[s - l->a] + (tail ? 4 : 0);
          rect(X(v->x + xs[s - l->a]), Y(v->y), w * g_s, l->h * g_s, 0x3C8C5A, .28f);
        }
      }
      if (g_img.p == v->p && g_img.o >= l->a && g_img.o < l->b && !v->rep) {
        Image *im = image_get(fmt_get(q->t[g_img.o].f)->obj);
        float *xs = line_xs(q, l), w = xs[g_img.o - l->a + 1] - xs[g_img.o - l->a], h;
        if (im->w < w) w = im->w;
        h = im->h * w / im->w;
        g_img_box = (Box) {
          x + (v->x + xs[g_img.o - l->a]) * K(), y + (v->y + l->asc - h) * K(), w * K(), h * K()
        };
      }
    }
    for (i = 0; i < L->nb; i++) if (L->b[i].page == pg) {
        const VBox *z = &L->b[i];
        if (!z->borders) frame(X(z->x), Y(z->y), z->w * g_s + 1, z->h * g_s + 1, 1, 0x9FB8C8, .5f);
        if (cells && z->tbl == D->s.p[a.p]->tbl && z->row >= r0 && z->row <= r1 && z->col >= c0 && z->col <= c1) rect(X(z->x), Y(z->y), z->w * g_s, z->h * g_s, 0x3C8C5A, .28f);
      }
    decos(L, pg, 0, 0, 0);
    if (D->s.pg.sep) for (i = 1; i < L->cols; i++) rect(X(L->ml + (L->cw + L->gap) * (float)i - L->gap / 2), Y(L->mt), g_px, L->th * g_s, 0x888888, 1);
    for (i = k = 0; i < L->nnt; i++) if (L->nt[i].page == pg) {
        Note *n = note_get(L->nt[i].id);
        float ny = L->nt[i].y, nx = L->nt[i].x;
        char s[16];
        CharFmt f = D->s.st[ST_NORMAL].cf;
        if (i && L->nt[i - 1].page == pg && L->nt[i - 1].x != nx) k = 0;
        if (!k++) rect(X(nx), Y(ny - 5), 144 * g_s, g_px, 0x666666, 1);
        snprintf(s, sizeof s, "%d", L->nt[i].no);
        draw_str(s, &f, 6.5f, nx, ny + 7, 0x16181A);
        for (j = 0; j < n->para->lay->nl; j++) {
          draw_line(n->para, &n->para->lay->l[j], nx + 16, ny, NULL);
          ny += n->para->lay->l[j].h;
        }
      }
    for (i = 0; i < L->nsh; i++) if (L->sh[i].page == pg && !shape_get(L->sh[i].id)->below) draw_shape(&L->sh[i]);
    draw_hf(L, 0, pg);
    draw_hf(L, 1, pg);
  }
  if (g_img.p >= 0) {
    Box z = g_img_box;
    frame(z.x * g_px, z.y * g_px, z.w * g_px, z.h * g_px, 2 * g_px, ACCENT, 1);
    rect((z.x + z.w - 5) * g_px, (z.y + z.h - 5) * g_px, 10 * g_px, 10 * g_px, ACCENT, 1);
  }
}
static void draw_caret(void) {
  Layout *L = doc_layout(D);
  int pg;
  float x, y, h;
  const char *pre = luna_ime_preedit();
  Pos p = D->s.car;
  float cl = L->ml + (float)L->v[caret_rect(D, p, D->aff, &pg, &x, &y, &h)].col * (L->cw + L->gap);
  g_caret = (Box) {
    page_x(L) + x * K(), page_y(L, pg) + y * K(), 1, h * K()
  };
  if (pre && *pre && luna_focused_element() < 0) {                            /* text that is still being converted */
    CharFmt f = cur_fmt(D);
    float pt = f.hps / 2.f, w = text_width(pre, f.font, pt), b, as, ht, m = cl + L->cw;
    g_ox = floorf(page_x(L) * g_px + .5f);
    g_oy = floorf(page_y(L, pg) * g_px + .5f);
    font_metrics(f.font, f.b, f.i, &as, &ht);
    b = y + (h - ht * pt) / 2 + as * pt;
    if (x + w > m) x = fmaxf(m - w, cl);
    rect(X(x), Y(y), w * g_s, h * g_s, 0xEAF4ED, 1);
    draw_str(pre, &f, pt, x, b, ink(f.color));
    rect(X(x), Y(y + h) - g_px, w * g_s, g_px, ACCENT, 1);
    g_caret.x = page_x(L) + (x + w) * K();
  }
  if (!has_sel(D) && g_focus && luna_focused_element() < 0 && fmod(g_now - g_blink, 1.06) < .56) rect(g_caret.x * g_px - g_px / 2, g_caret.y * g_px, fmaxf(1.4f * g_px, 1), g_caret.h * g_px, 0x101010, 1);
}
static int bars(Box *v, Box *h) {                                               /* scroll bar thumbs */
  Layout *L = doc_layout(D);
  float H = doc_h(L), W = L->pw * K() + GAP * 2, t;
  int r = 0;
  if (H > g_view.h) {
    t = fmaxf(g_view.h * g_view.h / H, 30);
    *v = (Box) {
      g_view.x + g_view.w - 11, g_view.y + (g_view.h - t) * g_sy / (H - g_view.h), 9, t
    };
    r |= 1;
  }
  if (W > g_view.w) {
    t = fmaxf(g_view.w * g_view.w / W, 30);
    *h = (Box) {
      g_view.x + (g_view.w - t) * g_sx / (W - g_view.w), g_view.y + g_view.h - 11, t, 9
    };
    r |= 2;
  }
  return r;
}
static void ruler_geo(float *o, float *w) {                                     /* left edge of the text and its width, logical px */
  Layout *L = doc_layout(D);
  int i = find_vline(D, D->s.car, D->aff);
  const Para *p = D->s.p[D->s.car.p];
  *o = page_x(L) + (i >= 0 ? L->v[i].x : L->ml) * K();
  *w = (p->tbl && p->lay ? p->lay->w : L->cw) * K();
}
static void draw_ruler(void) {
  Layout *L = doc_layout(D);
  float x0, w, k = K(), X0 = page_x(L), cy = g_rul.y + g_rul.h / 2, m = 72 / 25.4f * k;
  int i;
  const ParaFmt *f = &D->s.p[D->s.car.p]->pf;
  CharFmt cf = D->s.st[ST_NORMAL].cf;
  char s[8];
  if (!g_ruler || g_rul.h < 5) return;
  clip(g_rul);
  ruler_geo(&x0, &w);
  cf.font = (uint16_t)str_id("sans");
  cf.b = cf.i = 0;
  rect(X0 * g_px, (g_rul.y + 4) * g_px, L->pw * k * g_px, (g_rul.h - 8) * g_px, 0xDCE1DD, 1);
  rect(x0 * g_px, (g_rul.y + 4) * g_px, w * g_px, (g_rul.h - 8) * g_px, 0xFFFFFF, 1);
  g_ox = g_oy = 0;
  g_s = g_px;
  for (i = (int)((X0 - x0) / m); (float)i * m < X0 + L->pw * k - x0; i++) {
    float x = x0 + (float)i * m;
    if (i % 10 == 0 && i) {
      snprintf(s, sizeof s, "%d", abs(i / 10));
      draw_str(s, &cf, 9, x - text_width(s, cf.font, 9) / 2, cy + 3.4f, 0x5B6660);
    }
    else if (i % 5 == 0 || m > 4) rect(x * g_px, (cy - (i % 5 ? 1.5f : 3)) * g_px, g_px, (i % 5 ? 3 : 6) * g_px, 0x9AA59F, 1);
  }
  { float a = x0 + (float)(f->left + f->first) / 20 * k, b = x0 + (float)f->left / 20 * k, c = x0 + w - (float)f->right / 20 * k, t = g_rul.y + 2, e = g_rul.y + g_rul.h - 2, p = g_px;
    tri((a - 5) * p, t * p, (a + 5) * p, t * p, a * p, (t + 7) * p, ACCENT);
    tri((b - 5) * p, e * p, (b + 5) * p, e * p, b * p, (e - 7) * p, ACCENT);
    tri((c - 5) * p, e * p, (c + 5) * p, e * p, c * p, (e - 7) * p, ACCENT);
  }
}
static void follow_caret(void) {
  Layout *L = doc_layout(D);
  int pg;
  float x, y, h, t, m = 24;
  caret_rect(D, D->s.car, D->aff, &pg, &x, &y, &h);
  t = page_y(L, pg) + y * K();
  if (t < g_view.y + m) g_sy -= g_view.y + m - t;
  else if (t + h * K() > g_view.y + g_view.h - m) g_sy += t + h * K() - g_view.y - g_view.h + m;
  t = page_x(L) + x * K();
  if (t < g_view.x + m) g_sx -= g_view.x + m - t;
  else if (t > g_view.x + g_view.w - m) g_sx += t - g_view.x - g_view.w + m;
  clamp_scroll();
}

/* ── ribbon ────────────────────────────────────────────────────────── */
/* kind: 'g' group, 'n' second row, 'b' small button, 'B' large button, 'd' drop-down, 't' small button with text */
typedef struct {
  char tab, kind;
  const char *id;
  int icon;
  const char *label;
} Item;
static const Item items[] = {
  {'h','g',0,0,"Clipboard"}, {'h','B',"c-paste",0xf0ea,"Paste"}, {'h','r',0,0,0}, {'h','t',"c-cut",0xf0c4,"Cut"}, {'h','n',0,0,0}, {'h','t',"c-copy",0xf0c5,"Copy"},
  {'h','g',0,0,"Font"}, {'h','r',0,0,0}, {'h','d',"p-font",0,"font"}, {'h','d',"p-size",0,"size"}, {'h','b',"c-bigger",'+',0}, {'h','b',"c-smaller",'-',0}, {'h','n',0,0,0},
  {'h','b',"c-bold",0xf032,0}, {'h','b',"c-italic",0xf033,0}, {'h','b',"c-under",0xf0cd,0}, {'h','b',"c-strike",0xf0cc,0}, {'h','b',"c-sub",0xf12c,0}, {'h','b',"c-super",0xf12b,0}, {'h','b',"p-color",0xf031,0}, {'h','b',"p-hilite",0xf591,0}, {'h','b',"c-clear",0xf12d,0},
  {'h','g',0,0,"Paragraph"}, {'h','r',0,0,0}, {'h','b',"c-bullet",0xf0ca,0}, {'h','b',"c-number",0xf0cb,0}, {'h','b',"c-outdent",0xf03b,0}, {'h','b',"c-indent",0xf03c,0}, {'h','t',"p-line",0xf034,"Line spacing"}, {'h','n',0,0,0}, {'h','b',"c-left",0xf036,0}, {'h','b',"c-center",0xf037,0}, {'h','b',"c-right",0xf038,0}, {'h','b',"c-justify",0xf039,0}, {'h','t',"c-para",0xf1dd,"Details"},
  {'h','g',0,0,"Styles"}, {'h','r',0,0,0}, {'h','d',"p-style",0,"style"}, {'h','n',0,0,0}, {'h','t',"c-stylesel",0xf2f9,"Update to match"},
  {'h','g',0,0,"Edit"}, {'h','B',"c-find",0xf002,"Find and replace"},
  {'i','g',0,0,"Table"}, {'i','B',"c-table",0xf0ce,"Table"}, {'i','g',0,0,"Pictures and links"}, {'i','B',"c-image",0xf03e,"Picture"}, {'i','B',"c-link",0xf0c1,"Link"},
  {'i','g',0,0,"References"}, {'i','B',"c-note",0xf249,"Footnote"}, {'i','B',"c-toc",0xf03a,"Contents"}, {'i','g',0,0,"Comment"}, {'i','B',"c-comment",0xf075,"Comment"}, {'i','B',"c-nextcmt",0xf061,"Next"}, {'i','g',0,0,"Page layout"}, {'i','B',"c-header",0xf15c,"Header/footer"}, {'i','B',"c-break",0xf56e,"Page break"},
  {'i','g',0,0,"Text"}, {'i','B',"p-symbol",0xf534,"Symbol"}, {'i','B',"c-date",0xf133,"Date"},
  {'l','g',0,0,"Page setup"}, {'l','B',"p-paper",0xf15b,"Size"}, {'l','B',"c-orient",0xf2f9,"Portrait/landscape"}, {'l','B',"p-margin",0xf0b2,"Margins"}, {'l','B',"p-cols",0xf0db,"Column layout"}, {'l','B',"c-page",0xf013,"More settings"}, {'l','g',0,0,"Paragraph"}, {'l','B',"c-para",0xf1dd,"Indents and spacing"}, {'l','B',"c-pgbefore",0xf56e,"Page break before"},
  {'t','g',0,0,"Insert"}, {'t','B',"c-table",0xf0ce,"New table"}, {'t','r',0,0,0}, {'t','t',"t-0",0xf062,"Row above"}, {'t','t',"t-2",0xf060,"Column left"}, {'t','n',0,0,0}, {'t','t',"t-1",0xf063,"Row below"}, {'t','t',"t-3",0xf061,"Column right"},
  {'t','g',0,0,"Delete"}, {'t','r',0,0,0}, {'t','t',"t-4",0xf00d,"Rows"}, {'t','t',"t-5",0xf00d,"Columns"}, {'t','n',0,0,0}, {'t','t',"t-6",0xf2ed,"Delete table"}, {'t','g',0,0,"Cells"}, {'t','r',0,0,0}, {'t','t',"t-7",0xf066,"Merge"}, {'t','n',0,0,0}, {'t','t',"t-8",0xf065,"Unmerge"},
  {'t','g',0,0,"Design"}, {'t','r',0,0,0}, {'t','t',"p-shade",0xf575,"Shading"}, {'t','n',0,0,0}, {'t','t',"t-9",0xf0c8,"Borders"}, {'t','t',"t-10",0xf0c9,"Repeat header rows"},
  {'k','g',0,0,"Changes"}, {'k','B',"c-track",0xf044,"Track changes"}, {'k','B',"c-prevchg",0xf060,"Previous"}, {'k','B',"c-nextchg",0xf061,"Next"}, {'k','g',0,0,"Accept or reject"}, {'k','B',"c-accept",0xf00c,"Accept"}, {'k','B',"c-reject",0xf00d,"Reject"}, {'k','B',"c-acceptall",0xf058,"Accept all"}, {'k','B',"c-rejectall",0xf057,"Reject all"},
  {'k','g',0,0,"Comment"}, {'k','B',"c-comment",0xf075,"Comment"}, {'k','B',"c-nextcmt",0xf061,"Next"}, {'k','g',0,0,"Options"}, {'k','B',"c-author",0xf007,"Author name"},
  {'v','g',0,0,"Zoom"}, {'v','B',"c-zoomin",0xf00e,"Zoom in"}, {'v','B',"c-zoomout",0xf010,"Zoom out"}, {'v','B',"c-zoom100",0xf002,"100%"}, {'v','B',"c-fit",0xf07e,"Fit width"}, {'v','g',0,0,"View"}, {'v','B',"c-ruler",0xf545,"Ruler"}, {'v','B',"c-marks",0xf1dd,"Marks"}, {'v','g',0,0,"Document"}, {'v','B',"c-stats",0xf1ec,"Word count"}, {'v','B',"c-about",0xf05a,"Information"},
};
static const char *const tabs[][2] = { {"h", "Home"}, {"i", "Insert"}, {"l", "Layout"}, {"t", "Table"}, {"k", "Review"}, {"v", "View"} };
static char g_tab = 'h';
static void ribbon(Buf *o) {
  int i, grp = 0, rows = 0;
  const char *cap = "";
#define ENDROWS() do { if (rows) buf_str(o, "</div></div>"); rows = 0; } while (0)
#define ENDGRP() do { ENDROWS(); if (grp) { buf_fmt(o, "</div><div class=\"cap\">%s</div></div>", cap); } grp = 0; } while (0)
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

/* ── menus ─────────────────────────────────────────────────────────── */
typedef struct {
  char cmd[64], label[96];
  int icon, on;
} MItem;
static MItem g_menu[64];
static int g_nmenu, g_menu_on, g_pal;
static char g_from[32];
static void menu_close(void) {
  if (g_menu_on) {
    g_menu_on = 0;
    show(E_MENU, 0);
  }
}
static void mi(const char *cmd, const char *label, int icon, int on) {
  if (g_nmenu < 64) {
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
static const uint32_t palette[] = { 0x000000, 0x404040, 0x7F7F7F, 0xBFBFBF, 0xE5E7EB, 0xFFFFFF, 0x7F1D1D, 0xC00000, 0xFF0000, 0xF87171, 0xFECACA, 0xFDE8E8, 0x7C2D12, 0xC55A11, 0xED7D31, 0xFDBA74, 0xFED7AA, 0xFFF1E0, 0x7F6000, 0xBF9000, 0xFFC000, 0xFFFF00, 0xFFF2CC, 0xFFFBE6, 0x14532D, 0x2F6B3C, 0x00B050, 0x86EFAC, 0xC6E0B4, 0xE8F5E9, 0x1F3864, 0x0B5CAD, 0x0070C0, 0x7DB8E8, 0xBDD7EE, 0xE6F1FA, 0x4C1D95, 0x7030A0, 0xA855F7, 0xD8B4FE, 0xE9D5FF, 0xF6EEFE };
static void palette_open(int kind, float x, float y) {
  Buf o = {0};
  int i;
  g_pal = kind;
  g_nmenu = 0;
  buf_fmt(&o, "<div class=\"mi\" id=\"k-none\" onclick=\"cmd\"><span class=\"ic\">%s</span><span>%s</span></div><div class=\"sws\">", ic(0xf05e), kind == 'c' ? _("Automatic") : _("None"));
  for (i = 0; i < COUNT(palette); i++) buf_fmt(&o, "<div class=\"sw\" id=\"k-%06X\" style=\"background:#%06X\" onclick=\"cmd\"></div>", palette[i], palette[i]);
  buf_str(&o, "</div>");
  menu_place(&o, x, y, 172, 214);
}
static const float sizes[] = { 8, 9, 10, 10.5f, 11, 12, 14, 16, 18, 20, 24, 28, 32, 36, 48, 60, 72, 96 };
static void menu_for(const char *id) {
  Box b = el_box(by_id(id));
  CharFmt f = cur_fmt(D);
  const Para *p = D->s.p[D->s.car.p];
  char c[64], t[64];
  int i;
  float w = 190, y = b.y + b.h + 3;
  if (g_menu_on && !strcmp(g_from, id)) {
    menu_close();
    return;
  }
  snprintf(g_from, sizeof g_from, "%s", id);
  g_nmenu = 0;
  if (!strcmp(id, "p-color")) {
    palette_open('c', b.x, y);
    return;
  }
  if (!strcmp(id, "p-hilite")) {
    palette_open('h', b.x, y);
    return;
  }
  if (!strcmp(id, "p-shade")) {
    palette_open('s', b.x, y);
    return;
  }
  if (!strcmp(id, "p-font")) {
    w = 240;
    for (i = 0; font_list[i]; i++) {
      snprintf(c, sizeof c, "font:%s", font_list[i]);
      mi(c, font_list[i], 0, !strcmp(font_list[i], str_get(f.font)));
    }
  }
  else if (!strcmp(id, "p-size")) {
    w = 90;
    for (i = 0; i < COUNT(sizes); i++) {
      snprintf(c, sizeof c, "size:%g", sizes[i]);
      snprintf(t, sizeof t, "%g", sizes[i]);
      mi(c, t, 0, f.hps == (int)(sizes[i] * 2));
    }
  }
  else if (!strcmp(id, "p-style")) for (i = 0; i < ST_COUNT; i++) {
      snprintf(c, sizeof c, "style:%d", i);
      mi(c, style_label[i], 0, p->pf.style == i);
    }
  else if (!strcmp(id, "p-line")) {
    static const int l[] = { 100, 115, 125, 150, 200, 250, 300 };
    w = 130;
    for (i = 0; i < COUNT(l); i++) {
      snprintf(c, sizeof c, "line:%d", l[i]);
      snprintf(t, sizeof t, _("%g lines"), l[i] / 100.);
      mi(c, t, 0, !p->pf.rule && p->pf.line == LINE_PCT(l[i]));
    }
  }
  else if (!strcmp(id, "p-paper")) {
    mi("paper:11906x16838", "A4 (210 × 297 mm)", 0, 0);
    mi("paper:16838x23811", "A3 (297 × 420 mm)", 0, 0);
    mi("paper:8391x11906", "A5 (148 × 210 mm)", 0, 0);
    mi("paper:10318x14570", "B5 (182 × 257 mm)", 0, 0);
    mi("paper:14570x20636", "B4 (257 × 364 mm)", 0, 0);
    mi("paper:12240x15840", "Letter (8.5 × 11 in)", 0, 0);
    mi("paper:5669x8391", _("Postcard (100 × 148 mm)"), 0, 0);
    w = 220;
    for (i = 0; i < g_nmenu; i++) {
      int pw, ph;
      sscanf(g_menu[i].cmd, "paper:%dx%d", &pw, &ph);
      g_menu[i].on = abs(pw - D->s.pg.w) < 20 || abs(pw - D->s.pg.h) < 20;
    }
  }
  else if (!strcmp(id, "p-cols")) {
    mi("cols:1", _("1 column"), 0, D->s.pg.cols < 2);
    mi("cols:2", _("2 columns"), 0, D->s.pg.cols == 2);
    mi("cols:3", _("3 columns"), 0, D->s.pg.cols == 3);
    mi("cols:4", _("4 columns"), 0, D->s.pg.cols == 4);
    mi("cols:0", _("Line between columns"), 0, D->s.pg.sep);
  }
  else if (!strcmp(id, "p-margin")) {
    mi("margin:30", _("Normal (30 mm)"), 0, 0);
    mi("margin:25", _("Slightly narrow (25 mm)"), 0, 0);
    mi("margin:13", _("Narrow (13 mm)"), 0, 0);
    mi("margin:45", _("Wide (45 mm)"), 0, 0);
    mi("c-page", _("More settings…"), 0xf013, 0);
  }
  else if (!strcmp(id, "p-symbol")) {
    static const char *const s[] = { "…", "—", "・", "※", "→", "←", "↑", "↓", "●", "○", "■", "□", "◆", "★", "☆", "✓", "①", "②", "③", "④", "⑤", "℃", "％", "±", "×", "÷", "≠", "≦", "≧", "∞", "√", "∑", "α", "β", "π", "Ω", "©", "®", "™", "€", "£", "¥", "〒", "々", "〆", "「」", "『』", "【】" };
    Buf o = {0};
    buf_str(&o, "<div class=\"sws sy\">");
    for (i = 0; i < COUNT(s); i++) {
      snprintf(c, sizeof c, "text:%s", s[i]);
      mi(c, s[i], 0, 0);
      buf_fmt(&o, "<div class=\"sl\" id=\"m-%d\" onclick=\"cmd\">%s</div>", i, s[i]);
    }
    buf_str(&o, "</div>");
    menu_place(&o, b.x, y, 282, 208);
    return;
  }
  else if (!strcmp(id, "p-file")) {
    const char *k = MAC ? "⌘" : "Ctrl+";
    char q[4][64];
    snprintf(q[0], 64, _("New  %sN"), k);
    snprintf(q[1], 64, _("Open…  %sO"), k);
    snprintf(q[2], 64, _("Save  %sS"), k);
    snprintf(q[3], 64, _("Export as PDF…  %sP"), k);
    w = 236;
    mi("c-new", q[0], 0xf15b, 0);
    mi("c-open", q[1], 0xf07c, 0);
    mi("", "", 0, 0);
    mi("c-save", q[2], 0xf0c7, 0);
    mi("save:docx", _("Save as Word document (.docx)…"), 0xf56d, 0);
    mi("save:rtf", _("Save as rich text (.rtf)…"), 0xf56d, 0);
    mi("save:html", _("Save as web page (.html)…"), 0xf56d, 0);
    mi("save:md", _("Save as Markdown (.md)…"), 0xf56d, 0);
    mi("save:txt", _("Save as text (.txt)…"), 0xf56d, 0);
    mi("", "", 0, 0);
    mi("save:pdf", q[3], 0xf1c1, 0);
    mi("", "", 0, 0);
    mi("c-title", _("Document title…"), 0xf02b, 0);
    mi("c-stats", _("Word count…"), 0xf1ec, 0);
    mi("c-about", _("About bWord"), 0xf05a, 0);
    if (!MOBILE) mi("c-quit", _("Quit"), 0xf011, 0);
  } else return;
  menu_open(b.x, y, w);
}
static void context_menu(float x, float y) {
  const Para *p = D->s.p[D->s.car.p];
  CharFmt f = p->n ? *fmt_get(p->t[D->s.car.o < p->n ? D->s.car.o : p->n - 1].f) : cur_fmt(D);
  g_nmenu = 0;
  g_from[0] = 0;
  if (has_sel(D)) {
    mi("c-cut", _("Cut"), 0xf0c4, 0);
    mi("c-copy", _("Copy"), 0xf0c5, 0);
  }
  mi("c-paste", _("Paste"), 0xf0ea, 0);
  if (MOBILE) mi("c-all", _("Select all"), 0xf246, 0);
  mi("", "", 0, 0);
  if (f.link) {
    mi("c-openlink", _("Open link"), 0xf08e, 0);
    mi("c-link", _("Edit link…"), 0xf0c1, 0);
    mi("c-unlink", _("Remove link"), 0xf127, 0);
  }
  else mi("c-link", _("Link…"), 0xf0c1, 0);
  if (p->tbl) {
    mi("", "", 0, 0);
    mi("t-0", _("Insert rows above"), 0xf062, 0);
    mi("t-1", _("Insert Row Below"), 0xf063, 0);
    mi("t-2", _("Insert columns left"), 0xf060, 0);
    mi("t-3", _("Insert Column Right"), 0xf061, 0);
    mi("t-4", _("Delete rows"), 0, 0);
    mi("t-5", _("Delete columns"), 0, 0);
    mi("t-7", _("Merge cells"), 0xf066, 0);
    mi("t-8", _("Split cells"), 0xf065, 0);
    mi("t-6", _("Delete table"), 0xf2ed, 0);
  }
  else {
    mi("c-para", _("Paragraph…"), 0xf1dd, 0);
    mi("c-note", _("Insert footnote…"), 0xf249, 0);
    mi("c-comment", comment_at(D, D->s.car, NULL, NULL) ? _("Edit comment…") : _("Comment…"), 0xf075, 0);
  }
  menu_open(x, y, 200);
}

/* ── dialogs ───────────────────────────────────────────────────────── */
/* ── settings: one "key=value" per line ────────────────────────────── */
static int author_named(void) {
  return strcmp(author(), _("Author")) != 0;
}
#ifdef __EMSCRIPTEN__
EM_JS(int, web_set, (const char *v), { try {
  localStorage.setItem('bword.author', UTF8ToString(v));
  return 1;
} catch (e) {
  return 0;
}
                                     });
EM_JS(void, web_get, (char *o, int cap), { let v = null; try {
  v = localStorage.getItem('bword.author');
} catch (e) {} stringToUTF8(v || "", o, cap); });
static int settings_save(void) {
  return web_set(author_named() ? author() : "");
}
static void settings_load(void) {
  char t[400];
  web_get(t, sizeof t);
  author_set(t);
}
#else
/* The folder for the application's own files, or one in it. */
static int app_dir(char *o, size_t cap, const char *sub, int mk) {
  char p[1100];
  int n = 0;
#ifdef _WIN32
  const wchar_t *h = _wgetenv(L"APPDATA");
  char u[1000];
  if (!h || !WideCharToMultiByte(CP_UTF8, 0, h, -1, u, sizeof u, NULL, NULL)) return 0;
  n = snprintf(p, sizeof p, "%s/" WC_NAME, u);
#elif defined(__ANDROID__)
  const char *h = luna_android_activity() ? luna_android_activity()->internalDataPath : NULL;
  if (!h) return 0;
  n = snprintf(p, sizeof p, "%s", h);
#elif defined(__APPLE__)
  const char *h = getenv("HOME");
  if (!h || !*h) return 0;
  n = snprintf(p, sizeof p, "%s/Library/Application Support/" WC_NAME, h);
#else
  const char *h = getenv("HOME"), *x = getenv("XDG_CONFIG_HOME");
  if (x && *x == '/') n = snprintf(p, sizeof p, "%s/bword", x);
  else if (h && *h) n = snprintf(p, sizeof p, "%s/.config/bword", h);
  else return 0;
#endif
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
static FILE *settings_open(int wr) {
  char d[1100], p[1200];
  if (!app_dir(d, sizeof d, "", wr)) return NULL;
  snprintf(p, sizeof p, "%s/settings.txt", d);
  return file_open(p, wr ? "wb" : "rb");
}
static int settings_save(void) {
  FILE *f = settings_open(1);
  int ok;
  if (!f) return 0;
  ok = fprintf(f, "author=%s\n", author_named() ? author() : "") > 0;
  return !fclose(f) && ok;
}
static void settings_load(void) {
  FILE *f = settings_open(0);
  char t[400];
  if (!f) return;
  while (fgets(t, sizeof t, f)) if (!strncmp(t, "author=", 7)) author_set(t + 7);
  fclose(f);
}
#endif
enum { DL_NONE, DL_INFO, DL_SAVE, DL_LOST, DL_TABLE, DL_LINK, DL_NOTE, DL_COMMENT, DL_HEADER, DL_PAGE, DL_PARA, DL_TITLE, DL_AUTHOR, DL_REC, DL_FILES };
static int g_dlg, g_seg[4];
static char g_after[1100], g_dlg_path[1024];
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
  if (kind != DL_INFO) buf_fmt(o, "<div class=\"btn\" id=\"d-no\" onclick=\"cmd\">%s</div>", kind == DL_REC ? _("Later") : _("Cancel"));
  if (ok) buf_fmt(o, "<div class=\"btn pri\" id=\"d-ok\" onclick=\"cmd\">%s</div>", ok);
  buf_str(o, "</div>");
  g_dlg = kind;
  html(E_DLG, o->p);
  free(o->p);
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
    char t[600];
    e = s + strcspn(s, "\n");
    snprintf(t, sizeof t, "%.*s", (int)(e - s), s);
    buf_str(&o, "<div class=\"dm\">");
    hesc(&o, t);
    buf_str(&o, "</div>");
  }
  dlg_open(DL_INFO, &o, "OK", NULL, NULL);
}
static char *dup_str(const char *s) {
  char *p = xalloc(strlen(s) + 1);
  strcpy(p, s);
  return p;
}
static void link_range(void) {                                                  /* caret inside a link: select all of it */
  Pos c = D->s.car;
  const Para *p = D->s.p[c.p];
  int a = c.o, b = c.o, l;
  if (has_sel(D) || !p->n) return;
  l = c.o < p->n ? fmt_get(p->t[c.o].f)->link : 0;
  if (!l && c.o) l = fmt_get(p->t[c.o - 1].f)->link;
  if (!l) return;
  while (a > 0 && fmt_get(p->t[a - 1].f)->link == l) a--;
  while (b < p->n && fmt_get(p->t[b].f)->link == l) b++;
  set_caret(D, (Pos) {
    c.p, a
  }, 0);
  set_caret(D, (Pos) {
    c.p, b
  }, 1);
}
static int cur_link(void) {
  Pos a, b;
  sel_range(D, &a, &b);
  const Para *p = D->s.p[a.p];
  int l = a.o < p->n ? fmt_get(p->t[a.o].f)->link : 0;
  return l || !a.o || has_sel(D) ? l : fmt_get(p->t[a.o - 1].f)->link;
}
static void dlg_show(int k) {
  Buf o = {0};
  static const char *const al[3] = { "Left", "Centre", "Right" };
  if (k == DL_TABLE) {
    dlg_head(&o, _("Insert table"));
    buf_str(&o, "<div class=\"cols\">");
    dlg_num(&o, _("Row count"), "d-a", 3);
    dlg_num(&o, _("Column count"), "d-b", 3);
    buf_str(&o, "</div>");
    dlg_open(k, &o, _("Insert"), NULL, "d-a");
  }
  else if (k == DL_LINK) {
    link_range();
    char *t = has_sel(D) ? sel_text(D) : dup_str("");
    int l = cur_link();
    dlg_head(&o, _("Link"));
    if (!has_sel(D)) dlg_in(&o, _("Text to show"), "d-b", t);
    dlg_in(&o, _("Address (URL)"), "d-a", l ? str_get(l) : "https://");
    free(t);
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_NOTE) {
    int id = 0;
    Pos a, b;
    sel_range(D, &a, &b);
    if (b.o == a.o + 1 && a.p == b.p && fmt_get(D->s.p[a.p]->t[a.o].f)->kind == K_NOTE) id = fmt_get(D->s.p[a.p]->t[a.o].f)->obj;
    dlg_head(&o, id ? _("Edit footnote") : _("Insert footnote"));
    dlg_in(&o, _("Footnote text (shown at the foot of the page)"), "d-a", id ? note_get(id)->text : "");
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_COMMENT) {
    Pos a, b;
    int id = comment_at(D, D->s.car, NULL, NULL);
    char who[200], when[64];
    const char *s = "";
    Buf t = {0};
    buf_str(&t, "");
    if (!id && !has_sel(D)) {
      word_at(D, D->s.car, &a, &b);
      if (pos_cmp(a, b) >= 0) {
        toast(_("Select the text to comment on"));
        free(t.p);
        return;
      }
      set_caret(D, a, 0);
      set_caret(D, b, 1);
      touch();
    }
    if (id) comment_parts(id, who, sizeof who, when, sizeof when, &s);
    for (; *s; s++) if (*s == '\n') buf_str(&t, "⏎");
      else buf_add(&t, s, 1);
    buf_str(&t, "");
    dlg_head(&o, id ? _("Edit comment") : _("Insert comment"));
    dlg_in(&o, _("Comment (not printed and not in PDFs)"), "d-a", t.p);
    free(t.p);
    dlg_open(k, &o, "OK", id ? _("Delete") : NULL, "d-a");
  }
  else if (k == DL_HEADER) {
    dlg_head(&o, _("Header and footer"));
    dlg_in(&o, _("Page header"), "d-a", str_get(D->s.hdr));
    dlg_seg(&o, 0, D->s.hal, al, 3);
    dlg_in(&o, _("Page footer"), "d-b", str_get(D->s.ftr));
    dlg_seg(&o, 1, D->s.fal, al, 3);
    buf_str(&o, "<div class=\"dl\">{page} page number   {pages} number of pages   {title} title   {date} date</div>");
    dlg_open(k, &o, "OK", _("Show page numbers"), "d-a");
  }
  else if (k == DL_PAGE) {
    const PageSetup *g = &D->s.pg;
    static const char *const or[2] = { "Portrait", "Landscape" };
    dlg_head(&o, _("Page setup (mm)"));
    buf_str(&o, "<div class=\"cols\">");
    dlg_num(&o, _("Width"), "d-a", round(g->w / MM * 10) / 10);
    dlg_num(&o, _("Height"), "d-b", round(g->h / MM * 10) / 10);
    buf_str(&o, "</div>");
    dlg_seg(&o, 0, g->w > g->h, or, 2);
    buf_str(&o, "<div class=\"cols\">");
    dlg_num(&o, _("Top margin"), "d-c", round(g->t / MM * 10) / 10);
    dlg_num(&o, _("Bottom margin"), "d-d", round(g->b / MM * 10) / 10);
    buf_str(&o, "</div><div class=\"cols\">");
    dlg_num(&o, _("Left margin"), "d-e", round(g->l / MM * 10) / 10);
    dlg_num(&o, _("Right margin"), "d-f", round(g->r / MM * 10) / 10);
    buf_str(&o, "</div>");
    dlg_open(k, &o, "OK", NULL, NULL);
  }
  else if (k == DL_PARA) {
    const ParaFmt *f = &D->s.p[D->s.car.p]->pf;
    dlg_head(&o, _("Paragraph"));
    buf_str(&o, "<div class=\"cols\">");
    dlg_num(&o, _("Left indent (mm)"), "d-a", round(f->left / MM * 10) / 10);
    dlg_num(&o, _("Right indent (mm)"), "d-b", round(f->right / MM * 10) / 10);
    buf_str(&o, "</div>");
    dlg_num(&o, _("First line (mm, negative = hanging)"), "d-c", round(f->first / MM * 10) / 10);
    buf_str(&o, "<div class=\"cols\">");
    dlg_num(&o, _("Before paragraph (pt)"), "d-d", f->before / 20.);
    dlg_num(&o, _("After paragraph (pt)"), "d-e", f->after / 20.);
    buf_str(&o, "</div>");
    dlg_num(&o, f->rule == LINE_EXACT ? _("Line spacing (exact, pt)") : f->rule ? _("Line spacing (at least, pt)") : _("Line spacing (%)"), "d-f", f->rule ? f->line / 20. : round(f->line / .24) / 10);
    dlg_open(k, &o, "OK", NULL, NULL);
  }
  else if (k == DL_TITLE) {
    dlg_head(&o, _("Document title"));
    dlg_in(&o, _("Used for {title} in headers and in the PDF information"), "d-a", str_get(D->s.title));
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_AUTHOR) {
    dlg_head(&o, _("Author name"));
    dlg_in(&o, _("Name for your next comments and tracked changes"), "d-a", author_named() ? author() : "");
    buf_str(&o, "<div class=\"dl\">It stays in saved documents. If empty, “Author” is used.</div>");
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
}

/* ── files ─────────────────────────────────────────────────────────── */
enum { FK_OPEN, FK_IMAGE, FK_SAVE };
static int g_fk;
static char g_fext[8];
static void run(const char *c);
static void go(Pos p, int shift, int aff);
static void set_doc(Doc *d, const char *path) {
  doc_free(D);
  D = d;
  snprintf(g_path, sizeof g_path, "%s", path);
  g_sx = g_sy = 0;
  changed();
  if (*d->lost) {
    char t[600];
    snprintf(t, sizeof t, _("This document has parts that bWord cannot handle.\nThey are not shown and are lost when you save: %s\nTo keep the original, save under another name."), d->lost);
    info(_("Some parts could not be read"), t);
  }
}
static void insert_image(const char *path) {
  size_t n;
  unsigned char *b = file_read(path, &n);
  int id = b && n < 0x7FFFFFFF ? image_add(b, (int)n, 0, 0) : 0;
  Image *im;
  float w = (float)page_colw(&D->s.pg) / 20;
  free(b);
  if (!id) {
    info(_("Cannot insert the picture"), _("Choose a PNG, JPEG, GIF or BMP picture."));
    return;
  }
  im = image_get(id);
  if (im->w > w) id = image_resized(id, w, im->h * w / im->w);
  ed_object(D, K_IMAGE, id);
  changed();
}
static int is_image(const char *p) {
  static const char *const e[] = { "png", "jpg", "jpeg", "gif", "bmp" };
  char x[8];
  int i;
  const char *q = path_ext(p);
  for (i = 0; q[i] && i < 7; i++) x[i] = (char)(q[i] | 32);
  x[i] = 0;
  for (i = 0; i < COUNT(e); i++) if (!strcmp(e[i], x)) return 1;
  return 0;
}
static void open_file(const char *path) {
  char err[300], p[1024];
  snprintf(p, sizeof p, "%s", path);
  Doc *d = doc_open(p, err, sizeof err);
  if (d) set_doc(d, p);
  else info(_("Cannot open"), err);
}
#ifdef __EMSCRIPTEN__
EM_JS(void, web_open, (int image), {
  const i = document.createElement('input'); i.type = 'file'; i.accept = image ? 'image/*' : '.docx,.doc,.dot,.rtf,.html,.htm,.txt,.md,.markdown,.pages';
  i.onchange = async () => { if (!i.files[0]) return; const p = '/' + i.files[0].name.replaceAll('/', '_'); FS.writeFile(p, new Uint8Array(await i.files[0].arrayBuffer())); const n = lengthBytesUTF8(p) + 1, q = _malloc(n); stringToUTF8(p, q, n); _web_opened(q); _free(q); };
  i.click();
});
EM_JS(void, web_download, (const char *path), { const p = UTF8ToString(path), a = document.createElement('a'); a.href = URL.createObjectURL(new Blob([FS.readFile(p)])); a.download = p.split('/').pop(); a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 5000); });
EMSCRIPTEN_KEEPALIVE void web_opened(const char *p) {
  char c[1100];
  snprintf(c, sizeof c, "%s:%s", g_fk == FK_IMAGE ? "image" : "open", p);
  post(c);
}
#endif
static int save_to(const char *path) {
  char err[300], p[1100];
  const char *e = path_ext(path);
  int pdf, copy;
  snprintf(p, sizeof p, *e ? "%s" : "%s.docx", path);
  pdf = !strcmp(path_ext(p), "pdf");
  copy = pdf;
  if (!doc_save(D, p, err, sizeof err)) {
    info(_("Cannot save"), err);
    return 0;
  }
#ifdef __EMSCRIPTEN__
  web_download(p);
#endif
  if (!copy) {
    snprintf(g_path, sizeof g_path, "%.1000s", p);
    doc_saved(D);
    D->lost[0] = 0;
  }
  toast(pdf ? _("Exported as PDF") : !strcmp(path_ext(p), "txt") ? _("Saved (plain text keeps no formatting)") : !strcasecmp(path_ext(p), "md") || !strcasecmp(path_ext(p), "markdown") ? _("Saved (formatting that Markdown does not have, such as colours and positions, is not kept)") : !pdf && strcmp(path_ext(p), "docx") && (comment_next(D, (Pos) {
    0, 0
  }, &(Pos) {
    0, 0
  }) || change_next(D, (Pos) {
    0, 0
  }, &(Pos) {
    0, 0
  })) ? _("Saved (this format keeps no comments or tracked changes)") : _("Saved"));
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
    const char *x = path_ext(e->d_name);
    if (e->d_name[0] == '.') continue;
    snprintf(p, sizeof p, "%s/%s", g_dir, e->d_name);
    dir = !stat(p, &st) && S_ISDIR(st.st_mode) && strcasecmp(x, "pages");
    if (dir || (g_fk == FK_IMAGE ? is_image(p) : !strcasecmp(x, "docx") || !strcasecmp(x, "doc") || !strcasecmp(x, "dot") || !strcasecmp(x, "rtf") || !strcasecmp(x, "html") || !strcasecmp(x, "htm") || !strcasecmp(x, "txt") || !strcasecmp(x, "md") || !strcasecmp(x, "markdown") || !strcasecmp(x, "pages"))) snprintf(g_files[g_nfiles++], 256, "%.250s%s", e->d_name, dir ? "/" : "");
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
  snprintf(name, sizeof name, "%.300s", *g_path ? base_name(g_path) : *str_get(D->s.title) ? str_get(D->s.title) : _("Document"));
  if ((dot = strrchr(name, '.')) && dot != name) *dot = 0;
  for (dot = name; *dot; dot++) if (strchr("/\\:*?\"<>|", *dot)) *dot = '_';
  if (kind == FK_SAVE) {
    strcat(name, ".");
    strcat(name, ext);
  }
#if MAC
  if (!getenv("WC_FILES")) {
    NSSavePanel *p = kind == FK_SAVE ? [NSSavePanel savePanel] : [NSOpenPanel openPanel];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    p.allowedFileTypes = kind == FK_SAVE ? @[ [NSString stringWithUTF8String:ext] ] : kind == FK_IMAGE ? @[ @"png", @"jpg", @"jpeg", @"gif", @"bmp" ] : @[ @"docx", @"doc", @"dot", @"rtf", @"html", @"htm", @"txt", @"md", @"markdown", @"pages" ];
#pragma clang diagnostic pop
    if (kind == FK_SAVE) p.nameFieldStringValue = [NSString stringWithUTF8String:name];
    if ([p runModal] == NSModalResponseOK && p.URL) picked(p.URL.fileSystemRepresentation);
    return;
  }
#endif
#ifdef _WIN32
  wchar_t f[1024];
  char u[3100];
  OPENFILENAMEW o;
  int ok;
  memset(&o, 0, sizeof o);
  f[0] = 0;
  if (kind == FK_SAVE) MultiByteToWideChar(CP_UTF8, 0, name, -1, f, 1024);
  wchar_t we[8];
  MultiByteToWideChar(CP_UTF8, 0, ext, -1, we, 8);
  o.lStructSize = sizeof o;
  o.lpstrFile = f;
  o.nMaxFile = 1024;
  o.lpstrDefExt = kind == FK_SAVE ? we : NULL;
  o.Flags = OFN_NOCHANGEDIR | (kind == FK_SAVE ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
  o.lpstrFilter = kind == FK_IMAGE ? L"Images\0*.png;*.jpg;*.jpeg;*.gif;*.bmp\0" : kind == FK_SAVE ? L"All files\0*.*\0" : L"Documents\0*.docx;*.doc;*.dot;*.rtf;*.html;*.htm;*.txt;*.md;*.markdown;*.pages\0All files\0*.*\0";
  ok = kind == FK_SAVE ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o);
  if (ok && WideCharToMultiByte(CP_UTF8, 0, f, -1, u, sizeof u, NULL, NULL)) picked(u);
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
  if (!doc_dirty(D)) return 1;
  snprintf(g_after, sizeof g_after, "%s", then);
  dlg_head(&o, _("Save changes?"));
  buf_fmt(&o, "<div class=\"dm\">%s", _("If you do not save, your changes to “"));
  hesc(&o, *g_path ? base_name(g_path) : _("Untitled document"));
  buf_fmt(&o, "%s</div>", _("” are lost."));
  dlg_open(DL_SAVE, &o, _("Save"), _("Don't save"), NULL);
  return 0;
}
static int read_only_kind(const char *p) {
  const char *e = path_ext(p);
  return !strcasecmp(e, "pages") || !strcasecmp(e, "doc") || !strcasecmp(e, "dot");
}
static int save(void) {
  if (!*g_path) {
    ask_file(FK_SAVE, "docx");
    return *g_path && !doc_dirty(D);
  }
  if (read_only_kind(g_path)) {
    toast(_("This format cannot be written, so the document is saved as .docx"));
    ask_file(FK_SAVE, "docx");
    return !read_only_kind(g_path) && !doc_dirty(D);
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
static void open_url(const char *u) {
  if (*u == '#') {
    unsigned bm = !strncmp(u, "#_wc", 4) ? (unsigned)atoi(u + 4) : 0;
    int i;
    for (i = 0; bm && i < D->s.n; i++) if (D->s.p[i]->bm == bm) {
        set_caret(D, (Pos) {
          i, 0
        }, 0);
        g_sy = 1e9f;
        changed();
        return;
      }
    toast(_("The target of the link was not found"));
    return;
  }
  if (strncmp(u, "http://", 7) && strncmp(u, "https://", 8) && strncmp(u, "mailto:", 7)) {
    toast(_("Links of this kind cannot be opened"));  /* a document must not start programs */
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

/* ── clipboard ─────────────────────────────────────────────────────── */
static Frag *frag_all(Doc *d) {
  set_caret(d, (Pos) {
    0, 0
  }, 0);
  set_caret(d, (Pos) {
    d->s.n - 1, d->s.p[d->s.n - 1]->n
  }, 1);
  return frag_copy(d);
}
static void copy(void) {
  Frag *f;
  if (!has_sel(D) || !(f = frag_copy(D))) return;
  frag_free(g_clip);
  free(g_clip_text);
  g_clip = f;
  g_clip_text = sel_text(D);
  luna_clipboard_set(g_clip_text);
#if MAC
  {
    Doc *t = doc_new();
    Buf b = {0};
    memcpy(t->s.st, D->s.st, sizeof t->s.st);
    ed_paste(t, f);
    doc_layout(t);
    rtf_write(t, &b);
    [[NSPasteboard generalPasteboard] setData:[NSData dataWithBytes:b.p length:b.n] forType:NSPasteboardTypeRTF];
    free(b.p);
    doc_free(t);
  }
#endif
}
static void paste(int plain) {
  char *t = luna_clipboard_get();
  if (!plain && g_clip && (!t || same_text(t, g_clip_text))) {
    ed_paste(D, g_clip);
    if (t) luna_clipboard_free(t);
    changed();
    return;
  }
#if MAC
  if (!plain) {
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    NSData *r = [pb dataForType:NSPasteboardTypeRTF], *g = r ? nil : [pb dataForType:NSPasteboardTypePNG];
    if (!r && !g && !t) {
      NSData *tf = [pb dataForType:NSPasteboardTypeTIFF];
      if (tf) g = [[NSBitmapImageRep imageRepWithData:tf] representationUsingType:NSBitmapImageFileTypePNG properties:@ {}];
    }
    if (r) {
      Doc *d = rtf_read(r.bytes, r.length);
      if (d) {
        Frag *f = frag_all(d);
        if (f) {
          ed_paste(D, f);
          frag_free(f);
        }
        doc_free(d);
        if (t) luna_clipboard_free(t);
        changed();
        return;
      }
    }
    if (g && !t && g.length < 0x7FFFFFFF) {
      int id = image_add(g.bytes, (int)g.length, 0, 0);
      if (id) {
        Image *im = image_get(id);
        float w = (float)page_colw(&D->s.pg) / 20;
        if (im->w > w) id = image_resized(id, w, im->h * w / im->w);
        ed_object(D, K_IMAGE, id);
        changed();
        return;
      }
    }
  }
#endif
  if (t) {
    ed_text(D, t);
    luna_clipboard_free(t);
  }
  else if (g_clip_text) ed_text(D, g_clip_text);
  changed();
}

/* ── find ──────────────────────────────────────────────────────────── */
static int g_find, g_case;
static void find_open(int on) {
  if (on) {
    Pos a, b;
    sel_range(D, &a, &b);
    if (has_sel(D) && a.p == b.p) {
      char *t = sel_text(D);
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
  Pos a, b, s, e;
  char q[300];
  snprintf(q, sizeof q, "%s", val("q-a"));
  if (!*q) return 0;
  sel_range(D, &s, &e);
  if (!find_next(D, q, !g_case, back ? s : e, back, &a, &b) && !find_next(D, q, !g_case, back ? (Pos) {
  D->s.n - 1, D->s.p[D->s.n - 1]->n
  } : (Pos) {
    0, 0
  }, back, &a, &b)) {
    toast(_("Not found"));
    return 0;
  }
  set_caret(D, a, 0);
  set_caret(D, b, 1);
  changed();
  return 1;
}
static void find_replace(int all) {
  char q[300], w[300], t[64];
  int n;
  Pos a, b, s, e;
  snprintf(q, sizeof q, "%s", val("q-a"));
  snprintf(w, sizeof w, "%s", val("q-b"));
  if (!*q) return;
  if (all) {
    n = ed_replace_all(D, q, w, !g_case);
    snprintf(t, sizeof t, _("Replaced %d"), n);
    toast(t);
    changed();
    return;
  }
  sel_range(D, &s, &e);
  if (has_sel(D) && find_next(D, q, !g_case, s, 0, &a, &b) && !pos_cmp(a, s) && !pos_cmp(b, e)) ed_replace_sel(D, w);
  find_go(0);
}

/* ── commands ──────────────────────────────────────────────────────── */
static void fmt_toggle(int mask) {
  CharFmt f = cur_fmt(D);
  if (mask == CF_B) f.b = !f.b;
  else if (mask == CF_I) f.i = !f.i;
  else if (mask == CF_U) f.u = f.u ? U_NONE : U_SINGLE;
  else if (mask == CF_S) f.s = !f.s;
  ed_char_fmt(D, &f, mask);
  changed();
}
static void set_align(int a) {
  ParaFmt p = D->s.p[D->s.car.p]->pf;
  p.align = (uint8_t)a;
  ed_para_fmt(D, &p, PF_ALIGN);
  changed();
}
static void set_size(int hps) {
  CharFmt f = cur_fmt(D);
  f.hps = (uint16_t)CLAMP(hps, 2, 800);
  ed_char_fmt(D, &f, CF_SIZE);
  changed();
}
static void size_step(int dir) {
  float s = cur_fmt(D).hps / 2.f;
  int i;
  if (dir > 0) {
    for (i = 0; i < COUNT(sizes); i++) if (sizes[i] > s + .1f) {
        set_size((int)(sizes[i] * 2));
        return;
      }
  }
  else for (i = COUNT(sizes) - 1; i >= 0; i--) if (sizes[i] < s - .1f) {
        set_size((int)(sizes[i] * 2));
        return;
      }
}
static void fit_width(void) {
  Layout *L = doc_layout(D);
  if (g_view.w > 50) {
    g_zoom = CLAMP((g_view.w - GAP * 2) / (L->pw * 96 / 72), .25f, 5);
    clamp_scroll();
    touch();
  }
}
/* ════════════════════════════════════════════════════════════════════
 * Autosave and recovery
 * While a document has unsaved changes, a copy goes to the application's own folder (web: IndexedDB) every
 * few seconds.  It is removed as soon as the document is saved or given up.  Every window holds a lock, so
 * a copy whose lock is free belongs to a program that crashed or a tab that was closed: it is offered at
 * the next start.  The user's own file is never touched.
 * ════════════════════════════════════════════════════════════════════ */
static struct {
  double every, next, dirty_at;
  unsigned rev;
  int has, failed, off;
} g_rec = { 10, 0, 0, 0, 0, 0, 0 };
static struct {
  Buf b;
  int ready, more;
  char path[1024], when[32];
} g_orph;     /* the copy on offer */

/* ── where the copies are kept ─────────────────────────────────────── */
#ifdef __EMSCRIPTEN__
EM_JS(void, rec_start, (void), {
  const M = Module.rec = {}; M.id = Date.now().toString(36) + Math.random().toString(36).slice(2, 8); M.claim = null;
M.db = new Promise((ok, no) => { const r = indexedDB.open('bword', 1); r.onupgradeneeded = () => r.result.createObjectStore('rec', { keyPath: 'id' }); r.onsuccess = () => ok(r.result); r.onerror = () => no(r.error); });
  M.run = async (mode, f) => { const db = await M.db; return new Promise((ok, no) => { const t = db.transaction('rec', mode), r = f(t.objectStore('rec')); t.oncomplete = () => ok(r.result); t.onerror = t.onabort = () => no(t.error); }); };
  M.q = M.db.catch(() => {}); M.add = (f) => { M.q = M.q.then(f).catch(() => _web_rec_failed()); };
  const locks = navigator.locks;
  if (locks) locks.request('bword-' + M.id, () => new Promise(() => {}));
  else if (window.BroadcastChannel) {
    M.ch = new BroadcastChannel('bword');
    M.alive = new Set();
    M.ch.onmessage = (e) => {
      if (e.data === '?') M.ch.postMessage(M.id);
      else M.alive.add(e.data);
    };
  }
  M.scan = async () => {
    let live = [];
    if (locks) live = (await locks.query()).held.map((l) => l.name.slice(6));
    else if (M.ch) {
      M.ch.postMessage('?');
      await new Promise((r) => setTimeout(r, 800));
      live = [...M.alive];
    }
    const all = (await M.run('readonly', (s) => s.getAll())).filter((e) => e.id !== M.id && !live.includes(e.id)).sort((a, b) => b.t - a.t);
    for (const e of all) {
      let mine = true;
      if (locks) mine = await new Promise((ok) => locks.request('bword-' + e.id, {
ifAvailable: true
      }, (l) => {
        ok(!!l);
        return l ? new Promise((free) => {
          M.free = free;
        }) : null;
        }));
      if (!mine) continue;
      M.claim = e.id;
      const p = _malloc(e.data.length);
      HEAPU8.set(e.data, p);
      _web_orphan(p, e.data.length, all.length - 1);
      _free(p);
      return;
    }
  };
  /* browsers report the lock of a crashed tab as held for some seconds more, so look again for a while */
  const look = async (n) => { try {
      await M.scan();
    } catch (e) {
      console.warn(e);
    } if (!M.claim && n < 5) setTimeout(() => look(n + 1), [1000, 2000, 3000, 4000, 5000][n]);
  }; look(0);
  document.addEventListener('visibilitychange', () => { if (document.hidden) _web_hidden(); }); window.addEventListener('pagehide', () => _web_hidden());
});
EM_JS(int, rec_write, (const char *p, int n), { const M = Module.rec, data = HEAPU8.slice(p, p + n); M.add(() => M.run('readwrite', (s) => s.put({ id: M.id, t: Date.now(), data }))); return 1; });
EM_JS(void, rec_erase, (void), { const M = Module.rec; M.add(() => M.run('readwrite', (s) => s.delete(M.id))); });
EM_JS(void, orphan_end, (int erase, int next), { const M = Module.rec, id = M.claim; if (!id) return; M.claim = null; M.add(async () => { if (erase) await M.run('readwrite', (s) => s.delete(id)); if (M.free) M.free(); M.free = null; if (next) await M.scan(); }); });
#else
static char g_rec_id[40];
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
  remove(p);
  close(l);
}
#endif
static Lock g_lock = NOLOCK, g_olock = NOLOCK;
static char g_oid[40];
static int rec_path(char *o, size_t cap, const char *id, const char *ext, int mk) {
  char d[1100];
  return app_dir(d, sizeof d, "recovery", mk) && snprintf(o, cap, "%s/%s%s", d, id, ext) < (int)cap;
}
static int rec_write(const char *b, int n) {
  char p[1300], t[1300];
  FILE *f;
  int ok;
  if (g_lock == NOLOCK) {
    if (!*g_rec_id) snprintf(g_rec_id, sizeof g_rec_id, "%llx-%lx", (long long)time(NULL), (unsigned long)
#ifdef _WIN32
                               GetCurrentProcessId());
#else
                               getpid());
#endif
    if (!rec_path(p, sizeof p, g_rec_id, ".lock", 1) || (g_lock = lock_take(p)) == NOLOCK) return 0;
  }
  if (!rec_path(p, sizeof p, g_rec_id, ".rec", 1) || !rec_path(t, sizeof t, g_rec_id, ".tmp", 0) || !(f = file_open(t, "wb"))) return 0;
  ok = fwrite(b, 1, (size_t)n, f) == (size_t)n && !fflush(f);
#ifndef _WIN32
  if (ok && fsync(fileno(f))) ok = 0;
#endif
  if (fclose(f)) ok = 0;
  if (!ok || !file_replace(t, p)) {
    file_remove(t);
    return 0;
  }
  return 1;
}
static void rec_erase(void) {
  char p[1300];
  if (g_lock == NOLOCK) return;
  if (rec_path(p, sizeof p, g_rec_id, ".rec", 0)) file_remove(p);
  if (rec_path(p, sizeof p, g_rec_id, ".lock", 0)) lock_free(g_lock, p);
  g_lock = NOLOCK;
}
static void orphan_take(Buf *b, int more);
static void rec_scan(void) {                                                    /* the newest copy that nobody holds */
  char d[1100], names[64][40], p[1300];
  int n = 0, i, best = -1, more = 0;
  long long t, bt = 0;
  if (!app_dir(d, sizeof d, "recovery", 0)) return;
#ifdef _WIN32
  { wchar_t w[1200];
    WIN32_FIND_DATAW e;
    HANDLE h;
    char u[600];
    snprintf(p, sizeof p, "%s/*.rec", d);
    MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 1200);
    if ((h = FindFirstFileW(w, &e)) != INVALID_HANDLE_VALUE) {
      do {
        size_t l;
        WideCharToMultiByte(CP_UTF8, 0, e.cFileName, -1, u, sizeof u, NULL, NULL);
        l = strlen(u);
        if (n < 64 && l > 4 && l < 40) {
          memcpy(names[n], u, l - 4);
          names[n++][l - 4] = 0;
        }
      }
      while (FindNextFileW(h, &e));
      FindClose(h);
    }
  }
#else
  {
    DIR *h = opendir(d);
    struct dirent *e;
    while (h && (e = readdir(h))) {
      size_t l = strlen(e->d_name);
      if (n < 64 && l > 4 && l < 40 && !strcmp(e->d_name + l - 4, ".rec")) {
        memcpy(names[n], e->d_name, l - 4);
        names[n++][l - 4] = 0;
      }
    }
    if (h) closedir(h);
  }
#endif
  for (i = 0; i < n; i++) {
    Lock l;
    if (!strcmp(names[i], g_rec_id) || !rec_path(p, sizeof p, names[i], ".lock", 0) || (l = lock_take(p)) == NOLOCK) continue;
    more++;
    t = strtoll(names[i], NULL, 16);
    if (best < 0 || t > bt) {
      if (best >= 0) {
        char q[1300];
        if (rec_path(q, sizeof q, names[best], ".lock", 0)) lock_free(g_olock, q);
      }
      best = i;
      bt = t;
      g_olock = l;
    }
    else lock_free(l, p);
  }
  if (best >= 0) {
    Buf b = {0};
    size_t k;
    unsigned char *f;
    strcpy(g_oid, names[best]);
    if (rec_path(p, sizeof p, g_oid, ".rec", 0) && (f = file_read(p, &k))) {
      buf_add(&b, f, k);
      free(f);
    }
    buf_str(&b, "");
    orphan_take(&b, more - 1);
  }
}
static void orphan_end(int erase, int next) {
  char p[1300];
  if (g_olock == NOLOCK) return;
  if (erase && rec_path(p, sizeof p, g_oid, ".rec", 0)) file_remove(p);
  if (rec_path(p, sizeof p, g_oid, ".lock", 0)) lock_free(g_olock, p);
  g_olock = NOLOCK;
  if (next) rec_scan();
}
static void rec_start(void) {
  rec_scan();
}
#endif

/* ── what is in a copy: a line each for the mark, path, time, caret and lost parts, then the document ─ */
#define REC_MARK "bWord recovery 1"
static void rec_save(void) {
  Buf b = {0};
  double t = luna_platform_time();
  int ok;
  if (g_rec.off || !D || !doc_dirty(D) || (g_rec.has && g_rec.rev == D->s.rev)) return;
  buf_fmt(&b, REC_MARK "\n%s\n%lld\n%d %d %d\n%s\n", strchr(g_path, '\n') ? "" : g_path, (long long)time(NULL), D->s.car.p, D->s.car.o, D->track, D->lost);
  doc_pack(D, g_path, &b);
  ok = b.n < 0x7FFFFFFF && rec_write(b.p, (int)b.n);
  free(b.p);
  if (ok) {
    g_rec.has = 1;
    g_rec.rev = D->s.rev;
  }
  if (!ok && !g_rec.failed) {
    g_rec.failed = 1;
    toast(_("Cannot save automatically. Save often"));
  }
  if (ok) g_rec.failed = 0;
  t = luna_platform_time() - t;
  g_rec.next = luna_platform_time() + fmax(g_rec.every, t * 20);   /* at most a twentieth of the time */
}
static void rec_clean(void) {
  if (!g_rec.off && g_rec.has && !doc_dirty(D)) {
    rec_erase();
    g_rec.has = 0;
  }
}
static const char *rec_line(const char **s, const char *e, char *o, size_t cap) {
  const char *z = memchr(*s, '\n', (size_t)(e - *s));
  size_t n;
  if (!z) {
    *o = 0;
    *s = e;
    return o;
  }
  n = (size_t)(z - *s);
  if (n >= cap) n = cap - 1;
  memcpy(o, *s, n);
  o[n] = 0;
  *s = z + 1;
  return o;
}
static void orphan_take(Buf *b, int more) {
  char t[64];
  const char *s = b->p, *e = b->p + b->n;
  time_t w;
  free(g_orph.b.p);
  g_orph.b = *b;
  g_orph.more = more;
  *g_orph.path = *g_orph.when = 0;
  if (!strcmp(rec_line(&s, e, t, sizeof t), REC_MARK)) {
    rec_line(&s, e, g_orph.path, sizeof g_orph.path);
    w = (time_t)strtoll(rec_line(&s, e, t, sizeof t), NULL, 10);
    if (localtime(&w)) strftime(g_orph.when, sizeof g_orph.when, "%Y-%m-%d %H:%M", localtime(&w));
  }
  g_orph.ready = 1;
  redraw();
}
static void rec_dialog(void) {
  Buf o = {0};
  g_orph.ready = 0;
  dlg_head(&o, _("There is an unsaved document"));
  buf_fmt(&o, "<div class=\"dm\">%s", _("“"));
  hesc(&o, *g_orph.path ? base_name(g_orph.path) : _("Untitled document"));
  (buf_fmt(&o, _("” seems to have been closed before it was saved.")), buf_fmt(&o, "</div><div class=\"dm\">"), buf_fmt(&o, _("Saved automatically: %s"), *g_orph.when ? g_orph.when : _("Unknown time")), buf_fmt(&o, "</div>"));
  if (g_orph.more > 0) (buf_fmt(&o, "<div class=\"dl\">"), buf_fmt(&o, _("There are %d more. You will be asked about them at the next start."), g_orph.more), buf_fmt(&o, "</div>"));
  dlg_open(DL_REC, &o, _("Recover"), _("Discard"), NULL);
}
static void rec_restore(void) {
  char mark[64], path[1024], t[64], lost[256];
  const char *s = g_orph.b.p, *e = s + g_orph.b.n;
  Pos c = { 0, 0 };
  int tr = 0;
  Doc *d = NULL;
  if (!s) return;
  if (!strcmp(rec_line(&s, e, mark, sizeof mark), REC_MARK)) {
    rec_line(&s, e, path, sizeof path);
    rec_line(&s, e, t, sizeof t);
    sscanf(rec_line(&s, e, t, sizeof t), "%d %d %d", &c.p, &c.o, &tr);
    rec_line(&s, e, lost, sizeof lost);
    d = doc_unpack((const unsigned char *)s, (size_t)(e - s), path);
  }
  free(g_orph.b.p);
  g_orph.b = (Buf) {
    0
  };
  if (!d) {
    orphan_end(0, 0);
    info(_("Cannot recover"), _("The automatically saved data is damaged."));
    return;
  }
  *d->lost = 0;
  set_doc(d, path);
  strcpy(D->lost, lost);
  D->track = tr;
  D->saved_rev = 0xFFFFFFFFu;
  c.p = CLAMP(c.p, 0, D->s.n - 1);
  c.o = CLAMP(c.o, 0, D->s.p[c.p]->n);
  set_caret(D, c, 0);
  changed();
  g_rec.has = 0;
  rec_save();
  if (g_rec.has) orphan_end(1, 0);
  else orphan_end(0, 0);   /* the old copy goes when there is a new one */
  toast(_("Recovered. The original file does not change until you save"));
}
static void rec_frame(void) {
  int dirty = doc_dirty(D);
  if (g_rec.off) return;
  if (g_orph.ready && !g_dlg) rec_dialog();
  if (!dirty) {
    rec_clean();
    g_rec.dirty_at = 0;
    return;
  }
  if (!g_rec.dirty_at) {
    g_rec.dirty_at = g_now;
    if (g_rec.next < g_now + g_rec.every) g_rec.next = g_now + g_rec.every;
  }
  if (g_now >= g_rec.next) rec_save();
}
static void rec_init(void) {
  const char *s = getenv("WC_REC");                                           /* seconds between copies, for tests */
  if (s) g_rec.every = atof(s);
  else if (*g_shot) g_rec.off = 1;
  if (!g_rec.off) rec_start();
}
#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE void web_hidden(void) {
  rec_save();
}
EMSCRIPTEN_KEEPALIVE void web_rec_failed(void) {
  g_rec.has = 0;
  if (!g_rec.failed) {
    g_rec.failed = 1;
    toast(_("Cannot save automatically. Save often"));
  }
}
EMSCRIPTEN_KEEPALIVE void web_orphan(const char *p, int n, int more) {
  Buf b = {0};
  buf_add(&b, p, (size_t)n);
  buf_str(&b, "");
  orphan_take(&b, more);
}
#endif

static void quit(void) {
  rec_clean();
  g_quit = 1;
  luna_platform_request_close();
}
static void dlg_done(const char *btn) {                                         /* "ok" or "mid" */
  int k = g_dlg, mid = !strcmp(btn, "mid");
  char a[1200], b[1200];
  snprintf(a, sizeof a, "%s", val("d-a"));
  snprintf(b, sizeof b, "%s", val("d-b"));
  if (k == DL_HEADER && mid) {
    luna_set_value(by_id("d-b"), "{page} / {pages}");
    run("s-1-1");
    return;
  }
  double n[6];
  {
    char id[4] = "d-a";
    for (int i = 0; i < 6; i++) {
      id[2] = (char)('a' + i);
      n[i] = num(id, -2000, 2000, 0);
    }
  }
  dlg_close();
  if (k == DL_SAVE) {
    if (!mid && !save()) return;
    doc_saved(D);
    snprintf(a, sizeof a, "%s", g_after);
    run(a);
  }
  else if (k == DL_REC) {
    if (mid) {
      orphan_end(1, 1);
      toast(_("Discarded the automatically saved data"));
    }
    else run("c-recover");
  }
  else if (k == DL_LOST) {
    if (mid) save_to(g_path);
    else ask_file(FK_SAVE, "docx");
  }
  else if (k == DL_TABLE) {
    if (D->s.p[D->s.car.p]->tbl) toast(_("A table cannot go inside a table"));
    else {
      ed_table(D, (int)CLAMP(n[0], 1, 500), (int)CLAMP(n[1], 1, MAX_TCOLS));
      changed();
    }
  }
  else if (k == DL_LINK) {
    if (*a && strcmp(a, "https://")) {
      if (!strchr(a, ':') && *a != '#') {
        snprintf(b + strlen(b), 1, "%s", "");
        char t[1210];
        snprintf(t, sizeof t, "https://%s", a);
        snprintf(a, sizeof a, "%s", t);
      }
      ed_link(D, a, has_sel(D) ? NULL : *b ? b : a);
      changed();
    }
  }
  else if (k == DL_NOTE) {
    if (*a) {
      ed_object(D, K_NOTE, note_add(a));
      changed();
    }
  }
  else if (k == DL_COMMENT) {
    Pos x, y;
    int id = comment_at(D, D->s.car, &x, &y);
    char who[200], when[64], *q;
    const char *s;
    time_t now = time(NULL);
    struct tm *tm = gmtime(&now);
    strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%SZ", tm);
    snprintf(who, sizeof who, "%s", author());
    if (id) comment_parts(id, who, sizeof who, when, sizeof when, &s);
    else sel_range(D, &x, &y);
    while ((q = strstr(a, "⏎"))) {
      *q = '\n';
      memmove(q + 1, q + 3, strlen(q + 3) + 1);
    }
    if (mid) *a = 0;
    if (*a || id) {
      ed_comment(D, x, y, who, when, a);
      changed();
      if (*a && !id) {
        set_caret(D, y, 0);
        touch();
      }
    }
  }
  else if (k == DL_HEADER) {
    ed_header(D, a, g_seg[0], b, g_seg[1]);
    changed();
  }
  else if (k == DL_PAGE) {
    PageSetup g = D->s.pg;
    double w = CLAMP(n[0], 50, 550), h = CLAMP(n[1], 50, 550);
    if ((w > h) != g_seg[0]) {
      double t = w;
      w = h;
      h = t;
    }
    g.w = (int)(w * MM + .5);
    g.h = (int)(h * MM + .5);
    g.t = (int)(CLAMP(n[2], 0, h / 2 - 10) * MM + .5);
    g.b = (int)(CLAMP(n[3], 0, h / 2 - 10) * MM + .5);
    g.l = (int)(CLAMP(n[4], 0, w / 2 - 10) * MM + .5);
    g.r = (int)(CLAMP(n[5], 0, w / 2 - 10) * MM + .5);
    ed_page(D, &g);
    changed();
  }
  else if (k == DL_PARA) {
    ParaFmt f = D->s.p[D->s.car.p]->pf;
    f.left = (int)(CLAMP(n[0], 0, 300) * MM + .5);
    f.right = (int)(CLAMP(n[1], 0, 300) * MM + .5);
    f.first = (int)round(CLAMP(n[2], -n[0], 300) * MM);
    f.before = (int)(CLAMP(n[3], 0, 500) * 20);
    f.after = (int)(CLAMP(n[4], 0, 500) * 20);
    f.line = f.rule ? (int)(CLAMP(n[5], 1, 1584) * 20 + .5) : LINE_PCT(CLAMP(n[5], 10, 1000));
    ed_para_fmt(D, &f, PF_LEFT | PF_RIGHT | PF_FIRST | PF_BEFORE | PF_AFTER | PF_LINE);
    changed();
  }
  else if (k == DL_TITLE) {
    doc_begin(D, 0);
    D->s.title = str_id(a);
    changed();
  }
  else if (k == DL_AUTHOR) {
    author_set(a);
    if (!settings_save()) toast(_("Could not store the author name. It is valid until you quit"));
    else {
      char t[200];
      snprintf(t, sizeof t, _("The author name is now “%s”"), author());
      toast(t);
    }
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
  CharFmt f;
  ParaFmt p;
  int i, n;
  snprintf(c, sizeof c, "%s", c0);
  a = strchr(c, ':');
  a = a ? a + 1 : "";
#define IS(s) !strcmp(c, s)
#define PRE(s) !strncmp(c, s, strlen(s))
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
  if (PRE("p-")) {
    menu_for(c);
    return;
  }
  menu_close();
  f = cur_fmt(D);
  p = D->s.p[D->s.car.p]->pf;
  if (PRE("k-")) {
    uint32_t col = IS("k-none") ? NO_COLOR : (uint32_t)strtoul(c + 2, NULL, 16);
    if (g_pal == 'c') {
      f.color = col;
      ed_char_fmt(D, &f, CF_COLOR);
    }
    else if (g_pal == 'h') {
      f.hilite = col;
      ed_char_fmt(D, &f, CF_HILITE);
    }
    else ed_cell_shade(D, col);
    changed();
  }
  else if (PRE("s-")) {
    int g = c[2] - '0', j, e;
    char id[16];
    for (j = 0; j < 4; j++) {
      snprintf(id, sizeof id, "s-%d-%d", g, j);
      if ((e = by_id(id)) >= 0) {
        if (j == c[4] - '0') luna_add_class(e, "on");
        else luna_remove_class(e, "on");
      }
    }
    g_seg[g] = c[4] - '0';
  }
  else if (IS("d-no")) {
    if (g_dlg == DL_REC) orphan_end(0, 0);
    dlg_close();
  }
  else if (PRE("d-")) dlg_done(c + 2);
  else if (PRE("r-")) {
    Buf o = {0};
    char id[8];
    g_tab = c[2];
    ribbon(&o);
    html(E_RIBBON, o.p);
    free(o.p);
    for (i = 0; i < COUNT(tabs); i++) {
      snprintf(id, sizeof id, "r-%s", tabs[i][0]);
      if (tabs[i][0][0] == g_tab) luna_add_class(by_id(id), "on");
      else luna_remove_class(by_id(id), "on");
    }
    g_ui = 2;
  }
  else if (PRE("t-")) {
    n = atoi(c + 2);
    if (!p.style && !D->s.p[D->s.car.p]->tbl) toast(_("Put the cursor in a table"));
    else if (!ed_table_op(D, n)) toast(n == TB_MERGE ? _("Select the cells to merge") : n == TB_SPLIT ? _("This is not a merged cell") : _("This cannot be done here"));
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
    ed_char_fmt(D, &f, CF_FONT);
    changed();
  }
  else if (PRE("size:")) set_size((int)(atof(a) * 2 + .5));
  else if (PRE("style:")) {
    ed_style(D, atoi(a));
    changed();
  }
  else if (PRE("line:")) {
    p.line = LINE_PCT(atoi(a));
    p.rule = LINE_AUTO;
    ed_para_fmt(D, &p, PF_LINE);
    changed();
  }
  else if (PRE("text:")) {
    ed_text(D, a);
    changed();
  }
  else if (PRE("paper:")) {
    PageSetup g = D->s.pg;
    int w, h;
    if (sscanf(a, "%dx%d", &w, &h) == 2) {
      if (g.w > g.h) {
        int t = w;
        w = h;
        h = t;
      }
      g.w = w;
      g.h = h;
      if (g.l + g.r > w - 1500) g.l = g.r = w / 8;
      if (g.t + g.b > h - 1500) g.t = g.b = h / 8;
      ed_page(D, &g);
      changed();
    }
  }
  else if (PRE("cols:")) {
    PageSetup g = D->s.pg;
    if (*a == '0') {
      g.sep = !g.sep;
      if (g.sep && g.cols < 2) g.cols = 2;
    }
    else g.cols = atoi(a);
    ed_page(D, &g);
    changed();
  }
  else if (PRE("margin:")) {
    PageSetup g = D->s.pg;
    g.l = g.r = g.t = g.b = (int)(atof(a) * MM + .5);
    if (g.l * 2 > g.w - 1500) g.l = g.r = g.w / 8;
    ed_page(D, &g);
    changed();
  }
  else if (PRE("save:")) ask_file(FK_SAVE, a);
  else if (PRE("saveas:")) save_to(a);
  else if (PRE("image:")) insert_image(a);
  else if (PRE("open:")) {
    if (guard(c)) open_file(a);
  }
  else if (PRE("zoom:")) set_zoom((float)atof(a) / 100, g_view.x, g_view.y);
  else if (IS("c-new")) {
    if (guard(c)) set_doc(doc_new(), "");
  }
  else if (IS("c-open")) {
    if (guard(c)) ask_file(FK_OPEN, "");
  }
  else if (IS("c-save")) save();
  else if (IS("c-quit")) {
    if (guard(c)) quit();
  }
  else if (IS("c-recover")) {
    if (guard(c)) rec_restore();
  }
  else if (IS("c-undo")) {
    if (doc_undo(D)) changed();
  }
  else if (IS("c-redo")) {
    if (doc_redo(D)) changed();
  }
  else if (IS("c-copy")) copy();
  else if (IS("c-cut")) {
    if (has_sel(D)) {
      copy();
      ed_delete(D);
      changed();
    }
  }
  else if (IS("c-paste")) paste(0);
  else if (IS("c-pasteplain")) paste(1);
  else if (IS("c-all")) {
    set_caret(D, (Pos) {
      0, 0
    }, 0);
    set_caret(D, (Pos) {
      D->s.n - 1, D->s.p[D->s.n - 1]->n
    }, 1);
    touch();
  }
  else if (IS("c-bold")) fmt_toggle(CF_B);
  else if (IS("c-italic")) fmt_toggle(CF_I);
  else if (IS("c-under")) fmt_toggle(CF_U);
  else if (IS("c-strike")) fmt_toggle(CF_S);
  else if (IS("c-super") || IS("c-sub")) {
    n = IS("c-super") ? VA_SUPER : VA_SUB;
    f.va = (uint8_t)(f.va == n ? VA_BASE : n);
    ed_char_fmt(D, &f, CF_VA);
    changed();
  }
  else if (IS("c-clear")) {
    ed_clear_fmt(D);
    changed();
  }
  else if (IS("c-bigger")) size_step(1);
  else if (IS("c-smaller")) size_step(-1);
  else if (IS("c-left")) set_align(AL_LEFT);
  else if (IS("c-center")) set_align(AL_CENTER);
  else if (IS("c-right")) set_align(AL_RIGHT);
  else if (IS("c-justify")) set_align(AL_JUSTIFY);
  else if (IS("c-bullet") || IS("c-number")) {
    ed_list(D, IS("c-bullet") ? LS_BULLET : LS_NUMBER);
    changed();
  }
  else if (IS("c-indent")) {
    ed_indent(D, 1);
    changed();
  }
  else if (IS("c-outdent")) {
    ed_indent(D, -1);
    changed();
  }
  else if (IS("c-stylesel")) {
    ed_style_from_sel(D, p.style);
    changed();
    snprintf(c, sizeof c, _("Updated “%s”"), _(style_label[p.style]));
    toast(c);
  }
  else if (IS("c-pgbefore")) {
    p.pgbrk = !p.pgbrk;
    ed_para_fmt(D, &p, PF_PGBRK);
    changed();
  }
  else if (IS("c-table")) dlg_show(DL_TABLE);
  else if (IS("c-image")) ask_file(FK_IMAGE, "");
  else if (IS("c-link")) dlg_show(DL_LINK);
  else if (IS("c-unlink")) {
    link_range();
    ed_link(D, "", NULL);
    changed();
  }
  else if (IS("c-openlink")) {
    i = cur_link();
    if (i) open_url(str_get(i));
  }
  else if (IS("c-note")) dlg_show(DL_NOTE);
  else if (IS("c-comment")) dlg_show(DL_COMMENT);
  else if (IS("c-author")) dlg_show(DL_AUTHOR);
  else if (IS("c-track")) {
    D->track = !D->track;
    toast(D->track ? author_named() ? _("Changes are now tracked") : _("Changes are now tracked (set your name under “Author name”)") : _("Changes are no longer tracked"));
    g_ui = 1;
    touch();
  }
  else if (IS("c-nextchg") || IS("c-prevchg")) {
    Pos q;
    if ((IS("c-nextchg") ? change_next : change_prev)(D, D->s.car, &q)) go(q, 0, 0);
    else toast(_("There are no tracked changes"));
  }
  else if (IS("c-accept") || IS("c-reject")) {
    if (ed_change(D, IS("c-accept"))) changed();
    else toast(_("There is no tracked change here"));
  }
  else if (IS("c-acceptall") || IS("c-rejectall")) {
    if (ed_change_all(D, IS("c-acceptall"))) {
      changed();
      toast(IS("c-acceptall") ? _("Accepted all changes") : _("Rejected all changes"));
    }
    else toast(_("There are no tracked changes"));
  }
  else if (IS("c-nextcmt")) {
    Pos q;
    if (comment_next(D, D->s.car, &q)) {
      q.o++;
      go(q, 0, 0);
    }
    else toast(_("There are no comments"));
  }
  else if (IS("c-delcmt")) {
    Pos x, y;
    if (comment_at(D, D->s.car, &x, &y)) {
      ed_comment(D, x, y, "", "", "");
      changed();
    }
  }
  else if (IS("c-header")) dlg_show(DL_HEADER);
  else if (IS("c-page")) dlg_show(DL_PAGE);
  else if (IS("c-para")) dlg_show(DL_PARA);
  else if (IS("c-title")) dlg_show(DL_TITLE);
  else if (IS("c-toc")) {
    for (i = n = 0; i < D->s.n; i++) n += D->s.p[i]->pf.style >= ST_H1 && D->s.p[i]->pf.style <= ST_H3;
    if (!n) info(_("Cannot make a table of contents"), _("No paragraph has the style Heading 1 to 3."));
    else {
      ed_toc(D);
      changed();
      toast(_("Made the table of contents (F9 updates it)"));
    }
  }
  else if (IS("c-break")) {
    ed_type(D, '\f');
    changed();
  }
  else if (IS("c-orient")) {
    PageSetup g = D->s.pg, o = g;
    g.w = o.h;
    g.h = o.w;
    g.l = o.t;
    g.r = o.b;
    g.t = o.l;
    g.b = o.r;
    ed_page(D, &g);
    changed();
  }
  else if (IS("c-date")) {
    time_t t = time(NULL);
    struct tm *m = localtime(&t);
    snprintf(c, sizeof c, _("%d-%02d-%02d"), m->tm_year + 1900, m->tm_mon + 1, m->tm_mday);
    ed_text(D, c);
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
    if (g_case) luna_add_class(by_id("q-case"), "on");
    else luna_remove_class(by_id("q-case"), "on");
  }
  else if (IS("c-zoomin") || IS("c-zoomout")) {
    static const float z[] = { .25f, .5f, .75f, .9f, 1, 1.1f, 1.25f, 1.5f, 1.75f, 2, 2.5f, 3, 4, 5 };
    float cx = g_view.x + g_view.w / 2, cy = g_view.y + g_view.h / 2;
    if (IS("c-zoomin")) {
      for (i = 0; i < COUNT(z) - 1 && z[i] <= g_zoom + .01f; i++) {}
    } else for (i = COUNT(z) - 1; i > 0 && z[i] >= g_zoom - .01f; i--) {} set_zoom(z[i], cx, cy);
  }
  else if (IS("c-zoom100")) set_zoom(1, g_view.x + g_view.w / 2, g_view.y + g_view.h / 2);
  else if (IS("c-fit")) fit_width();
  else if (IS("c-marks")) {
    g_marks = !g_marks;
    touch();
  }
  else if (IS("c-ruler")) {
    g_ruler = !g_ruler;
    show(E_RULER, g_ruler);
    touch();
  }
  else if (IS("c-stats")) {
    Stats s;
    doc_stats(D, &s);
    snprintf(c, sizeof c, _("Pages: %d\nCharacters (with spaces): %d\nCharacters (without spaces): %d\nWords: %d\nParagraphs: %d\nFootnotes: %d"), doc_layout(D)->npages, s.chars, s.chars_ns, s.words, s.paras, s.notes);
    info(_("Word count"), c);
  }
  else if (IS("c-about")) info(WC_NAME, _("A word processor written in C with luna-ui.\nReads and writes DOCX, RTF, HTML and text, and exports PDF."));
#undef IS
#undef PRE
}

/* ── mouse ─────────────────────────────────────────────────────────── */
static int over_ui(double x, double y) {
  return g_dlg || (g_menu_on && inside(el_box(g_el[E_MENU]), x, y)) || (g_find && inside(el_box(g_el[E_FIND]), x, y)) || (g_cmt && inside(el_box(g_el[E_CMT]), x, y));
}
static int col_edge(double x, double y, int *col) {                              /* table under a column border */
  Layout *L = doc_layout(D);
  int i;
  for (i = 0; i < L->nb; i++) {
    const VBox *b = &L->b[i];
    float t = page_y(L, b->page), r = page_x(L) + (b->x + b->w) * K();
    if (fabs(x - r) < (MOBILE ? 8 : 3.5) && y > t + b->y * K() && y < t + (b->y + b->h) * K()) {
      Table *q = tbl_find(D, b->tbl);
      if (!q) return 0;
      *col = b->col + CELL(q, b->row, b->col).cs - 1;
      return b->tbl;
    }
  }
  return 0;
}
static int ruler_mark(double x, double y) {                                     /* 1 first line, 2 left, 3 right */
  float o, w, k = K();
  const ParaFmt *f = &D->s.p[D->s.car.p]->pf;
  ruler_geo(&o, &w);
  if (y < g_rul.y + g_rul.h / 2 && fabs(x - (o + (f->left + f->first) / 20.f * k)) < 7) return 1;
  if (fabs(x - (o + f->left / 20.f * k)) < 7) return 2;
  return fabs(x - (o + w - f->right / 20.f * k)) < 7 ? 3 : 0;
}
static void sel_drag(double x, double y) {
  int aff = 0;
  Pos p = at_point(x, y, &aff), a, b;
  if (M.clicks >= 2) {
    if (M.clicks == 2) word_at(D, p, &a, &b);
    else {
      a = (Pos) {
        p.p, 0
      };
      b = (Pos) {
        p.p, D->s.p[p.p]->n
      };
    }
    if (pos_cmp(p, M.a) < 0) {
      set_caret(D, M.b, 0);
      set_caret(D, a, 1);
    }
    else {
      set_caret(D, M.a, 0);
      set_caret(D, pos_cmp(b, M.b) > 0 ? b : M.b, 1);
    }
  }
  else set_caret(D, p, 1);
  D->aff = aff;
  g_goal = -1;
  touch();
}
static void press(double x, double y, int mods, int clicks) {
  int aff = 0;
  Pos p = at_point(x, y, &aff), a, b;
  const Para *q = D->s.p[p.p];
  float cx, cy, ch;
  int pg;
  memset(&M, 0, sizeof M);
  M.kind = M_SEL;
  M.clicks = clicks;
  M.x = M.x0 = x;
  M.y = M.y0 = y;
  if (g_img.p >= 0 && inside((Box) {
  g_img_box.x + g_img_box.w - 9, g_img_box.y + g_img_box.h - 9, 18, 18
}, x, y)) {
    M.kind = M_IMG;
    M.v0 = g_img_box.w;
    return;
  }
  if ((M.tbl = col_edge(x, y, &M.col))) {
    M.kind = M_COL;
    M.v0 = (float)tbl_find(D, M.tbl)->colw[M.col];
    doc_begin(D, 0);
    return;
  }
  caret_rect(D, p, aff, &pg, &cx, &cy, &ch);                                  /* a click on a picture or a note selects it */
  {
    int o = page_x(doc_layout(D)) + cx * K() <= x ? p.o : p.o - 1;
    if (o >= 0 && o < q->n && fmt_get(q->t[o].f)->kind && y > page_y(doc_layout(D), pg) + cy * K()) {
      set_caret(D, (Pos) {
        p.p, o
      }, 0);
      set_caret(D, (Pos) {
        p.p, o + 1
      }, 1);
      M.kind = M_NONE;
      touch();
      if (clicks == 2 && fmt_get(q->t[o].f)->kind == K_NOTE) dlg_show(DL_NOTE);
      return;
    }
  }
  if ((mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER)) && p.o <= q->n && q->n) {
    int l = fmt_get(q->t[p.o < q->n ? p.o : q->n - 1].f)->link;
    if (l) {
      M.kind = M_NONE;
      open_url(str_get(l));
      return;
    }
  }
  if (clicks == 2) {
    word_at(D, p, &a, &b);
    set_caret(D, a, 0);
    set_caret(D, b, 1);
    M.a = a;
    M.b = b;
  }
  else if (clicks >= 3) {
    M.a = (Pos) {
      p.p, 0
    };
    M.b = (Pos) {
      p.p, q->n
    };
    set_caret(D, M.a, 0);
    set_caret(D, M.b, 1);
  }
  else set_caret(D, p, mods & LUNA_MOD_SHIFT);
  D->aff = aff;
  g_goal = -1;
  g_kbd = 1;
  touch();
}
static int on_button(int button, int action, int mods, double x, double y, void *ud) {
  Box v = {0}, h = {0};
  int r;
  static double lt;
  static double lx, ly;
  static int n;
  (void)ud;
  if (action == LUNA_RELEASE) {
    int k = M.kind;
    if (k == M_IMG && M.moved && g_img.p >= 0) {
      Image *im = image_get(fmt_get(D->s.p[g_img.p]->t[g_img.o].f)->obj);
      float w = CLAMP(g_img_box.w + (float)(M.x - M.x0), 12, D->s.pg.w / 20.f * K()) / K();
      ed_object(D, K_IMAGE, image_resized(fmt_get(D->s.p[g_img.p]->t[g_img.o].f)->obj, w, im->h * w / im->w));
      Pos c = D->s.car;
      set_caret(D, (Pos) {
        c.p, c.o - 1
      }, 0);
      set_caret(D, c, 1);
      changed();
    }
    M.kind = M_NONE;
    return k != M_NONE;
  }
  if (over_ui(x, y)) return 0;
  if (g_menu_on) {
    menu_close();
    if (inside(g_view, x, y)) return 1;
    return 0;
  }
  if (inside(g_rul, x, y) && g_ruler) {
    memset(&M, 0, sizeof M);
    if (button == LUNA_MOUSE_BUTTON_LEFT && (M.mark = ruler_mark(x, y))) {
      M.kind = M_RULER;
      doc_begin(D, 0);
    }
    return 1;
  }
  if (!inside(g_view, x, y)) return 0;
  if (luna_focused_element() >= 0) luna_focus_element(-1);
  if (button == LUNA_MOUSE_BUTTON_RIGHT) {
    Pos a, b, p;
    int aff;
    p = at_point(x, y, &aff);
    sel_range(D, &a, &b);
    if (!has_sel(D) || pos_cmp(p, a) < 0 || pos_cmp(p, b) > 0) {
      set_caret(D, p, 0);
      touch();
    }
    context_menu((float)x, (float)y);
    return 1;
  }
  if (button != LUNA_MOUSE_BUTTON_LEFT) return 1;
  r = bars(&v, &h);
  if ((r & 1) && x > g_view.x + g_view.w - 14) {
    memset(&M, 0, sizeof M);
    M.kind = M_VBAR;
    M.y0 = y;
    if (!inside((Box) {
    v.x - 5, v.y, 20, v.h
  }, x, y)) g_sy = (float)(y - g_view.y - v.h / 2) / (g_view.h - v.h) * (doc_h(doc_layout(D)) - g_view.h);
    clamp_scroll();
    M.v0 = g_sy;
    redraw();
    return 1;
  }
  if ((r & 2) && y > g_view.y + g_view.h - 14) {
    memset(&M, 0, sizeof M);
    M.kind = M_HBAR;
    M.x0 = x;
    M.v0 = g_sx;
    return 1;
  }
  n = g_now - lt < .45 && hypot(x - lx, y - ly) < 5 ? n + 1 : 1;
  lt = g_now;
  lx = x;
  ly = y;
  press(x, y, mods, n > 3 ? 3 : n);
  return 1;
}
static int on_move(double x, double y, void *ud) {
  Layout *L;
  Box v, h;
  (void)ud;
  if (M.kind == M_NONE) return 0;
  if (hypot(x - M.x0, y - M.y0) > 2) M.moved = 1;
  M.x = x;
  M.y = y;
  L = doc_layout(D);
  if (M.kind == M_SEL) {
    if (M.moved) sel_drag(x, y);
  }
  else if (M.kind == M_VBAR) {
    bars(&v, &h);
    g_sy = M.v0 + (float)(y - M.y0) * (doc_h(L) - g_view.h) / fmaxf(g_view.h - v.h, 1);
    clamp_scroll();
  }
  else if (M.kind == M_HBAR) {
    bars(&v, &h);
    g_sx = M.v0 + (float)(x - M.x0) * (L->pw * K() + GAP * 2 - g_view.w) / fmaxf(g_view.w - h.w, 1);
    clamp_scroll();
  }
  else if (M.kind == M_COL) {
    if (M.moved) {
      ed_col_width(D, M.tbl, M.col, (int)(M.v0 + (float)(x - M.x0) / K() * 20));
      touch();
    }
  }
  else if (M.kind == M_RULER) {
    float o, w;
    ParaFmt f = D->s.p[D->s.car.p]->pf;
    int t;
    ruler_geo(&o, &w);
    t = (int)(roundf((float)(x - o) / K() * 20 / (MM * 2.5f)) * MM * 2.5f);
    if (M.mark == 3) {
      f.right = CLAMP((int)(w / K() * 20) - t, 0, 20000);
      ed_para_fmt(D, &f, PF_RIGHT);
    }
    else if (M.mark == 2) {
      f.left = CLAMP(t, 0, 20000);
      if (f.first < -f.left) f.first = -f.left;
      ed_para_fmt(D, &f, PF_LEFT | PF_FIRST);
    }
    else {
      f.first = CLAMP(t - f.left, -f.left, 20000);
      ed_para_fmt(D, &f, PF_FIRST);
    }
    touch();
  }
  redraw();
  return 1;
}
static int on_scroll(double dx, double dy, void *ud) {
  double x, y;
  (void)ud;
  luna_get_pointer(&x, &y);
  if (over_ui(x, y) || !inside(g_view, x, y)) return 0;
  menu_close();
  if (g_mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER)) {
    set_zoom(g_zoom * (float)pow(1.1, dy), (float)x, (float)y);
    return 1;
  }
  if (g_mods & LUNA_MOD_SHIFT && !dx) {
    dx = dy;
    dy = 0;
  }
  g_sy -= (float)dy * 40;
  g_sx -= (float)dx * 40;
  clamp_scroll();
  redraw();
  return 1;
}
/* Fingers: drag scrolls, tap sets the caret, two taps select a word, a long press selects and opens the menu, two fingers zoom. */
static struct {
  int on, drag, n, fired, taps;
  int64_t id, id2;
  double x, y, x0, y0, x2, y2, t, d, lt;
  float z;
} T;
static int on_touch(const LunaTouchEvent *e, void *ud) {
  int down = e->phase == LUNA_TOUCH_DOWN, up = e->phase == LUNA_TOUCH_UP || e->phase == LUNA_TOUCH_CANCEL;
  (void)ud;
  if (down && !T.on) {
    if (g_menu_on && !over_ui(e->x, e->y)) {
      menu_close();
      return inside(g_view, e->x, e->y);
    }
    if (!inside(g_view, e->x, e->y) || over_ui(e->x, e->y)) return 0;
    T.taps = g_now - T.lt < .4 && hypot(e->x - T.x0, e->y - T.y0) < 24 ? T.taps + 1 : 1;
    T.lt = g_now;
    T.on = 1;
    T.n = 1;
    T.id = e->id;
    T.x = T.x0 = e->x;
    T.y = T.y0 = e->y;
    T.t = g_now;
    T.drag = T.fired = 0;
    if ((g_img.p >= 0 && inside((Box) {
    g_img_box.x + g_img_box.w - 16, g_img_box.y + g_img_box.h - 16, 32, 32
  }, e->x, e->y))) {
      T.drag = 2;
      on_button(LUNA_MOUSE_BUTTON_LEFT, LUNA_PRESS, 0, g_img_box.x + g_img_box.w, g_img_box.y + g_img_box.h, NULL);
    }
    redraw();
    return 1;
  }
  if (!T.on) return 0;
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
      T.n = 1;
      if (e->id == T.id) T.on = 0;
    }
    else if (T.d > 20) set_zoom(T.z * (float)(hypot(T.x - T.x2, T.y - T.y2) / T.d), (float)(T.x + T.x2) / 2, (float)(T.y + T.y2) / 2);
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
    if (!T.drag && !T.fired && e->phase == LUNA_TOUCH_UP) {
      if (luna_focused_element() >= 0) luna_focus_element(-1);
      press(e->x, e->y, 0, T.taps > 3 ? 3 : T.taps);
      M.kind = M_NONE;
    }
    else if (T.fired && T.drag != 3) context_menu((float)e->x, (float)e->y + 14);
    return 1;
  }
  if (T.fired) {
    if (hypot(e->x - T.x0, e->y - T.y0) > 9) T.drag = 3;
    if (T.drag == 3) sel_drag(e->x, e->y);
  }
  else {
    if (!T.drag && hypot(e->x - T.x0, e->y - T.y0) > 9) T.drag = 1;
    if (T.drag) {
      g_sx -= (float)(e->x - T.x);
      g_sy -= (float)(e->y - T.y);
      clamp_scroll();
      redraw();
    }
  }
  T.x = e->x;
  T.y = e->y;
  return 1;
}

/* ── keyboard ──────────────────────────────────────────────────────── */
static Pos step(Pos p, int dir) {
  if (dir > 0) {
    if (p.o < D->s.p[p.p]->n) p.o++;
    else if (p.p + 1 < D->s.n) {
      p.p++;
      p.o = 0;
    }
  }
  else if (p.o) p.o--;
  else if (p.p) {
    p.p--;
    p.o = D->s.p[p.p]->n;
  }
  return p;
}
static int blank(Pos p) {
  const Para *q = D->s.p[p.p];
  return p.o >= q->n || q->t[p.o].c <= 32 || q->t[p.o].c == 0x3000;
}
static Pos word_step(Pos p, int dir) {
  Pos a, b;
  if (dir > 0) {
    if (p.o >= D->s.p[p.p]->n) return step(p, 1);
    word_at(D, p, &a, &b);
    if (pos_cmp(b, p) <= 0) b = step(p, 1);
    while (b.o < D->s.p[b.p]->n && blank(b)) b.o++;
    return b;
  }
  if (!p.o) return step(p, -1);
  p.o--;
  while (p.o && blank(p)) p.o--;
  word_at(D, p, &a, &b);
  return pos_cmp(a, p) < 0 ? a : p;
}
static void go(Pos p, int shift, int aff) {
  set_caret(D, p, shift);
  D->aff = aff;
  g_follow = 1;
  g_ui = 1;
  touch();
}
static int on_key(int key, int sc, int action, int mods, void *ud) {
  int cmd = mods & (MAC ? LUNA_MOD_SUPER : LUNA_MOD_CONTROL), sh = mods & LUNA_MOD_SHIFT, alt = mods & LUNA_MOD_ALT, word = mods & (MAC ? LUNA_MOD_ALT : LUNA_MOD_CONTROL), aff = 0, foc = luna_focused_element() >= 0, i;
  Pos p = D->s.car, a, b;
  (void)sc;
  (void)ud;
  g_mods = key >= LUNA_KEY_LEFT_SHIFT && key <= LUNA_KEY_RIGHT_SUPER ? (action == LUNA_RELEASE ? 0 : mods) : mods;
  if (action == LUNA_RELEASE) return 0;
#ifdef __EMSCRIPTEN__
  if (mods & LUNA_MOD_SUPER) cmd = 1;
#endif
  if (luna_ime_composing()) return foc ? 0 : 1;
  if (key == LUNA_KEY_ESCAPE) {
    if (g_menu_on) menu_close();
    else if (g_dlg) dlg_close();
    else if (g_find) find_open(0);
    else {
      sel_range(D, &a, &b);
      set_caret(D, D->s.car, 0);
      touch();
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
  if (cmd) {
    static const struct {
      int key;
      const char *c;
    } sc1[] = { {LUNA_KEY_N, "c-new"}, {LUNA_KEY_O, "c-open"}, {LUNA_KEY_S, "c-save"}, {LUNA_KEY_P, "save:pdf"}, {LUNA_KEY_F, "c-find"}, {LUNA_KEY_H, "c-find"}, {LUNA_KEY_B, "c-bold"}, {LUNA_KEY_I, "c-italic"}, {LUNA_KEY_U, "c-under"}, {LUNA_KEY_L, "c-left"}, {LUNA_KEY_E, "c-center"}, {LUNA_KEY_R, "c-right"}, {LUNA_KEY_J, "c-justify"}, {LUNA_KEY_K, "c-link"}, {LUNA_KEY_M, "c-indent"},
      {LUNA_KEY_Z, "c-undo"}, {LUNA_KEY_Y, "c-redo"}, {LUNA_KEY_X, "c-cut"}, {LUNA_KEY_C, "c-copy"}, {LUNA_KEY_V, "c-paste"}, {LUNA_KEY_A, "c-all"}, {LUNA_KEY_ENTER, "c-break"}, {LUNA_KEY_RIGHT_BRACKET, "c-bigger"}, {LUNA_KEY_LEFT_BRACKET, "c-smaller"}, {LUNA_KEY_0, "c-zoom100"}, {LUNA_KEY_EQUAL, "c-zoomin"}, {LUNA_KEY_MINUS, "c-zoomout"}, {LUNA_KEY_Q, "c-quit"}, {LUNA_KEY_W, "c-quit"}
    };
    if (foc && (key == LUNA_KEY_A || key == LUNA_KEY_C || key == LUNA_KEY_V || key == LUNA_KEY_X || key == LUNA_KEY_Z)) return 0;
    if (alt && key >= LUNA_KEY_0 && key <= LUNA_KEY_3) {
      ed_style(D, key - LUNA_KEY_0);
      changed();
      return 1;
    }
    if (cmd && sh && key == LUNA_KEY_E) {
      post("c-track");
      return 1;
    }
    if (alt && key == LUNA_KEY_F) {
      post("c-note");
      return 1;
    }
    if (sh && key == LUNA_KEY_Z) {
      post("c-redo");
      return 1;
    }
    if (sh && key == LUNA_KEY_S) {
      post("save:docx");
      return 1;
    }
    if (sh && key == LUNA_KEY_V) {
      post("c-pasteplain");
      return 1;
    }
    if (sh && key == LUNA_KEY_M) {
      post("c-outdent");
      return 1;
    }
    if (sh && key == LUNA_KEY_L) {
      post("c-bullet");
      return 1;
    }
    for (i = 0; i < COUNT(sc1); i++) if (sc1[i].key == key) {
        post(sc1[i].c);
        return 1;
      }
  }
  if (key == LUNA_KEY_F3) {
    find_go(!!sh);
    return 1;
  }
  if (key == LUNA_KEY_F9) {
    post("c-toc");
    return 1;
  }
  if (foc) {
    if ((key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER) && g_find) {
      int e = luna_focused_element(), rep = e == by_id("q-b");
      post(rep ? "q-rep" : sh ? "q-prev" : "q-next");
      return 1;
    }
    return 0;
  }
  menu_close();
  switch (key) {
  case LUNA_KEY_LEFT:
  case LUNA_KEY_RIGHT:
    i = key == LUNA_KEY_RIGHT ? 1 : -1;
    g_goal = -1;
    if (MAC && cmd) p = line_edge(D, p, i > 0, &aff);
    else if (word) p = word_step(p, i);
    else if (has_sel(D) && !sh) {
      sel_range(D, &a, &b);
      p = i > 0 ? b : a;
    }
    else p = step(p, i);
    go(p, sh, aff);
    return 1;
  case LUNA_KEY_UP:
  case LUNA_KEY_DOWN:
    i = key == LUNA_KEY_DOWN ? 1 : -1;
    if (MAC && cmd) p = i > 0 ? (Pos) {
      D->s.n - 1, D->s.p[D->s.n - 1]->n
} : (Pos) {
      0, 0
    };
    else {
      aff = D->aff;
      p = move_vert(D, p, i, &g_goal, &aff);
    }
    go(p, sh, aff);
    return 1;
  case LUNA_KEY_PAGE_UP:
  case LUNA_KEY_PAGE_DOWN: {
    float h = g_view.h * .85f, x = g_caret.x, y = g_caret.y + g_caret.h / 2;
    i = key == LUNA_KEY_PAGE_DOWN ? 1 : -1;
    g_sy += h * (float)i;
    {
      float want = g_sy;
      clamp_scroll();
      if (fabsf(want - g_sy) > 1) y += (float)i * h;
    }
    p = at_point(x, y, &aff);
    go(p, sh, aff);
    return 1;
  }
  case LUNA_KEY_HOME:
  case LUNA_KEY_END:
    g_goal = -1;
    i = key == LUNA_KEY_END;
    if (mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER)) p = i ? (Pos) {
      D->s.n - 1, D->s.p[D->s.n - 1]->n
} : (Pos) {
      0, 0
    };
    else p = line_edge(D, p, i, &aff);
    go(p, sh, aff);
    return 1;
  case LUNA_KEY_ENTER:
  case LUNA_KEY_KP_ENTER:
    if (sh) ed_type(D, '\n');
    else ed_enter(D);
    changed();
    return 1;
  case LUNA_KEY_BACKSPACE:
  case LUNA_KEY_DELETE:
    i = key == LUNA_KEY_DELETE ? 1 : -1;
    if (word && !has_sel(D)) set_caret(D, word_step(p, i), 1);
    if (i > 0) ed_delete(D);
    else ed_backspace(D);
    changed();
    return 1;
  case LUNA_KEY_TAB:
    if (D->s.p[p.p]->tbl) ed_tab_cell(D, sh ? -1 : 1);
    else if (!p.o && !has_sel(D) && D->s.p[p.p]->pf.list) ed_indent(D, sh ? -1 : 1);
    else if (sh) ed_indent(D, -1);
    else ed_type(D, '\t');
    changed();
    return 1;
  case LUNA_KEY_INSERT:
    post(sh ? "c-paste" : cmd ? "c-copy" : "");
    return 1;
  }
#ifdef __EMSCRIPTEN__
  /* Let the browser deliver printable keys to the IME textarea via input. */
  return 0;
#else
  return 1;
#endif
}
static int on_char(unsigned int c, void *ud) {
  (void)ud;
  if (g_dlg || luna_focused_element() >= 0) return 0;
  if (c < 32 || c == 127 || (c >= 0xE000 && c < 0xF900 && c >= 0xF700) || (c < 128 && ((g_mods & (LUNA_MOD_SUPER | (MAC ? LUNA_MOD_CONTROL : 0))) || ((g_mods & LUNA_MOD_CONTROL) && !(g_mods & LUNA_MOD_ALT))))) return 1;
  ed_type(D, c);
  if (c == ' ' || c == '*' || c == '`') ed_autofmt(D);
  changed();
  return 1;
}

/* ── the frame ─────────────────────────────────────────────────────── */
static void set_txt(const char *id, const char *s) {
  int e = by_id(id);
  if (e >= 0) luna_set_text(e, s);
}
static void ui_sync(int all) {
  static unsigned was = ~0u;
  static char ts[6][400];
  char t[6][400];
  CharFmt f = cur_fmt(D);
  const ParaFmt *p = &D->s.p[D->s.car.p]->pf;
  Layout *L = doc_layout(D);
  int i, v = find_vline(D, D->s.car, D->aff);
  Stats st;
  static const char *const id[] = { "c-bold", "c-italic", "c-under", "c-strike", "c-super", "c-sub", "c-bullet", "c-number", "c-left", "c-center", "c-right", "c-justify", "c-marks", "c-ruler", "c-pgbefore", "c-track" };
  unsigned on = (unsigned)(f.b | f.i << 1 | !!f.u << 2 | f.s << 3 | (f.va == VA_SUPER) << 4 | (f.va == VA_SUB) << 5 | (p->list == LS_BULLET) << 6 | (p->list == LS_NUMBER) << 7 | 256 << p->align | g_marks << 12 | g_ruler << 13 | p->pgbrk << 14 | (unsigned)!!D->track << 15);
  for (i = 0; i < COUNT(id); i++) if (all || ((on ^ was) >> i & 1)) set_cls(id[i], (int)(on >> i & 1));
  if (!(i = has_sel(D) ? 0 : comment_at(D, D->s.car, NULL, NULL)) && !has_sel(D) && !D->track) i = change_at(D, D->s.car, NULL, NULL);
  if (i != g_cmt) {
    if ((g_cmt = i)) {
      char who[200], when[64];
      const char *s, *e;
      Buf o = {0};
      int kd = !str_get(i)[0] || str_get(i)[1] != 31 || comment_at(D, D->s.car, NULL, NULL) == i ? 0 : chg_kind(i);
      comment_parts(i, who, sizeof who, when, sizeof when, &s);
      char m[300], by[200], t0[64];
      int in = kd ? chg_origin(i) : 0;
      if (kd) {
        chg_parts(i, who, sizeof who, when, sizeof when);
        s = kd == 'D' ? _("This text was deleted") : _("This text was inserted");
      }
      if (in) {
        chg_parts(in, by, sizeof by, t0, sizeof t0);
        snprintf(m, sizeof m, _("Inserted by %s and deleted afterwards"), by);
        s = m;
      }
      when[10] = 0;
      buf_str(&o, "<div class=\"ch\"><div class=\"cw\" translate=\"no\">");
      hesc(&o, who);
      buf_fmt(&o, "</div><div class=\"cd\">%s</div></div>", when);
      for (; *s; s = *e ? e + 1 : e) {
        char t[1200];
        e = s + strcspn(s, "\n");
        snprintf(t, sizeof t, "%.*s", (int)(e - s), s);
        buf_str(&o, "<div class=\"ct\">");
        hesc(&o, t);
        buf_str(&o, "</div>");
      }
      if (kd) buf_str(&o, "<div class=\"fr\"><div class=\"btn\" id=\"c-accept\" onclick=\"cmd\">Accept</div><div class=\"btn\" id=\"c-reject\" onclick=\"cmd\">Reject</div><div class=\"btn\" id=\"c-nextchg\" onclick=\"cmd\">Next</div></div>");
      else buf_str(&o, "<div class=\"fr\"><div class=\"btn\" id=\"c-comment\" onclick=\"cmd\">Edit</div><div class=\"btn\" id=\"c-delcmt\" onclick=\"cmd\">Delete</div><div class=\"btn\" id=\"c-nextcmt\" onclick=\"cmd\">Next</div></div>");
      html(E_CMT, o.p);
      free(o.p);
    }
    show(E_CMT, g_cmt != 0);
    redraw();
  }
  was = on;
  doc_stats(D, &st);
  snprintf(t[0], 400, "%.300s%s", *g_path ? base_name(g_path) : _("Untitled document"), doc_dirty(D) ? " •" : "");
  snprintf(t[1], 400, _("Page %d / %d   %d characters%s"), v >= 0 ? L->v[v].page + 1 : 1, L->npages, st.chars_ns, D->track ? _("   tracking changes") : "");
  snprintf(t[2], 400, "%.0f%%", g_zoom * 100);
  snprintf(t[3], 400, "%.60s", str_get(f.font));
  snprintf(t[4], 400, "%g", f.hps / 2.);
  snprintf(t[5], 400, "%s", style_label[p->style]);
  static const char *const tid[6] = { "title", "stat", "zoomv", "v-font", "v-size", "v-style" };
  for (i = 0; i < 6; i++) if (strcmp(t[i], ts[i]) || (all && i > 2)) {
      set_txt(tid[i], t[i]);
      if (!i) {
        char w[500];
        snprintf(w, sizeof w, "%s - " WC_NAME, t[0]);
        luna_platform_set_title(w);
      }
      strcpy(ts[i], t[i]);
    }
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
  if (M.kind == M_SEL && M.moved && (M.y < g_view.y || M.y > g_view.y + g_view.h)) {
    g_sy += (float)(M.y < g_view.y ? M.y - g_view.y : M.y - g_view.y - g_view.h) * .3f;
    clamp_scroll();
    sel_drag(M.x, CLAMP(M.y, g_view.y + 2, g_view.y + g_view.h - 2));
  }
  if (T.on && T.n == 1 && !T.drag && !T.fired && g_now - T.t > .5) {
    T.fired = 1;
    press(T.x, T.y, 0, 2);
    M.kind = M_SEL;
    M.clicks = 2;
  }
  if (g_toast_end && g_now > g_toast_end) {
    g_toast_end = 0;
    show(E_TOAST, 0);
    redraw();
  }
  rec_frame();
  if (g_ui) {
    b = g_ui;
    g_ui = 0;
    ui_sync(b == 2 || g_frames < 3);
  }
  b = fmod(g_now - g_blink, 1.06) < .56;
  if (b != blink || T.on || g_toast_end || (M.kind == M_SEL && M.moved)) {
    blink = b;
    redraw();
  }
}
static void on_render(int fw, int fh, void *ud) {
  Box v, h, last = g_view;
  int r;
  (void)ud;
  if (!g_prog) gl_setup();
  g_fw = fw;
  g_fh = fh;
  g_px = fmaxf((float)fw / fmaxf(luna_window_width, 1), .5f);
  g_view = el_box(g_el[E_VIEW]);
  g_rul = g_ruler ? el_box(g_el[E_RULER]) : (Box) {
    0
  };
  if (g_fit && g_view.w > 50 && last.w != g_view.w) {
    fit_width();
    if (!MOBILE) g_fit = 0;
  }
  if (g_follow) {
    g_follow = 0;
    follow_caret();
  }
  else clamp_scroll();
  luna_invalidate_gl_state();
  luna_p_glViewport(0, 0, fw, fh);
  luna_p_glDisable(GL_SCISSOR_TEST);
  luna_p_glClearColor(.925f, .937f, .925f, 1);
  luna_p_glClear(GL_COLOR_BUFFER_BIT);
  g_nv = 0;
  if (g_view.w > 20 && g_view.h > 20) {
    draw_pages();
    draw_caret();
    r = bars(&v, &h);
    if (r & 1) rect((v.x + 2) * g_px, v.y * g_px, 6 * g_px, v.h * g_px, 0x5C6B62, M.kind == M_VBAR ? .75f : .42f);
    if (r & 2) rect(h.x * g_px, (h.y + 2) * g_px, h.w * g_px, 6 * g_px, 0x5C6B62, M.kind == M_HBAR ? .75f : .42f);
    if (M.kind == M_IMG && M.moved) {
      float w = fmaxf(g_img_box.w + (float)(M.x - M.x0), 12);
      frame(g_img_box.x * g_px, g_img_box.y * g_px, w * g_px, w * g_img_box.h / g_img_box.w * g_px, g_px, ACCENT, 1);
    }
    draw_ruler();
  }
  flush();
  luna_p_glDisable(GL_SCISSOR_TEST);
  luna_invalidate_gl_state();
  luna_set_preserve_backdrop(1);
  luna_render(fw, fh);
  luna_invalidate_gl_state();
  {
    static Box at;
    static int was = -1;
    int want = (!MOBILE || g_kbd) && !g_dlg;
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
  if (g_quit || !doc_dirty(D)) return 1;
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
  g_focus = f;
  g_mods = 0;
  if (!f) rec_save();
  redraw();
}
static unsigned char *res(const char *p, size_t *n) {
  return g_luna_platform.read_resource ? g_luna_platform.read_resource(p, n) : NULL;
}
static unsigned char *role(int r, size_t *n) {
  return g_luna_platform.load_font ? g_luna_platform.load_font(r, n) : NULL;
}
static void on_init(void *ud) {
  settings_load();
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
  luna_platform_set_size_limits(420, 320, LUNA_DONT_CARE, LUNA_DONT_CARE);
  if (*g_arg) open_file(g_arg);
  rec_init();
  g_ui = 2;
}
/* WC_UI with --shot, steps separated by ";":  command or element id | ~text | #key,mods | %x,y[,x2,y2[,button]] click or drag | =id,text */
static void script(void) {
  static const char *s;
  char t[400];
  int n;
  float a[5] = { 0, 0, -1, -1, 0 };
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
  else if (*t == '%') {
    sscanf(t + 1, "%f,%f,%f,%f,%f", &a[0], &a[1], &a[2], &a[3], &a[4]);
    on_button((int)a[4], LUNA_PRESS, 0, a[0], a[1], NULL);
    if (a[2] >= 0) {
      on_move((a[0] + a[2]) / 2, (a[1] + a[3]) / 2, NULL);
      on_move(a[2], a[3], NULL);
      a[0] = a[2];
      a[1] = a[3];
    }
    on_button((int)a[4], LUNA_RELEASE, 0, a[0], a[1], NULL);
  }
  else post(t);
}

static const char css[] =
  ":root{--fg:#1d2420;--line:#d8dfda;--dim:#66716b;--hover:#e4eee7;--on:#cbe1d1;--accent:#2f6b3c}"
  "*{box-sizing:border-box;margin:0;padding:0}html,body{width:100%;height:100%;overflow:hidden;background:transparent;font-size:13px;color:var(--fg);font-family:sans-serif}"
  "#app{position:absolute;left:0;top:0;width:100%;height:100%;display:flex;flex-direction:column}.off{display:none!important}"
  "#top{height:40px;flex-shrink:0;background:var(--accent);display:flex;align-items:center;padding:0 8px;gap:2px;overflow:hidden}"
  ".tb{width:32px;height:30px;border-radius:6px;display:flex;align-items:center;justify-content:center;cursor:pointer;color:#fff;font-size:14px;flex-shrink:0}.tb:hover{background:rgba(255,255,255,.2)}"
  ".tab{height:30px;padding:0 13px;border-radius:6px;display:flex;align-items:center;cursor:pointer;color:#fff;flex-shrink:0;white-space:nowrap}.tab:hover{background:rgba(255,255,255,.16)}.tab.on{background:rgba(255,255,255,.27);font-weight:700}"
  "#title{flex:1;text-align:right;padding-right:10px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;color:#fff;min-width:0}"
  "#ribbon{height:90px;flex-shrink:0;background:#fff;border-bottom:1px solid var(--line);overflow-x:auto;overflow-y:hidden}"
  ".pane{display:flex;height:88px;padding:5px 4px 0 4px}.grp{display:flex;flex-direction:column;flex-shrink:0;padding:0 8px;border-right:1px solid var(--line);height:80px}.gb{display:flex;height:62px;align-items:center;gap:4px}"
  ".rows{display:flex;flex-direction:column;gap:3px}.row{display:flex;gap:2px;height:28px;align-items:center}.cap{height:16px;font-size:11px;color:var(--dim);text-align:center;white-space:nowrap}"
  ".b{min-width:28px;height:28px;border-radius:5px;display:flex;align-items:center;justify-content:center;cursor:pointer;flex-shrink:0;white-space:nowrap}.b:hover,.bb:hover,.dd:hover{background:var(--hover)}.b.on,.bb.on{background:var(--on)}"
  ".lb{justify-content:flex-start;padding:0 8px 0 6px;gap:6px}.bb{min-width:56px;height:60px;padding:0 7px;border-radius:6px;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:6px;cursor:pointer;white-space:nowrap;flex-shrink:0}"
  ".ic{font-size:14px}.bb .ic{font-size:19px;color:var(--accent)}.lb .ic{color:var(--accent)}.bl{font-size:12px;white-space:nowrap}"
  ".dd{height:26px;border:1px solid var(--line);border-radius:5px;display:flex;align-items:center;justify-content:space-between;padding:0 7px;cursor:pointer;background:#fff;flex-shrink:0}.dd.font{width:158px}.dd.size{width:56px}.dd.style{width:158px}.dv{white-space:nowrap;overflow:hidden;font-size:12px}.sm{font-size:9px;color:var(--dim);padding-left:4px}"
  "#ruler{height:24px;flex-shrink:0;border-bottom:1px solid var(--line)}#view{flex:1;min-height:0;cursor:text}"
  "#bottom{height:28px;flex-shrink:0;background:#f3f6f3;border-top:1px solid var(--line);display:flex;align-items:center;padding:0 8px;gap:4px;font-size:12px;color:var(--dim)}#stat{flex:1;white-space:nowrap;overflow:hidden}#zoomv{width:44px;text-align:center}#bottom .b{height:22px}#bottom .ic{font-size:11px}"
  "#menu{position:absolute;left:0;top:0;width:200px;height:100px;background:#fff;border:1px solid var(--line);border-radius:8px;box-shadow:0 8px 26px rgba(0,0,0,.22);padding:4px;overflow-y:auto;overflow-x:hidden;z-index:50}"
  ".mi{height:28px;display:flex;align-items:center;gap:9px;padding:0 9px;border-radius:5px;cursor:pointer;white-space:nowrap}.mi:hover{background:var(--hover)}.mi .ic{width:17px;text-align:center;color:var(--accent);font-size:12px;flex-shrink:0}.mi.on{font-weight:700}.sep{height:1px;background:var(--line);margin:4px 6px}"
  ".sws{display:flex;flex-wrap:wrap;gap:4px;padding:6px 7px}.sw{width:21px;height:21px;border-radius:4px;border:1px solid #c5cec8;cursor:pointer}.sw:hover{border:2px solid var(--accent)}.sl{width:30px;height:30px;border-radius:4px;display:flex;align-items:center;justify-content:center;font-size:15px;cursor:pointer}.sl:hover{background:var(--hover)}.sy{gap:3px}"
  "#back{position:absolute;left:0;top:0;width:100%;height:100%;background:rgba(20,30,24,.34);display:flex;align-items:center;justify-content:center;z-index:60}#dlg{width:430px;max-width:96%;background:#fff;border-radius:12px;box-shadow:0 14px 44px rgba(0,0,0,.3);padding:20px;display:flex;flex-direction:column;gap:12px}"
  ".dt{font-size:16px;font-weight:700}.dm{line-height:21px}.dl{font-size:12px;color:var(--dim);line-height:17px}.fd{display:flex;flex-direction:column;gap:4px;flex:1;min-width:0}.cols{display:flex;gap:12px}.di{width:100%;height:32px;border:1px solid #bfc9c2;border-radius:6px;padding:0 9px;background:#fff;color:var(--fg);font-size:14px}.di:focus{border:1px solid var(--accent)}"
  ".segs{display:flex;gap:6px}.seg{height:28px;padding:0 14px;border-radius:14px;border:1px solid var(--line);display:flex;align-items:center;cursor:pointer}.seg:hover{background:var(--hover)}.seg.on{background:var(--on);font-weight:700}"
  ".dr{display:flex;gap:8px;justify-content:flex-end;padding-top:4px}.btn{height:32px;padding:0 17px;border-radius:7px;border:1px solid var(--line);display:flex;align-items:center;cursor:pointer;background:#fff;white-space:nowrap}.btn:hover{background:var(--hover)}.pri{background:var(--accent);color:#fff;border-color:var(--accent)}.pri:hover{background:#3b8049}"
  ".list{height:260px;overflow-y:auto;border:1px solid var(--line);border-radius:6px;padding:3px}"
  "#cmt{position:absolute;right:22px;bottom:44px;width:290px;max-width:94%;background:#fffaf0;border:1px solid #e6c48a;border-radius:9px;box-shadow:0 8px 26px rgba(0,0,0,.2);padding:11px;display:flex;flex-direction:column;gap:7px;z-index:28}.ch{display:flex;gap:8px;align-items:center}.cw{font-size:12px;font-weight:bold;flex:1}.cd{font-size:11px;color:#6b7280}.ct{font-size:13px;line-height:19px}"
  "#find{position:absolute;right:22px;top:164px;width:380px;max-width:94%;background:#fff;border:1px solid var(--line);border-radius:9px;box-shadow:0 8px 26px rgba(0,0,0,.2);padding:10px;display:flex;flex-direction:column;gap:7px;z-index:30}.fr{display:flex;gap:5px;align-items:center}.fr .di{flex:1;height:28px;font-size:13px;min-width:0}.fr .btn{height:28px;padding:0 10px;font-size:12px}"
  "#toast{position:absolute;left:0;bottom:46px;width:100%;height:36px;display:flex;justify-content:center;z-index:70}.tt{height:36px;padding:0 18px;border-radius:18px;background:#26302b;color:#fff;display:flex;align-items:center;white-space:nowrap}";
static char *page(void) {
  Buf o = {0};
  int i;
  buf_fmt(&o, "<!DOCTYPE html><html><head><title>" WC_NAME "</title></head><body><div id=\"app\"><div id=\"top\"><div class=\"tb\" id=\"c-save\" onclick=\"cmd\">%s</div><div class=\"tb\" id=\"c-undo\" onclick=\"cmd\">%s</div><div class=\"tb\" id=\"c-redo\" onclick=\"cmd\">%s</div><div class=\"tab\" id=\"p-file\" onclick=\"cmd\">File</div>", ic(0xf0c7), ic(0xf0e2), ic(0xf01e));
  for (i = 0; i < COUNT(tabs); i++) buf_fmt(&o, "<div class=\"tab%s\" id=\"r-%s\" onclick=\"cmd\">%s</div>", tabs[i][0][0] == g_tab ? " on" : "", tabs[i][0], tabs[i][1]);
  buf_str(&o, "<div id=\"title\" translate=\"no\"></div></div><div id=\"ribbon\">");
  ribbon(&o);
  buf_fmt(&o, "</div><div id=\"ruler\"></div><div id=\"view\"></div><div id=\"bottom\"><div id=\"stat\" translate=\"no\"></div><div class=\"b\" id=\"c-zoomout\" onclick=\"cmd\"><span class=\"ic\">-</span></div><div id=\"zoomv\"></div><div class=\"b\" id=\"c-zoomin\" onclick=\"cmd\"><span class=\"ic\">+</span></div></div></div><div id=\"find\" class=\"off\"><div class=\"fr\"><input class=\"di\" type=\"text\" id=\"q-a\" placeholder=\"Text to find\"><div class=\"b\" id=\"q-prev\" onclick=\"cmd\"><span class=\"ic\">%s</span></div><div class=\"b\" id=\"q-next\" onclick=\"cmd\"><span class=\"ic\">%s</span></div><div class=\"b\" id=\"q-x\" onclick=\"cmd\"><span class=\"ic\">%s</span></div></div>", ic(0xf077), ic(0xf078), ic(0xf00d));
  buf_str(&o, "<div class=\"fr\"><input class=\"di\" type=\"text\" id=\"q-b\" placeholder=\"Replace with\"><div class=\"btn\" id=\"q-rep\" onclick=\"cmd\">Replace</div><div class=\"btn\" id=\"q-all\" onclick=\"cmd\">All</div></div><div class=\"fr\"><div class=\"seg\" id=\"q-case\" onclick=\"cmd\">Match case</div></div></div><div id=\"cmt\" class=\"off\"></div><div id=\"menu\" class=\"off\"></div><div id=\"back\" class=\"off\"><div id=\"dlg\"></div></div><div id=\"toast\" class=\"off\"></div></body></html>");
  return o.p;
}
LunaAppConfig luna_app_config(void) {
  lang_start(NULL);
  text_tr = lang_tr;
  static char *h;
  LunaAppConfig c;
  if (!D) D = doc_new();
  if (!h) h = page();
  memset(&c, 0, sizeof c);
  c.title = WC_NAME;
  c.width = 1180;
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
      if (!d || !doc_save(d, argv[i + 2], err, sizeof err)) {
        fprintf(stderr, "%s\n", err);
        return 1;
      }
      if (*d->lost) fprintf(stderr, _("Not converted: %s\n"), d->lost);
      return 0;
    }
    if (!strcmp(argv[i], "--shot") && i + 1 < argc) full_path(argv[++i], g_shot, sizeof g_shot);
    else if (!strcmp(argv[i], "--help")) {
      puts(_("bword [FILE]\nbword --convert IN OUT   (docx doc rtf html md txt pages → docx rtf html md txt pdf)\nbword --shot OUT.png [FILE]"));
      return 0;
    }
    else if (argv[i][0] != '-') full_path(argv[i], g_arg, sizeof g_arg);
  }
  if ((s = getenv("WC_UI"))) snprintf(g_script, sizeof g_script, "%s", s);
  to_exe_dir();
  LunaAppConfig c = luna_app_config();
  return luna_app_run(&c);
}
#endif
