/*
 * bIllust
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * file.c - SVG in and out, PDF, PNG, JPEG, image tracing.  The native format is SVG too: what SVG has no words
 * for goes into data-b-* attributes, layers and artboards are written the way Inkscape does it.
 */
#include "il.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── numbers and path data ─────────────────────────────────────────── */
static int num(const char **s, double *v) {                  /* skips separators; numbers may touch, as in 1.5.5-3 */
  const char *p = *s, *b;
  char t[64];
  int n = 0, dot = 0, dig = 0;
  while (isspace((unsigned char)*p) || *p == ',') p++;
  b = p;
  if (*p == '+' || *p == '-') p++;
  while (isdigit((unsigned char)*p) || (*p == '.' && !dot)) {
    if (*p == '.') dot = 1;
    else dig = 1;
    p++;
  }
  if (!dig) return 0;
  if ((*p == 'e' || *p == 'E') && (isdigit((unsigned char)p[1]) || ((p[1] == '-' || p[1] == '+') && isdigit((unsigned char)p[2])))) {
    p += 2;
    while (isdigit((unsigned char)*p)) p++;
  }
  n = (int)(p - b);
  if (n > 63) n = 63;
  memcpy(t, b, (size_t)n);
  t[n] = 0;
  *v = strtod(t, NULL);
  if (!isfinite(*v) || fabs(*v) > 1e9) *v = 0;
  *s = p;
  return 1;
}
static void out_num(Buf *b, double v) {
  char t[48], *e;
  snprintf(t, sizeof t, "%.4f", v);
  for (e = t + strlen(t) - 1; *e == '0'; e--) *e = 0;
  if (*e == '.') *e = 0;
  buf_str(b, !strcmp(t, "-0") ? "0" : t);
}
static void out_pt(Buf *b, Pt p) {
  out_num(b, p.x);
  buf_add(b, " ", 1);
  out_num(b, p.y);
}
static int same(Pt a, Pt b) {
  return dist(a, b) < 1e-7;
}
void path_write(Buf *b, const Path *p) {
  int i, k;
  Pt q[4];
  for (i = 0; i < p->n; i++) {
    const Sub *s = &p->s[i];
    if (!s->n) continue;
    buf_str(b, i ? " M" : "M");
    out_pt(b, s->a[0].p);
    for (k = 0; k < sub_segs(s); k++) {
      sub_seg(s, k, q);
      if (same(q[0], q[1]) && same(q[2], q[3])) {
        if (s->closed && k == s->n - 1) break;
        buf_str(b, " L");
        out_pt(b, q[3]);
      }
      else {
        buf_str(b, " C");
        out_pt(b, q[1]);
        buf_add(b, " ", 1);
        out_pt(b, q[2]);
        buf_add(b, " ", 1);
        out_pt(b, q[3]);
      }
    }
    if (s->closed) buf_str(b, " Z");
  }
}
static void arc_to(Sub *s, Pt a, double rx, double ry, double rot, int large, int sweep, Pt b) {
  double c = cos(rot * PI / 180), n = sin(rot * PI / 180), x = (a.x - b.x) / 2, y = (a.y - b.y) / 2, x1 = c * x + n * y, y1 = -n * x + c * y, l, k, cx, cy, t0, dt;
  int i, m;
  rx = fabs(rx);
  ry = fabs(ry);
  if (same(a, b)) return;
  if (rx < 1e-9 || ry < 1e-9) {
    sub_add(s, b, b, b, 0);
    return;
  }
  l = x1 * x1 / (rx * rx) + y1 * y1 / (ry * ry);
  if (l > 1) {
    rx *= sqrt(l);
    ry *= sqrt(l);
  }
  k = (rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1) / (rx * rx * y1 * y1 + ry * ry * x1 * x1);
  k = sqrt(MAX(k, 0)) * (large == sweep ? -1 : 1);
  cx = k * rx * y1 / ry;
  cy = -k * ry * x1 / rx;
  t0 = atan2((y1 - cy) / ry, (x1 - cx) / rx);
  dt = atan2((-y1 - cy) / ry, (-x1 - cx) / rx) - t0;
  if (sweep && dt < 0) dt += 2 * PI;
  if (!sweep && dt > 0) dt -= 2 * PI;
  m = (int)ceil(fabs(dt) / (PI / 2) - 1e-9);
  m = MAX(m, 1);
  { Mat e = { c * rx, n * rx, -n * ry, c * ry, c * cx - n * cy + (a.x + b.x) / 2, n * cx + c * cy + (a.y + b.y) / 2 };
    double h = 4. / 3 * tan(dt / m / 4);
    for (i = 0; i < m; i++) {
      double u = t0 + dt * i / m, v = t0 + dt * (i + 1) / m;
      Pt p = i == m - 1 ? b : mat_pt(e, pt(cos(v), sin(v)));
      s->a[s->n - 1].o = mat_pt(e, pt(cos(u) - h * sin(u), sin(u) + h * cos(u)));
      sub_add(s, p, mat_pt(e, pt(cos(v) + h * sin(v), sin(v) - h * cos(v))), p, 0);
    }
  }
}
static void tidy(Path *p) {                                  /* fold the doubled start of closed parts, mark smooth anchors */
  int i, k;
  for (i = p->n - 1; i >= 0; i--) {
    Sub *s = &p->s[i];
    if (s->closed && s->n > 1 && dist(s->a[0].p, s->a[s->n - 1].p) < 1e-6) {
      s->a[0].i = s->a[s->n - 1].i;
      s->n--;
    }
    if (s->n < 1) {
      path_del_sub(p, i);
      continue;
    }
    for (k = 0; k < s->n; k++) {
      Anchor *a = &s->a[k];
      Pt u = sub(a->p, a->i), v = sub(a->o, a->p);
      a->smooth = hypot(u.x, u.y) > 1e-6 && hypot(v.x, v.y) > 1e-6 && dot(unit(u), unit(v)) > .9999;
    }
  }
}
void path_parse(Path *p, const char *s) {
  char c = 0;
  Sub *u = NULL;
  Pt at = {0, 0}, start = {0, 0}, h2 = {0, 0};
  double v[7];
  int i, last = 0;
  for (;;) {
    int rel, n, fresh = 0;
    char C;
    Pt o;
    while (isspace((unsigned char)*s) || *s == ',') s++;
    if (!*s) break;
    if (isalpha((unsigned char)*s)) {
      c = *s++;
      fresh = 1;
    }
    else if (!c || c == 'z' || c == 'Z') break;
    C = (char)toupper((unsigned char)c);
    rel = c != C;
    if (C == 'Z') {
      if (u) u->closed = 1;
      u = NULL;
      at = start;
      last = 'Z';
      continue;
    }
    n = C == 'H' || C == 'V' ? 1 : C == 'M' || C == 'L' || C == 'T' ? 2 : C == 'S' || C == 'Q' ? 4 : C == 'C' ? 6 : C == 'A' ? 7 : 0;
    if (!n) break;
    for (i = 0; i < n; i++) {
      if (C == 'A' && (i == 3 || i == 4)) {
        while (isspace((unsigned char)*s) || *s == ',') s++;
        if (*s != '0' && *s != '1') break;
        v[i] = *s++ - '0';
      }
      else if (!num(&s, &v[i])) break;
    }
    if (i < n) break;
    o = rel ? at : pt(0, 0);
    if (C == 'M' && fresh) {
      at = start = pt(o.x + v[0], o.y + v[1]);
      u = path_sub(p, 0);
      sub_add(u, at, at, at, 0);
      c = rel ? 'l' : 'L';
      last = 'M';
      continue;
    }
    if (!u) {
      u = path_sub(p, 0);
      sub_add(u, at, at, at, 0);
      start = at;
    }
    if (C == 'L' || C == 'H' || C == 'V' || C == 'M') {
      Pt e = C == 'H' ? pt(o.x + v[0], at.y) : C == 'V' ? pt(at.x, o.y + v[0]) : pt(o.x + v[0], o.y + v[1]);
      sub_add(u, e, e, e, 0);
      at = e;
    }
    else if (C == 'C' || C == 'S') {
      Pt a = C == 'C' ? pt(o.x + v[0], o.y + v[1]) : last == 'C' || last == 'S' ? sub(mul(at, 2), h2) : at, b = pt(o.x + v[n - 4], o.y + v[n - 3]), e = pt(o.x + v[n - 2], o.y + v[n - 1]);
      u->a[u->n - 1].o = a;
      sub_add(u, e, b, e, 0);
      h2 = b;
      at = e;
    } else if (C == 'Q' || C == 'T') {
      Pt q = C == 'Q' ? pt(o.x + v[0], o.y + v[1]) : last == 'Q' || last == 'T' ? sub(mul(at, 2), h2) : at, e = pt(o.x + v[n - 2], o.y + v[n - 1]);
      u->a[u->n - 1].o = lerp(at, q, 2. / 3);
      sub_add(u, e, lerp(e, q, 2. / 3), e, 0);
      h2 = q;
      at = e;
    } else if (C == 'A') {
      Pt e = pt(o.x + v[5], o.y + v[6]);
      arc_to(u, at, v[0], v[1], v[2], v[3] != 0, v[4] != 0, e);
      at = e;
    }
    last = C;
  }
  tidy(p);
}

/* ── colors ────────────────────────────────────────────────────────── */
static const char *const color_names = "aliceblue f0f8ff antiquewhite faebd7 aqua 00ffff aquamarine 7fffd4 azure f0ffff beige f5f5dc bisque ffe4c4 black 000000 blanchedalmond ffebcd blue 0000ff blueviolet 8a2be2 brown a52a2a burlywood deb887 cadetblue 5f9ea0 chartreuse 7fff00 chocolate d2691e coral ff7f50 cornflowerblue 6495ed cornsilk fff8dc crimson dc143c cyan 00ffff "
                                       "darkblue 00008b darkcyan 008b8b darkgoldenrod b8860b darkgray a9a9a9 darkgrey a9a9a9 darkgreen 006400 darkkhaki bdb76b darkmagenta 8b008b darkolivegreen 556b2f darkorange ff8c00 darkorchid 9932cc darkred 8b0000 darksalmon e9967a darkseagreen 8fbc8f darkslateblue 483d8b darkslategray 2f4f4f darkslategrey 2f4f4f darkturquoise 00ced1 darkviolet 9400d3 deeppink ff1493 "
                                       "deepskyblue 00bfff dimgray 696969 dimgrey 696969 dodgerblue 1e90ff firebrick b22222 floralwhite fffaf0 forestgreen 228b22 fuchsia ff00ff gainsboro dcdcdc ghostwhite f8f8ff gold ffd700 goldenrod daa520 gray 808080 grey 808080 green 008000 greenyellow adff2f honeydew f0fff0 hotpink ff69b4 indianred cd5c5c indigo 4b0082 ivory fffff0 khaki f0e68c lavender e6e6fa "
                                       "lavenderblush fff0f5 lawngreen 7cfc00 lemonchiffon fffacd lightblue add8e6 lightcoral f08080 lightcyan e0ffff lightgoldenrodyellow fafad2 lightgray d3d3d3 lightgrey d3d3d3 lightgreen 90ee90 lightpink ffb6c1 lightsalmon ffa07a lightseagreen 20b2aa lightskyblue 87cefa lightslategray 778899 lightslategrey 778899 lightsteelblue b0c4de lightyellow ffffe0 lime 00ff00 "
                                       "limegreen 32cd32 linen faf0e6 magenta ff00ff maroon 800000 mediumaquamarine 66cdaa mediumblue 0000cd mediumorchid ba55d3 mediumpurple 9370db mediumseagreen 3cb371 mediumslateblue 7b68ee mediumspringgreen 00fa9a mediumturquoise 48d1cc mediumvioletred c71585 midnightblue 191970 mintcream f5fffa mistyrose ffe4e1 moccasin ffe4b5 navajowhite ffdead navy 000080 "
                                       "oldlace fdf5e6 olive 808000 olivedrab 6b8e23 orange ffa500 orangered ff4500 orchid da70d6 palegoldenrod eee8aa palegreen 98fb98 paleturquoise afeeee palevioletred db7093 papayawhip ffefd5 peachpuff ffdab9 peru cd853f pink ffc0cb plum dda0dd powderblue b0e0e6 purple 800080 rebeccapurple 663399 red ff0000 rosybrown bc8f8f royalblue 4169e1 saddlebrown 8b4513 "
                                       "salmon fa8072 sandybrown f4a460 seagreen 2e8b57 seashell fff5ee sienna a0522d silver c0c0c0 skyblue 87ceeb slateblue 6a5acd slategray 708090 slategrey 708090 snow fffafa springgreen 00ff7f steelblue 4682b4 tan d2b48c teal 008080 thistle d8bfd8 tomato ff6347 turquoise 40e0d0 violet ee82ee wheat f5deb3 white ffffff whitesmoke f5f5f5 yellow ffff00 yellowgreen 9acd32 ";
int parse_color(const char *s, uint32_t *c, float *a) {      /* 0: not a color */
  char t[32];
  int n = 0, i;
  const char *p;
  if (a) *a = 1;
  while (isspace((unsigned char)*s)) s++;
  if (*s == '#') {
    unsigned v;
    while (n < 9 && isxdigit((unsigned char)s[n + 1])) n++;
    if (n != 3 && n != 4 && n != 6 && n != 8) return 0;
    memcpy(t, s + 1, (size_t)n);
    t[n] = 0;
    v = (unsigned)strtoul(t, NULL, 16);
    if (n < 5) {
      unsigned w = 0;
      for (i = n - 1; i >= 0; i--) w = w << 8 | (v >> i * 4 & 15) * 17;
      v = w;
    }
    if (n == 4 || n == 8) {
      if (a) *a = (float)(v & 255) / 255;
      v >>= 8;
    }
    *c = v;
    return 1;
  }
  if (!strncmp(s, "rgb", 3) || !strncmp(s, "hsl", 3)) {
    double v[4] = { 0, 0, 0, 1 };
    int hsl = *s == 'h', pc[4] = {0};
    if (!(p = strchr(s, '('))) return 0;
    p++;
    for (i = 0; i < 4; i++) {
      while (*p == '/' || isspace((unsigned char)*p)) p++;
      if (!num(&p, &v[i])) break;
      if (*p == '%') {
        pc[i] = 1;
        p++;
      }
      else if (!strncmp(p, "deg", 3)) p += 3;
    }
    if (i < 3) return 0;
    if (a) *a = (float)CLAMP(pc[3] ? v[3] / 100 : v[3], 0, 1);
    if (hsl) {
      double h = fmod(fmod(v[0], 360) + 360, 360) / 60, S = CLAMP(v[1] / 100, 0, 1), L = CLAMP(v[2] / 100, 0, 1), C = (1 - fabs(2 * L - 1)) * S, X = C * (1 - fabs(fmod(h, 2) - 1)), m = L - C / 2;
      double q[6][3] = { {C, X, 0}, {X, C, 0}, {0, C, X}, {0, X, C}, {X, 0, C}, {C, 0, X} };
      for (i = 0; i < 3; i++) v[i] = (q[(int)h % 6][i] + m) * 255;
    }
    else for (i = 0; i < 3; i++) if (pc[i]) v[i] *= 2.55;
    for (*c = 0, i = 0; i < 3; i++) *c = *c << 8 | (uint32_t)(CLAMP(v[i], 0, 255) + .5);
    return 1;
  }
  while (n < 30 && isalpha((unsigned char)s[n])) {
    t[n + 1] = (char)tolower((unsigned char)s[n]);
    n++;
  }
  if (!n) return 0;
  if (n == 11 && !strncmp(t + 1, "transparent", 11)) {
    *c = 0;
    if (a) *a = 0;
    return 1;
  }
  t[n + 1] = ' ';
  if (n > 28) return 0;
  for (p = color_names; (p = strstr(p, (t[n + 2 < 32 ? n + 2 : 31] = 0, t + 1))); p++) if ((p == color_names || p[-1] == ' ') && isxdigit((unsigned char)p[n + 1]) && p[n + 7] == ' ') {
      *c = (uint32_t)strtoul(p + n + 1, NULL, 16);
      return 1;
    }
  return 0;
}

/* ── base64 ────────────────────────────────────────────────────────── */
static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
void b64_put(Buf *b, const unsigned char *p, size_t n) {
  size_t i;
  for (i = 0; i < n; i += 3) {
    unsigned v = (unsigned)p[i] << 16 | (i + 1 < n ? (unsigned)p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0u);
    char t[4] = { b64[v >> 18], b64[v >> 12 & 63], i + 1 < n ? b64[v >> 6 & 63] : '=', i + 2 < n ? b64[v & 63] : '=' };
    buf_add(b, t, 4);
  }
}
unsigned char *b64_get(const char *s, size_t *n) {
  unsigned char *o = xalloc(strlen(s) * 3 / 4 + 4);
  unsigned v = 0;
  int k = 0;
  const char *q;
  *n = 0;
  for (; *s && *s != '='; s++) {
    if (!(q = strchr(b64, *s))) continue;
    v = v << 6 | (unsigned)(q - b64);
    if (++k == 4) {
      o[(*n)++] = (unsigned char)(v >> 16);
      o[(*n)++] = (unsigned char)(v >> 8);
      o[(*n)++] = (unsigned char)v;
      v = 0;
      k = 0;
    }
  }
  if (k == 2) o[(*n)++] = (unsigned char)(v >> 4);
  else if (k == 3) {
    o[(*n)++] = (unsigned char)(v >> 10);
    o[(*n)++] = (unsigned char)(v >> 2);
  }
  return o;
}

/* ── writing ───────────────────────────────────────────────────────── */
static void esc(Buf *b, const char *s) {
  for (; *s; s++) if (*s == '<') buf_str(b, "&lt;");
    else if (*s == '>') buf_str(b, "&gt;");
    else if (*s == '&') buf_str(b, "&amp;");
    else if (*s == '"') buf_str(b, "&quot;");
    else if (*s == '\n') buf_str(b, "&#10;");
    else if ((unsigned char)*s >= 32 || *s == '\t') buf_add(b, s, 1);
}
static void out_mat(Buf *b, Mat m) {
  buf_fmt(b, "%.9g %.9g %.9g %.9g %.9g %.9g", m.a, m.b, m.c, m.d, m.e, m.f);
}
typedef struct {
  Doc *d;
  Buf defs, body;
  int plain, ids, sel;
  Rc clip;
  Mat own;
} W;      /* own: the document in the space of the element being written */
static void attr(Buf *b, const char *k, double v) {
  buf_fmt(b, " %s=\"", k);
  out_num(b, v);
  buf_add(b, "\"", 1);
}
static void w_paint(W *w, Buf *b, const char *what, const Paint *p) {
  int i;
  if (p->kind == PT_NONE) buf_fmt(b, " %s=\"none\"", what);
  else if (p->kind == PT_SOLID) buf_fmt(b, " %s=\"#%06x\"", what, p->c);
  else {
    buf_fmt(&w->defs, "<%s id=\"g%d\" gradientUnits=\"userSpaceOnUse\" %s gradientTransform=\"matrix(", p->kind == PT_LINEAR ? "linearGradient" : "radialGradient", ++w->ids, p->kind == PT_LINEAR ? "x1=\"0\" y1=\"0\" x2=\"1\" y2=\"0\"" : "cx=\"0\" cy=\"0\" r=\"1\"");
    out_mat(&w->defs, mat_mul(w->own, p->m));
    buf_str(&w->defs, ")\">");
    for (i = 0; i < p->n; i++) {
      buf_fmt(&w->defs, "<stop offset=\"%.5g\" stop-color=\"#%06x\"", p->s[i].t, p->s[i].c);
      if (p->s[i].a < 1) buf_fmt(&w->defs, " stop-opacity=\"%.4g\"", p->s[i].a);
      buf_str(&w->defs, "/>");
    }
    buf_fmt(&w->defs, "</%s>\n", p->kind == PT_LINEAR ? "linearGradient" : "radialGradient");
    buf_fmt(b, " %s=\"url(#g%d)\"", what, w->ids);
  }
}
static void w_stroke(W *w, Buf *b, const Stroke *s) {
  static const char *const caps[] = { "butt", "round", "square" }, *const joins[] = { "miter", "round", "bevel" };
  int i;
  if (!s->p.kind) return;
  w_paint(w, b, "stroke", &s->p);
  attr(b, "stroke-width", s->w * mat_size(w->own));
  if (s->cap) buf_fmt(b, " stroke-linecap=\"%s\"", caps[s->cap]);
  if (s->join) buf_fmt(b, " stroke-linejoin=\"%s\"", joins[s->join]);
  else attr(b, "stroke-miterlimit", s->miter);
  if (s->ndash) {
    buf_str(b, " stroke-dasharray=\"");
    for (i = 0; i < s->ndash; i++) {
      if (i) buf_add(b, " ", 1);
      out_num(b, s->dash[i] * mat_size(w->own));
    }
    buf_add(b, "\"", 1);
  }
  if (!w->plain && s->align) buf_fmt(b, " data-b-align=\"%d\"", s->align);
  if (!w->plain && (s->a0 || s->a1)) buf_fmt(b, " data-b-arrows=\"%d %d\"", s->a0, s->a1);
}
static void w_common(W *w, Buf *b, int i) {                  /* opacity, blending, effects, name */
  const Node *v = &w->d->s.v[i];
  const Obj *o = v->o;
  const Fx *f = o->fx;
  int k;
  if (*o->name && o->kind != O_LAYER) {
    buf_str(b, " data-name=\"");
    esc(b, o->name);
    buf_add(b, "\"", 1);
  }
  if (o->op < 1) buf_fmt(b, " opacity=\"%.4g\"", o->op);
  if (o->mode) buf_fmt(b, " style=\"mix-blend-mode:%s\"", blend_info[o->mode].css);
  if (v->hide) buf_str(b, " display=\"none\"");
  if (v->lock && !w->plain) buf_str(b, " sodipodi:insensitive=\"true\"");
  if (f[0].on || f[1].on || f[2].on) {
    Rc r = rc_xform(w->own, rc_grow(node_bounds(w->d, i, 1), 2));
    double z = mat_size(w->own);
    Pt mv = sub(mat_pt(w->own, pt(f[0].dx, f[0].dy)), mat_pt(w->own, pt(0, 0)));
    const char *src = "SourceGraphic";
    Buf *q = &w->defs;
    buf_fmt(q, "<filter id=\"f%d\" filterUnits=\"userSpaceOnUse\" x=\"%.6g\" y=\"%.6g\" width=\"%.6g\" height=\"%.6g\" color-interpolation-filters=\"sRGB\"", ++w->ids, r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
    if (!w->plain) {
      buf_str(q, " data-b-fx=\"");
      for (k = 0; k < FX_COUNT; k++) buf_fmt(q, "%s%d %u %.6g %.6g %.6g %.6g", k ? " " : "", f[k].on, f[k].c, f[k].op, f[k].dx, f[k].dy, f[k].r);
      buf_add(q, "\"", 1);
    }
    buf_str(q, ">");
    if (f[FX_BLUR].on) {
      buf_fmt(q, "<feGaussianBlur in=\"SourceGraphic\" stdDeviation=\"%.6g\" result=\"b\"/>", f[FX_BLUR].r / 2 * z);
      src = "b";
    }
    for (k = 0; k < 2; k++) if (f[k].on) buf_fmt(q, "<feGaussianBlur in=\"%s\" stdDeviation=\"%.6g\"/><feOffset dx=\"%.6g\" dy=\"%.6g\" result=\"o%d\"/>%s<feFlood flood-color=\"#%06x\" flood-opacity=\"%.4g\"/><feComposite operator=\"in\" in2=\"o%d\" result=\"e%d\"/>", src, f[k].r / 2 * z, k ? 0. : mv.x, k ? 0. : mv.y, k, k ? "<feComponentTransfer in=\"o1\" result=\"o1\"><feFuncA type=\"linear\" slope=\"2\"/></feComponentTransfer>" : "", f[k].c, f[k].op, k, k);
    buf_str(q, "<feMerge>");
    for (k = 0; k < 2; k++) if (f[k].on) buf_fmt(q, "<feMergeNode in=\"e%d\"/>", k);
    buf_fmt(q, "<feMergeNode in=\"%s\"/></feMerge></filter>\n", src);
    buf_fmt(b, " filter=\"url(#f%d)\"", w->ids);
  }
}
static void w_d(Buf *b, const Path *p) {
  buf_str(b, " d=\"");
  path_write(b, p);
  buf_add(b, "\"", 1);
}
static void w_text(W *w, Buf *b, int i, const Obj *o) {
  const Text *t = &o->t;
  TLay l;
  int k, line = -1;
  static const char *const anchor[] = { "start", "middle", "end", "start" };
  if (t->mode == TX_PATH) {
    buf_fmt(&w->defs, "<path id=\"p%d\"", ++w->ids);
    w_d(&w->defs, &o->path);
    buf_str(&w->defs, "/>\n");
  }
  k = w->ids;
  buf_str(b, "<text xml:space=\"preserve\" font-family=\"'");
  esc(b, t->font);
  buf_str(b, "', sans-serif\"");
  attr(b, "font-size", t->size);
  if (t->bold) buf_str(b, " font-weight=\"bold\"");
  if (t->italic) buf_str(b, " font-style=\"italic\"");
  if (t->track != 0) attr(b, "letter-spacing", t->track * t->size / 1000);
  if (t->vert) buf_str(b, " writing-mode=\"vertical-rl\"");
  if (t->mode == TX_POINT && t->align) buf_fmt(b, " text-anchor=\"%s\"", anchor[t->align]);
  if (t->mode != TX_PATH) {
    buf_str(b, " transform=\"matrix(");
    out_mat(b, t->m);
    buf_str(b, ")\"");
  }
  buf_fmt(b, " data-b-tx=\"%d %d %d %.9g %.9g %.9g %.9g %.9g\" data-b-text=\"", t->mode, t->align, t->vert, t->w, t->h, t->lead, t->track, t->start);
  esc(b, t->s ? t->s : "");
  buf_add(b, "\"", 1);
  if (t->mode == TX_PATH) {
    buf_str(b, " data-b-path=\"");
    path_write(b, &o->path);
    buf_add(b, "\"", 1);
  }
  if (t->mode != TX_PATH) w->own = mat_inv(t->m);
  w_paint(w, b, "fill", &o->fill);
  w_stroke(w, b, &o->st);
  w_common(w, b, i);
  w->own = MAT_ID;
  buf_add(b, ">", 1);
  if (t->mode == TX_PATH) {
    buf_fmt(b, "<textPath href=\"#p%d\" startOffset=\"%.4g%%\">", k, t->start * 100);
    esc(b, t->s ? t->s : "");
    buf_str(b, "</textPath></text>\n");
    return;
  }
  l = text_layout(t, &o->path);
  for (k = 0; k < l.n; k++) {
    const TGlyph *g = &l.g[k];
    char c[8];
    if (!g->cp || g->cp == '\n') continue;
    if (g->line != line) {
      double x = g->x;
      if (line >= 0) buf_str(b, "</tspan>");
      if (t->mode == TX_POINT && t->align && !t->vert) x = 0;
      buf_str(b, "<tspan");
      attr(b, "x", x);
      attr(b, "y", t->vert ? g->y : g->y);
      buf_add(b, ">", 1);
      line = g->line;
    }
    c[u8_put(c, g->cp)] = 0;
    esc(b, c);
  }
  if (line >= 0) buf_str(b, "</tspan>");
  buf_str(b, "</text>\n");
  free(l.g);
}
static void w_node(W *w, Buf *b, int i) {
  Node *v = &w->d->s.v[i];
  Obj *o = v->o;
  int j, e, c;
  if (w->plain && v->hide) return;
  if (rc_ok(w->clip) && o->kind != O_LAYER && !rc_hit(node_bounds(w->d, i, 1), w->clip)) return;
  if (o->kind <= O_GROUP) {
    c = node_clip(w->d, i);
    buf_str(b, "<g");
    if (o->kind == O_LAYER) {
      buf_str(b, " inkscape:groupmode=\"layer\" inkscape:label=\"");
      esc(b, o->name);
      buf_add(b, "\"", 1);
    }
    w_common(w, b, i);
    if (c >= 0) {
      Obj *k = w->d->s.v[c].o;
      buf_fmt(&w->defs, "<clipPath id=\"c%d\"><path", ++w->ids);
      w_d(&w->defs, obj_outline(k));
      buf_fmt(&w->defs, "%s/></clipPath>\n", k->evenodd ? " clip-rule=\"evenodd\"" : "");
      buf_fmt(b, " clip-path=\"url(#c%d)\"", w->ids);
    }
    buf_str(b, ">\n");
    for (e = node_end(w->d, i), j = i + 1; j < e; j = node_end(w->d, j)) if (j != c) w_node(w, b, j);
    buf_str(b, "</g>\n");
    return;
  }
  if (o->kind == O_IMAGE) {
    Image *im = o->im;
    buf_fmt(b, "<image width=\"%d\" height=\"%d\" preserveAspectRatio=\"none\" transform=\"matrix(", im->w, im->h);
    out_mat(b, o->m);
    buf_str(b, ")\"");
    w->own = mat_inv(o->m);
    w_common(w, b, i);
    w->own = MAT_ID;
    if (im->file) {
      buf_fmt(b, " href=\"data:image/%s;base64,", im->file[0] == 0xFF ? "jpeg" : "png");
      b64_put(b, im->file, im->len);
    }
    else {
      Buf p = {0};
      png_put(&p, im->px, im->w, im->h);
      buf_str(b, " href=\"data:image/png;base64,");
      b64_put(b, (unsigned char *)p.p, p.n);
      free(p.p);
    }
    buf_str(b, "\"/>\n");
    return;
  }
  if (o->kind == O_TEXT && !w->plain) {
    w_text(w, b, i, o);
    return;
  }
  if (w->plain && o->st.p.kind && (o->st.align || o->st.a0 || o->st.a1)) {              /* other programs do not know these: write the area */
    Path s = stroke_outline(o);
    buf_str(b, "<g");
    w_common(w, b, i);
    buf_str(b, ">");
    if (o->fill.kind) {
      buf_str(b, "<path");
      w_d(b, obj_outline(o));
      w_paint(w, b, "fill", &o->fill);
      buf_str(b, "/>");
    }
    buf_str(b, "<path");
    w_d(b, &s);
    w_paint(w, b, "fill", &o->st.p);
    buf_str(b, "/></g>\n");
    path_free(&s);
    return;
  }
  buf_str(b, "<path");
  w_d(b, obj_outline(o));
  w_paint(w, b, "fill", &o->fill);
  if (o->evenodd) buf_str(b, " fill-rule=\"evenodd\"");
  w_stroke(w, b, &o->st);
  if (o->live && !w->plain) {
    buf_fmt(b, " data-b-live=\"%d %.9g %.9g %.9g %.9g ", o->live, o->lp[0], o->lp[1], o->lp[2], o->lp[3]);
    out_mat(b, o->lm);
    buf_add(b, "\"", 1);
  }
  w_common(w, b, i);
  buf_str(b, "/>\n");
}
static char *w_doc(Doc *d, int plain, int board, int sel, size_t *n) {
  W w;
  Buf o = {0};
  int i;
  Rc v = d->s.b[MAX(board, 0) < d->s.nb ? MAX(board, 0) : 0].r;
  memset(&w, 0, sizeof w);
  w.d = d;
  w.plain = plain;
  w.clip = RC_NONE;
  w.own = MAT_ID;
  if (sel) v = sel_bounds(d, 1);
  else if (plain && board >= 0) w.clip = v;
  buf_str(&w.body, "");
  if (sel) {
    for (i = sel_first(d); i >= 0; i = sel_next(d, i)) w_node(&w, &w.body, i);
  }
  else for (i = 0; i < d->s.n; i = node_end(d, i)) w_node(&w, &w.body, i);
  buf_str(&o, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:inkscape=\"http://www.inkscape.org/namespaces/inkscape\" xmlns:sodipodi=\"http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd\"");
  buf_str(&o, " width=\"");
  out_num(&o, v.x1 - v.x0);
  buf_str(&o, "pt\" height=\"");
  out_num(&o, v.y1 - v.y0);
  buf_str(&o, "pt\" viewBox=\"");
  out_num(&o, v.x0);
  buf_add(&o, " ", 1);
  out_num(&o, v.y0);
  buf_add(&o, " ", 1);
  out_num(&o, v.x1 - v.x0);
  buf_add(&o, " ", 1);
  out_num(&o, v.y1 - v.y0);
  buf_str(&o, "\">\n");
  if (!plain && !sel) {
    buf_str(&o, "<sodipodi:namedview>");
    for (i = 0; i < d->s.nb; i++) {
      const Board *b = &d->s.b[i];
      buf_str(&o, "<inkscape:page");
      attr(&o, "x", b->r.x0);
      attr(&o, "y", b->r.y0);
      attr(&o, "width", b->r.x1 - b->r.x0);
      attr(&o, "height", b->r.y1 - b->r.y0);
      buf_str(&o, " inkscape:label=\"");
      esc(&o, b->name);
      buf_str(&o, "\"/>");
    }
    buf_str(&o, "</sodipodi:namedview>\n");
  }
  if (w.defs.n) {
    buf_str(&o, "<defs>\n");
    buf_add(&o, w.defs.p, w.defs.n);
    buf_str(&o, "</defs>\n");
  }
  buf_add(&o, w.body.p, w.body.n);
  buf_str(&o, "</svg>\n");
  free(w.defs.p);
  free(w.body.p);
  *n = o.n;
  return o.p;
}
char *svg_write(Doc *d, int how, int board, size_t *n) {
  return w_doc(d, how == SVG_PLAIN, board, 0, n);
}
char *svg_clip(Doc *d, size_t *n) {
  return w_doc(d, 0, 0, 1, n);
}

/* ── XML ───────────────────────────────────────────────────────────── */
typedef struct El {
  char *tag, *text;
  char **a;
  int na, busy;
  struct El *kid, *last, *next, *up;
} El;      /* a: name, value, name, ...; tag NULL: text */
static char *cut(const char *a, const char *b) {
  char *p = xalloc((size_t)(b - a) + 1);
  memcpy(p, a, (size_t)(b - a));
  return p;
}
static char *unesc(const char *a, const char *b) {
  char *o = xalloc((size_t)(b - a) + 1), *p = o;
  const char *e;
  while (a < b) {
    if (*a == '&' && (e = memchr(a, ';', (size_t)MIN(b - a, 12)))) {
      uint32_t c = 0;
      if (a[1] == '#') c = (uint32_t)(a[2] == 'x' ? strtoul(a + 3, NULL, 16) : strtoul(a + 2, NULL, 10));
      else if (!strncmp(a, "&lt;", 4)) c = '<';
      else if (!strncmp(a, "&gt;", 4)) c = '>';
      else if (!strncmp(a, "&amp;", 5)) c = '&';
      else if (!strncmp(a, "&quot;", 6)) c = '"';
      else if (!strncmp(a, "&apos;", 6)) c = '\'';
      if (c && c < 0x110000) {
        if (c < 0x10000 || e - a > 6) p += u8_put(p, c);
        a = e + 1;
        continue;
      }
    }
    if (*a != '\r') *p++ = *a;
    a++;
  }
  return o;
}
static El *el_new(El *up) {
  El *e = xalloc(sizeof *e);
  e->up = up;
  if (up) {
    if (up->last) up->last->next = e;
    else up->kid = e;
    up->last = e;
  }
  return e;
}
static void el_free(El *e) {
  while (e) {
    El *n = e->next;
    int i;
    el_free(e->kid);
    for (i = 0; i < e->na * 2; i++) free(e->a[i]);
    free(e->a);
    free(e->tag);
    free(e->text);
    free(e);
    e = n;
  }
}
static int name_ch(int c) {
  return isalnum(c) || c == '_' || c == '-' || c == ':' || c == '.' || c >= 0x80;
}
static El *xml(const char *s, const char *end) {
  El *root = el_new(NULL), *at = root;
  int depth = 0;
  const char *p = s, *q;
  while (p < end) {
    if (*p != '<') {
      for (q = p; q < end && *q != '<'; q++) {} {
        El *t = el_new(at);
        t->text = unesc(p, q);
      }
      p = q;
      continue;
    }
    if (end - p > 3 && !strncmp(p, "<!--", 4)) {
      q = strstr(p + 4, "-->");
      p = q ? q + 3 : end;
      continue;
    }
    if (end - p > 8 && !strncmp(p, "<![CDATA[", 9)) {
      q = strstr(p + 9, "]]>");
      if (!q) q = end;
      {
        El *t = el_new(at);
        t->text = cut(p + 9, q);
      }
      p = q < end ? q + 3 : end;
      continue;
    }
    if (p[1] == '!' || p[1] == '?') {
      int br = 0;
      for (; p < end && (*p != '>' || br > 0); p++) {
        if (*p == '[') br++;
        else if (*p == ']') br--;
      }
      p++;
      continue;
    }
    if (p[1] == '/') {
      for (q = p + 2; q < end && name_ch((unsigned char)*q); q++) {} {
        El *u = at;
        while (u != root && (strlen(u->tag) != (size_t)(q - p - 2) || strncmp(u->tag, p + 2, (size_t)(q - p - 2)))) u = u->up;
        if (u != root) {
          while (at != u) {
            at = at->up;
            depth--;
          }
          at = u->up;
          depth--;
        }
      }
      while (q < end && *q != '>') q++;
      p = q + 1;
      continue;
    }
    for (q = ++p; q < end && name_ch((unsigned char)*q); q++) {}
    if (q == p) continue;
    { El *e = el_new(at);
      int self = 0;
      const char *t;
      e->tag = cut(p, q);
      if (!strncmp(e->tag, "svg:", 4)) memmove(e->tag, e->tag + 4, strlen(e->tag) - 3);
      for (p = q; p < end && *p != '>'; ) {
        if (*p == '/') {
          self = 1;
          p++;
          continue;
        }
        if (!name_ch((unsigned char)*p)) {
          p++;
          continue;
        }
        for (q = p; q < end && name_ch((unsigned char)*q); q++) {}
        for (t = q; t < end && isspace((unsigned char)*t); t++) {}
        e->a = xrealloc(e->a, sizeof(char *) * (size_t)(e->na * 2 + 2));
        e->a[e->na * 2] = cut(p, q);
        self = 0;
        if (t < end && *t == '=') {
          char k;
          for (t++; t < end && isspace((unsigned char)*t); t++) {} k = t < end ? *t : 0;
          if (k == '"' || k == '\'') {
            for (q = ++t; q < end && *q != k; q++) {}
          } else {
            k = 0;
            for (q = t; q < end && !isspace((unsigned char)*q) && *q != '>'; q++) {}
          } e->a[e->na * 2 + 1] = unesc(t, q);
          p = q + (k && q < end);
        }
        else {
          e->a[e->na * 2 + 1] = xstrdup("");
          p = q;
        }
        e->na++;
      }
      p++;
      if (!self) {
        if (++depth > 400) break;
        at = e;
      }
    }
  }
  return root;
}
static const char *get(const El *e, const char *k) {
  int i;
  for (i = 0; i < e->na; i++) if (!strcmp(e->a[i * 2], k)) return e->a[i * 2 + 1];
  return NULL;
}
static const char *href(const El *e) {
  const char *h = get(e, "href");
  return h ? h : get(e, "xlink:href");
}
static El *find_id(El *e, const char *id, size_t n) {
  El *r;
  const char *s;
  for (; e; e = e->next) {
    if (e->tag && (s = get(e, "id")) && strlen(s) == n && !strncmp(s, id, n)) return e;
    if (e->kid && (r = find_id(e->kid, id, n))) return r;
  }
  return NULL;
}

/* ── reading ───────────────────────────────────────────────────────── */
typedef struct {
  char *sel, *decl;
} Rule;
typedef struct {
  Doc *d;
  El *root, *clipped;
  Rule *r;
  int nr, depth;
  double z;
} R;     /* clipped: its clip is being taken care of; z: scale */
typedef struct {
  char fill[80], stroke[80], font[64], dash[160];
  double fo, so, w, miter, size, track;
  int cap, join, eo, bold, italic, anchor, vert, hidden;
  uint32_t cur;
} St;
static void lose(Doc *d, const char *what) {
  if (!strstr(d->lost, what) && strlen(d->lost) + strlen(what) + 4 < sizeof d->lost) {
    if (*d->lost) strcat(d->lost, "、");
    strcat(d->lost, what);
  }
}
static int decl_get(const char *s, const char *k, char *o, size_t cap) {     /* the last one wins */
  size_t n = strlen(k);
  int hit = 0;
  while (*s) {
    const char *e = s, *c;
    int par = 0;
    while (isspace((unsigned char)*s)) s++;
    for (e = s; *e && (*e != ';' || par); e++) {
      if (*e == '(') par++;
      else if (*e == ')') par--;
    }
    c = memchr(s, ':', (size_t)(e - s));
    if (c) {
      const char *z = c;
      while (z > s && isspace((unsigned char)z[-1])) z--;
      if ((size_t)(z - s) == n && !strncmp(s, k, n)) {
        const char *v = c + 1, *w = e, *im;
        while (v < w && isspace((unsigned char)*v)) v++;
        while (w > v && isspace((unsigned char)w[-1])) w--;
        for (im = v; im < w; im++) if (*im == '!') {
            w = im;
            break;
          }
        snprintf(o, cap, "%.*s", (int)(w - v), v);
        hit = 1;
      }
    }
    s = *e ? e + 1 : e;
  }
  return hit;
}
static int has_class(const El *e, const char *c, size_t n) {
  const char *s = get(e, "class");
  while (s && *s) {
    size_t k;
    while (isspace((unsigned char)*s)) s++;
    k = strcspn(s, " \t\n");
    if (k == n && !strncmp(s, c, n)) return 1;
    s += k;
  }
  return 0;
}
static int matches(const El *e, const char *s) {             /* one compound: tag.class#id */
  size_t n = strcspn(s, ".#:[");
  if (strpbrk(s, " >+~:[")) return 0;
  if (n && !(n == 1 && *s == '*') && (strlen(e->tag) != n || strncmp(e->tag, s, n))) return 0;
  for (s += n; *s; s += n) {
    char k = *s++;
    n = strcspn(s, ".#");
    if (k == '.' ? !has_class(e, s, n) : !(get(e, "id") && strlen(get(e, "id")) == n && !strncmp(get(e, "id"), s, n))) return 0;
  }
  return 1;
}
static int prop(const R *r, const El *e, const char *k, char *o, size_t cap) {
  const char *s = get(e, "style");
  int i, hit = 0, best = -1;
  if (s && decl_get(s, k, o, cap)) return 1;
  for (i = 0; i < r->nr; i++) if (matches(e, r->r[i].sel)) {
      int w = strchr(r->r[i].sel, '#') ? 2 : strchr(r->r[i].sel, '.') ? 1 : 0;
      if (w >= best && decl_get(r->r[i].decl, k, o, cap)) {
        best = w;
        hit = 1;
      }
    }
  if (hit) return 1;
  if ((s = get(e, k))) {
    snprintf(o, cap, "%s", s);
    return 1;
  }
  return 0;
}
static double unit_of(const char *u, double pc) {
  return !strncmp(u, "mm", 2) ? 72 / 25.4 : !strncmp(u, "cm", 2) ? 72 / 2.54 : !strncmp(u, "in", 2) ? 72 : !strncmp(u, "pc", 2) ? 12 : *u == '%' ? pc / 100 : !strncmp(u, "em", 2) || !strncmp(u, "rem", 3) ? 16 : 1;
}
static double len(const char *s, double pc, double def) {
  double v;
  if (!s || !num(&s, &v)) return def;
  return v * unit_of(s, pc);
}
static double lattr(const El *e, const char *k, double pc, double def) {
  return len(get(e, k), pc, def);
}
static Mat parse_xform(const char *s) {
  Mat m = MAT_ID;
  if (!s) return m;
  while (*s) {
    char f[16];
    int n = 0, k = 0;
    double v[6] = {0};
    Mat t = MAT_ID;
    while (*s && !isalpha((unsigned char)*s)) s++;
    while (isalpha((unsigned char)*s) && n < 15) f[n++] = *s++;
    f[n] = 0;
    while (*s && *s != '(') s++;
    if (!*s) break;
    for (s++; k < 6 && num(&s, &v[k]); k++) {}
    while (*s && *s != ')') s++;
    if (!strcmp(f, "matrix") && k == 6) t = (Mat) {
      v[0], v[1], v[2], v[3], v[4], v[5]
    };
    else if (!strcmp(f, "translate")) t = mat_move(v[0], v[1]);
    else if (!strcmp(f, "scale")) t = mat_scale(v[0], k > 1 ? v[1] : v[0], pt(0, 0));
    else if (!strcmp(f, "rotate")) t = mat_rot(v[0], pt(v[1], v[2]));
    else if (!strcmp(f, "skewX")) t.c = tan(v[0] * PI / 180);
    else if (!strcmp(f, "skewY")) t.b = tan(v[0] * PI / 180);
    m = mat_mul(m, t);
  }
  return m;
}
static void inherit(R *r, const El *e, St *s) {
  char t[256];
  float a;
  const char *p;
  double v;
  if (prop(r, e, "color", t, sizeof t)) parse_color(t, &s->cur, NULL);
  if (prop(r, e, "fill", t, sizeof t) && strcmp(t, "inherit")) {
    snprintf(s->fill, sizeof s->fill, "%.79s", t);
  }
  if (prop(r, e, "stroke", t, sizeof t) && strcmp(t, "inherit")) snprintf(s->stroke, sizeof s->stroke, "%.79s", t);
  if (prop(r, e, "fill-opacity", t, sizeof t)) s->fo = CLAMP(len(t, 1, 1), 0, 1);
  if (prop(r, e, "stroke-opacity", t, sizeof t)) s->so = CLAMP(len(t, 1, 1), 0, 1);
  if (prop(r, e, "stroke-width", t, sizeof t)) s->w = len(t, 100, 1);
  if (prop(r, e, "stroke-miterlimit", t, sizeof t)) s->miter = len(t, 1, 4);
  if (prop(r, e, "stroke-linecap", t, sizeof t)) s->cap = !strcmp(t, "round") ? CAP_ROUND : !strcmp(t, "square") ? CAP_SQUARE : CAP_BUTT;
  if (prop(r, e, "stroke-linejoin", t, sizeof t)) s->join = !strcmp(t, "round") ? JOIN_ROUND : !strcmp(t, "bevel") ? JOIN_BEVEL : JOIN_MITER;
  if (prop(r, e, "stroke-dasharray", t, sizeof t)) snprintf(s->dash, sizeof s->dash, "%.159s", t);
  if (prop(r, e, !strcmp(e->tag, "clipPath") ? "clip-rule" : "fill-rule", t, sizeof t)) s->eo = !strcmp(t, "evenodd");
  if (prop(r, e, "font-family", t, sizeof t)) {
    for (p = t; *p == '\'' || *p == '"' || *p == ' '; p++) {} snprintf(s->font, sizeof s->font, "%.*s", (int)MIN(strcspn(p, "'\","), 63), p);
  }
  if (prop(r, e, "font-size", t, sizeof t)) {
    p = t;
    if (num(&p, &v)) s->size = *p == '%' ? s->size * v / 100 : !strncmp(p, "em", 2) ? s->size * v : v * unit_of(p, 1);
  }
  if (prop(r, e, "font-weight", t, sizeof t)) s->bold = !strncmp(t, "bold", 4) || atoi(t) >= 600;
  if (prop(r, e, "font-style", t, sizeof t)) s->italic = !strcmp(t, "italic") || !strcmp(t, "oblique");
  if (prop(r, e, "text-anchor", t, sizeof t)) s->anchor = !strcmp(t, "middle") ? 1 : !strcmp(t, "end") ? 2 : 0;
  if (prop(r, e, "letter-spacing", t, sizeof t)) s->track = !strcmp(t, "normal") ? 0 : strstr(t, "em") ? atof(t) * s->size : len(t, 1, 0);
  if (prop(r, e, "writing-mode", t, sizeof t)) s->vert = !strncmp(t, "vertical", 8) || !strncmp(t, "tb", 2);
  if (prop(r, e, "visibility", t, sizeof t)) s->hidden = !strcmp(t, "hidden") || !strcmp(t, "collapse");
  (void)a;
}
static El *ref(R *r, const char *u) {
  const char *a = strchr(u, '#'), *e;
  if (!a) return NULL;
  a++;
  e = a + strcspn(a, ")'\"");
  return find_id(r->root->kid, a, (size_t)(e - a));
}
static void see_through(Paint *p, double a) {                /* a solid color of less than full opacity */
  int i;
  if (a >= 1) return;
  if (p->kind == PT_SOLID) {
    p->kind = PT_LINEAR;
    p->n = 2;
    p->s[0] = (Stop) {
      0, 1, p->c
    };
    p->s[1] = (Stop) {
      1, 1, p->c
    };
    p->m = MAT_ID;
  }
  for (i = 0; i < p->n; i++) p->s[i].a *= (float)a;
}
static Paint paint_of(R *r, const char *v, const St *s, Rc bb, Mat ctm, double *op) {
  Paint p;
  El *g, *h;
  const char *k;
  float a = 1;
  int i, lin, hops;
  memset(&p, 0, sizeof p);
  if (!strncmp(v, "none", 4)) return p;
  if (!strncmp(v, "url", 3)) {
    const El *at[8];
    int n = 0;
    const char *units = NULL, *gt = NULL, *q[6] = {0};
    static const char *const ln[] = { "x1", "y1", "x2", "y2" }, *const rn[] = { "cx", "cy", "r" };
    double c[4];
    int box;
    Mat m, B;
    if (!(g = ref(r, v)) || (strcmp(g->tag, "linearGradient") && strcmp(g->tag, "radialGradient"))) {
      if (g && !strcmp(g->tag, "pattern")) lose(r->d, "パターン");
      k = strchr(v, ')');
      if (k) for (k++; *k == ' '; k++) {}
      if (k && *k && strncmp(k, "none", 4) && parse_color(k, &p.c, &a)) p.kind = PT_SOLID;
      else if (g) {
        p.kind = PT_SOLID;
        p.c = 0x999999;
      }
      return p;
    }
    lin = !strcmp(g->tag, "linearGradient");
    for (h = g, hops = 0; h && hops < 8; hops++) {
      at[n++] = h;
      k = href(h);
      h = k ? ref(r, k) : NULL;
    }
    for (i = 0; i < n; i++) {
      int j;
      if (!units) units = get(at[i], "gradientUnits");
      if (!gt) gt = get(at[i], "gradientTransform");
      for (j = 0; j < (lin ? 4 : 3); j++) if (!q[j]) q[j] = get(at[i], lin ? ln[j] : rn[j]);
    }
    box = !units || strcmp(units, "userSpaceOnUse");
    if (lin) for (i = 0; i < 4; i++) c[i] = len(q[i], box ? 1 : i & 1 ? bb.y1 - bb.y0 : bb.x1 - bb.x0, i == 2 ? (box ? 1 : bb.x1 - bb.x0) : 0);
    else for (i = 0; i < 3; i++) c[i] = len(q[i], 1, .5);
    m = lin ? (Mat) {
      c[2] - c[0], c[3] - c[1], -(c[3] - c[1]), c[2] - c[0], c[0], c[1]
} : (Mat) {
      c[2], 0, 0, c[2], c[0], c[1]
    };
    B = box && rc_ok(bb) ? (Mat) {
      bb.x1 - bb.x0, 0, 0, bb.y1 - bb.y0, bb.x0, bb.y0
} : MAT_ID;
    p.m = mat_mul(ctm, mat_mul(B, mat_mul(parse_xform(gt), m)));
    p.kind = lin ? PT_LINEAR : PT_RADIAL;
    for (i = 0; i < n && !p.n; i++) for (h = at[i]->kid; h; h = h->next) if (h->tag && !strcmp(h->tag, "stop")) {
          char t[80];
          Stop z = { 0, 1, 0 };
          z.t = (float)CLAMP(lattr(h, "offset", 1, 0), 0, 1);
          if (p.n && z.t < p.s[p.n - 1].t) z.t = p.s[p.n - 1].t;
          if (prop(r, h, "stop-color", t, sizeof t)) {
            if (!strcmp(t, "currentColor")) z.c = s->cur;
            else parse_color(t, &z.c, &z.a);
          }
          if (prop(r, h, "stop-opacity", t, sizeof t)) z.a *= (float)CLAMP(len(t, 1, 1), 0, 1);
          if (p.n < STOPS) p.s[p.n++] = z;
          else p.s[STOPS - 1] = z;
        }
    if (!p.n) p.kind = PT_NONE;
    else if (p.n == 1) {
      p.kind = PT_SOLID;
      p.c = p.s[0].c;
      a = p.s[0].a;
    }
  } else if (!strcmp(v, "currentColor") || !strcmp(v, "context-fill")) {
    p.kind = PT_SOLID;
    p.c = s->cur;
  }
  else {
    p.kind = PT_SOLID;
    if (!parse_color(v, &p.c, &a)) p.c = 0;
  }
  *op *= a;
  return p;
}
static void dress(R *r, Obj *o, const St *s, Mat ctm, Rc bb, const El *e) {
  double fa = s->fo, sa = s->so, z = mat_size(ctm);
  const char *p;
  double v;
  int i;
  o->fill = paint_of(r, s->fill, s, bb, ctm, &fa);
  o->st.p = paint_of(r, s->stroke, s, bb, ctm, &sa);
  if (fa <= 0) o->fill.kind = PT_NONE;
  if (sa <= 0 || s->w <= 0) o->st.p.kind = PT_NONE;
  o->st.w = s->w * z;
  o->st.miter = s->miter;
  o->st.cap = s->cap;
  o->st.join = s->join;
  o->evenodd = s->eo;
  if (strncmp(s->dash, "none", 4)) for (p = s->dash; o->st.ndash < 6 && num(&p, &v); ) {
      p += strspn(p, "px%");
      o->st.dash[o->st.ndash++] = MAX(v, 0) * z;
    }
  if (o->st.ndash & 1 && o->st.ndash <= 3) {
    for (i = 0; i < o->st.ndash; i++) o->st.dash[o->st.ndash + i] = o->st.dash[i];
    o->st.ndash *= 2;
  }
  if ((p = get(e, "data-b-align"))) o->st.align = CLAMP(atoi(p), 0, 2);
  if ((p = get(e, "data-b-arrows")) && sscanf(p, "%d %d", &o->st.a0, &o->st.a1) == 2) {
    o->st.a0 = CLAMP(o->st.a0, 0, ARR_COUNT - 1);
    o->st.a1 = CLAMP(o->st.a1, 0, ARR_COUNT - 1);
  }
  if (!o->st.p.kind) o->op *= fa;
  else if (!o->fill.kind) o->op *= sa;
  else {
    see_through(&o->fill, fa);
    see_through(&o->st.p, sa);
  }
}
static int put_node(R *r, int dep, Obj *o) {
  return node_insert(r->d, r->d->s.n, dep, o);
}
static void effects(R *r, El *e, Obj *o, int i) {
  char t[256];
  int k;
  if (prop(r, e, "opacity", t, sizeof t)) o->op *= CLAMP(len(t, 1, 1), 0, 1);
  if (prop(r, e, "mix-blend-mode", t, sizeof t)) for (k = 0; k < BM_COUNT; k++) if (!strcmp(t, blend_info[k].css)) o->mode = k;
  if (prop(r, e, "display", t, sizeof t) && !strcmp(t, "none")) r->d->s.v[i].hide = 1;
  if (get(e, "sodipodi:insensitive")) r->d->s.v[i].lock = 1;
  if (get(e, "data-name")) snprintf(o->name, sizeof o->name, "%.63s", get(e, "data-name"));
  if (prop(r, e, "filter", t, sizeof t) && strncmp(t, "none", 4)) {
    El *f = ref(r, t), *c;
    const char *q = f ? get(f, "data-b-fx") : NULL;
    if (q) {
      for (k = 0; k < FX_COUNT; k++) {
        double v[6] = {0};
        int j;
        for (j = 0; j < 6 && num(&q, &v[j]); j++) {} if (j == 6) o->fx[k] = (Fx) {
          v[0] != 0, (uint32_t)CLAMP(v[1], 0, 16777215), (float)CLAMP(v[2], 0, 1), (float)v[3], (float)v[4], (float)CLAMP(v[5], 0, 500)
        };
      }
    }
    else if (f && (c = f->kid)) {
      int n = 0, known = 0;
      for (; c; c = c->next) if (c->tag) {
          n++;
          if (!strcmp(c->tag, "feDropShadow")) {
            uint32_t col = 0;
            float a = 1;
            if (prop(r, c, "flood-color", t, sizeof t)) parse_color(t, &col, &a);
            if (prop(r, c, "flood-opacity", t, sizeof t)) a *= (float)len(t, 1, 1);
            o->fx[FX_SHADOW] = (Fx) {
              1, col, a, (float)(lattr(c, "dx", 1, 2) * r->z), (float)(lattr(c, "dy", 1, 2) * r->z), (float)(lattr(c, "stdDeviation", 1, 2) * 2 * r->z)
            };
            known = 1;
          }
          else if (!strcmp(c->tag, "feGaussianBlur") && n == 1 && !c->next) {
            o->fx[FX_BLUR].on = 1;
            o->fx[FX_BLUR].r = (float)(lattr(c, "stdDeviation", 1, 2) * 2 * r->z);
            known = 1;
          }
        }
      if (!known) lose(r->d, "フィルター");
    } else lose(r->d, "フィルター");
  }
  if (prop(r, e, "mask", t, sizeof t) && strncmp(t, "none", 4)) lose(r->d, "マスク");
}
static int shape_path(R *r, const El *e, Path *p) {          /* 0: not a shape */
  const char *t = e->tag, *q;
  (void)r;
  if (!strcmp(t, "path")) {
    if ((q = get(e, "d"))) path_parse(p, q);
  }
  else if (!strcmp(t, "rect")) {
    double x = lattr(e, "x", 100, 0), y = lattr(e, "y", 100, 0), w = lattr(e, "width", 100, 0), h = lattr(e, "height", 100, 0), rx = lattr(e, "rx", 1, -1), ry = lattr(e, "ry", 1, -1);
    if (rx < 0) rx = ry;
    if (ry < 0) ry = rx;
    rx = CLAMP(rx, 0, w / 2);
    ry = CLAMP(ry, 0, h / 2);
    if (w > 0 && h > 0) {
      if (rx > 0 && ry > 0) {
        path_rect(p, x / rx, y / ry, w / rx, h / ry, 1);
        path_xform(p, mat_scale(rx, ry, pt(0, 0)));
      }
      else path_rect(p, x, y, w, h, 0);
    }
  } else if (!strcmp(t, "circle")) {
    double c = lattr(e, "r", 100, 0);
    if (c > 0) path_ellipse(p, lattr(e, "cx", 100, 0), lattr(e, "cy", 100, 0), c, c);
  }
  else if (!strcmp(t, "ellipse")) {
    double a = lattr(e, "rx", 100, 0), b = lattr(e, "ry", 100, 0);
    if (a > 0 && b > 0) path_ellipse(p, lattr(e, "cx", 100, 0), lattr(e, "cy", 100, 0), a, b);
  }
  else if (!strcmp(t, "line")) {
    Sub *s = path_sub(p, 0);
    Pt a = pt(lattr(e, "x1", 100, 0), lattr(e, "y1", 100, 0)), b = pt(lattr(e, "x2", 100, 0), lattr(e, "y2", 100, 0));
    sub_add(s, a, a, a, 0);
    sub_add(s, b, b, b, 0);
  }
  else if (!strcmp(t, "polyline") || !strcmp(t, "polygon")) {
    double x, y;
    Sub *s = path_sub(p, t[4] == 'g');
    if ((q = get(e, "points"))) while (num(&q, &x) && num(&q, &y)) sub_add(s, pt(x, y), pt(x, y), pt(x, y), 0);
    tidy(p);
  }
  else return 0;
  return 1;
}
static void clip_geom(R *r, El *c, Mat m, Path *out, int *eo, int depth) {
  El *k;
  if (depth > 8) return;
  for (k = c->kid; k; k = k->next) if (k->tag) {
      Path p = {0};
      Mat t = mat_mul(m, parse_xform(get(k, "transform")));
      char v[32];
      if (!strcmp(k->tag, "use")) {
        El *u = href(k) ? ref(r, href(k)) : NULL;
        if (u) {
          El one;
          memset(&one, 0, sizeof one);
          t = mat_mul(t, mat_move(lattr(k, "x", 1, 0), lattr(k, "y", 1, 0)));
          if (shape_path(r, u, &p)) {
            path_xform(&p, mat_mul(t, parse_xform(get(u, "transform"))));
            path_join(out, &p);
            path_free(&p);
          }
        }
        continue;
      }
      if (!strcmp(k->tag, "g")) {
        clip_geom(r, k, t, out, eo, depth + 1);
        continue;
      }
      if (!shape_path(r, k, &p)) continue;
      if (prop(r, k, "clip-rule", v, sizeof v) && !strcmp(v, "evenodd")) *eo = 1;
      path_xform(&p, t);
      path_join(out, &p);
      path_free(&p);
    }
}
static void text_flat(const El *e, Buf *b, int keep) {
  for (e = e->kid; e; e = e->next) if (e->tag) text_flat(e, b, keep);
    else {
      const char *s;
      for (s = e->text; *s; s++) {
        char c = *s == '\n' || *s == '\t' ? ' ' : *s;
        if (c == ' ' && !keep && (!b->n || b->p[b->n - 1] == ' ')) continue;
        buf_add(b, &c, 1);
      }
    }
}
static void text_runs(R *r, El *e, St s, Mat ctm, int dep, Pt *at, int keep, El *top) {
  El *k;
  const char *q;
  double v;
  if ((q = get(e, "x")) && num(&q, &v)) at->x = v * unit_of(q, 1);
  if ((q = get(e, "y")) && num(&q, &v)) at->y = v * unit_of(q, 1);
  if ((q = get(e, "dx")) && num(&q, &v)) at->x += strncmp(q, "em", 2) ? v : v * s.size;
  if ((q = get(e, "dy")) && num(&q, &v)) at->y += strncmp(q, "em", 2) ? v : v * s.size;
  for (k = e->kid; k; k = k->next) {
    if (k->tag) {
      St t = s;
      El *u;
      if (strcmp(k->tag, "tspan") && strcmp(k->tag, "textPath") && strcmp(k->tag, "a")) continue;
      inherit(r, k, &t);
      if (!strcmp(k->tag, "textPath") && href(k) && (u = ref(r, href(k)))) {
        Buf b = {0};
        Obj *o;
        Path p = {0};
        buf_str(&b, "");
        text_flat(k, &b, keep);
        shape_path(r, u, &p);
        path_xform(&p, mat_mul(ctm, parse_xform(get(u, "transform"))));
        if (b.n && p.n) {
          o = obj_new(r->d, O_TEXT);
          o->path = p;
          o->t.mode = TX_PATH;
          o->t.s = b.p;
          snprintf(o->t.font, sizeof o->t.font, "%s", t.font);
          o->t.size = t.size * mat_size(ctm);
          o->t.bold = t.bold;
          o->t.italic = t.italic;
          o->t.align = t.anchor;
          o->t.start = CLAMP(lattr(k, "startOffset", 1, 0), 0, 1);
          dress(r, o, &t, ctm, path_bounds(&p), k);
          put_node(r, dep, o);
        }
        else {
          path_free(&p);
          free(b.p);
        }
        continue;
      }
      text_runs(r, k, t, ctm, dep, at, keep, top);
      continue;
    }
    { Buf b = {0};
      const char *c;
      int blank = 1;
      Obj *o;
      double w;
      buf_str(&b, "");
      for (c = k->text; *c; c++) {
        char h = *c == '\n' || *c == '\t' ? ' ' : *c;
        if (h == ' ' && !keep && ((!b.n && (e == top ? k == top->kid : 1) && (c == k->text)) || (b.n && b.p[b.n - 1] == ' '))) continue;
        if (h != ' ') blank = 0;
        buf_add(&b, &h, 1);
      }
      if (blank || s.hidden) {
        free(b.p);
        continue;
      }
      o = obj_new(r->d, O_TEXT);
      o->t.s = b.p;
      snprintf(o->t.font, sizeof o->t.font, "%s", s.font);
      o->t.size = s.size;
      o->t.bold = s.bold;
      o->t.italic = s.italic;
      o->t.vert = s.vert;
      o->t.align = s.anchor;
      o->t.track = s.size > 0 ? s.track * 1000 / s.size : 0;
      o->t.m = mat_mul(ctm, mat_move(at->x, at->y));
      dress(r, o, &s, ctm, RC_NONE, k->up);
      put_node(r, dep, o);
      w = text_run(&o->t, b.p);
      if (s.vert) at->y += w;
      else at->x += w;
    }
  }
}
static void read_el(R *r, El *e, St s, Mat ctm, int dep);
static void read_kids(R *r, El *e, const St *s, Mat ctm, int dep) {
  for (e = e->kid; e; e = e->next) if (e->tag) read_el(r, e, *s, ctm, dep);
}
static Mat viewbox(const El *e, double w, double h) {        /* contents into a box of w x h */
  const char *v = get(e, "viewBox"), *a = get(e, "preserveAspectRatio");
  double b[4], sx, sy;
  int i;
  if (!v) return MAT_ID;
  for (i = 0; i < 4; i++) if (!num(&v, &b[i])) return MAT_ID;
  if (b[2] <= 0 || b[3] <= 0) return MAT_ID;
  sx = w / b[2];
  sy = h / b[3];
  if (!a || strncmp(a, "none", 4)) sx = sy = a && strstr(a, "slice") ? MAX(sx, sy) : MIN(sx, sy);
  return (Mat) {
    sx, 0, 0, sy, (w - b[2] * sx) / 2 - b[0] * sx, (h - b[3] * sy) / 2 - b[1] * sy
  };
}
static void read_el(R *r, El *e, St s, Mat ctm, int dep) {
  static const char *const skip[] = { "defs", "symbol", "clipPath", "mask", "linearGradient", "radialGradient", "pattern", "filter", "marker", "style", "script", "title", "desc", "metadata", "sodipodi:namedview", "i:aipgf", "i:pgf" };
  const char *t = e->tag, *q;
  int i, k;
  char v[256];
  Obj *o;
  Path p = {0};
  Doc *d = r->d;
  St was;
  Mat up;
  int mine;
  for (i = 0; i < COUNT(skip); i++) if (!strcmp(t, skip[i])) return;
  if (r->depth > 150 || e->busy || d->s.n > 400000) return;
  was = s;
  up = ctm;
  inherit(r, e, &s);
  ctm = mat_mul(ctm, parse_xform(get(e, "transform")));
  r->z = mat_size(ctm);
  r->depth++;
  mine = r->clipped == e;
  if (mine) r->clipped = NULL;
  if (!dep && (mine || !(q = get(e, "inkscape:groupmode")) || strcmp(q, "layer"))) dep = 1;                /* only layers stand at the bottom */
  if (!mine && prop(r, e, "clip-path", v, sizeof v) && !strncmp(v, "url", 3)) {        /* the clip and its contents become a group */
    El *c = ref(r, v);
    int eo = 0;
    Path g = {0};
    const char *u;
    int grp = !strcmp(t, "g"), at;
    Rc bb = RC_NONE;
    if (c) {
      o = obj_new(d, O_GROUP);
      o->clip = 1;
      strcpy(o->name, "クリップグループ");
      at = put_node(r, dep, o);
      if (grp) {
        effects(r, e, o, at);
        read_kids(r, e, &s, ctm, dep + 1);
      }
      else {
        r->clipped = e;
        read_el(r, e, was, up, dep + 1);
      }
      u = get(c, "clipPathUnits");
      {
        Mat cm = mat_mul(ctm, parse_xform(get(c, "transform")));
        if (u && !strcmp(u, "objectBoundingBox")) {
          bb = node_bounds(d, at + 1 < d->s.n ? at + 1 : at, 0);
          cm = rc_ok(bb) ? (Mat) {
            bb.x1 - bb.x0, 0, 0, bb.y1 - bb.y0, bb.x0, bb.y0
} : cm;
        }
        clip_geom(r, c, cm, &g, &eo, 0);
      }
      if (d->s.n == at + 1) {
        node_remove(d, at);
        path_free(&g);
        r->depth--;
        return;
      }
      {
        Obj *z = obj_new(d, O_PATH);
        if (!g.n) path_rect(&g, 0, 0, 1e-3, 1e-3, 0);
        z->path = g;
        z->evenodd = eo;
        put_node(r, dep + 1, z);
      }
      r->depth--;
      return;
    }
  }
  if (!strcmp(t, "g") || !strcmp(t, "a") || !strcmp(t, "svg") || !strcmp(t, "switch")) {
    int lay = (q = get(e, "inkscape:groupmode")) && !strcmp(q, "layer") && dep == 0;
    if (!strcmp(t, "svg")) {
      double w = lattr(e, "width", 100, 100), h = lattr(e, "height", 100, 100);
      ctm = mat_mul(ctm, mat_mul(mat_move(lattr(e, "x", 1, 0), lattr(e, "y", 1, 0)), viewbox(e, w, h)));
    }
    if (dep == 0 && !lay) dep = 1;
    o = obj_new(d, lay ? O_LAYER : O_GROUP);
    i = put_node(r, dep, o);
    d->s.v[i].open = (uint8_t)lay;
    if ((q = get(e, "inkscape:label"))) snprintf(o->name, sizeof o->name, "%.63s", q);
    else if (!(q = get(e, "data-name")) && (q = get(e, "id"))) snprintf(o->name, sizeof o->name, "%.63s", q);
    effects(r, e, o, i);
    if (!*o->name) strcpy(o->name, lay ? "レイヤー" : "グループ");
    read_kids(r, e, &s, ctm, dep + 1);
    if (!lay && d->s.n == i + 1) node_remove(d, i);
    r->depth--;
    return;
  }
  if (dep == 0) dep = 1;
  if (!strcmp(t, "use")) {
    El *u = (q = href(e)) ? ref(r, q) : NULL;
    if (u) {
      Mat m = mat_mul(ctm, mat_move(lattr(e, "x", 1, 0), lattr(e, "y", 1, 0)));
      int n = d->s.n;
      o = obj_new(d, O_GROUP);
      i = put_node(r, dep, o);
      effects(r, e, o, i);
      strcpy(o->name, "インスタンス");
      e->busy = 1;
      if (!strcmp(u->tag, "symbol")) {
        if (get(u, "viewBox")) m = mat_mul(m, viewbox(u, lattr(e, "width", 100, 100), lattr(e, "height", 100, 100)));
        u->busy = 1;
        read_kids(r, u, &s, m, dep + 1);
        u->busy = 0;
      }
      else read_el(r, u, s, m, dep + 1);
      e->busy = 0;
      if (d->s.n == n + 1) node_remove(d, n);
      else if (node_end(d, n + 1) == d->s.n && o->op == 1 && !o->mode && !o->fx[0].on && !o->fx[1].on && !o->fx[2].on && !d->s.v[n].hide) {
        obj_drop(o);
        memmove(d->s.v + n, d->s.v + n + 1, sizeof(Node) * (size_t)(d->s.n - n - 1));
        d->s.n--;
        for (k = n; k < d->s.n; k++) d->s.v[k].d--;
      }
    }
    r->depth--;
    return;
  }
  if (!strcmp(t, "text")) {
    const char *raw = get(e, "data-b-text"), *tx = get(e, "data-b-tx");
    if (raw && tx) {
      double x[8] = {0};
      for (k = 0; k < 8 && num(&tx, &x[k]); k++) {}
      o = obj_new(d, O_TEXT);
      o->t.mode = CLAMP((int)x[0], 0, 2);
      o->t.align = CLAMP((int)x[1], 0, 3);
      o->t.vert = x[2] != 0;
      o->t.w = x[3];
      o->t.h = x[4];
      o->t.lead = x[5];
      o->t.track = x[6];
      o->t.start = x[7];
      o->t.s = xstrdup(raw);
      snprintf(o->t.font, sizeof o->t.font, "%s", s.font);
      o->t.size = CLAMP(s.size, .01, 1e5);
      o->t.bold = s.bold;
      o->t.italic = s.italic;
      o->t.m = ctm;
      if ((q = get(e, "data-b-path"))) {
        path_parse(&o->path, q);
        path_xform(&o->path, ctm);
      }
      dress(r, o, &s, ctm, RC_NONE, e);
      i = put_node(r, dep, o);
      effects(r, e, o, i);
    } else {
      Pt at = {0, 0};
      int first = d->s.n, n;
      St z = s;
      q = get(e, "xml:space");
      if (prop(r, e, "white-space", v, sizeof v) && !strncmp(v, "pre", 3)) q = "preserve";
      o = obj_new(d, O_GROUP);
      strcpy(o->name, "テキスト");
      i = put_node(r, dep, o);
      effects(r, e, o, i);
      text_runs(r, e, z, ctm, dep + 1, &at, q && !strcmp(q, "preserve"), e);
      n = d->s.n - first - 1;
      if (!n) node_remove(d, first);
      else if (n == 1) {
        Obj *c = d->s.v[first + 1].o;
        c->op *= o->op;
        c->mode = o->mode;
        memcpy(c->fx, o->fx, sizeof c->fx);
        d->s.v[first + 1].hide = d->s.v[first].hide;
        d->s.v[first + 1].d--;
        obj_drop(o);
        memmove(d->s.v + first, d->s.v + first + 1, sizeof(Node));
        d->s.n--;
      }
    }
    r->depth--;
    return;
  }
  if (!strcmp(t, "image")) {
    q = href(e);
    o = NULL;
    if (q && !strncmp(q, "data:", 5) && strchr(q, ',') && strstr(q, "base64")) {
      size_t n;
      unsigned char *b = b64_get(strchr(q, ',') + 1, &n);
      Image *im = image_load(b, n);
      free(b);
      if (im) {
        double w = lattr(e, "width", 1, im->w), h = lattr(e, "height", 1, im->h), sx = w / im->w, sy = h / im->h, x = lattr(e, "x", 1, 0), y = lattr(e, "y", 1, 0);
        if (!(q = get(e, "preserveAspectRatio")) || strncmp(q, "none", 4)) {
          double z = MIN(sx, sy);
          x += (w - im->w * z) / 2;
          y += (h - im->h * z) / 2;
          sx = sy = z;
        }
        o = obj_new(d, O_IMAGE);
        o->im = im;
        o->m = mat_mul(ctm, (Mat) {
          sx, 0, 0, sy, x, y
        });
        i = put_node(r, dep, o);
        effects(r, e, o, i);
      }
    }
    if (!o) lose(d, "外部の画像");
    r->depth--;
    return;
  }
  if (!shape_path(r, e, &p)) {
    if (!strcmp(t, "foreignObject")) lose(d, "埋め込み HTML");
    r->depth--;
    return;
  }
  if (!p.n || s.hidden) {
    path_free(&p);
    r->depth--;
    return;
  }
  o = obj_new(d, O_PATH);
  dress(r, o, &s, ctm, path_bounds(&p), e);
  path_xform(&p, ctm);
  o->path = p;
  if ((q = get(e, "data-b-live"))) {
    double x[11];
    for (k = 0; k < 11 && num(&q, &x[k]); k++) {} if (k == 11 && x[0] >= 1 && x[0] <= LV_STAR) {
      o->live = (int)x[0];
      for (k = 0; k < 4; k++) o->lp[k] = x[1 + k];
      o->lm = mat_mul(ctm, (Mat) {
        x[5], x[6], x[7], x[8], x[9], x[10]
      });
    }
  }
  if (get(e, "marker-end") || get(e, "marker-start")) lose(d, "マーカー");
  i = put_node(r, dep, o);
  effects(r, e, o, i);
  r->depth--;
}
static void css_rules(R *r, const El *e) {
  for (; e; e = e->next) if (e->tag) {
      if (!strcmp(e->tag, "style")) {
        Buf b = {0};
        const El *k;
        char *s, *c, *z;
        buf_str(&b, "");
        for (k = e->kid; k; k = k->next) if (k->text) buf_str(&b, k->text);
        while ((c = strstr(b.p, "/*"))) {
          z = strstr(c + 2, "*/");
          if (z) memmove(c, z + 2, strlen(z + 2) + 1);
          else *c = 0;
        }
        for (s = b.p; (c = strchr(s, '{')); s = z + 1) {
          char *sel = s;
          if (!(z = strchr(c, '}'))) break;
          *c = *z = 0;
          if (strchr(sel, '@')) continue;
          while (*sel) {
            size_t n = strcspn(sel, ",");
            char *a = sel, *q = sel + n;
            int more = *q == ',';
            while (a < q && isspace((unsigned char)*a)) a++;
            while (q > a && isspace((unsigned char)q[-1])) q--;
            r->r = xrealloc(r->r, sizeof(Rule) * (size_t)(r->nr + 1));
            r->r[r->nr].sel = cut(a, q);
            r->r[r->nr++].decl = xstrdup(c + 1);
            sel += n + (size_t)more;
          }
        }
        free(b.p);
      }
      css_rules(r, e->kid);
    }
}
static void read_boards(Doc *d, const El *e, Mat m) {
  for (; e; e = e->next) if (e->tag) {
      if (!strcmp(e->tag, "inkscape:page")) {
        Board b;
        const char *q = get(e, "inkscape:label");
        double x = lattr(e, "x", 1, 0), y = lattr(e, "y", 1, 0), w = lattr(e, "width", 1, 0), h = lattr(e, "height", 1, 0);
        if (w <= 0 || h <= 0) continue;
        memset(&b, 0, sizeof b);
        b.r = rc_xform(m, (Rc) {
          x, y, x + w, y + h
        });
        if (q && *q) snprintf(b.name, sizeof b.name, "%.47s", q);
        else snprintf(b.name, sizeof b.name, "アートボード %d", d->s.nb + 1);
        d->s.b = xrealloc(d->s.b, sizeof(Board) * (size_t)(d->s.nb + 1));
        d->s.b[d->s.nb++] = b;
      } else if (!strcmp(e->tag, "sodipodi:namedview")) read_boards(d, e->kid, m);
    }
}
Doc *svg_read(const char *src, size_t n, char *err, size_t cap) {
  R r;
  El *e;
  Doc *d;
  St s;
  double w, h, b[4];
  const char *v;
  int i, own;
  Mat m;
  char *copy = xalloc(n + 1);
  memcpy(copy, src, n);
  memset(&r, 0, sizeof r);
  r.root = xml(copy, copy + n);
  free(copy);
  for (e = r.root->kid; e && (!e->tag || strcmp(e->tag, "svg")); e = e->next) {}
  if (!e) {
    snprintf(err, cap, "SVG ではないか、壊れたファイルです。");
    el_free(r.root);
    return NULL;
  }
  css_rules(&r, r.root->kid);
  v = get(e, "viewBox");
  for (i = 0; v && i < 4 && num(&v, &b[i]); i++) {}
  if (i < 4 || b[2] <= 0 || b[3] <= 0) {
    b[0] = b[1] = 0;
    b[2] = lattr(e, "width", 800, 800);
    b[3] = lattr(e, "height", 600, 600);
    if (b[2] <= 0) b[2] = 800;
    if (b[3] <= 0) b[3] = 600;
  }
  w = lattr(e, "width", b[2], b[2]);
  h = lattr(e, "height", b[3], b[3]);
  if (w <= 0) w = b[2];
  if (h <= 0) h = b[3];
  {
    double z = MIN(w / b[2], h / b[3]);  /* a file of ours keeps its coordinates */
    m = fabs(z - 1) < 1e-6 ? MAT_ID : (Mat) {
      z, 0, 0, z, -b[0] * z, -b[1] * z
    };
  }
  d = doc_new(b[2] * m.a, b[3] * m.d);
  node_remove(d, 0);
  d->s.b[0].r = rc_xform(m, (Rc) {
    b[0], b[1], b[0] + b[2], b[1] + b[3]
  });
  r.d = d;
  {
    int nb = d->s.nb;
    Board first = d->s.b[0];
    d->s.nb = 0;
    read_boards(d, e->kid, m);
    if (!d->s.nb) {
      d->s.b[0] = first;
      d->s.nb = nb;
    }
  }
  memset(&s, 0, sizeof s);
  strcpy(s.fill, "#000");
  strcpy(s.stroke, "none");
  strcpy(s.font, "serif");
  strcpy(s.dash, "none");
  s.fo = s.so = s.w = 1;
  s.miter = 4;
  s.size = 16;
  inherit(&r, e, &s);
  read_kids(&r, e, &s, m, 0);
  /* whatever stands outside of a layer gets one */
  for (i = 0, own = 0; i < d->s.n; i = node_end(d, i)) if (d->s.v[i].d >= 1 && !own) {
      Obj *l = obj_new(d, O_LAYER);
      strcpy(l->name, "レイヤー 1");
      node_insert(d, i, 0, l);
      d->s.v[i].open = 1;
      own = 1;
    }
    else if (d->s.v[i].d == 0) own = 0;
  d->s.layer = 0;
  layer_cur(d);
  sel_none(d);
  d->ih = -1;
  doc_commit(d, "開く");
  doc_saved(d);
  for (i = 0; i < r.nr; i++) {
    free(r.r[i].sel);
    free(r.r[i].decl);
  }
  free(r.r);
  el_free(r.root);
  return d;
}

#ifdef _WIN32
#include <windows.h>
#endif
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include "stb_image.h"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* ── files ─────────────────────────────────────────────────────────── */
static FILE *open_u8(const char *path, const char *mode) {
#ifdef _WIN32
  wchar_t w[1024], m[8];
  if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1024) || !MultiByteToWideChar(CP_UTF8, 0, mode, -1, m, 8)) return NULL;
  return _wfopen(w, m);
#else
  return fopen(path, mode);
#endif
}
unsigned char *file_read(const char *path, size_t *n) {
  FILE *f = open_u8(path, "rb");
  long len;
  unsigned char *p = NULL;
  *n = 0;
  if (!f) return NULL;
  if (!fseek(f, 0, SEEK_END) && (len = ftell(f)) >= 0 && len < 0x40000000 && !fseek(f, 0, SEEK_SET)) {
    p = xalloc((size_t)len + 1);
    if (fread(p, 1, (size_t)len, f) != (size_t)len) {
      free(p);
      p = NULL;
    }
    else *n = (size_t)len;
  }
  fclose(f);
  return p;
}
int file_write(const char *path, const void *p, size_t n) {
  FILE *f = open_u8(path, "wb");
  int ok;
  if (!f) return 0;
  ok = fwrite(p, 1, n, f) == n;
  return !fclose(f) && ok;
}
const char *path_ext(const char *p) {
  const char *e = "";
  for (; *p; p++) if (*p == '.') e = p + 1;
    else if (*p == '/' || *p == '\\') e = "";
  return e;
}
static int is_ext(const char *p, const char *x) {
  const char *e = path_ext(p);
  for (; *e && *x; e++, x++) if ((*e | 32) != (*x | 32)) return 0;
  return !*e && !*x;
}

/* ── pixels ────────────────────────────────────────────────────────── */
static void to_buf(void *ud, void *p, int n) {
  buf_add(ud, p, (size_t)n);
}
void png_put(Buf *b, const uint8_t *px, int w, int h) {
  stbi_write_png_to_func(to_buf, b, w, h, 4, px, w * 4);
}
Image *image_load(const unsigned char *b, size_t n) {
  int w, h, c;
  uint8_t *px, *own;
  Image *im;
  if (n > 0x7FFFFFFF || !stbi_info_from_memory(b, (int)n, &w, &h, &c) || (double)w * h > 2e8 || !(px = stbi_load_from_memory(b, (int)n, &w, &h, &c, 4))) return NULL;
  own = xalloc((size_t)w * (size_t)h * 4);
  memcpy(own, px, (size_t)w * (size_t)h * 4);
  stbi_image_free(px);
  im = image_from(own, w, h);
  if ((b[0] == 0xFF && b[1] == 0xD8) || !memcmp(b, "\x89PNG", 4)) {
    im->file = xalloc(n);
    memcpy(im->file, b, n);
    im->len = n;
  }
  return im;
}
Obj *obj_image(Doc *d, Image *im, Pt at, double maxw, double maxh) {
  Obj *o = obj_new(d, O_IMAGE);
  double z = MIN(1, MIN(maxw / im->w, maxh / im->h));
  o->im = im;
  o->m = (Mat) {
    z, 0, 0, z, at.x - im->w * z / 2, at.y - im->h * z / 2
  };
  strcpy(o->name, "画像");
  return o;
}

/* ── PDF ───────────────────────────────────────────────────────────── */
typedef struct {
  Buf out, xo, gs, sh;
  size_t *at;
  int n;
  Doc *d;
} Pdf;    /* xo, gs, sh: entries of the one resource dictionary */
#define RES 3
static int p_new(Pdf *p) {
  p->at = xrealloc(p->at, sizeof(size_t) * (size_t)(p->n + 2));
  p->at[++p->n] = 0;
  return p->n;
}
static void p_begin(Pdf *p, int id) {
  p->at[id] = p->out.n;
  buf_fmt(&p->out, "%d 0 obj\n", id);
}
static void p_stream(Pdf *p, int id, const char *dict, const void *data, size_t n) {
  int zn = 0;
  unsigned char *z = stbi_zlib_compress((unsigned char *)(n ? data : ""), (int)n, &zn, 8);
  p_begin(p, id);
  buf_fmt(&p->out, "<<%s/Filter/FlateDecode/Length %d>>stream\n", dict, zn);
  buf_add(&p->out, z, (size_t)zn);
  buf_str(&p->out, "\nendstream\nendobj\n");
  STBIW_FREE(z);
}
static void f2(Buf *b, double v) {
  char t[48], *e;
  snprintf(t, sizeof t, "%.4f", v);
  for (e = t + strlen(t) - 1; *e == '0'; e--) *e = 0;
  if (*e == '.') *e = 0;
  buf_str(b, t);
  buf_add(b, " ", 1);
}
static void p_mat(Buf *b, Mat m) {
  buf_fmt(b, "%.7f %.7f %.7f %.7f %.5f %.5f cm\n", m.a, m.b, m.c, m.d, m.e, m.f);
}
static void p_path(Buf *b, const Path *p) {
  int i, k;
  Pt q[4];
  for (i = 0; i < p->n; i++) {
    const Sub *s = &p->s[i];
    if (!s->n) continue;
    f2(b, s->a[0].p.x);
    f2(b, s->a[0].p.y);
    buf_str(b, "m\n");
    for (k = 0; k < sub_segs(s); k++) {
      sub_seg(s, k, q);
      if (dist(q[0], q[1]) < 1e-7 && dist(q[2], q[3]) < 1e-7) {
        f2(b, q[3].x);
        f2(b, q[3].y);
        buf_str(b, "l\n");
      }
      else {
        f2(b, q[1].x);
        f2(b, q[1].y);
        f2(b, q[2].x);
        f2(b, q[2].y);
        f2(b, q[3].x);
        f2(b, q[3].y);
        buf_str(b, "c\n");
      }
    }
    if (s->closed) buf_str(b, "h\n");
  }
}
static void p_color(Buf *b, uint32_t c, const char *op) {
  f2(b, (c >> 16 & 255) / 255.);
  f2(b, (c >> 8 & 255) / 255.);
  f2(b, (c & 255) / 255.);
  buf_str(b, op);
  buf_add(b, "\n", 1);
}
static void p_gs(Pdf *p, Buf *b, double op, int mode) {
  int id = p_new(p);
  p_begin(p, id);
  buf_fmt(&p->out, "<</Type/ExtGState/ca %.4f/CA %.4f/BM/%s>>\nendobj\n", op, op, blend_info[mode].pdf);
  buf_fmt(&p->gs, "/G%d %d 0 R", id, id);
  buf_fmt(b, "/G%d gs\n", id);
}
static void p_shade(Pdf *p, Buf *b, const Paint *g) {        /* the clip is set */
  int id = p_new(p), i;
  Buf *o = &p->out;
  double t0 = g->s[0].t, t1 = g->s[g->n - 1].t;
  if (t1 - t0 < 1e-5) t1 = t0 + 1e-5;
  p_begin(p, id);
  buf_fmt(o, "<</ShadingType %d/ColorSpace/DeviceRGB/Extend[true true]/Coords[%s]/Domain[%.5f %.5f]/Function<</FunctionType 3/Domain[%.5f %.5f]/Bounds[", g->kind == PT_LINEAR ? 2 : 3, "%", t0, t1, t0, t1);
  {
    char *c = strstr(o->p + p->at[id], "[%]");
    char co[80];
    Buf t = {0};
    if (g->kind == PT_LINEAR) snprintf(co, sizeof co, "[%.5f 0 %.5f 0]", t0, t1);
    else snprintf(co, sizeof co, "[0 0 %.5f 0 0 %.5f]", t0, t1);
    buf_str(&t, c + 3);
    o->n = (size_t)(c - o->p);
    buf_str(o, co);
    buf_add(o, t.p, t.n);
    free(t.p);
  }
  for (i = 1; i + 1 < g->n; i++) {
    double v = CLAMP(g->s[i].t, t0 + 1e-6 * i, t1);
    buf_fmt(o, "%.6f ", v);
  }
  buf_str(o, "]/Encode[");
  for (i = 0; i + 1 < g->n; i++) buf_str(o, "0 1 ");
  buf_str(o, "]/Functions[");
  for (i = 0; i + 1 < g->n; i++) {
    uint32_t a = g->s[i].c, c = g->s[i + 1].c;
    buf_fmt(o, "<</FunctionType 2/N 1/Domain[0 1]/C0[%.4f %.4f %.4f]/C1[%.4f %.4f %.4f]>>", (a >> 16 & 255) / 255., (a >> 8 & 255) / 255., (a & 255) / 255., (c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255.);
  }
  buf_str(o, "]>>>>\nendobj\n");
  buf_fmt(&p->sh, "/S%d %d 0 R", id, id);
  p_mat(b, g->m);
  buf_fmt(b, "/S%d sh\n", id);
}
static int jpeg_rgb(const unsigned char *b, size_t n) {
  size_t i = 2;
  while (i + 9 < n && b[i] == 0xFF) {
    int m = b[i + 1];
    if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) return b[i + 9] == 3 && b[i + 4] == 8;
    i += 2 + ((size_t)b[i + 2] << 8 | b[i + 3]);
  }
  return 0;
}
static void p_pixels(Pdf *p, Buf *b, const uint8_t *px, int w, int h, const unsigned char *jpg, size_t jn) {      /* into the unit square, upside down for the page */
  int id = p_new(p), mask = 0;
  size_t i, n = (size_t)w * (size_t)h;
  char dict[200];
  if (jpg && jpeg_rgb(jpg, jn)) {
    p_begin(p, id);
    buf_fmt(&p->out, "<</Type/XObject/Subtype/Image/Width %d/Height %d/ColorSpace/DeviceRGB/BitsPerComponent 8/Filter/DCTDecode/Length %zu>>stream\n", w, h, jn);
    buf_add(&p->out, jpg, jn);
    buf_str(&p->out, "\nendstream\nendobj\n");
  }
  else {
    uint8_t *c = xalloc(n * 3), *a = xalloc(n);
    for (i = 0; i < n; i++) {
      c[i * 3] = px[i * 4];
      c[i * 3 + 1] = px[i * 4 + 1];
      c[i * 3 + 2] = px[i * 4 + 2];
      a[i] = px[i * 4 + 3];
      if (a[i] < 255) mask = 1;
    }
    if (mask) {
      mask = p_new(p);
      snprintf(dict, sizeof dict, "/Type/XObject/Subtype/Image/Width %d/Height %d/ColorSpace/DeviceGray/BitsPerComponent 8", w, h);
      p_stream(p, mask, dict, a, n);
    }
    i = (size_t)snprintf(dict, sizeof dict, "/Type/XObject/Subtype/Image/Width %d/Height %d/ColorSpace/DeviceRGB/BitsPerComponent 8", w, h);
    if (mask) snprintf(dict + i, sizeof dict - i, "/SMask %d 0 R", mask);
    p_stream(p, id, dict, c, n * 3);
    free(c);
    free(a);
  }
  buf_fmt(&p->xo, "/X%d %d 0 R", id, id);
  buf_fmt(b, "1 0 0 -1 0 1 cm /X%d Do\n", id);
}
static int see(const Paint *p) {
  int i;
  if (p->kind > PT_SOLID) for (i = 0; i < p->n; i++) if (p->s[i].a < .999f) return 1;
  return 0;
}
static void p_node(Pdf *p, Buf *b, int i, Rc page) {
  Doc *d = p->d;
  Obj *o = d->s.v[i].o;
  Rc r;
  int j, e, c, plain = o->op >= 1 && !o->mode;
  Buf in = {0}, *t = b;
  if (d->s.v[i].hide) return;
  r = node_bounds(d, i, 1);
  if (!rc_ok(r) || !rc_hit(r, page)) return;
  if (o->fx[0].on || o->fx[1].on || o->fx[2].on || (o->kind != O_IMAGE && o->kind > O_GROUP && (see(&o->fill) || see(&o->st.p)))) {      /* PDF has no such thing: pixels, 300 per inch */
    double z = 300 / 72.;
    int w, h;
    Surf s;
    uint8_t *px;
    size_t k, n;
    r = rc_grow(r, 1);
    r.x0 = MAX(r.x0, page.x0 - 20);
    r.y0 = MAX(r.y0, page.y0 - 20);
    r.x1 = MIN(r.x1, page.x1 + 20);
    r.y1 = MIN(r.y1, page.y1 + 20);
    z = MIN(z, 5000 / MAX(MAX(r.x1 - r.x0, r.y1 - r.y0), 1));
    w = (int)ceil((r.x1 - r.x0) * z);
    h = (int)ceil((r.y1 - r.y0) * z);
    s = surf_new(0, 0, w, h);
    render_node(d, i, &s, (Mat) {
      z, 0, 0, z, -r.x0 * z, -r.y0 * z
    });
    px = s.px;
    n = (size_t)w * (size_t)h;
    for (k = 0; k < n; k++) {
      unsigned a = px[k * 4 + 3], q, v;
      if (a && a < 255) for (q = 0; q < 3; q++) {
          v = px[k * 4 + q] * 255u / a;
          px[k * 4 + q] = (uint8_t)MIN(v, 255u);
        }
    }
    buf_str(b, "q\n");
    p_gs(p, b, 1, o->mode);
    p_mat(b, (Mat) {
      w / z, 0, 0, h / z, r.x0, r.y0
    });
    p_pixels(p, b, px, w, h, NULL, 0);
    buf_str(b, "Q\n");
    surf_free(&s);
    return;
  }
  if (!plain) t = &in;
  if (o->kind <= O_GROUP) {
    c = node_clip(d, i);
    if (c >= 0) {
      Obj *k = d->s.v[c].o;
      buf_str(t, "q\n");
      p_path(t, obj_outline(k));
      buf_str(t, k->evenodd ? "W* n\n" : "W n\n");
    }
    for (e = node_end(d, i), j = i + 1; j < e; j = node_end(d, j)) if (j != c) p_node(p, t, j, page);
    if (c >= 0) buf_str(t, "Q\n");
  } else if (o->kind == O_IMAGE) {
    buf_str(t, "q\n");
    p_mat(t, mat_mul(o->m, mat_scale(o->im->w, o->im->h, pt(0, 0))));
    p_pixels(p, t, o->im->px, o->im->w, o->im->h, o->im->file && o->im->file[0] == 0xFF ? o->im->file : NULL, o->im->len);
    buf_str(t, "Q\n");
  }
  else {
    const Path *q = obj_outline(o);
    const Stroke *s = &o->st;
    int k;
    if (o->fill.kind == PT_SOLID && q->n) {
      p_color(t, o->fill.c, "rg");
      p_path(t, q);
      buf_str(t, o->evenodd ? "f*\n" : "f\n");
    }
    else if (o->fill.kind && q->n) {
      buf_str(t, "q\n");
      p_path(t, q);
      buf_str(t, o->evenodd ? "W* n\n" : "W n\n");
      p_shade(p, t, &o->fill);
      buf_str(t, "Q\n");
    }
    if (s->p.kind && s->w > 0 && q->n) {
      if (s->p.kind == PT_SOLID && !s->align && !s->a0 && !s->a1) {
        p_color(t, s->p.c, "RG");
        f2(t, s->w);
        buf_fmt(t, "w %d J %d j ", s->cap, s->join);
        f2(t, MAX(s->miter, 1));
        buf_str(t, "M [");
        for (k = 0; k < s->ndash; k++) f2(t, s->dash[k]);
        buf_str(t, "] 0 d\n");
        p_path(t, q);
        buf_str(t, "S\n");
      } else {
        Path a = stroke_outline(o);
        if (a.n) {
          if (s->p.kind == PT_SOLID) {
            p_color(t, s->p.c, "rg");
            p_path(t, &a);
            buf_str(t, "f\n");
          } else {
            buf_str(t, "q\n");
            p_path(t, &a);
            buf_str(t, "W n\n");
            p_shade(p, t, &s->p);
            buf_str(t, "Q\n");
          }
        }
        path_free(&a);
      }
    }
  }
  if (!plain) {
    int id = p_new(p);
    char dict[260];
    snprintf(dict, sizeof dict, "/Type/XObject/Subtype/Form/BBox[%.3f %.3f %.3f %.3f]/Group<</S/Transparency/I false>>/Resources %d 0 R", r.x0 - 1, r.y0 - 1, r.x1 + 1, r.y1 + 1, RES);
    p_stream(p, id, dict, in.p, in.n);
    buf_fmt(&p->xo, "/X%d %d 0 R", id, id);
    buf_str(b, "q\n");
    p_gs(p, b, o->op, o->mode);
    buf_fmt(b, "/X%d Do\nQ\n", id);
    free(in.p);
  }
}
int pdf_write(Doc *d, int board, Buf *out) {
  Pdf p;
  int i, k, kids[400], nk = 0, start = board < 0 ? 0 : board, end = board < 0 ? d->s.nb : board + 1;
  size_t xr;
  memset(&p, 0, sizeof p);
  p.d = d;
  buf_str(&p.out, "%PDF-1.6\n%\xE2\xE3\xCF\xD3\n");
  for (i = 0; i < 3; i++) p_new(&p);
  for (i = start; i < end && nk < 400; i++) {
    Rc r = d->s.b[i].r;
    Buf c = {0};
    int pg = p_new(&p), st;
    buf_str(&c, "");
    p_mat(&c, (Mat) {
      1, 0, 0, -1, -r.x0, r.y1
    });
    for (k = 0; k < d->s.n; k = node_end(d, k)) p_node(&p, &c, k, r);
    st = p_new(&p);
    p_stream(&p, st, "", c.p, c.n);
    free(c.p);
    p_begin(&p, pg);
    buf_fmt(&p.out, "<</Type/Page/Parent 2 0 R/MediaBox[0 0 %.3f %.3f]/Contents %d 0 R/Resources %d 0 R/Group<</S/Transparency/CS/DeviceRGB>>>>\nendobj\n", r.x1 - r.x0, r.y1 - r.y0, st, RES);
    kids[nk++] = pg;
  }
  p_begin(&p, 1);
  buf_str(&p.out, "<</Type/Catalog/Pages 2 0 R>>\nendobj\n");
  p_begin(&p, 2);
  buf_str(&p.out, "<</Type/Pages/Kids[");
  for (i = 0; i < nk; i++) buf_fmt(&p.out, "%d 0 R ", kids[i]);
  buf_fmt(&p.out, "]/Count %d>>\nendobj\n", nk);
  p_begin(&p, RES);
  buf_fmt(&p.out, "<</ProcSet[/PDF/ImageC]/XObject<<%s>>", p.xo.p ? p.xo.p : "");
  buf_str(&p.out, "/ExtGState<<");
  buf_str(&p.out, p.gs.p ? p.gs.p : "");
  buf_str(&p.out, ">>/Shading<<");
  buf_str(&p.out, p.sh.p ? p.sh.p : "");
  buf_str(&p.out, ">>>>\nendobj\n");
  xr = p.out.n;
  buf_fmt(&p.out, "xref\n0 %d\n0000000000 65535 f \n", p.n + 1);
  for (i = 1; i <= p.n; i++) buf_fmt(&p.out, "%010zu 00000 n \n", p.at[i]);
  buf_fmt(&p.out, "trailer\n<</Size %d/Root 1 0 R>>\nstartxref\n%zu\n%%%%EOF\n", p.n + 1, xr);
  buf_add(out, p.out.p, p.out.n);
  free(p.out.p);
  free(p.xo.p);
  free(p.gs.p);
  free(p.sh.p);
  free(p.at);
  return nk;
}

/* ── open, save, export ────────────────────────────────────────────── */
Doc *doc_open(const char *path, char *err, size_t cap) {
  size_t n;
  unsigned char *b = file_read(path, &n);
  Doc *d = NULL;
  Image *im;
  if (!b) {
    snprintf(err, cap, "ファイルを読めません。");
    return NULL;
  }
  if (n > 18 && b[0] == 0x1F && b[1] == 0x8B) {            /* svgz */
    size_t k = 10;
    int m, f = b[3];
    char *t;
    if (f & 4) k += 2 + (size_t)(b[10] | b[11] << 8);
    if (f & 8) {
      while (k < n && b[k]) k++;
      k++;
    }
    if (f & 16) {
      while (k < n && b[k]) k++;
      k++;
    }
    if (f & 2) k += 2;
    t = k < n ? stbi_zlib_decode_noheader_malloc((const char *)b + k, (int)(n - k), &m) : NULL;
    if (t) {
      free(b);
      b = xalloc((size_t)m + 1);
      memcpy(b, t, (size_t)m);
      n = (size_t)m;
      stbi_image_free(t);
    }
  }
  if (n > 4 && (!memcmp(b, "%PDF", 4) || !memcmp(b, "%!PS", 4) || is_ext(path, "ai"))) snprintf(err, cap, "PDF / AI / EPS は読み込めません。SVG に書き出してから開いてください。");
  else if ((im = image_load(b, n))) {
    d = doc_new(im->w, im->h);
    doc_add(d, obj_image(d, im, pt(im->w / 2., im->h / 2.), im->w, im->h));
    sel_none(d);
    d->ih = -1;
    doc_commit(d, "開く");
    doc_saved(d);
  }
  else d = svg_read((char *)b, n, err, cap);
  free(b);
  if (d) snprintf(d->path, sizeof d->path, "%s", path);
  return d;
}
int doc_save(Doc *d, const char *path, char *err, size_t cap) {
  size_t n;
  char *s = svg_write(d, SVG_NATIVE, -1, &n);
  int ok = file_write(path, s, n);
  free(s);
  if (!ok) {
    snprintf(err, cap, "ファイルに書き込めません。");
    return 0;
  }
  snprintf(d->path, sizeof d->path, "%s", path);
  d->lost[0] = 0;
  doc_saved(d);
  return 1;
}
int doc_export(Doc *d, const char *path, int board, double scale, int clear, char *err, size_t cap) {
  Buf b = {0};
  int ok = 1;
  if (is_ext(path, "svg")) {
    size_t n;
    char *s = svg_write(d, SVG_PLAIN, board, &n);
    buf_add(&b, s, n);
    free(s);
  }
  else if (is_ext(path, "pdf")) pdf_write(d, board, &b);
  else if (is_ext(path, "png") || is_ext(path, "jpg") || is_ext(path, "jpeg")) {
    int w, h, png = is_ext(path, "png");
    Rc r = d->s.b[CLAMP(board, 0, d->s.nb - 1)].r;
    uint8_t *px;
    if ((r.x1 - r.x0) * scale > 20000 || (r.y1 - r.y0) * scale > 20000 || (r.x1 - r.x0) * (r.y1 - r.y0) * scale * scale > 2e8) {
      snprintf(err, cap, "画像が大きすぎます。倍率を下げてください。");
      return 0;
    }
    px = render_board(d, r, scale, clear && png, &w, &h);
    if (png) png_put(&b, px, w, h);
    else ok = stbi_write_jpg_to_func(to_buf, &b, w, h, 4, px, 92);
    free(px);
  } else {
    snprintf(err, cap, "この形式には書き出せません (svg、pdf、png、jpg)。");
    return 0;
  }
  ok = ok && b.n && file_write(path, b.p, b.n);
  free(b.p);
  if (!ok) snprintf(err, cap, "ファイルに書き込めません。");
  return ok;
}

/* ── tracing: colors become stacked shapes ─────────────────────────── */
static uint8_t *shrink(const Image *im, int *w, int *h, int lim) {         /* average down, or double small ones */
  double z = (double)lim / MAX(im->w, im->h);
  int W, H, x, y, c;
  uint8_t *o;
  if (z > 2) z = 2;
  W = MAX((int)(im->w * z), 1);
  H = MAX((int)(im->h * z), 1);
  o = xalloc((size_t)W * (size_t)H * 4);
  for (y = 0; y < H; y++) for (x = 0; x < W; x++) {
      int x0 = (int)(x / z), x1 = MAX((int)((x + 1) / z), x0 + 1), y0 = (int)(y / z), y1 = MAX((int)((y + 1) / z), y0 + 1), i, j, n = 0;
      unsigned s[4] = {0};
      uint8_t *q = o + ((size_t)y * (size_t)W + (size_t)x) * 4;
      if (z > 1) {
        double u = CLAMP((x + .5) / z - .5, 0, im->w - 1), v = CLAMP((y + .5) / z - .5, 0, im->h - 1);
        int a = (int)u, b = (int)v, a2 = MIN(a + 1, im->w - 1), b2 = MIN(b + 1, im->h - 1);
        const uint8_t *p = im->px;
        u -= a;
        v -= b;
#define P(X, Y) p[((size_t)(Y) * (size_t)im->w + (size_t)(X)) * 4 + (size_t)c]
        for (c = 0; c < 4; c++) q[c] = (uint8_t)((P(a, b) * (1 - u) + P(a2, b) * u) * (1 - v) + (P(a, b2) * (1 - u) + P(a2, b2) * u) * v + .5);
#undef P
        continue;
      }
      for (j = y0; j < MIN(y1, im->h); j++) for (i = x0; i < MIN(x1, im->w); i++, n++) for (c = 0; c < 4; c++) s[c] += im->px[((size_t)j * (size_t)im->w + (size_t)i) * 4 + (size_t)c];
      for (c = 0; c < 4; c++) q[c] = (uint8_t)(s[c] / (unsigned)MAX(n, 1));
    }
  *w = W;
  *h = H;
  return o;
}
static void loops(const uint8_t *in, int w, int h, double tol, double minarea, Path *out) {        /* outlines of the set pixels, inside on the right */
  uint8_t *used = xalloc((size_t)(w + 1) * (size_t)(h + 1));
  int x, y;
  Pt *v = NULL, *t;
  int cap = 0;
#define IN(X, Y) ((X) >= 0 && (Y) >= 0 && (X) < w && (Y) < h && in[(size_t)(Y) * (size_t)w + (size_t)(X)])
  for (y = 0; y <= h; y++) for (x = 0; x < w; x++) {       /* start on top edges, walked to the right */
      int cx = x, cy = y, dir = 0, n = 0, i, k;
      double area = 0;
      static const int dx[4] = { 1, 0, -1, 0 }, dy[4] = { 0, 1, 0, -1 };
      if (!IN(x, y) || IN(x, y - 1) || used[(size_t)y * (size_t)(w + 1) + (size_t)x]) continue;
      do {
        int l, r, nx = cx + dx[dir], ny = cy + dy[dir];
        if (dir == 0) used[(size_t)cy * (size_t)(w + 1) + (size_t)cx] = 1;
        if (n == cap) {
          cap = cap * 2 + 256;
          v = xrealloc(v, sizeof(Pt) * (size_t)cap);
        }
        v[n++] = pt(cx + dx[dir] * .5, cy + dy[dir] * .5);
        area += cx * (double)ny - nx * (double)cy;
        cx = nx;
        cy = ny;
        /* the pixels ahead, left and right of the way */
        l = dir == 0 ? IN(cx, cy - 1) : dir == 1 ? IN(cx, cy) : dir == 2 ? IN(cx - 1, cy) : IN(cx - 1, cy - 1);
        r = dir == 0 ? IN(cx, cy) : dir == 1 ? IN(cx - 1, cy) : dir == 2 ? IN(cx - 1, cy - 1) : IN(cx, cy - 1);
        if (!r) dir = (dir + 1) & 3;
        else if (l) dir = (dir + 3) & 3;
      } while ((cx != x || cy != y || dir != 0) && n < 40000000);
      if (fabs(area) / 2 < minarea || n < 4) continue;
      t = xalloc(sizeof(Pt) * (size_t)n);
      for (k = 0; k < 3; k++) {
        for (i = 0; i < n; i++) t[i] = add(mul(v[i], .5), mul(add(v[(i + n - 1) % n], v[(i + 1) % n]), .25));
        memcpy(v, t, sizeof(Pt) * (size_t)n);
      }
      free(t);
      fit_curve(v, n, 1, tol, path_sub(out, 1));
      if (out->s[out->n - 1].n < 2) path_del_sub(out, out->n - 1);
    }
#undef IN
  free(used);
  free(v);
}
int image_trace(Doc *d, int i, int colors, double detail) {
  Obj *o = d->s.v[i].o, *g;
  int w, h, k, j, it, x, y, dep = d->s.v[i].d, nk, made = 0;
  uint8_t *px, *lab, *t;
  size_t n, q;
  double (*c)[3], *cnt;
  int ord[64], rank[65];
  Mat m;
  double tol = .5 + (1 - CLAMP(detail, 0, 1)) * 1.6, small = 2 + (1 - CLAMP(detail, 0, 1)) * 60;
  if (o->kind != O_IMAGE || !o->im) return 0;
  colors = CLAMP(colors, 2, 64);
  px = shrink(o->im, &w, &h, 1200);
  n = (size_t)w * (size_t)h;
  lab = xalloc(n);
  t = xalloc(n);
  c = xalloc(sizeof(double[3]) * 64);
  cnt = xalloc(sizeof(double) * 64);
  /* start with colors far from each other, then let them settle */
  { double *gap = xalloc(sizeof(double) * n);
    size_t best = 0;
    for (q = 0; q < n; q++) {
      gap[q] = 1e9;
      if (px[q * 4 + 3] >= 128 && px[best * 4 + 3] < 128) best = q;
    }
    for (nk = 0; nk < colors; nk++) {
      double bd = 0;
      for (j = 0; j < 3; j++) c[nk][j] = px[best * 4 + (size_t)j];
      for (q = 0; q < n; q++) {
        double e = 0;
        if (px[q * 4 + 3] < 128) continue;
        for (j = 0; j < 3; j++) {
          double z = px[q * 4 + (size_t)j] - c[nk][j];
          e += z * z;
        }
        if (e < gap[q]) gap[q] = e;
        if (gap[q] > bd) {
          bd = gap[q];
          best = q;
        }
      }
      if (bd < 120) {
        nk++;
        break;
      }
    }
    free(gap);
  }
  for (it = 0; it < 12; it++) {
    double (*s)[3] = xalloc(sizeof(double[3]) * 64);
    memset(cnt, 0, sizeof(double) * 64);
    for (q = 0; q < n; q++) {
      double bd = 1e18;
      int b = 0;
      if (px[q * 4 + 3] < 128) {
        lab[q] = 255;
        continue;
      }
      for (k = 0; k < nk; k++) {
        double e = 0;
        for (j = 0; j < 3; j++) {
          double z = px[q * 4 + (size_t)j] - c[k][j];
          e += z * z;
        }
        if (e < bd) {
          bd = e;
          b = k;
        }
      }
      lab[q] = (uint8_t)b;
      cnt[b]++;
      for (j = 0; j < 3; j++) s[b][j] += px[q * 4 + (size_t)j];
    }
    for (k = 0; k < nk; k++) if (cnt[k] > 0) for (j = 0; j < 3; j++) c[k][j] = s[k][j] / cnt[k];
    free(s);
  }
  for (it = 0; it < 2; it++) {
    for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
        int v[9], nv = 0, a, b, best = 0, bl = lab[y * w + x];
        for (b = -1; b <= 1; b++) for (a = -1; a <= 1; a++) if (x + a >= 0 && x + a < w && y + b >= 0 && y + b < h) v[nv++] = lab[(y + b) * w + x + a];
        for (a = 0; a < nv; a++) {
          int z = 0;
          for (b = 0; b < nv; b++) z += v[b] == v[a];
          if (z > best || (z == best && v[a] == lab[y * w + x])) {
            best = z;
            bl = v[a];
          }
        }
        t[y * w + x] = (uint8_t)bl;
      }
    memcpy(lab, t, n);
  }
  memset(cnt, 0, sizeof(double) * 64);
  for (q = 0; q < n; q++) if (lab[q] != 255) cnt[lab[q]]++;
  for (k = 0; k < nk; k++) {
    ord[k] = k;
    for (j = k; j > 0 && cnt[ord[j]] > cnt[ord[j - 1]]; j--) {
      int z = ord[j];
      ord[j] = ord[j - 1];
      ord[j - 1] = z;
    }
  }
  for (k = 0; k < nk; k++) rank[ord[k]] = k;
  m = mat_mul(o->m, mat_scale((double)o->im->w / w, (double)o->im->h / h, pt(0, 0)));
  g = obj_new(d, O_GROUP);
  strcpy(g->name, "画像トレース");
  g->op = o->op;
  g->mode = o->mode;
  x = node_insert(d, i + 1, dep, g);
  for (k = 0; k < nk && cnt[ord[k]] > 0; k++) {
    Obj *s = obj_new(d, O_PATH);
    for (q = 0; q < n; q++) t[q] = lab[q] != 255 && rank[lab[q]] >= k;
    loops(t, w, h, tol, small, &s->path);
    if (!s->path.n) {
      obj_drop(s);
      continue;
    }
    path_xform(&s->path, m);
    paint_solid(&s->fill, (uint32_t)(c[ord[k]][0] + .5) << 16 | (uint32_t)(c[ord[k]][1] + .5) << 8 | (uint32_t)(c[ord[k]][2] + .5));
    node_insert(d, node_end(d, x), dep + 1, s);
    made++;
  }
  free(px);
  free(lab);
  free(t);
  free(c);
  free(cnt);
  if (!made) {
    node_remove(d, x);
    return 0;
  }
  node_remove(d, i);
  sel_none(d);
  d->s.v[i].sel = 1;
  return made;
}
