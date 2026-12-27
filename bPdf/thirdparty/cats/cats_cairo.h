/*
 * cats_cairo.h - a small software renderer with the shape of the cairo C API, no dependencies.
 *
 * Implements the part of cairo that cats_pdf.h and luna-pdf use: ARGB32 / A8 image surfaces,
 * matrices, paths (lines, cubics, arcs), fill (non-zero / even-odd) and stroke (caps, joins,
 * miter limit, dashes), clipping with anti-aliased masks, solid / surface / linear / radial
 * patterns with extend modes and filters, push/pop group, the separable and HSL blend
 * operators and text through cats_font.h.
 *
 * Coverage is exact horizontally and sampled 8 times per pixel vertically.  Everything is
 * static; include once.  Needs <math.h>, cats_glib.h and cats_font.h.
 */
#ifndef CATS_CAIRO_H
#define CATS_CAIRO_H

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "cats_glib.h"
#include "cats_font.h"

typedef int cairo_bool_t;
typedef enum { CAIRO_STATUS_SUCCESS = 0, CAIRO_STATUS_NO_MEMORY, CAIRO_STATUS_INVALID_MATRIX, CAIRO_STATUS_INVALID_SIZE, CAIRO_STATUS_READ_ERROR } cairo_status_t;
typedef enum { CAIRO_FORMAT_INVALID = -1, CAIRO_FORMAT_ARGB32 = 0, CAIRO_FORMAT_RGB24 = 1, CAIRO_FORMAT_A8 = 2 } cairo_format_t;
typedef enum { CAIRO_CONTENT_COLOR = 0x1000, CAIRO_CONTENT_ALPHA = 0x2000, CAIRO_CONTENT_COLOR_ALPHA = 0x3000 } cairo_content_t;
typedef enum {
  CAIRO_OPERATOR_CLEAR, CAIRO_OPERATOR_SOURCE, CAIRO_OPERATOR_OVER, CAIRO_OPERATOR_IN, CAIRO_OPERATOR_OUT, CAIRO_OPERATOR_ATOP,
  CAIRO_OPERATOR_DEST, CAIRO_OPERATOR_DEST_OVER, CAIRO_OPERATOR_DEST_IN, CAIRO_OPERATOR_DEST_OUT, CAIRO_OPERATOR_DEST_ATOP,
  CAIRO_OPERATOR_XOR, CAIRO_OPERATOR_ADD, CAIRO_OPERATOR_SATURATE, CAIRO_OPERATOR_MULTIPLY, CAIRO_OPERATOR_SCREEN,
  CAIRO_OPERATOR_OVERLAY, CAIRO_OPERATOR_DARKEN, CAIRO_OPERATOR_LIGHTEN, CAIRO_OPERATOR_COLOR_DODGE, CAIRO_OPERATOR_COLOR_BURN,
  CAIRO_OPERATOR_HARD_LIGHT, CAIRO_OPERATOR_SOFT_LIGHT, CAIRO_OPERATOR_DIFFERENCE, CAIRO_OPERATOR_EXCLUSION,
  CAIRO_OPERATOR_HSL_HUE, CAIRO_OPERATOR_HSL_SATURATION, CAIRO_OPERATOR_HSL_COLOR, CAIRO_OPERATOR_HSL_LUMINOSITY
} cairo_operator_t;
typedef enum { CAIRO_FILL_RULE_WINDING, CAIRO_FILL_RULE_EVEN_ODD } cairo_fill_rule_t;
typedef enum { CAIRO_LINE_CAP_BUTT, CAIRO_LINE_CAP_ROUND, CAIRO_LINE_CAP_SQUARE } cairo_line_cap_t;
typedef enum { CAIRO_LINE_JOIN_MITER, CAIRO_LINE_JOIN_ROUND, CAIRO_LINE_JOIN_BEVEL } cairo_line_join_t;
typedef enum { CAIRO_EXTEND_NONE, CAIRO_EXTEND_REPEAT, CAIRO_EXTEND_REFLECT, CAIRO_EXTEND_PAD } cairo_extend_t;
typedef enum { CAIRO_FILTER_FAST, CAIRO_FILTER_GOOD, CAIRO_FILTER_BEST, CAIRO_FILTER_NEAREST, CAIRO_FILTER_BILINEAR } cairo_filter_t;
typedef enum { CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_SLANT_ITALIC, CAIRO_FONT_SLANT_OBLIQUE } cairo_font_slant_t;
typedef enum { CAIRO_FONT_WEIGHT_NORMAL, CAIRO_FONT_WEIGHT_BOLD } cairo_font_weight_t;
typedef enum { CAIRO_HINT_METRICS_DEFAULT, CAIRO_HINT_METRICS_OFF, CAIRO_HINT_METRICS_ON } cairo_hint_metrics_t;
typedef enum { CAIRO_HINT_STYLE_DEFAULT, CAIRO_HINT_STYLE_NONE } cairo_hint_style_t;

typedef struct { double xx, yx, xy, yy, x0, y0; } cairo_matrix_t;
typedef struct { double x, y, width, height; } cairo_rectangle_t;
typedef struct { unsigned long index; double x, y; } cairo_glyph_t;
typedef struct { double x_bearing, y_bearing, width, height, x_advance, y_advance; } cairo_text_extents_t;
typedef struct { int dummy; } cairo_font_options_t;

/* ------------------------------------------------------------------ matrix */

static inline void cairo_matrix_init(cairo_matrix_t *m, double xx, double yx, double xy, double yy, double x0, double y0)
{ m->xx = xx; m->yx = yx; m->xy = xy; m->yy = yy; m->x0 = x0; m->y0 = y0; }
static inline void cairo_matrix_init_identity(cairo_matrix_t *m) { cairo_matrix_init(m, 1, 0, 0, 1, 0, 0); }
static inline void cairo_matrix_multiply(cairo_matrix_t *r, const cairo_matrix_t *a, const cairo_matrix_t *b)
{
  cairo_matrix_t t;
  t.xx = a->xx * b->xx + a->yx * b->xy;
  t.yx = a->xx * b->yx + a->yx * b->yy;
  t.xy = a->xy * b->xx + a->yy * b->xy;
  t.yy = a->xy * b->yx + a->yy * b->yy;
  t.x0 = a->x0 * b->xx + a->y0 * b->xy + b->x0;
  t.y0 = a->x0 * b->yx + a->y0 * b->yy + b->y0;
  *r = t;
}
static inline void cairo_matrix_translate(cairo_matrix_t *m, double tx, double ty)
{ cairo_matrix_t t; cairo_matrix_init(&t, 1, 0, 0, 1, tx, ty); cairo_matrix_multiply(m, &t, m); }
static inline void cairo_matrix_scale(cairo_matrix_t *m, double sx, double sy)
{ cairo_matrix_t t; cairo_matrix_init(&t, sx, 0, 0, sy, 0, 0); cairo_matrix_multiply(m, &t, m); }
static inline void cairo_matrix_rotate(cairo_matrix_t *m, double a)
{ double s = sin(a), c = cos(a); cairo_matrix_t t; cairo_matrix_init(&t, c, s, -s, c, 0, 0); cairo_matrix_multiply(m, &t, m); }
static inline void cairo_matrix_transform_point(const cairo_matrix_t *m, double *x, double *y)
{ double nx = m->xx * *x + m->xy * *y + m->x0, ny = m->yx * *x + m->yy * *y + m->y0; *x = nx; *y = ny; }
static inline void cairo_matrix_transform_distance(const cairo_matrix_t *m, double *x, double *y)
{ double nx = m->xx * *x + m->xy * *y, ny = m->yx * *x + m->yy * *y; *x = nx; *y = ny; }
static inline cairo_status_t cairo_matrix_invert(cairo_matrix_t *m)
{
  double det = m->xx * m->yy - m->yx * m->xy;
  if (!(fabs(det) > 1e-300) || !isfinite(det)) return CAIRO_STATUS_INVALID_MATRIX;
  cairo_matrix_t r;
  r.xx = m->yy / det; r.yx = -m->yx / det; r.xy = -m->xy / det; r.yy = m->xx / det;
  r.x0 = -(r.xx * m->x0 + r.xy * m->y0);
  r.y0 = -(r.yx * m->x0 + r.yy * m->y0);
  *m = r;
  return CAIRO_STATUS_SUCCESS;
}
static inline const char *cairo_status_to_string(cairo_status_t s)
{
  switch (s) {
    case CAIRO_STATUS_SUCCESS: return "no error has occurred";
    case CAIRO_STATUS_NO_MEMORY: return "out of memory";
    case CAIRO_STATUS_INVALID_MATRIX: return "invalid matrix (not invertible)";
    default: return "invalid size";
  }
}

/* ------------------------------------------------------------------ surfaces */

typedef struct cairo_surface_s {
  int ref, w, h, stride;
  cairo_format_t fmt;
  cairo_status_t status;
  guint8 *data;
  struct cairo_surface_s *mip[12]; /* box-filtered halvings, built on demand (ARGB32 / A8) */
} cairo_surface_t;

static inline cairo_surface_t *cairo_image_surface_create(cairo_format_t fmt, int w, int h)
{
  cairo_surface_t *s = g_new0(cairo_surface_t, 1);
  s->ref = 1; s->fmt = fmt; s->w = w; s->h = h;
  if (w < 0 || h < 0 || w > 65535 || h > 65535) { s->status = CAIRO_STATUS_INVALID_SIZE; s->w = s->h = 0; return s; }
  s->stride = fmt == CAIRO_FORMAT_A8 ? ((w + 3) & ~3) : w * 4;
  gsize n = (gsize)s->stride * (gsize)h;
  s->data = (guint8 *)calloc(n ? n : 1, 1);
  if (!s->data) { s->status = CAIRO_STATUS_NO_MEMORY; s->w = s->h = 0; }
  return s;
}
static inline cairo_surface_t *cairo_surface_reference(cairo_surface_t *s) { if (s) s->ref++; return s; }
static inline void cairo_surface_destroy(cairo_surface_t *s)
{
  if (!s || --s->ref > 0) return;
  for (int i = 0; i < 12; i++) if (s->mip[i]) cairo_surface_destroy(s->mip[i]);
  free(s->data);
  g_free(s);
}
static inline cairo_status_t cairo_surface_status(cairo_surface_t *s) { return s ? s->status : CAIRO_STATUS_NO_MEMORY; }
static inline void cairo_surface_flush(cairo_surface_t *s) { (void)s; }
static inline void cairo_surface_mark_dirty(cairo_surface_t *s)
{
  if (!s) return;
  for (int i = 0; i < 12; i++) if (s->mip[i]) { cairo_surface_destroy(s->mip[i]); s->mip[i] = NULL; }
}
static inline guint8 *cairo_image_surface_get_data(cairo_surface_t *s) { return s->data; }
static inline int cairo_image_surface_get_width(cairo_surface_t *s) { return s->w; }
static inline int cairo_image_surface_get_height(cairo_surface_t *s) { return s->h; }
static inline int cairo_image_surface_get_stride(cairo_surface_t *s) { return s->stride; }
static inline cairo_format_t cairo_image_surface_get_format(cairo_surface_t *s) { return s->fmt; }

/* ------------------------------------------------------------------ patterns */

typedef enum { CATS_PAT_SOLID, CATS_PAT_SURFACE, CATS_PAT_LINEAR, CATS_PAT_RADIAL } CatsPatType;
typedef struct { double off, r, g, b, a; } CatsStop;
typedef struct cairo_pattern_s {
  int ref;
  CatsPatType type;
  double r, g, b, a;           /* solid */
  cairo_surface_t *surf;
  double g0[6];                /* linear x0 y0 x1 y1 / radial cx0 cy0 r0 cx1 cy1 r1 */
  CatsStop *stops;
  int nstops, capstops;
  cairo_extend_t extend;
  cairo_filter_t filter;
  cairo_matrix_t matrix;       /* user space -> pattern space */
  cairo_matrix_t inner;        /* pattern space -> surface pixels, applied after matrix (cats_pattern_set_inner) */
} cairo_pattern_t;

static inline cairo_pattern_t *cats_cairo__pat_new(CatsPatType t)
{
  cairo_pattern_t *p = g_new0(cairo_pattern_t, 1);
  p->ref = 1; p->type = t; p->filter = CAIRO_FILTER_GOOD;
  p->extend = t == CATS_PAT_SURFACE || t == CATS_PAT_SOLID ? CAIRO_EXTEND_NONE : CAIRO_EXTEND_PAD;
  cairo_matrix_init_identity(&p->matrix);
  cairo_matrix_init_identity(&p->inner);
  return p;
}
static inline cairo_pattern_t *cairo_pattern_create_rgba(double r, double g, double b, double a)
{
  cairo_pattern_t *p = cats_cairo__pat_new(CATS_PAT_SOLID);
  p->r = r; p->g = g; p->b = b; p->a = a;
  return p;
}
static inline cairo_pattern_t *cairo_pattern_create_for_surface(cairo_surface_t *s)
{
  cairo_pattern_t *p = cats_cairo__pat_new(CATS_PAT_SURFACE);
  p->surf = cairo_surface_reference(s);
  return p;
}
static inline cairo_pattern_t *cairo_pattern_create_linear(double x0, double y0, double x1, double y1)
{
  cairo_pattern_t *p = cats_cairo__pat_new(CATS_PAT_LINEAR);
  p->g0[0] = x0; p->g0[1] = y0; p->g0[2] = x1; p->g0[3] = y1;
  return p;
}
static inline cairo_pattern_t *cairo_pattern_create_radial(double cx0, double cy0, double r0, double cx1, double cy1, double r1)
{
  cairo_pattern_t *p = cats_cairo__pat_new(CATS_PAT_RADIAL);
  p->g0[0] = cx0; p->g0[1] = cy0; p->g0[2] = r0; p->g0[3] = cx1; p->g0[4] = cy1; p->g0[5] = r1;
  return p;
}
static inline cairo_pattern_t *cairo_pattern_reference(cairo_pattern_t *p) { if (p) p->ref++; return p; }
static inline void cairo_pattern_destroy(cairo_pattern_t *p)
{
  if (!p || --p->ref > 0) return;
  if (p->surf) cairo_surface_destroy(p->surf);
  g_free(p->stops);
  g_free(p);
}
static inline void cairo_pattern_add_color_stop_rgba(cairo_pattern_t *p, double off, double r, double g, double b, double a)
{
  if (p->nstops == p->capstops) { p->capstops = p->capstops ? p->capstops * 2 : 4; p->stops = (CatsStop *)g_realloc(p->stops, sizeof(CatsStop) * (gsize)p->capstops); }
  int i = p->nstops++;
  while (i > 0 && p->stops[i - 1].off > off) { p->stops[i] = p->stops[i - 1]; i--; }
  CatsStop s = {off, r, g, b, a};
  p->stops[i] = s;
}
static inline void cairo_pattern_add_color_stop_rgb(cairo_pattern_t *p, double off, double r, double g, double b) { cairo_pattern_add_color_stop_rgba(p, off, r, g, b, 1); }
static inline void cairo_pattern_set_extend(cairo_pattern_t *p, cairo_extend_t e) { p->extend = e; }
static inline void cairo_pattern_set_filter(cairo_pattern_t *p, cairo_filter_t f) { p->filter = f; }
static inline void cairo_pattern_set_matrix(cairo_pattern_t *p, const cairo_matrix_t *m) { p->matrix = *m; }
/* extension: a fixed pattern-space -> pixels transform for tiles drawn at device resolution */
static inline void cats_pattern_set_inner(cairo_pattern_t *p, const cairo_matrix_t *m) { p->inner = *m; }

/* ------------------------------------------------------------------ fonts */

typedef struct cairo_font_face_s { int ref; CatsFont *font; } cairo_font_face_t;
static inline cairo_font_face_t *cairo_font_face_reference(cairo_font_face_t *f) { if (f) f->ref++; return f; }
static inline void cairo_font_face_destroy(cairo_font_face_t *f)
{
  if (!f || --f->ref > 0) return;
  cats_font_unref(f->font);
  g_free(f);
}
static inline cairo_font_face_t *cairo_font_face_create_for_cats_font(CatsFont *font)
{
  cairo_font_face_t *f = g_new0(cairo_font_face_t, 1);
  f->ref = 1;
  f->font = cats_font_ref(font);
  return f;
}
static inline cairo_font_options_t *cairo_font_options_create(void) { return g_new0(cairo_font_options_t, 1); }
static inline void cairo_font_options_destroy(cairo_font_options_t *o) { g_free(o); }
static inline void cairo_font_options_set_hint_metrics(cairo_font_options_t *o, cairo_hint_metrics_t m) { (void)o; (void)m; }
static inline void cairo_font_options_set_hint_style(cairo_font_options_t *o, cairo_hint_style_t m) { (void)o; (void)m; }

/* ------------------------------------------------------------------ context */

typedef struct { int t; double x[3], y[3]; } CatsSeg; /* t: 0 move, 1 line, 2 curve, 3 close */
typedef struct { CatsSeg *s; int n, cap; } CatsPath;

typedef struct CatsClip {
  int ref;
  double fx0, fy0, fx1, fy1;  /* exact rectangle in device px */
  int x0, y0, x1, y1;         /* integer bounds of the rectangle */
  guint8 *mask;               /* optional, (x1-x0)*(y1-y0) over the bounds at creation */
  int mx0, my0, mx1, my1;
} CatsClip;

typedef struct {
  cairo_matrix_t ctm;
  cairo_pattern_t *src;
  cairo_matrix_t src_ctm;     /* ctm in effect when the source was set */
  cairo_matrix_t src_pm;      /* the pattern's matrix at that time */
  double lw, miter;
  cairo_line_cap_t cap;
  cairo_line_join_t join;
  double *dash; int ndash; double dash_off;
  cairo_fill_rule_t rule;
  cairo_operator_t op;
  CatsClip *clip;
  cairo_font_face_t *font;
  double fsize;
  cairo_surface_t *target;
} CatsGState;

typedef struct cairo_s {
  int ref;
  cairo_status_t status;
  CatsGState g;
  CatsGState *stack; int nstack, capstack;
  CatsPath path;
  double cx, cy, sx, sy;       /* current / start point, device space */
  gboolean has_cp;
  cairo_surface_t *base;
  CatsGState *groups;          /* unused placeholder */
} cairo_t;
typedef struct { int dummy; } cairo_user_data_key_t;

static inline CatsClip *cats_clip__ref(CatsClip *c) { if (c) c->ref++; return c; }
static inline void cats_clip__unref(CatsClip *c) { if (c && --c->ref <= 0) { free(c->mask); g_free(c); } }

static inline void cats_gs__ref(CatsGState *g)
{
  cairo_pattern_reference(g->src);
  cats_clip__ref(g->clip);
  cairo_font_face_reference(g->font);
  cairo_surface_reference(g->target);
  if (g->ndash) g->dash = (double *)g_memdup2(g->dash, sizeof(double) * (gsize)g->ndash);
  else g->dash = NULL;
}
static inline void cats_gs__unref(CatsGState *g)
{
  cairo_pattern_destroy(g->src);
  cats_clip__unref(g->clip);
  cairo_font_face_destroy(g->font);
  cairo_surface_destroy(g->target);
  g_free(g->dash);
}

static inline cairo_t *cairo_create(cairo_surface_t *s)
{
  cairo_t *cr = g_new0(cairo_t, 1);
  cr->ref = 1;
  cr->status = s && s->status == CAIRO_STATUS_SUCCESS ? CAIRO_STATUS_SUCCESS : CAIRO_STATUS_NO_MEMORY;
  cairo_matrix_init_identity(&cr->g.ctm);
  cairo_matrix_init_identity(&cr->g.src_ctm);
  cairo_matrix_init_identity(&cr->g.src_pm);
  cr->g.src = cairo_pattern_create_rgba(0, 0, 0, 1);
  cr->g.lw = 2; cr->g.miter = 10;
  cr->g.cap = CAIRO_LINE_CAP_BUTT; cr->g.join = CAIRO_LINE_JOIN_MITER;
  cr->g.rule = CAIRO_FILL_RULE_WINDING; cr->g.op = CAIRO_OPERATOR_OVER;
  cr->g.fsize = 10;
  cr->g.target = cairo_surface_reference(s);
  cr->base = s;
  if (s && s->status == CAIRO_STATUS_SUCCESS) {
    CatsClip *c = g_new0(CatsClip, 1);
    c->ref = 1;
    c->fx0 = 0; c->fy0 = 0; c->fx1 = s->w; c->fy1 = s->h;
    c->x0 = 0; c->y0 = 0; c->x1 = s->w; c->y1 = s->h;
    cr->g.clip = c;
  }
  return cr;
}
static inline cairo_t *cairo_reference(cairo_t *cr) { cr->ref++; return cr; }
static inline void cairo_destroy(cairo_t *cr)
{
  if (!cr || --cr->ref > 0) return;
  for (int i = 0; i < cr->nstack; i++) cats_gs__unref(&cr->stack[i]);
  cats_gs__unref(&cr->g);
  g_free(cr->stack);
  free(cr->path.s);
  g_free(cr);
}
static inline cairo_status_t cairo_status(cairo_t *cr) { return cr->status; }

static inline void cairo_save(cairo_t *cr)
{
  if (cr->nstack == cr->capstack) { cr->capstack = cr->capstack ? cr->capstack * 2 : 16; cr->stack = (CatsGState *)g_realloc(cr->stack, sizeof(CatsGState) * (gsize)cr->capstack); }
  CatsGState c = cr->g;
  cats_gs__ref(&c);
  cr->stack[cr->nstack++] = c;
}
static inline void cairo_restore(cairo_t *cr)
{
  if (!cr->nstack) return;
  cats_gs__unref(&cr->g);
  cr->g = cr->stack[--cr->nstack];
}

static inline void cairo_set_operator(cairo_t *cr, cairo_operator_t op) { cr->g.op = op; }
static inline void cairo_set_fill_rule(cairo_t *cr, cairo_fill_rule_t r) { cr->g.rule = r; }
static inline void cairo_set_line_width(cairo_t *cr, double w) { cr->g.lw = w < 0 ? 0 : w; }
static inline double cairo_get_line_width(cairo_t *cr) { return cr->g.lw; }
static inline void cairo_set_line_cap(cairo_t *cr, cairo_line_cap_t c) { cr->g.cap = c; }
static inline void cairo_set_line_join(cairo_t *cr, cairo_line_join_t j) { cr->g.join = j; }
static inline void cairo_set_miter_limit(cairo_t *cr, double m) { cr->g.miter = m; }
static inline void cairo_set_tolerance(cairo_t *cr, double t) { (void)cr; (void)t; }
static inline void cairo_set_dash(cairo_t *cr, const double *d, int n, double off)
{
  g_free(cr->g.dash);
  cr->g.dash = NULL; cr->g.ndash = 0;
  double sum = 0;
  for (int i = 0; i < n; i++) { if (d[i] < 0) return; sum += d[i]; }
  if (n <= 0 || sum <= 0) return;
  cr->g.dash = (double *)g_memdup2(d, sizeof(double) * (gsize)n);
  cr->g.ndash = n;
  cr->g.dash_off = off;
}

static inline void cairo_set_source(cairo_t *cr, cairo_pattern_t *p)
{
  cairo_pattern_reference(p);
  cairo_pattern_destroy(cr->g.src);
  cr->g.src = p;
  cr->g.src_ctm = cr->g.ctm;
  cr->g.src_pm = p->matrix;
}
static inline cairo_pattern_t *cairo_get_source(cairo_t *cr) { return cr->g.src; }
static inline void cairo_set_source_rgba(cairo_t *cr, double r, double g, double b, double a)
{
  cairo_pattern_t *p = cairo_pattern_create_rgba(r, g, b, a);
  cairo_set_source(cr, p);
  cairo_pattern_destroy(p);
}
static inline void cairo_set_source_rgb(cairo_t *cr, double r, double g, double b) { cairo_set_source_rgba(cr, r, g, b, 1); }
static inline void cairo_set_source_surface(cairo_t *cr, cairo_surface_t *s, double x, double y)
{
  cairo_pattern_t *p = cairo_pattern_create_for_surface(s);
  cairo_matrix_init(&p->matrix, 1, 0, 0, 1, -x, -y);
  cairo_set_source(cr, p);
  cairo_pattern_destroy(p);
}

/* matrix */
static inline void cairo_get_matrix(cairo_t *cr, cairo_matrix_t *m) { *m = cr->g.ctm; }
static inline void cairo_set_matrix(cairo_t *cr, const cairo_matrix_t *m) { cr->g.ctm = *m; }
static inline void cairo_identity_matrix(cairo_t *cr) { cairo_matrix_init_identity(&cr->g.ctm); }
static inline void cairo_transform(cairo_t *cr, const cairo_matrix_t *m) { cairo_matrix_multiply(&cr->g.ctm, m, &cr->g.ctm); }
static inline void cairo_translate(cairo_t *cr, double x, double y) { cairo_matrix_translate(&cr->g.ctm, x, y); }
static inline void cairo_scale(cairo_t *cr, double x, double y) { cairo_matrix_scale(&cr->g.ctm, x, y); }
static inline void cairo_rotate(cairo_t *cr, double a) { cairo_matrix_rotate(&cr->g.ctm, a); }
static inline void cairo_user_to_device(cairo_t *cr, double *x, double *y) { cairo_matrix_transform_point(&cr->g.ctm, x, y); }
static inline void cairo_device_to_user_distance(cairo_t *cr, double *dx, double *dy)
{
  cairo_matrix_t m = cr->g.ctm;
  if (cairo_matrix_invert(&m)) return;
  cairo_matrix_transform_distance(&m, dx, dy);
}

/* ------------------------------------------------------------------ path building */

static inline CatsSeg *cats__seg(cairo_t *cr)
{
  CatsPath *p = &cr->path;
  if (p->n == p->cap) { p->cap = p->cap ? p->cap * 2 : 64; p->s = (CatsSeg *)g_realloc(p->s, sizeof(CatsSeg) * (gsize)p->cap); }
  return &p->s[p->n++];
}
static inline void cairo_new_path(cairo_t *cr) { cr->path.n = 0; cr->has_cp = FALSE; }
static inline void cairo_new_sub_path(cairo_t *cr) { cr->has_cp = FALSE; }
static inline void cats__move_dev(cairo_t *cr, double x, double y)
{
  CatsSeg *s = cats__seg(cr);
  s->t = 0; s->x[0] = x; s->y[0] = y;
  cr->cx = cr->sx = x; cr->cy = cr->sy = y;
  cr->has_cp = TRUE;
}
static inline void cats__line_dev(cairo_t *cr, double x, double y)
{
  if (!cr->has_cp) { cats__move_dev(cr, x, y); return; }
  CatsSeg *s = cats__seg(cr);
  s->t = 1; s->x[0] = x; s->y[0] = y;
  cr->cx = x; cr->cy = y;
}
static inline void cairo_move_to(cairo_t *cr, double x, double y) { cairo_user_to_device(cr, &x, &y); cats__move_dev(cr, x, y); }
static inline void cairo_line_to(cairo_t *cr, double x, double y) { cairo_user_to_device(cr, &x, &y); cats__line_dev(cr, x, y); }
static inline void cats__curve_dev(cairo_t *cr, double x1, double y1, double x2, double y2, double x3, double y3)
{
  if (!cr->has_cp) cats__move_dev(cr, x1, y1);
  CatsSeg *s = cats__seg(cr);
  s->t = 2;
  s->x[0] = x1; s->y[0] = y1; s->x[1] = x2; s->y[1] = y2; s->x[2] = x3; s->y[2] = y3;
  cr->cx = x3; cr->cy = y3;
}
static inline void cairo_curve_to(cairo_t *cr, double x1, double y1, double x2, double y2, double x3, double y3)
{
  cairo_user_to_device(cr, &x1, &y1); cairo_user_to_device(cr, &x2, &y2); cairo_user_to_device(cr, &x3, &y3);
  cats__curve_dev(cr, x1, y1, x2, y2, x3, y3);
}
static inline void cairo_close_path(cairo_t *cr)
{
  if (!cr->has_cp) return;
  CatsSeg *s = cats__seg(cr);
  s->t = 3;
  cr->cx = cr->sx; cr->cy = cr->sy;
  /* cairo: a move_to to the start point follows, the next segment starts a new subpath there */
  CatsSeg *m = cats__seg(cr);
  m->t = 0; m->x[0] = cr->sx; m->y[0] = cr->sy;
}
static inline gboolean cairo_has_current_point(cairo_t *cr) { return cr->has_cp; }
static inline void cairo_get_current_point(cairo_t *cr, double *x, double *y)
{
  double px = 0, py = 0;
  if (cr->has_cp) {
    px = cr->cx; py = cr->cy;
    cairo_matrix_t m = cr->g.ctm;
    if (!cairo_matrix_invert(&m)) cairo_matrix_transform_point(&m, &px, &py);
  }
  if (x) *x = px;
  if (y) *y = py;
}
static inline void cairo_rectangle(cairo_t *cr, double x, double y, double w, double h)
{
  cairo_move_to(cr, x, y);
  cairo_line_to(cr, x + w, y);
  cairo_line_to(cr, x + w, y + h);
  cairo_line_to(cr, x, y + h);
  cairo_close_path(cr);
}
static inline void cats__arc(cairo_t *cr, double xc, double yc, double r, double a1, double a2, gboolean neg)
{
  if (neg) { while (a2 > a1) a2 -= 2 * M_PI; } else { while (a2 < a1) a2 += 2 * M_PI; }
  double x = xc + r * cos(a1), y = yc + r * sin(a1);
  if (cr->has_cp) cairo_line_to(cr, x, y); else cairo_move_to(cr, x, y);
  double total = a2 - a1;
  int n = (int)ceil(fabs(total) / (M_PI / 2) - 1e-9);
  if (n < 1) n = 1;
  double da = total / n, h = 4.0 / 3.0 * tan(da / 4);
  double a = a1;
  for (int i = 0; i < n; i++) {
    double c0 = cos(a), s0 = sin(a), c1 = cos(a + da), s1 = sin(a + da);
    cairo_curve_to(cr, xc + r * (c0 - h * s0), yc + r * (s0 + h * c0), xc + r * (c1 + h * s1), yc + r * (s1 - h * c1), xc + r * c1, yc + r * s1);
    a += da;
  }
}
static inline void cairo_arc(cairo_t *cr, double xc, double yc, double r, double a1, double a2) { cats__arc(cr, xc, yc, r, a1, a2, FALSE); }
static inline void cairo_arc_negative(cairo_t *cr, double xc, double yc, double r, double a1, double a2) { cats__arc(cr, xc, yc, r, a1, a2, TRUE); }

/* ------------------------------------------------------------------ flattening */

typedef struct { double *p; int n, cap; } CatsPts;
typedef struct { CatsPts pts; int *start; int ns, cap; gboolean *closed; } CatsPoly;

static inline void cats_pts__add(CatsPts *a, double x, double y)
{
  if (a->n == a->cap) { a->cap = a->cap ? a->cap * 2 : 64; a->p = (double *)g_realloc(a->p, sizeof(double) * 2 * (gsize)a->cap); }
  a->p[a->n * 2] = x; a->p[a->n * 2 + 1] = y; a->n++;
}
static inline void cats_poly__begin(CatsPoly *pl)
{
  if (pl->ns == pl->cap) {
    pl->cap = pl->cap ? pl->cap * 2 : 16;
    pl->start = (int *)g_realloc(pl->start, sizeof(int) * (gsize)(pl->cap + 1));
    pl->closed = (gboolean *)g_realloc(pl->closed, sizeof(gboolean) * (gsize)pl->cap);
  }
  pl->start[pl->ns] = pl->pts.n;
  pl->closed[pl->ns] = FALSE;
  pl->ns++;
}
static inline void cats_poly__free(CatsPoly *pl) { free(pl->pts.p); g_free(pl->start); g_free(pl->closed); memset(pl, 0, sizeof *pl); }

static inline void cats__flat_curve(CatsPts *o, double x0, double y0, const double *x, const double *y, double tol)
{
  double ax = x0 - 2 * x[0] + x[1], ay = y0 - 2 * y[0] + y[1];
  double bx = x[0] - 2 * x[1] + x[2], by = y[0] - 2 * y[1] + y[2];
  double dd = fmax(sqrt(ax * ax + ay * ay), sqrt(bx * bx + by * by));
  int n = (int)ceil(sqrt(0.75 * dd / tol));
  if (!(n >= 1)) n = 1;
  if (n > 256) n = 256;
  for (int i = 1; i <= n; i++) {
    double t = (double)i / n, u = 1 - t;
    double c0 = u * u * u, c1 = 3 * u * u * t, c2 = 3 * u * t * t, c3 = t * t * t;
    cats_pts__add(o, c0 * x0 + c1 * x[0] + c2 * x[1] + c3 * x[2], c0 * y0 + c1 * y[0] + c2 * y[1] + c3 * y[2]);
  }
}
/* flattens the path (device space); open subpaths keep closed = FALSE */
static inline void cats__flatten(const CatsPath *path, CatsPoly *pl, double tol)
{
  double cx = 0, cy = 0, sx = 0, sy = 0;
  gboolean open = FALSE;
  for (int i = 0; i < path->n; i++) {
    const CatsSeg *s = &path->s[i];
    switch (s->t) {
      case 0:
        cats_poly__begin(pl);
        cats_pts__add(&pl->pts, s->x[0], s->y[0]);
        cx = sx = s->x[0]; cy = sy = s->y[0];
        open = TRUE;
        break;
      case 1:
        if (!open) { cats_poly__begin(pl); cats_pts__add(&pl->pts, cx, cy); open = TRUE; }
        cats_pts__add(&pl->pts, s->x[0], s->y[0]);
        cx = s->x[0]; cy = s->y[0];
        break;
      case 2:
        if (!open) { cats_poly__begin(pl); cats_pts__add(&pl->pts, cx, cy); open = TRUE; }
        cats__flat_curve(&pl->pts, cx, cy, s->x, s->y, tol);
        cx = s->x[2]; cy = s->y[2];
        break;
      case 3:
        if (open) pl->closed[pl->ns - 1] = TRUE;
        cx = sx; cy = sy;
        open = FALSE;
        break;
    }
  }
  if (pl->ns) pl->start[pl->ns] = pl->pts.n; /* start has cap+1 entries */
}

/* ------------------------------------------------------------------ rasterizer */

typedef struct { double x0, y0, x1, y1; int dir; double dxdy; } CatsEdge;
typedef struct { CatsEdge *e; int n, cap; double minx, miny, maxx, maxy; } CatsEdges;
typedef struct { guint8 *a; int x0, y0, x1, y1; } CatsCov; /* a: (x1-x0)*(y1-y0) */

static inline void cats_edges__init(CatsEdges *E) { memset(E, 0, sizeof *E); E->minx = E->miny = 1e30; E->maxx = E->maxy = -1e30; }
static inline void cats_edges__add(CatsEdges *E, double x0, double y0, double x1, double y1)
{
  if (!isfinite(x0 + y0 + x1 + y1)) return;
  if (x0 < E->minx) E->minx = x0;
  if (x1 < E->minx) E->minx = x1;
  if (x0 > E->maxx) E->maxx = x0;
  if (x1 > E->maxx) E->maxx = x1;
  if (y0 < E->miny) E->miny = y0;
  if (y1 < E->miny) E->miny = y1;
  if (y0 > E->maxy) E->maxy = y0;
  if (y1 > E->maxy) E->maxy = y1;
  if (y0 == y1) return;
  if (E->n == E->cap) { E->cap = E->cap ? E->cap * 2 : 256; E->e = (CatsEdge *)g_realloc(E->e, sizeof(CatsEdge) * (gsize)E->cap); }
  CatsEdge *e = &E->e[E->n++];
  if (y0 < y1) { e->x0 = x0; e->y0 = y0; e->x1 = x1; e->y1 = y1; e->dir = 1; }
  else { e->x0 = x1; e->y0 = y1; e->x1 = x0; e->y1 = y0; e->dir = -1; }
  e->dxdy = (e->x1 - e->x0) / (e->y1 - e->y0);
}
static inline void cats_edges__poly(CatsEdges *E, const double *p, int n, gboolean close_it)
{
  if (n < 2) return;
  for (int i = 0; i + 1 < n; i++) cats_edges__add(E, p[i * 2], p[i * 2 + 1], p[i * 2 + 2], p[i * 2 + 3]);
  if (close_it) cats_edges__add(E, p[(n - 1) * 2], p[(n - 1) * 2 + 1], p[0], p[1]);
}
static int cats__edge_cmp(const void *a, const void *b)
{
  double ya = ((const CatsEdge *)a)->y0, yb = ((const CatsEdge *)b)->y0;
  return ya < yb ? -1 : ya > yb;
}
typedef struct { double x; int dir; } CatsXing;
static int cats__int_cmp(const void *a, const void *b) { int x = *(const int *)a, y = *(const int *)b; return x < y ? -1 : x > y; }
static int cats__xing_cmp(const void *a, const void *b)
{
  double xa = ((const CatsXing *)a)->x, xb = ((const CatsXing *)b)->x;
  return xa < xb ? -1 : xa > xb;
}

#ifndef CATS_SS
#define CATS_SS 8
#endif
/* stable LSD radix sort of the edges by y0 (float keys, 3 passes of 11 bits) */
static inline void cats__sort_edges(CatsEdges *E)
{
  int n = E->n;
  if (n <= 48) {
    for (int i = 1; i < n; i++) { CatsEdge t = E->e[i]; int j = i - 1; while (j >= 0 && E->e[j].y0 > t.y0) { E->e[j + 1] = E->e[j]; j--; } E->e[j + 1] = t; }
    return;
  }
  guint64 *a = (guint64 *)g_try_malloc(sizeof(guint64) * 2 * (gsize)n);
  if (!a) { qsort(E->e, (gsize)n, sizeof(CatsEdge), cats__edge_cmp); return; }
  guint64 *b = a + n;
  for (int i = 0; i < n; i++) {
    float f = (float)E->e[i].y0;
    guint32 k;
    memcpy(&k, &f, 4);
    k = (k & 0x80000000u) ? ~k : (k | 0x80000000u);
    a[i] = (guint64)k << 32 | (guint32)i;
  }
  for (int pass = 0; pass < 3; pass++) {
    int shift = 32 + pass * 11;
    guint cnt[2049];
    memset(cnt, 0, sizeof cnt);
    for (int i = 0; i < n; i++) cnt[((a[i] >> shift) & 2047) + 1]++;
    for (int i = 0; i < 2048; i++) cnt[i + 1] += cnt[i];
    for (int i = 0; i < n; i++) b[cnt[(a[i] >> shift) & 2047]++] = a[i];
    guint64 *t = a; a = b; b = t;
  }
  CatsEdge *tmp = (CatsEdge *)g_try_malloc(sizeof(CatsEdge) * (gsize)n);
  if (tmp) {
    for (int i = 0; i < n; i++) tmp[i] = E->e[(guint32)a[i]];
    memcpy(E->e, tmp, sizeof(CatsEdge) * (gsize)n);
    g_free(tmp);
  }
  g_free(a < b ? a : b);
}
/* Rasterizes the edges inside [bx0,bx1)x[by0,by1); returns FALSE when nothing is covered. */
static inline gboolean cats__rasterize(CatsEdges *E, cairo_fill_rule_t rule, int bx0, int by0, int bx1, int by1, CatsCov *out)
{
  memset(out, 0, sizeof *out);
  if (!E->n) return FALSE;
  int x0 = (int)floor(E->minx > bx0 ? E->minx : bx0), x1 = (int)ceil(E->maxx < bx1 ? E->maxx : bx1);
  int y0 = (int)floor(E->miny > by0 ? E->miny : by0), y1 = (int)ceil(E->maxy < by1 ? E->maxy : by1);
  if (x1 <= x0 || y1 <= y0) return FALSE;
  int w = x1 - x0, h = y1 - y0;
  guint8 *cov = (guint8 *)calloc((gsize)w * (gsize)h, 1);
  float *acc = (float *)calloc((gsize)w + 2, sizeof(float)), *dif = (float *)calloc((gsize)w + 2, sizeof(float)); /* TODO merge */
  CatsEdge *actbuf[128];
  CatsXing xsbuf[128];
  gboolean small = E->n <= 128;
  CatsEdge **act = small ? actbuf : (CatsEdge **)g_malloc(sizeof(CatsEdge *) * (gsize)E->n);
  CatsXing *xs = small ? xsbuf : (CatsXing *)g_malloc(sizeof(CatsXing) * (gsize)E->n);
  if (!cov || !acc || !dif) { free(cov); free(acc); free(dif); if (!small) { g_free(act); g_free(xs); } return FALSE; }
  cats__sort_edges(E);
  int next = 0, nact = 0;
  const float u = 1.0f / CATS_SS;
  gsize nwords = ((gsize)w + 2 + 63) / 64;
  guint64 *touch = (guint64 *)g_malloc0(sizeof(guint64) * nwords); /* columns of the row whose acc/dif were written */
  const gboolean nz = rule == CAIRO_FILL_RULE_WINDING;
  for (int y = y0; y < y1; y++) {
    double yt = y, yb = y + 1;
    while (next < E->n && E->e[next].y0 < yb) { if (E->e[next].y1 > yt) act[nact++] = &E->e[next]; next++; }
    int k = 0;
    for (int i = 0; i < nact; i++) if (act[i]->y1 > yt) act[k++] = act[i];
    nact = k;
    if (!nact) continue;
    gsize tlo = nwords, thi = 0;
    for (int ss = 0; ss < CATS_SS; ss++) {
      double sy = y + (ss + 0.5) / CATS_SS;
      int nx = 0;
      for (int i = 0; i < nact; i++) {
        const CatsEdge *e = act[i];
        if (sy < e->y0 || sy >= e->y1) continue;
        xs[nx].x = e->x0 + (sy - e->y0) * e->dxdy;
        xs[nx].dir = e->dir;
        nx++;
      }
      if (nx < 2) continue;
      if (nx < 64) { for (int i = 1; i < nx; i++) { CatsXing t = xs[i]; int j = i - 1; while (j >= 0 && xs[j].x > t.x) { xs[j + 1] = xs[j]; j--; } xs[j + 1] = t; } }
      else qsort(xs, (gsize)nx, sizeof(CatsXing), cats__xing_cmp);
      int wind = 0;
      for (int i = 0; i + 1 < nx; i++) {
        wind += xs[i].dir;
        if (nz ? wind == 0 : (i & 1)) continue;
        double xa = xs[i].x - x0, xb = xs[i + 1].x - x0;
        if (xa < 0) xa = 0;
        if (xb > w) xb = w;
        if (xb <= xa) continue;
        int ia = (int)xa, ib = (int)xb;
        touch[ia >> 6] |= (guint64)1 << (ia & 63);
        if ((gsize)(ia >> 6) < tlo) tlo = (gsize)(ia >> 6);
        if (ia == ib) acc[ia] += (float)(xb - xa) * u;
        else {
          acc[ia] += (float)(ia + 1 - xa) * u;
          if (ib < w) acc[ib] += (float)(xb - ib) * u;
          dif[ia + 1] += u;
          dif[ib] -= u;
          touch[(ia + 1) >> 6] |= (guint64)1 << ((ia + 1) & 63);
          touch[ib >> 6] |= (guint64)1 << (ib & 63);
          if ((gsize)(ib >> 6) > thi) thi = (gsize)(ib >> 6);
        }
        if ((gsize)(ia >> 6) > thi) thi = (gsize)(ia >> 6);
      }
    }
    if (tlo > thi) continue;
    float run = 0;
    guint8 *row = cov + (gsize)(y - y0) * (gsize)w;
    guint8 runb = 0; /* the byte for a column nothing touches: just the running sum */
    int px = 0;
    for (gsize wi = tlo; wi <= thi; wi++) {
      guint64 bw = touch[wi];
      touch[wi] = 0;
      while (bw) {
        int x = (int)(wi * 64) + __builtin_ctzll(bw);
        bw &= bw - 1;
        if (x >= w) continue; /* the column past the end */
        if (x > px && runb) memset(row + px, runb, (gsize)(x - px));
        float d = dif[x], a = acc[x];
        run += d;
        int c = (int)((a + run) * 255.0f + 0.5f);
        row[x] = (guint8)(c < 0 ? 0 : c > 255 ? 255 : c);
        c = (int)(run * 255.0f + 0.5f);
        runb = (guint8)(c < 0 ? 0 : c > 255 ? 255 : c);
        acc[x] = 0; dif[x] = 0;
        px = x + 1;
      }
    }
    if (px < w && runb) memset(row + px, runb, (gsize)(w - px)); /* a shape cut off by the region edge */
    acc[w] = 0; dif[w] = 0; dif[w + 1] = 0; acc[w + 1] = 0;
  }
  free(acc); free(dif); g_free(touch);
  if (!small) { g_free(act); g_free(xs); }
  out->a = cov; out->x0 = x0; out->y0 = y0; out->x1 = x1; out->y1 = y1;
  return TRUE;
}

/* ------------------------------------------------------------------ stroking */

static inline void cats__emit_poly(CatsEdges *E, const cairo_matrix_t *m, const double *u, int n)
{
  double d[64 * 2];
  double *q = n <= 64 ? d : (double *)g_malloc(sizeof(double) * 2 * (gsize)n);
  for (int i = 0; i < n; i++) { double x = u[i * 2], y = u[i * 2 + 1]; cairo_matrix_transform_point(m, &x, &y); q[i * 2] = x; q[i * 2 + 1] = y; }
  double area = 0;
  for (int i = 0; i < n; i++) { int j = (i + 1) % n; area += q[i * 2] * q[j * 2 + 1] - q[j * 2] * q[i * 2 + 1]; }
  if (area < 0) for (int i = 0; i < n / 2; i++) { double tx = q[i * 2], ty = q[i * 2 + 1]; int j = n - 1 - i; q[i * 2] = q[j * 2]; q[i * 2 + 1] = q[j * 2 + 1]; q[j * 2] = tx; q[j * 2 + 1] = ty; }
  cats_edges__poly(E, q, n, TRUE);
  if (q != d) g_free(q);
}
static inline void cats__emit_disc(CatsEdges *E, const cairo_matrix_t *m, double cx, double cy, double r, int nseg)
{
  double d[128 * 2];
  if (nseg > 128) nseg = 128;
  for (int i = 0; i < nseg; i++) { double a = 2 * M_PI * i / nseg; d[i * 2] = cx + r * cos(a); d[i * 2 + 1] = cy + r * sin(a); }
  cats__emit_poly(E, m, d, nseg);
}

typedef struct { const CatsGState *g; const cairo_matrix_t *m; double hw; int disc_n; gboolean round_ok; double dev_r; } CatsStroke;

static inline void cats__join(CatsEdges *E, const CatsStroke *S, double vx, double vy, double ax, double ay, double bx, double by)
{
  double cross = ax * by - ay * bx, dot = ax * bx + ay * by;
  if (fabs(cross) < 1e-12 && dot > 0) return;
  double hw = S->hw;
  double nax = -ay * hw, nay = ax * hw, nbx = -by * hw, nby = bx * hw;
  double s = cross > 0 ? -1 : 1; /* outer side */
  double oax = vx + s * nax, oay = vy + s * nay, obx = vx + s * nbx, oby = vy + s * nby;
  if (S->g->join == CAIRO_LINE_JOIN_ROUND) {
    double half = acos(fmax(-1, fmin(1, dot))) / 2;
    if (S->dev_r * (1 - cos(half)) > 0.04) { cats__emit_disc(E, S->m, vx, vy, hw, S->disc_n); return; }
  } else if (S->g->join == CAIRO_LINE_JOIN_MITER) {
    double lim = S->g->miter;
    double sinh_ = sqrt(fmax(0, (1 + dot) / 2)); /* sin(theta/2) */
    if (sinh_ > 1e-9 && 1.0 / sinh_ <= lim) {
      double k = 1.0 / (1 + dot);
      double tx = vx + ((oax - vx) + (obx - vx)) * k, ty = vy + ((oay - vy) + (oby - vy)) * k;
      double q[8] = {vx, vy, oax, oay, tx, ty, obx, oby};
      cats__emit_poly(E, S->m, q, 4);
      return;
    }
  }
  double q[6] = {vx, vy, oax, oay, obx, oby};
  cats__emit_poly(E, S->m, q, 3);
}
static inline void cats__cap(CatsEdges *E, const CatsStroke *S, double px, double py, double dx, double dy)
{
  /* (dx,dy) points out of the line */
  double hw = S->hw;
  if (S->g->cap == CAIRO_LINE_CAP_ROUND) { cats__emit_disc(E, S->m, px, py, hw, S->disc_n); return; }
  if (S->g->cap == CAIRO_LINE_CAP_SQUARE) {
    double nx = -dy * hw, ny = dx * hw;
    double q[8] = {px + nx, py + ny, px + nx + dx * hw, py + ny + dy * hw, px - nx + dx * hw, py - ny + dy * hw, px - nx, py - ny};
    cats__emit_poly(E, S->m, q, 4);
  }
}
/* one open or closed polyline in user space */
static inline void cats__stroke_line(CatsEdges *E, const CatsStroke *S, const double *p, int n, gboolean closed)
{
  /* drop repeated points */
  double *q = (double *)g_malloc(sizeof(double) * 2 * (gsize)(n + 1));
  int m = 0;
  for (int i = 0; i < n; i++) {
    if (m && fabs(p[i * 2] - q[(m - 1) * 2]) < 1e-12 && fabs(p[i * 2 + 1] - q[(m - 1) * 2 + 1]) < 1e-12) continue;
    q[m * 2] = p[i * 2]; q[m * 2 + 1] = p[i * 2 + 1]; m++;
  }
  if (closed && m > 1 && fabs(q[0] - q[(m - 1) * 2]) < 1e-12 && fabs(q[1] - q[(m - 1) * 2 + 1]) < 1e-12) m--;
  double hw = S->hw;
  if (m == 1) {
    if (S->g->cap == CAIRO_LINE_CAP_ROUND) cats__emit_disc(E, S->m, q[0], q[1], hw, S->disc_n);
    else if (S->g->cap == CAIRO_LINE_CAP_SQUARE) {
      double r[8] = {q[0] - hw, q[1] - hw, q[0] + hw, q[1] - hw, q[0] + hw, q[1] + hw, q[0] - hw, q[1] + hw};
      cats__emit_poly(E, S->m, r, 4);
    }
    g_free(q);
    return;
  }
  if (m < 2) { g_free(q); return; }
  if (m == 2) closed = FALSE;
  int nseg = closed ? m : m - 1;
  double *dir = (double *)g_malloc(sizeof(double) * 2 * (gsize)nseg);
  for (int i = 0; i < nseg; i++) {
    int j = (i + 1) % m;
    double dx = q[j * 2] - q[i * 2], dy = q[j * 2 + 1] - q[i * 2 + 1], l = sqrt(dx * dx + dy * dy);
    dir[i * 2] = dx / l; dir[i * 2 + 1] = dy / l;
    double nx = -dir[i * 2 + 1] * hw, ny = dir[i * 2] * hw;
    double r[8] = {q[i * 2] + nx, q[i * 2 + 1] + ny, q[j * 2] + nx, q[j * 2 + 1] + ny, q[j * 2] - nx, q[j * 2 + 1] - ny, q[i * 2] - nx, q[i * 2 + 1] - ny};
    cats__emit_poly(E, S->m, r, 4);
  }
  for (int i = closed ? 0 : 1; i < (closed ? m : m - 1); i++) {
    int a = (i + nseg - 1) % nseg, b = i % nseg;
    cats__join(E, S, q[i * 2], q[i * 2 + 1], dir[a * 2], dir[a * 2 + 1], dir[b * 2], dir[b * 2 + 1]);
  }
  if (!closed) {
    cats__cap(E, S, q[0], q[1], -dir[0], -dir[1]);
    cats__cap(E, S, q[(m - 1) * 2], q[(m - 1) * 2 + 1], dir[(nseg - 1) * 2], dir[(nseg - 1) * 2 + 1]);
  }
  g_free(q);
  g_free(dir);
}
/* splits a polyline into dashes and strokes each */
static inline void cats__stroke_dashed(CatsEdges *E, const CatsStroke *S, const double *p, int n, gboolean closed)
{
  const CatsGState *g = S->g;
  int total = n + (closed ? 1 : 0);
  double sum = 0;
  for (int i = 0; i < g->ndash; i++) sum += g->dash[i];
  if (g->ndash & 1) sum *= 2;
  int di = 0;
  double off = fmod(g->dash_off, sum * (g->ndash & 1 ? 1 : 1));
  if (off < 0) off += sum;
  gboolean on = TRUE;
  double left;
  {
    int nd = g->ndash;
    for (;;) {
      double d = g->dash[di % nd];
      if (off >= d && (d > 0 || off > 0)) { off -= d; di++; on = !on; if (di > 100000) break; }
      else { left = d - off; break; }
    }
    left = g->dash[di % nd] - off;
  }
  int nd = g->ndash;
  double *cur = (double *)g_malloc(sizeof(double) * 2 * (gsize)(total * 64 + 8));
  int cn = 0, ccap = total * 64 + 8;
  if (on) { cur[0] = p[0]; cur[1] = p[1]; cn = 1; }
  for (int i = 0; i + 1 < total; i++) {
    double x0 = p[(i % n) * 2], y0 = p[(i % n) * 2 + 1], x1 = p[((i + 1) % n) * 2], y1 = p[((i + 1) % n) * 2 + 1];
    double len = hypot(x1 - x0, y1 - y0), pos = 0;
    if (len <= 0) continue;
    while (len - pos > left) {
      pos += left;
      double t = pos / len, x = x0 + (x1 - x0) * t, y = y0 + (y1 - y0) * t;
      if (on) {
        if (cn < ccap) { cur[cn * 2] = x; cur[cn * 2 + 1] = y; cn++; }
        cats__stroke_line(E, S, cur, cn, FALSE);
        cn = 0;
      } else { cur[0] = x; cur[1] = y; cn = 1; }
      on = !on;
      di++;
      left = g->dash[di % nd];
      if (left <= 0 && !on) { /* zero-length gap */ }
      if (di > 5000000) goto done;
    }
    left -= len - pos;
    if (on && cn < ccap) { cur[cn * 2] = x1; cur[cn * 2 + 1] = y1; cn++; }
  }
done:
  if (on && cn > 0) cats__stroke_line(E, S, cur, cn, FALSE);
  g_free(cur);
}

static inline double cats__scale_of(const cairo_matrix_t *m)
{
  double a = hypot(m->xx, m->yx), b = hypot(m->xy, m->yy);
  return a > b ? a : b;
}
static inline gboolean cats__build_stroke(cairo_t *cr, CatsEdges *E)
{
  cairo_matrix_t inv = cr->g.ctm;
  if (cairo_matrix_invert(&inv)) return FALSE;
  CatsPoly pl;
  memset(&pl, 0, sizeof pl);
  cats__flatten(&cr->path, &pl, 0.1);
  double sc = cats__scale_of(&cr->g.ctm);
  CatsStroke S;
  S.g = &cr->g; S.m = &cr->g.ctm;
  S.hw = cr->g.lw / 2;
  S.dev_r = S.hw * sc;
  double ang = acos(fmax(-1, fmin(1, 1 - 0.1 / fmax(S.dev_r, 0.2))));
  S.disc_n = (int)ceil(M_PI / fmax(ang, 0.01));
  if (S.disc_n < 8) S.disc_n = 8;
  if (S.disc_n > 128) S.disc_n = 128;
  S.round_ok = TRUE;
  if (S.hw <= 0 && cr->g.lw <= 0) { cats_poly__free(&pl); return FALSE; }
  for (int s = 0; s < pl.ns; s++) {
    int a = pl.start[s], b = pl.start[s + 1], n = b - a;
    if (n < 1) continue;
    double *u = (double *)g_malloc(sizeof(double) * 2 * (gsize)n);
    for (int i = 0; i < n; i++) {
      double x = pl.pts.p[(a + i) * 2], y = pl.pts.p[(a + i) * 2 + 1];
      cairo_matrix_transform_point(&inv, &x, &y);
      u[i * 2] = x; u[i * 2 + 1] = y;
    }
    if (cr->g.ndash && n > 1) cats__stroke_dashed(E, &S, u, n, pl.closed[s]);
    else cats__stroke_line(E, &S, u, n, pl.closed[s]);
    g_free(u);
  }
  cats_poly__free(&pl);
  return TRUE;
}

/* ------------------------------------------------------------------ clip */

static inline void cats__clip_bounds(const CatsClip *c, int *x0, int *y0, int *x1, int *y1) { *x0 = c->x0; *y0 = c->y0; *x1 = c->x1; *y1 = c->y1; }

static inline guint8 cats__div255(guint v) { v += 128; return (guint8)((v + (v >> 8)) >> 8); }

/* coverage of a clip over [x0,x1) of row y, bytes 0..255 */
static inline void cats__clip_row(const CatsClip *c, int y, int x0, int x1, guint8 *out)
{
  int n = x1 - x0;
  if (n <= 0) return;
  double cy = (c->fy1 < y + 1 ? c->fy1 : y + 1) - (c->fy0 > y ? c->fy0 : y);
  int a = x0 > c->x0 ? x0 : c->x0, b = x1 < c->x1 ? x1 : c->x1;
  if (y < c->y0 || y >= c->y1 || cy <= 0 || b <= a) { memset(out, 0, (gsize)n); return; }
  int ry = (int)(cy * 255 + 0.5);
  if (a > x0) memset(out, 0, (gsize)(a - x0));
  if (b < x1) memset(out + (b - x0), 0, (gsize)(x1 - b));
  memset(out + (a - x0), ry, (gsize)(b - a));
  /* only the first and the last column of the rectangle can be partial */
  for (int pass = 0; pass < 2; pass++) {
    int x = pass ? c->x1 - 1 : c->x0;
    if (x < a || x >= b || (pass && c->x1 - 1 == c->x0)) continue;
    double cx = (c->fx1 < x + 1 ? c->fx1 : x + 1) - (c->fx0 > x ? c->fx0 : x);
    out[x - x0] = cx <= 0 ? 0 : (guint8)(cx * cy * 255 + 0.5);
  }
  if (c->mask) {
    for (int x = a; x < b; x++) {
      if (x < c->mx0 || x >= c->mx1 || y < c->my0 || y >= c->my1) { out[x - x0] = 0; continue; }
      guint8 m = c->mask[(gsize)(y - c->my0) * (gsize)(c->mx1 - c->mx0) + (gsize)(x - c->mx0)];
      out[x - x0] = m == 255 ? out[x - x0] : cats__div255((guint)out[x - x0] * m);
    }
  }
}

/* Intersects the clip with the edges (already built). */
static inline void cats__clip_with(cairo_t *cr, CatsEdges *E, cairo_fill_rule_t rule)
{
  CatsClip *old = cr->g.clip;
  if (!old) return;
  CatsClip *n = g_new0(CatsClip, 1);
  n->ref = 1;
  CatsCov cov;
  gboolean ok = E->n && cats__rasterize(E, rule, old->x0, old->y0, old->x1, old->y1, &cov);
  if (!ok) {
    n->x0 = n->x1 = old->x0; n->y0 = n->y1 = old->y0;
    n->fx0 = n->fx1 = old->x0; n->fy0 = n->fy1 = old->y0;
  } else {
    n->x0 = cov.x0; n->y0 = cov.y0; n->x1 = cov.x1; n->y1 = cov.y1;
    n->fx0 = n->x0; n->fy0 = n->y0; n->fx1 = n->x1; n->fy1 = n->y1;
    n->mx0 = cov.x0; n->my0 = cov.y0; n->mx1 = cov.x1; n->my1 = cov.y1;
    n->mask = cov.a;
    int w = cov.x1 - cov.x0;
    gboolean old_plain = !old->mask && old->fx0 <= cov.x0 && old->fx1 >= cov.x1 && old->fy0 <= cov.y0 && old->fy1 >= cov.y1;
    guint8 *row = old_plain ? NULL : (guint8 *)g_malloc((gsize)w);
    gboolean all = TRUE;
    for (int y = cov.y0; y < cov.y1; y++) {
      guint8 *p = &cov.a[(gsize)(y - cov.y0) * (gsize)w];
      if (row) {
        cats__clip_row(old, y, cov.x0, cov.x1, row);
        for (int x = 0; x < w; x++) if (row[x] != 255) p[x] = cats__div255((guint)p[x] * row[x]);
      }
      if (all) for (int x = 0; x < w; x++) if (p[x] != 255) { all = FALSE; break; }
    }
    g_free(row);
    if (all) { free(n->mask); n->mask = NULL; }
  }
  cats_clip__unref(cr->g.clip);
  cr->g.clip = n;
}
static inline gboolean cats__path_is_rect(const CatsPath *p, double *x0, double *y0, double *x1, double *y1)
{
  /* move, 3 or 4 lines, optional close, optionally a trailing move */
  int n = p->n;
  while (n > 0 && p->s[n - 1].t == 0 && n > 1) n--;
  if (n > 0 && p->s[n - 1].t == 3) n--;
  if (n < 4 || n > 5 || p->s[0].t != 0) return FALSE;
  for (int i = 1; i < n; i++) if (p->s[i].t != 1) return FALSE;
  double X[5], Y[5];
  for (int i = 0; i < n; i++) { X[i] = p->s[i].x[0]; Y[i] = p->s[i].y[0]; }
  if (n == 5) { if (fabs(X[4] - X[0]) > 1e-9 || fabs(Y[4] - Y[0]) > 1e-9) return FALSE; }
  gboolean h = fabs(Y[0] - Y[1]) < 1e-9 && fabs(X[1] - X[2]) < 1e-9 && fabs(Y[2] - Y[3]) < 1e-9 && fabs(X[3] - X[0]) < 1e-9;
  gboolean v = fabs(X[0] - X[1]) < 1e-9 && fabs(Y[1] - Y[2]) < 1e-9 && fabs(X[2] - X[3]) < 1e-9 && fabs(Y[3] - Y[0]) < 1e-9;
  if (!h && !v) return FALSE;
  *x0 = fmin(fmin(X[0], X[1]), fmin(X[2], X[3])); *x1 = fmax(fmax(X[0], X[1]), fmax(X[2], X[3]));
  *y0 = fmin(fmin(Y[0], Y[1]), fmin(Y[2], Y[3])); *y1 = fmax(fmax(Y[0], Y[1]), fmax(Y[2], Y[3]));
  return TRUE;
}
static inline void cairo_reset_clip(cairo_t *cr)
{
  cats_clip__unref(cr->g.clip);
  cr->g.clip = NULL;
  cairo_surface_t *s = cr->g.target;
  if (!s || s->status) return;
  CatsClip *c = g_new0(CatsClip, 1);
  c->ref = 1; c->fx1 = s->w; c->fy1 = s->h; c->x1 = s->w; c->y1 = s->h;
  cr->g.clip = c;
}
static inline void cairo_clip_preserve(cairo_t *cr)
{
  CatsClip *old = cr->g.clip;
  if (!old) return;
  double x0, y0, x1, y1;
  if (cats__path_is_rect(&cr->path, &x0, &y0, &x1, &y1)) {
    CatsClip *n = g_new0(CatsClip, 1);
    n->ref = 1;
    n->fx0 = fmax(old->fx0, x0); n->fy0 = fmax(old->fy0, y0); n->fx1 = fmin(old->fx1, x1); n->fy1 = fmin(old->fy1, y1);
    if (n->fx1 < n->fx0) n->fx1 = n->fx0;
    if (n->fy1 < n->fy0) n->fy1 = n->fy0;
    n->x0 = (int)floor(n->fx0); n->y0 = (int)floor(n->fy0); n->x1 = (int)ceil(n->fx1); n->y1 = (int)ceil(n->fy1);
    if (old->mask) {
      n->mask = (guint8 *)g_memdup2(old->mask, (gsize)(old->mx1 - old->mx0) * (gsize)(old->my1 - old->my0));
      n->mx0 = old->mx0; n->my0 = old->my0; n->mx1 = old->mx1; n->my1 = old->my1;
    }
    cats_clip__unref(cr->g.clip);
    cr->g.clip = n;
    return;
  }
  CatsPoly pl;
  memset(&pl, 0, sizeof pl);
  cats__flatten(&cr->path, &pl, 0.1);
  CatsEdges E;
  cats_edges__init(&E);
  for (int s = 0; s < pl.ns; s++) cats_edges__poly(&E, pl.pts.p + pl.start[s] * 2, pl.start[s + 1] - pl.start[s], TRUE);
  cats_poly__free(&pl);
  cats__clip_with(cr, &E, cr->g.rule);
  free(E.e);
}
static inline void cairo_clip(cairo_t *cr) { cairo_clip_preserve(cr); cairo_new_path(cr); }

/* ------------------------------------------------------------------ sources */

typedef struct { float r, g, b, a; } CatsPx; /* premultiplied */

typedef struct {
  const cairo_pattern_t *p;
  cairo_matrix_t inv;       /* device -> pattern space */
  cairo_surface_t *s;       /* possibly a mip level */
  double mipscale;
  int smooth;
  CatsPx solid;
  double lg_dx, lg_dy, lg_len2;
  double ra, rb, rc;        /* radial helpers */
  double alpha;
} CatsSrc;

static inline CatsPx cats__px_get(const cairo_surface_t *s, int x, int y)
{
  CatsPx o;
  if (s->fmt == CAIRO_FORMAT_A8) { o.r = o.g = o.b = 0; o.a = s->data[(gsize)y * (gsize)s->stride + (gsize)x] * (1.0f / 255); return o; }
  guint32 v = *(const guint32 *)(s->data + (gsize)y * (gsize)s->stride + (gsize)x * 4);
  o.a = (v >> 24) * (1.0f / 255); o.r = ((v >> 16) & 255) * (1.0f / 255); o.g = ((v >> 8) & 255) * (1.0f / 255); o.b = (v & 255) * (1.0f / 255);
  if (s->fmt == CAIRO_FORMAT_RGB24) o.a = 1;
  return o;
}
static inline cairo_surface_t *cats__mip(cairo_surface_t *s, int level)
{
  if (level <= 0) return s;
  if (level > 11) level = 11;
  for (int l = 1; l <= level; l++) {
    if (s->mip[l]) continue;
    cairo_surface_t *src = l == 1 ? s : s->mip[l - 1];
    int w = (src->w + 1) / 2, h = (src->h + 1) / 2;
    if (w < 1 || h < 1) { level = l - 1; break; }
    cairo_surface_t *d = cairo_image_surface_create(src->fmt, w, h);
    if (d->status) { cairo_surface_destroy(d); level = l - 1; break; }
    for (int y = 0; y < h; y++) {
      int y1 = y * 2 + 1 < src->h ? y * 2 + 1 : y * 2;
      for (int x = 0; x < w; x++) {
        int x1 = x * 2 + 1 < src->w ? x * 2 + 1 : x * 2;
        if (d->fmt == CAIRO_FORMAT_A8) {
          const guint8 *r0 = src->data + (gsize)(y * 2) * (gsize)src->stride, *r1 = src->data + (gsize)y1 * (gsize)src->stride;
          d->data[(gsize)y * (gsize)d->stride + (gsize)x] = (guint8)((r0[x * 2] + r0[x1] + r1[x * 2] + r1[x1] + 2) >> 2);
        } else {
          const guint32 *r0 = (const guint32 *)(src->data + (gsize)(y * 2) * (gsize)src->stride), *r1 = (const guint32 *)(src->data + (gsize)y1 * (gsize)src->stride);
          guint32 a = r0[x * 2], b = r0[x1], c = r1[x * 2], e = r1[x1];
          guint32 ag = ((a >> 8) & 0x00FF00FF) + ((b >> 8) & 0x00FF00FF) + ((c >> 8) & 0x00FF00FF) + ((e >> 8) & 0x00FF00FF) + 0x00020002;
          guint32 rb = (a & 0x00FF00FF) + (b & 0x00FF00FF) + (c & 0x00FF00FF) + (e & 0x00FF00FF) + 0x00020002;
          *(guint32 *)(d->data + (gsize)y * (gsize)d->stride + (gsize)x * 4) = ((ag >> 2) & 0x00FF00FF) << 8 | ((rb >> 2) & 0x00FF00FF);
        }
      }
    }
    s->mip[l] = d;
  }
  while (level > 0 && !s->mip[level]) level--;
  return level ? s->mip[level] : s;
}
static inline int cats__ext(int i, int n, cairo_extend_t e)
{
  if (i >= 0 && i < n) return i;
  switch (e) {
    case CAIRO_EXTEND_PAD: return i < 0 ? 0 : n - 1;
    case CAIRO_EXTEND_REPEAT: { int m = i % n; return m < 0 ? m + n : m; }
    case CAIRO_EXTEND_REFLECT: { int m = i % (2 * n); if (m < 0) m += 2 * n; return m < n ? m : 2 * n - 1 - m; }
    default: return -1;
  }
}
static inline CatsPx cats__tex(const CatsSrc *S, int x, int y)
{
  CatsPx z = {0, 0, 0, 0};
  int xi = cats__ext(x, S->s->w, S->p->extend), yi = cats__ext(y, S->s->h, S->p->extend);
  if (xi < 0 || yi < 0) return z;
  return cats__px_get(S->s, xi, yi);
}
static inline CatsPx cats__grad_color(const cairo_pattern_t *p, double t)
{
  CatsPx o = {0, 0, 0, 0};
  int n = p->nstops;
  if (!n) return o;
  switch (p->extend) {
    case CAIRO_EXTEND_REPEAT: t -= floor(t); break;
    case CAIRO_EXTEND_REFLECT: { t = fmod(t, 2.0); if (t < 0) t += 2; if (t > 1) t = 2 - t; break; }
    case CAIRO_EXTEND_NONE: if (t < 0 || t > 1) return o; break;
    default: break;
  }
  const CatsStop *a, *b;
  double f = 0;
  if (t <= p->stops[0].off) a = b = &p->stops[0];
  else if (t >= p->stops[n - 1].off) a = b = &p->stops[n - 1];
  else {
    int i = 1;
    while (i < n - 1 && p->stops[i].off < t) i++;
    a = &p->stops[i - 1]; b = &p->stops[i];
    double d = b->off - a->off;
    f = d > 1e-12 ? (t - a->off) / d : 1;
  }
  double al = a->a + (b->a - a->a) * f;
  o.a = (float)al;
  o.r = (float)((a->r * a->a + (b->r * b->a - a->r * a->a) * f));
  o.g = (float)((a->g * a->a + (b->g * b->a - a->g * a->a) * f));
  o.b = (float)((a->b * a->a + (b->b * b->a - a->b * a->a) * f));
  return o;
}
static inline gboolean cats__src_init(CatsSrc *S, cairo_t *cr, const cairo_pattern_t *p, const cairo_matrix_t *src_ctm, const cairo_matrix_t *pm, double alpha)
{
  memset(S, 0, sizeof *S);
  S->p = p;
  S->alpha = alpha;
  if (p->type == CATS_PAT_SOLID) {
    double a = p->a < 0 ? 0 : p->a > 1 ? 1 : p->a;
    S->solid.a = (float)a; S->solid.r = (float)(p->r * a); S->solid.g = (float)(p->g * a); S->solid.b = (float)(p->b * a);
    return TRUE;
  }
  /* device -> pattern : pm * src_ctm^-1 */
  cairo_matrix_t sc = *src_ctm;
  if (cairo_matrix_invert(&sc)) return FALSE;
  cairo_matrix_multiply(&S->inv, &sc, pm); /* device -> user -> pattern */
  cairo_matrix_multiply(&S->inv, &S->inv, &p->inner);
  if (p->type == CATS_PAT_SURFACE) {
    if (!p->surf || p->surf->status || !p->surf->data) return FALSE;
    cairo_matrix_t inv = S->inv;
    double det = fabs(inv.xx * inv.yy - inv.xy * inv.yx), sc2 = sqrt(det);
    int level = 0;
    if (p->filter != CAIRO_FILTER_NEAREST && p->filter != CAIRO_FILTER_FAST && sc2 > 1.5) { level = (int)floor(log2(sc2) + 0.25); if (level < 0) level = 0; }
    S->s = cats__mip(p->surf, level);
    S->mipscale = S->s == p->surf ? 1.0 : (double)p->surf->w / S->s->w;
    double f = 1.0 / S->mipscale;
    cairo_matrix_t sm;
    cairo_matrix_init(&sm, f, 0, 0, (double)S->s->h / p->surf->h, 0, 0);
    if (S->s != p->surf) cairo_matrix_multiply(&S->inv, &S->inv, &sm);
    S->smooth = p->filter != CAIRO_FILTER_NEAREST && p->filter != CAIRO_FILTER_FAST;
    if (S->smooth) {
      /* pure integer translation: nearest is exact */
      if (fabs(S->inv.xx - 1) < 1e-9 && fabs(S->inv.yy - 1) < 1e-9 && fabs(S->inv.xy) < 1e-9 && fabs(S->inv.yx) < 1e-9 &&
          fabs(S->inv.x0 - round(S->inv.x0)) < 1e-6 && fabs(S->inv.y0 - round(S->inv.y0)) < 1e-6) S->smooth = 0;
    }
    return TRUE;
  }
  if (p->type == CATS_PAT_LINEAR) {
    S->lg_dx = p->g0[2] - p->g0[0]; S->lg_dy = p->g0[3] - p->g0[1];
    S->lg_len2 = S->lg_dx * S->lg_dx + S->lg_dy * S->lg_dy;
    return p->nstops > 0;
  }
  return p->nstops > 0;
}
static inline CatsPx cats__src_at(const CatsSrc *S, int px, int py)
{
  const cairo_pattern_t *p = S->p;
  double x = px + 0.5, y = py + 0.5;
  cairo_matrix_transform_point(&S->inv, &x, &y);
  CatsPx o = {0, 0, 0, 0};
  if (p->type == CATS_PAT_SURFACE) {
    if (!S->smooth) return cats__tex(S, (int)floor(x), (int)floor(y));
    double fx = x - 0.5, fy = y - 0.5;
    int ix = (int)floor(fx), iy = (int)floor(fy);
    float tx = (float)(fx - ix), ty = (float)(fy - iy);
    CatsPx a = cats__tex(S, ix, iy), b = cats__tex(S, ix + 1, iy), c = cats__tex(S, ix, iy + 1), d = cats__tex(S, ix + 1, iy + 1);
    float w00 = (1 - tx) * (1 - ty), w10 = tx * (1 - ty), w01 = (1 - tx) * ty, w11 = tx * ty;
    o.r = a.r * w00 + b.r * w10 + c.r * w01 + d.r * w11;
    o.g = a.g * w00 + b.g * w10 + c.g * w01 + d.g * w11;
    o.b = a.b * w00 + b.b * w10 + c.b * w01 + d.b * w11;
    o.a = a.a * w00 + b.a * w10 + c.a * w01 + d.a * w11;
    return o;
  }
  if (p->type == CATS_PAT_LINEAR) {
    if (S->lg_len2 < 1e-18) return cats__grad_color(p, 0);
    double t = ((x - p->g0[0]) * S->lg_dx + (y - p->g0[1]) * S->lg_dy) / S->lg_len2;
    return cats__grad_color(p, t);
  }
  /* radial: circles c0,r0 -> c1,r1 */
  double cx0 = p->g0[0], cy0 = p->g0[1], r0 = p->g0[2], dxc = p->g0[3] - cx0, dyc = p->g0[4] - cy0, dr = p->g0[5] - r0;
  double ex = x - cx0, ey = y - cy0;
  double a = dxc * dxc + dyc * dyc - dr * dr, b = ex * dxc + ey * dyc + r0 * dr, c = ex * ex + ey * ey - r0 * r0;
  double t;
  gboolean ok = FALSE;
  if (fabs(a) < 1e-12) {
    if (fabs(b) < 1e-12) return o;
    t = c / (2 * b);
    ok = r0 + t * dr >= 0;
  } else {
    double disc = b * b - a * c;
    if (disc < 0) return o;
    double sq = sqrt(disc), t1 = (b + sq) / a, t2 = (b - sq) / a;
    if (t1 < t2) { double tmp = t1; t1 = t2; t2 = tmp; }
    t = t1;
    if (r0 + t * dr >= 0 && (p->extend != CAIRO_EXTEND_NONE || (t >= 0 && t <= 1))) ok = TRUE;
    else { t = t2; ok = r0 + t * dr >= 0; }
  }
  if (!ok) return o;
  return cats__grad_color(p, t);
}

/* ------------------------------------------------------------------ compositing */

static inline float cats__lum(float r, float g, float b) { return 0.3f * r + 0.59f * g + 0.11f * b; }
static inline void cats__clipcolor(float *r, float *g, float *b)
{
  float l = cats__lum(*r, *g, *b), n = fminf(*r, fminf(*g, *b)), x = fmaxf(*r, fmaxf(*g, *b));
  if (n < 0) { float d = l - n; *r = l + (*r - l) * l / d; *g = l + (*g - l) * l / d; *b = l + (*b - l) * l / d; }
  if (x > 1) { float d = x - l; *r = l + (*r - l) * (1 - l) / d; *g = l + (*g - l) * (1 - l) / d; *b = l + (*b - l) * (1 - l) / d; }
}
static inline void cats__setlum(float *r, float *g, float *b, float l)
{
  float d = l - cats__lum(*r, *g, *b);
  *r += d; *g += d; *b += d;
  cats__clipcolor(r, g, b);
}
static inline float cats__sat(float r, float g, float b) { return fmaxf(r, fmaxf(g, b)) - fminf(r, fminf(g, b)); }
static inline void cats__setsat(float *r, float *g, float *b, float s)
{
  float *c[3] = {r, g, b};
  for (int i = 0; i < 2; i++) for (int j = 0; j < 2 - i; j++) if (*c[j] > *c[j + 1]) { float *t = c[j]; c[j] = c[j + 1]; c[j + 1] = t; }
  if (*c[2] > *c[0]) { *c[1] = (*c[1] - *c[0]) * s / (*c[2] - *c[0]); *c[2] = s; } else { *c[1] = 0; *c[2] = 0; }
  *c[0] = 0;
}
static inline float cats__blend1(cairo_operator_t op, float cb, float cs)
{
  switch (op) {
    case CAIRO_OPERATOR_MULTIPLY: return cb * cs;
    case CAIRO_OPERATOR_SCREEN: return cb + cs - cb * cs;
    case CAIRO_OPERATOR_OVERLAY: return cats__blend1(CAIRO_OPERATOR_HARD_LIGHT, cs, cb);
    case CAIRO_OPERATOR_DARKEN: return fminf(cb, cs);
    case CAIRO_OPERATOR_LIGHTEN: return fmaxf(cb, cs);
    case CAIRO_OPERATOR_COLOR_DODGE: return cb <= 0 ? 0 : cs >= 1 ? 1 : fminf(1, cb / (1 - cs));
    case CAIRO_OPERATOR_COLOR_BURN: return cb >= 1 ? 1 : cs <= 0 ? 0 : 1 - fminf(1, (1 - cb) / cs);
    case CAIRO_OPERATOR_HARD_LIGHT: return cs <= 0.5f ? cb * 2 * cs : cats__blend1(CAIRO_OPERATOR_SCREEN, cb, 2 * cs - 1);
    case CAIRO_OPERATOR_SOFT_LIGHT: {
      if (cs <= 0.5f) return cb - (1 - 2 * cs) * cb * (1 - cb);
      float d = cb <= 0.25f ? ((16 * cb - 12) * cb + 4) * cb : sqrtf(cb);
      return cb + (2 * cs - 1) * (d - cb);
    }
    case CAIRO_OPERATOR_DIFFERENCE: return fabsf(cb - cs);
    case CAIRO_OPERATOR_EXCLUSION: return cb + cs - 2 * cb * cs;
    default: return cs;
  }
}
static inline CatsPx cats__op(cairo_operator_t op, CatsPx s, CatsPx d)
{
  CatsPx r;
  switch (op) {
    case CAIRO_OPERATOR_CLEAR: r.r = r.g = r.b = r.a = 0; return r;
    case CAIRO_OPERATOR_SOURCE: return s;
    case CAIRO_OPERATOR_DEST: return d;
    case CAIRO_OPERATOR_DEST_IN: r.r = d.r * s.a; r.g = d.g * s.a; r.b = d.b * s.a; r.a = d.a * s.a; return r;
    case CAIRO_OPERATOR_DEST_OUT: { float k = 1 - s.a; r.r = d.r * k; r.g = d.g * k; r.b = d.b * k; r.a = d.a * k; return r; }
    case CAIRO_OPERATOR_ADD: r.r = fminf(1, s.r + d.r); r.g = fminf(1, s.g + d.g); r.b = fminf(1, s.b + d.b); r.a = fminf(1, s.a + d.a); return r;
    case CAIRO_OPERATOR_IN: r.r = s.r * d.a; r.g = s.g * d.a; r.b = s.b * d.a; r.a = s.a * d.a; return r;
    case CAIRO_OPERATOR_OUT: { float k = 1 - d.a; r.r = s.r * k; r.g = s.g * k; r.b = s.b * k; r.a = s.a * k; return r; }
    case CAIRO_OPERATOR_ATOP: { float k = 1 - s.a; r.r = s.r * d.a + d.r * k; r.g = s.g * d.a + d.g * k; r.b = s.b * d.a + d.b * k; r.a = d.a; return r; }
    case CAIRO_OPERATOR_DEST_OVER: { float k = 1 - d.a; r.r = d.r + s.r * k; r.g = d.g + s.g * k; r.b = d.b + s.b * k; r.a = d.a + s.a * k; return r; }
    case CAIRO_OPERATOR_XOR: { float ks = 1 - s.a, kd = 1 - d.a; r.r = s.r * kd + d.r * ks; r.g = s.g * kd + d.g * ks; r.b = s.b * kd + d.b * ks; r.a = s.a * kd + d.a * ks; return r; }
    default: break;
  }
  if (op >= CAIRO_OPERATOR_MULTIPLY) {
    if (s.a <= 0) return d;
    float is = 1 / s.a, id = d.a > 0 ? 1 / d.a : 0;
    float cs[3] = {s.r * is, s.g * is, s.b * is}, cb[3] = {d.r * id, d.g * id, d.b * id}, B[3];
    if (op >= CAIRO_OPERATOR_HSL_HUE) {
      float tr, tg, tb;
      switch (op) {
        case CAIRO_OPERATOR_HSL_HUE: tr = cs[0]; tg = cs[1]; tb = cs[2]; cats__setsat(&tr, &tg, &tb, cats__sat(cb[0], cb[1], cb[2])); cats__setlum(&tr, &tg, &tb, cats__lum(cb[0], cb[1], cb[2])); break;
        case CAIRO_OPERATOR_HSL_SATURATION: tr = cb[0]; tg = cb[1]; tb = cb[2]; cats__setsat(&tr, &tg, &tb, cats__sat(cs[0], cs[1], cs[2])); cats__setlum(&tr, &tg, &tb, cats__lum(cb[0], cb[1], cb[2])); break;
        case CAIRO_OPERATOR_HSL_COLOR: tr = cs[0]; tg = cs[1]; tb = cs[2]; cats__setlum(&tr, &tg, &tb, cats__lum(cb[0], cb[1], cb[2])); break;
        default: tr = cb[0]; tg = cb[1]; tb = cb[2]; cats__setlum(&tr, &tg, &tb, cats__lum(cs[0], cs[1], cs[2])); break;
      }
      B[0] = tr; B[1] = tg; B[2] = tb;
    } else for (int i = 0; i < 3; i++) B[i] = cats__blend1(op, cb[i], cs[i]);
    float ks = 1 - d.a, kd = 1 - s.a, both = s.a * d.a;
    r.r = s.r * ks + d.r * kd + both * B[0];
    r.g = s.g * ks + d.g * kd + both * B[1];
    r.b = s.b * ks + d.b * kd + both * B[2];
    r.a = s.a + d.a - both;
    return r;
  }
  /* OVER */
  float k = 1 - s.a;
  r.r = s.r + d.r * k; r.g = s.g + d.g * k; r.b = s.b + d.b * k; r.a = s.a + d.a * k;
  return r;
}
static inline void cats__store(cairo_surface_t *t, int x, int y, CatsPx p)
{
  if (p.a < 0) p.a = 0; else if (p.a > 1) p.a = 1;
  if (t->fmt == CAIRO_FORMAT_A8) { t->data[(gsize)y * (gsize)t->stride + (gsize)x] = (guint8)(p.a * 255 + 0.5f); return; }
  float r = p.r > p.a ? p.a : p.r < 0 ? 0 : p.r, g = p.g > p.a ? p.a : p.g < 0 ? 0 : p.g, b = p.b > p.a ? p.a : p.b < 0 ? 0 : p.b;
  guint32 a8 = t->fmt == CAIRO_FORMAT_RGB24 ? 255 : (guint32)(p.a * 255 + 0.5f);
  *(guint32 *)(t->data + (gsize)y * (gsize)t->stride + (gsize)x * 4) = a8 << 24 | (guint32)(r * 255 + 0.5f) << 16 | (guint32)(g * 255 + 0.5f) << 8 | (guint32)(b * 255 + 0.5f);
}

/* ---- source rows: premultiplied ARGB32 bytes for [x0,x1) of row y */

static inline guint32 cats__pack(CatsPx p)
{
  float a = p.a < 0 ? 0 : p.a > 1 ? 1 : p.a;
  float r = p.r < 0 ? 0 : p.r > a ? a : p.r, g = p.g < 0 ? 0 : p.g > a ? a : p.g, b = p.b < 0 ? 0 : p.b > a ? a : p.b;
  return (guint32)(a * 255 + 0.5f) << 24 | (guint32)(r * 255 + 0.5f) << 16 | (guint32)(g * 255 + 0.5f) << 8 | (guint32)(b * 255 + 0.5f);
}
static inline CatsPx cats__unpack(guint32 v)
{
  CatsPx o;
  o.a = (v >> 24) * (1.0f / 255); o.r = ((v >> 16) & 255) * (1.0f / 255); o.g = ((v >> 8) & 255) * (1.0f / 255); o.b = (v & 255) * (1.0f / 255);
  return o;
}
static inline guint32 cats__lerp8(guint32 a, guint32 b, guint t) /* t 0..256 */
{
  guint32 ag = (a >> 8) & 0x00FF00FF, rb = a & 0x00FF00FF, ag2 = (b >> 8) & 0x00FF00FF, rb2 = b & 0x00FF00FF;
  ag = (ag * (256 - t) + ag2 * t) & 0xFF00FF00;
  rb = ((rb * (256 - t) + rb2 * t) >> 8) & 0x00FF00FF;
  return ag | rb;
}
static void cats__src_row(const CatsSrc *S, int y, int x0, int x1, guint32 *out)
{
  const cairo_pattern_t *p = S->p;
  int n = x1 - x0;
  if (p->type == CATS_PAT_SOLID) {
    guint32 v = cats__pack(S->solid);
    for (int i = 0; i < n; i++) out[i] = v;
    return;
  }
  if (p->type == CATS_PAT_SURFACE && S->s->fmt != CAIRO_FORMAT_A8) {
    const cairo_surface_t *s = S->s;
    const cairo_matrix_t *m = &S->inv;
    int w = s->w, h = s->h;
    guint32 force = s->fmt == CAIRO_FORMAT_RGB24 ? 0xFF000000u : 0;
    double u = m->xx * (x0 + 0.5) + m->xy * (y + 0.5) + m->x0, v = m->yx * (x0 + 0.5) + m->yy * (y + 0.5) + m->y0;
    const double du = m->xx, dv = m->yx;
    /* 16.16 fixed point; the span must stay well inside +-32767 px */
    gboolean fixedok = fabs(u) < 30000 && fabs(v) < 30000 && fabs(u + du * n) < 30000 && fabs(v + dv * n) < 30000;
    if (!S->smooth) {
      if (fixedok) {
        gint64 fu = (gint64)floor(u * 65536), fv = (gint64)floor(v * 65536), dfu = (gint64)floor(du * 65536 + 0.5), dfv = (gint64)floor(dv * 65536 + 0.5);
        for (int i = 0; i < n; i++, fu += dfu, fv += dfv) {
          int ix = (int)(fu >> 16), iy = (int)(fv >> 16);
          if ((unsigned)ix < (unsigned)w && (unsigned)iy < (unsigned)h) out[i] = *(const guint32 *)(s->data + (gsize)iy * (gsize)s->stride + (gsize)ix * 4) | force;
          else out[i] = cats__pack(cats__tex(S, ix, iy));
        }
        return;
      }
      for (int i = 0; i < n; i++, u += du, v += dv) {
        int ix = (int)floor(u), iy = (int)floor(v);
        if ((unsigned)ix < (unsigned)w && (unsigned)iy < (unsigned)h) out[i] = *(const guint32 *)(s->data + (gsize)iy * (gsize)s->stride + (gsize)ix * 4) | force;
        else out[i] = cats__pack(cats__tex(S, ix, iy));
      }
      return;
    }
    if (fixedok) {
      gint64 fu = (gint64)floor((u - 0.5) * 65536), fv = (gint64)floor((v - 0.5) * 65536), dfu = (gint64)floor(du * 65536 + 0.5), dfv = (gint64)floor(dv * 65536 + 0.5);
      for (int i = 0; i < n; i++, fu += dfu, fv += dfv) {
        int ix = (int)(fu >> 16), iy = (int)(fv >> 16);
        if (ix >= 0 && iy >= 0 && ix + 1 < w && iy + 1 < h) {
          const guint8 *r0 = s->data + (gsize)iy * (gsize)s->stride + (gsize)ix * 4;
          const guint8 *r1 = r0 + s->stride;
          guint tx = (guint)((fu >> 8) & 255), ty = (guint)((fv >> 8) & 255);
          guint32 a = *(const guint32 *)r0, b = *(const guint32 *)(r0 + 4), c = *(const guint32 *)r1, d = *(const guint32 *)(r1 + 4);
          out[i] = cats__lerp8(cats__lerp8(a, b, tx), cats__lerp8(c, d, tx), ty) | force;
        } else out[i] = cats__pack(cats__src_at(S, x0 + i, y));
      }
      return;
    }
    for (int i = 0; i < n; i++, u += du, v += dv) {
      double fx = u - 0.5, fy = v - 0.5;
      int ix = (int)floor(fx), iy = (int)floor(fy);
      if (ix >= 0 && iy >= 0 && ix + 1 < w && iy + 1 < h) {
        const guint8 *r0 = s->data + (gsize)iy * (gsize)s->stride + (gsize)ix * 4;
        const guint8 *r1 = r0 + s->stride;
        guint tx = (guint)((fx - ix) * 256), ty = (guint)((fy - iy) * 256);
        guint32 a = *(const guint32 *)r0, b = *(const guint32 *)(r0 + 4), c = *(const guint32 *)r1, d = *(const guint32 *)(r1 + 4);
        out[i] = cats__lerp8(cats__lerp8(a, b, tx), cats__lerp8(c, d, tx), ty) | force;
      } else out[i] = cats__pack(cats__src_at(S, x0 + i, y));
    }
    return;
  }
  for (int i = 0; i < n; i++) out[i] = cats__pack(cats__src_at(S, x0 + i, y));
}

typedef struct { double fx0, fy0, fx1, fy1; } CatsRectF;

/* draws source through coverage cov or the rectangle rect (both NULL = everywhere), the clip and an optional mask pattern */
static void cats__draw(cairo_t *cr, const CatsCov *cov, int rx0, int ry0, int rx1, int ry1, const cairo_pattern_t *mask, const cairo_matrix_t *mask_ctm, double alpha, const CatsRectF *rect)
{
  cairo_surface_t *t = cr->g.target;
  CatsClip *clip = cr->g.clip;
  if (!t || t->status || !clip) return;
  if (rx0 < clip->x0) rx0 = clip->x0;
  if (ry0 < clip->y0) ry0 = clip->y0;
  if (rx1 > clip->x1) rx1 = clip->x1;
  if (ry1 > clip->y1) ry1 = clip->y1;
  if (rx0 < 0) rx0 = 0;
  if (ry0 < 0) ry0 = 0;
  if (rx1 > t->w) rx1 = t->w;
  if (ry1 > t->h) ry1 = t->h;
  if (cov) {
    if (rx0 < cov->x0) rx0 = cov->x0;
    if (ry0 < cov->y0) ry0 = cov->y0;
    if (rx1 > cov->x1) rx1 = cov->x1;
    if (ry1 > cov->y1) ry1 = cov->y1;
  }
  CatsClip rc;
  if (rect) {
    memset(&rc, 0, sizeof rc);
    rc.fx0 = rect->fx0; rc.fy0 = rect->fy0; rc.fx1 = rect->fx1; rc.fy1 = rect->fy1;
    rc.x0 = (int)floor(rc.fx0); rc.y0 = (int)floor(rc.fy0); rc.x1 = (int)ceil(rc.fx1); rc.y1 = (int)ceil(rc.fy1);
    if (rx0 < rc.x0) rx0 = rc.x0;
    if (ry0 < rc.y0) ry0 = rc.y0;
    if (rx1 > rc.x1) rx1 = rc.x1;
    if (ry1 > rc.y1) ry1 = rc.y1;
  }
  if (rx1 <= rx0 || ry1 <= ry0) return;
  CatsSrc S, M;
  if (!cats__src_init(&S, cr, cr->g.src, &cr->g.src_ctm, &cr->g.src_pm, 1)) return; /* an unusable source paints nothing */
  gboolean has_mask = mask != NULL;
  if (has_mask && !cats__src_init(&M, cr, mask, mask_ctm, &mask->matrix, 1)) return;
  cairo_operator_t op = cr->g.op;
  gboolean argb = t->fmt != CAIRO_FORMAT_A8;
  gboolean clip_simple = !clip->mask && clip->fx0 <= rx0 && clip->fy0 <= ry0 && clip->fx1 >= rx1 && clip->fy1 >= ry1;
  gboolean solid = cr->g.src->type == CATS_PAT_SOLID;
  int W = rx1 - rx0;
  guint8 *cbuf = (guint8 *)g_malloc((gsize)W * 2);
  guint8 *kbuf = cbuf + W;
  guint32 *srow = (guint32 *)g_malloc(sizeof(guint32) * (gsize)W), *mrow = has_mask ? (guint32 *)g_malloc(sizeof(guint32) * (gsize)W) : NULL;
  guint ka = (guint)(alpha < 0 ? 0 : alpha > 1 ? 255 : alpha * 255 + 0.5);
  for (int y = ry0; y < ry1; y++) {
    /* coverage of this row: shape x rect x clip x mask x alpha */
    if (cov) memcpy(cbuf, cov->a + (gsize)(y - cov->y0) * (gsize)(cov->x1 - cov->x0) + (rx0 - cov->x0), (gsize)W);
    else if (rect) cats__clip_row(&rc, y, rx0, rx1, cbuf);
    else memset(cbuf, 255, (gsize)W);
    if (!clip_simple) {
      cats__clip_row(clip, y, rx0, rx1, kbuf);
      for (int i = 0; i < W; i++) if (kbuf[i] != 255) cbuf[i] = cats__div255((guint)cbuf[i] * kbuf[i]);
    }
    if (ka != 255) for (int i = 0; i < W; i++) cbuf[i] = cats__div255((guint)cbuf[i] * ka);
    int a = 0, b = W;
    while (a < b && !cbuf[a]) a++;
    while (b > a && !cbuf[b - 1]) b--;
    if (a >= b) continue;
    if (has_mask) {
      cats__src_row(&M, y, rx0 + a, rx0 + b, mrow + a);
      for (int i = a; i < b; i++) cbuf[i] = cats__div255((guint)cbuf[i] * (mrow[i] >> 24));
    }
    cats__src_row(&S, y, rx0 + a, rx0 + b, srow + a);
    guint32 *d = argb ? (guint32 *)(t->data + (gsize)y * (gsize)t->stride) + rx0 : NULL;
    if (argb && (op == CAIRO_OPERATOR_OVER || op == CAIRO_OPERATOR_SOURCE)) {
      gboolean over = op == CAIRO_OPERATOR_OVER;
      for (int i = a; i < b; i++) {
        guint c = cbuf[i];
        if (!c) continue;
        guint32 sv = srow[i];
        if (!over) { d[i] = c == 255 ? sv : cats__lerp8(d[i], sv, c + (c >> 7)); continue; }
        if (c != 255) {
          guint32 ag = (sv >> 8) & 0x00FF00FF, rb = sv & 0x00FF00FF;
          ag = ag * c + 0x00800080; ag = ((ag + ((ag >> 8) & 0x00FF00FF)) >> 8) & 0x00FF00FF;
          rb = rb * c + 0x00800080; rb = ((rb + ((rb >> 8) & 0x00FF00FF)) >> 8) & 0x00FF00FF;
          sv = ag << 8 | rb;
        }
        {
          guint sa = sv >> 24;
          if (sa == 255) { d[i] = sv; continue; }
          if (!sa) continue;
          guint ia = 255 - sa;
          guint32 dv = d[i];
          guint32 ag = (dv >> 8) & 0x00FF00FF, rb = dv & 0x00FF00FF;
          ag = ag * ia + 0x00800080; ag = ((ag + ((ag >> 8) & 0x00FF00FF)) >> 8) & 0x00FF00FF;
          rb = rb * ia + 0x00800080; rb = ((rb + ((rb >> 8) & 0x00FF00FF)) >> 8) & 0x00FF00FF;
          d[i] = (ag << 8 | rb) + sv; /* premultiplied: no byte can exceed 255 */
        }
      }
      continue;
    }
    for (int i = a; i < b; i++) {
      guint c = cbuf[i];
      if (!c && op != CAIRO_OPERATOR_SOURCE) continue;
      int x = rx0 + i;
      CatsPx s = cats__unpack(srow[i]);
      CatsPx dst = cats__px_get(t, x, y);
      CatsPx res = cats__op(op, s, dst);
      float cc = c * (1.0f / 255);
      CatsPx r;
      r.r = dst.r + (res.r - dst.r) * cc; r.g = dst.g + (res.g - dst.g) * cc; r.b = dst.b + (res.b - dst.b) * cc; r.a = dst.a + (res.a - dst.a) * cc;
      cats__store(t, x, y, r);
    }
  }
  (void)solid;
  g_free(cbuf); g_free(srow); g_free(mrow);
}

/* ------------------------------------------------------------------ painting entry points */

static inline void cats__fill_edges(cairo_t *cr, CatsEdges *E, cairo_fill_rule_t rule)
{
  CatsClip *clip = cr->g.clip;
  if (!clip || !E->n || cr->status) return;
  CatsCov cov;
  if (!cats__rasterize(E, rule, clip->x0, clip->y0, clip->x1, clip->y1, &cov)) return;
  cats__draw(cr, &cov, cov.x0, cov.y0, cov.x1, cov.y1, NULL, NULL, 1, NULL);
  free(cov.a);
}
static inline void cairo_fill_preserve(cairo_t *cr)
{
  if (cr->status) return;
  CatsRectF rf;
  if (cr->g.clip && cats__path_is_rect(&cr->path, &rf.fx0, &rf.fy0, &rf.fx1, &rf.fy1)) { /* axis-aligned rectangle: exact coverage without rasterizing */
    if (rf.fx1 > rf.fx0 && rf.fy1 > rf.fy0) cats__draw(cr, NULL, (int)floor(rf.fx0), (int)floor(rf.fy0), (int)ceil(rf.fx1), (int)ceil(rf.fy1), NULL, NULL, 1, &rf);
    return;
  }
  CatsPoly pl;
  memset(&pl, 0, sizeof pl);
  cats__flatten(&cr->path, &pl, 0.1);
  CatsEdges E;
  cats_edges__init(&E);
  for (int s = 0; s < pl.ns; s++) cats_edges__poly(&E, pl.pts.p + pl.start[s] * 2, pl.start[s + 1] - pl.start[s], TRUE);
  cats_poly__free(&pl);
  cats__fill_edges(cr, &E, cr->g.rule);
  free(E.e);
}
static inline void cairo_fill(cairo_t *cr) { cairo_fill_preserve(cr); cairo_new_path(cr); }
static inline void cairo_stroke_preserve(cairo_t *cr)
{
  if (cr->status) return;
  CatsEdges E;
  cats_edges__init(&E);
  if (cats__build_stroke(cr, &E)) cats__fill_edges(cr, &E, CAIRO_FILL_RULE_WINDING);
  free(E.e);
}
static inline void cairo_stroke(cairo_t *cr) { cairo_stroke_preserve(cr); cairo_new_path(cr); }
static inline void cairo_paint_with_alpha(cairo_t *cr, double a)
{
  if (cr->status) return;
  CatsClip *c = cr->g.clip;
  if (!c) return;
  cats__draw(cr, NULL, c->x0, c->y0, c->x1, c->y1, NULL, NULL, a < 0 ? 0 : a > 1 ? 1 : a, NULL);
}
static inline void cairo_paint(cairo_t *cr) { cairo_paint_with_alpha(cr, 1); }
static inline void cairo_mask(cairo_t *cr, cairo_pattern_t *m)
{
  if (cr->status) return;
  CatsClip *c = cr->g.clip;
  if (!c) return;
  cats__draw(cr, NULL, c->x0, c->y0, c->x1, c->y1, m, &cr->g.ctm, 1, NULL);
}

/* groups: the group surface has the size of the target and the same device space */
static inline void cairo_push_group(cairo_t *cr)
{
  cairo_surface_t *t = cr->g.target;
  cairo_save(cr);
  cairo_surface_t *g = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, t ? t->w : 0, t ? t->h : 0);
  cairo_surface_destroy(cr->g.target);
  cr->g.target = g;
  if (g->status) cr->status = g->status;
  cairo_pattern_destroy(cr->g.src);
  cr->g.src = cairo_pattern_create_rgba(0, 0, 0, 1);
  cr->g.op = CAIRO_OPERATOR_OVER;
}
static inline cairo_pattern_t *cairo_pop_group(cairo_t *cr)
{
  cairo_surface_t *g = cairo_surface_reference(cr->g.target);
  cairo_restore(cr);
  cairo_pattern_t *p = cairo_pattern_create_for_surface(g);
  cairo_surface_destroy(g);
  return p;
}
static inline void cairo_pop_group_to_source(cairo_t *cr)
{
  cairo_pattern_t *p = cairo_pop_group(cr);
  cairo_matrix_t save = cr->g.ctm;
  cairo_matrix_init_identity(&cr->g.ctm); /* the group is in device space: lock the source to identity */
  cairo_set_source(cr, p);
  cr->g.ctm = save;
  cairo_pattern_destroy(p);
}

/* ------------------------------------------------------------------ text */

static inline void cairo_set_font_size(cairo_t *cr, double s) { cr->g.fsize = s; }
static inline void cairo_set_font_options(cairo_t *cr, const cairo_font_options_t *o) { (void)cr; (void)o; }
static inline cairo_font_face_t *cairo_get_font_face(cairo_t *cr) { return cr->g.font; }
static inline void cairo_set_font_face(cairo_t *cr, cairo_font_face_t *f)
{
  cairo_font_face_reference(f);
  cairo_font_face_destroy(cr->g.font);
  cr->g.font = f;
}
static inline void cairo_select_font_face(cairo_t *cr, const char *family, cairo_font_slant_t slant, cairo_font_weight_t weight)
{
  CatsFont *f = cats_font_system(family, weight == CAIRO_FONT_WEIGHT_BOLD, slant != CAIRO_FONT_SLANT_NORMAL);
  cairo_font_face_t *ff = f ? cairo_font_face_create_for_cats_font(f) : NULL;
  cairo_font_face_destroy(cr->g.font);
  cr->g.font = ff;
}

typedef struct { cairo_t *cr; double ox, oy, sc; } CatsGlyphPath;
static inline void cats__glyph_cb(void *ud, int op, const double *v)
{
  CatsGlyphPath *g = (CatsGlyphPath *)ud;
  cairo_t *cr = g->cr;
  double p[6];
  for (int i = 0; i < 3; i++) { p[i * 2] = g->ox + v[i * 2] * g->sc; p[i * 2 + 1] = g->oy - v[i * 2 + 1] * g->sc; }
  switch (op) {
    case 0: cairo_move_to(cr, p[0], p[1]); break;
    case 1: cairo_line_to(cr, p[0], p[1]); break;
    case 2: cairo_curve_to(cr, p[0], p[1], p[2], p[3], p[4], p[5]); break;
    default: cairo_close_path(cr); break;
  }
}
static inline void cats__add_glyph(cairo_t *cr, CatsFont *f, unsigned gid, double ox, double oy, double size)
{
  CatsGlyphPath g = {cr, ox, oy, size};
  cats_font_outline(f, gid, cats__glyph_cb, &g);
}
static inline void cairo_glyph_path(cairo_t *cr, const cairo_glyph_t *gl, int n)
{
  if (!cr->g.font) return;
  for (int i = 0; i < n; i++) cats__add_glyph(cr, cr->g.font->font, (unsigned)gl[i].index, gl[i].x, gl[i].y, cr->g.fsize);
}
/* glyph for a code point: the face, then the fallback faces for what it lacks */
static inline CatsFont *cats__font_for(cairo_t *cr, gunichar u, unsigned *gid)
{
  CatsFont *f = cr->g.font ? cr->g.font->font : NULL;
  if (f && (*gid = cats_font_gid_unicode(f, u))) return f;
  CatsFont *fb = cats_font_fallback(u);
  if (fb && (*gid = cats_font_gid_unicode(fb, u))) return fb;
  *gid = 0;
  return f;
}
static inline void cairo_text_path(cairo_t *cr, const char *utf8)
{
  double x = 0, y = 0;
  if (cr->has_cp) cairo_get_current_point(cr, &x, &y);
  for (const char *p = utf8; *p; p = g_utf8_next_char(p)) {
    gunichar u = g_utf8_get_char(p);
    unsigned gid;
    CatsFont *f = cats__font_for(cr, u, &gid);
    if (!f) continue;
    if (gid) cats__add_glyph(cr, f, gid, x, y, cr->g.fsize);
    x += cats_font_advance(f, gid) * cr->g.fsize;
  }
  cairo_move_to(cr, x, y); /* like cairo: the current point is after the text */
}
static inline void cairo_text_extents(cairo_t *cr, const char *utf8, cairo_text_extents_t *e)
{
  memset(e, 0, sizeof *e);
  double x = 0;
  for (const char *p = utf8; *p; p = g_utf8_next_char(p)) {
    unsigned gid;
    CatsFont *f = cats__font_for(cr, g_utf8_get_char(p), &gid);
    if (f) x += cats_font_advance(f, gid) * cr->g.fsize;
  }
  e->x_advance = x;
  e->width = x;
  e->height = cr->g.fsize;
  e->y_bearing = -cr->g.fsize * 0.8;
}
static inline void cairo_show_text(cairo_t *cr, const char *utf8)
{
  double x = 0, y = 0;
  gboolean had = cr->has_cp;
  if (had) cairo_get_current_point(cr, &x, &y);
  cairo_new_path(cr);
  if (had) cairo_move_to(cr, x, y);
  cairo_text_path(cr, utf8);
  cairo_fill(cr);
  /* cairo leaves the current point after the text */
  cairo_text_extents_t e;
  cairo_text_extents(cr, utf8, &e);
  cairo_move_to(cr, x + e.x_advance, y);
}

/* ------------------------------------------------------------------ extras for cats_svg.h */

typedef enum { CAIRO_SURFACE_TYPE_IMAGE = 0, CAIRO_SURFACE_TYPE_RECORDING = 1 } cairo_surface_type_t;
static inline cairo_surface_type_t cairo_surface_get_type(cairo_surface_t *s) { (void)s; return CAIRO_SURFACE_TYPE_IMAGE; }
static inline void cairo_surface_get_device_offset(cairo_surface_t *s, double *x, double *y) { (void)s; *x = 0; *y = 0; }
static inline cairo_surface_t *cairo_get_group_target(cairo_t *cr) { return cr->g.target; }
static inline cairo_surface_t *cairo_recording_surface_create(cairo_content_t c, const cairo_rectangle_t *ext)
{
  (void)c; (void)ext;
  return cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1); /* only used to hold geometry: paths do not touch the target */
}
static inline void cairo_matrix_init_translate(cairo_matrix_t *m, double tx, double ty) { cairo_matrix_init(m, 1, 0, 0, 1, tx, ty); }
static inline void cairo_matrix_init_scale(cairo_matrix_t *m, double sx, double sy) { cairo_matrix_init(m, sx, 0, 0, sy, 0, 0); }
static inline void cairo_get_font_options(cairo_t *cr, cairo_font_options_t *o) { (void)cr; (void)o; }

/* paths in user space */
typedef enum { CAIRO_PATH_MOVE_TO, CAIRO_PATH_LINE_TO, CAIRO_PATH_CURVE_TO, CAIRO_PATH_CLOSE_PATH } cairo_path_data_type_t;
typedef union {
  struct { cairo_path_data_type_t type; int length; } header;
  struct { double x, y; } point;
} cairo_path_data_t;
typedef struct { cairo_status_t status; cairo_path_data_t *data; int num_data; } cairo_path_t;

static inline cairo_path_t *cats__copy_path(cairo_t *cr, gboolean flat)
{
  cairo_path_t *p = g_new0(cairo_path_t, 1);
  cairo_matrix_t inv = cr->g.ctm;
  if (cairo_matrix_invert(&inv)) { p->status = CAIRO_STATUS_INVALID_MATRIX; return p; }
  gsize cap = (gsize)cr->path.n * 4 + 16, n = 0;
  cairo_path_data_t *d = (cairo_path_data_t *)g_malloc(sizeof *d * cap);
#define CATS__EMIT(T, L) do { if (n + (gsize)(L) + 1 > cap) { cap = (cap + (gsize)(L)) * 2; d = (cairo_path_data_t *)g_realloc(d, sizeof *d * cap); } d[n].header.type = (T); d[n].header.length = (L); n += 1; } while (0)
#define CATS__PT(X, Y) do { double ux = (X), uy = (Y); cairo_matrix_transform_point(&inv, &ux, &uy); d[n].point.x = ux; d[n].point.y = uy; n++; } while (0)
  double px = 0, py = 0;
  for (int i = 0; i < cr->path.n; i++) {
    const CatsSeg *s = &cr->path.s[i];
    switch (s->t) {
      case 0: CATS__EMIT(CAIRO_PATH_MOVE_TO, 2); CATS__PT(s->x[0], s->y[0]); px = s->x[0]; py = s->y[0]; break;
      case 1: CATS__EMIT(CAIRO_PATH_LINE_TO, 2); CATS__PT(s->x[0], s->y[0]); px = s->x[0]; py = s->y[0]; break;
      case 2:
        if (!flat) {
          CATS__EMIT(CAIRO_PATH_CURVE_TO, 4);
          CATS__PT(s->x[0], s->y[0]); CATS__PT(s->x[1], s->y[1]); CATS__PT(s->x[2], s->y[2]);
        } else {
          /* flatten in device space with a tight tolerance */
          double dx = fabs(px - s->x[2]) + fabs(py - s->y[2]) + fabs(s->x[0] - px) + fabs(s->y[0] - py) + fabs(s->x[1] - s->x[2]) + fabs(s->y[1] - s->y[2]);
          int k = (int)(sqrt(dx) * 1.5) + 2;
          if (k > 200) k = 200;
          for (int j = 1; j <= k; j++) {
            double t = (double)j / k, u = 1 - t;
            double x = u * u * u * px + 3 * u * u * t * s->x[0] + 3 * u * t * t * s->x[1] + t * t * t * s->x[2];
            double y = u * u * u * py + 3 * u * u * t * s->y[0] + 3 * u * t * t * s->y[1] + t * t * t * s->y[2];
            CATS__EMIT(CAIRO_PATH_LINE_TO, 2); CATS__PT(x, y);
          }
        }
        px = s->x[2]; py = s->y[2];
        break;
      default: CATS__EMIT(CAIRO_PATH_CLOSE_PATH, 1); break;
    }
  }
#undef CATS__EMIT
#undef CATS__PT
  p->data = d;
  p->num_data = (int)n;
  return p;
}
static inline cairo_path_t *cairo_copy_path(cairo_t *cr) { return cats__copy_path(cr, FALSE); }
static inline cairo_path_t *cairo_copy_path_flat(cairo_t *cr) { return cats__copy_path(cr, TRUE); }
static inline void cairo_path_destroy(cairo_path_t *p) { if (p) { g_free(p->data); g_free(p); } }
static inline void cairo_append_path(cairo_t *cr, const cairo_path_t *p)
{
  if (!p || p->status) return;
  for (int i = 0; i < p->num_data;) {
    const cairo_path_data_t *d = p->data + i;
    switch (d->header.type) {
      case CAIRO_PATH_MOVE_TO: cairo_move_to(cr, d[1].point.x, d[1].point.y); break;
      case CAIRO_PATH_LINE_TO: cairo_line_to(cr, d[1].point.x, d[1].point.y); break;
      case CAIRO_PATH_CURVE_TO: cairo_curve_to(cr, d[1].point.x, d[1].point.y, d[2].point.x, d[2].point.y, d[3].point.x, d[3].point.y); break;
      default: cairo_close_path(cr); break;
    }
    i += d->header.length;
  }
}
/* bounding box of the path in user space (control points of curves are included via flattening) */
static inline void cairo_path_extents(cairo_t *cr, double *x1, double *y1, double *x2, double *y2)
{
  cairo_path_t *p = cats__copy_path(cr, TRUE);
  double lx = 0, ly = 0, hx = 0, hy = 0;
  gboolean any = FALSE;
  for (int i = 0; p->data && i < p->num_data;) {
    const cairo_path_data_t *d = p->data + i;
    if (d->header.type == CAIRO_PATH_MOVE_TO || d->header.type == CAIRO_PATH_LINE_TO) {
      double x = d[1].point.x, y = d[1].point.y;
      if (!any) { lx = hx = x; ly = hy = y; any = TRUE; }
      else { if (x < lx) lx = x; if (x > hx) hx = x; if (y < ly) ly = y; if (y > hy) hy = y; }
    }
    i += d->header.length;
  }
  cairo_path_destroy(p);
  *x1 = lx; *y1 = ly; *x2 = hx; *y2 = hy;
}

/* scaled font: glyph indices of the selected face and their advances */
typedef struct { CatsFont *font; double size; } cairo_scaled_font_t;
static inline cairo_scaled_font_t *cairo_get_scaled_font(cairo_t *cr)
{
  static cairo_scaled_font_t sf; /* single-threaded use only, like the rest of this renderer */
  sf.font = cr->g.font ? cr->g.font->font : NULL;
  sf.size = cr->g.fsize;
  return &sf;
}
static inline cairo_status_t cairo_scaled_font_text_to_glyphs(cairo_scaled_font_t *sf, double x, double y, const char *utf8, int len,
                                                              cairo_glyph_t **glyphs, int *n, void *clusters, int *nc, void *flags)
{
  (void)clusters; (void)nc; (void)flags;
  *glyphs = NULL; *n = 0;
  if (!sf->font) return CAIRO_STATUS_NO_MEMORY;
  gsize bytes = len < 0 ? strlen(utf8) : (gsize)len;
  cairo_glyph_t *g = (cairo_glyph_t *)g_malloc(sizeof *g * (bytes + 1));
  int c = 0;
  for (const char *p = utf8; p < utf8 + bytes; p = g_utf8_next_char(p)) {
    unsigned gid = cats_font_gid_unicode(sf->font, g_utf8_get_char(p));
    g[c].index = gid; g[c].x = x; g[c].y = y;
    x += cats_font_advance(sf->font, gid) * sf->size;
    c++;
  }
  *glyphs = g; *n = c;
  return CAIRO_STATUS_SUCCESS;
}
static inline void cairo_glyph_free(cairo_glyph_t *g) { g_free(g); }


#endif /* CATS_CAIRO_H */
