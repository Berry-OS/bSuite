/*
 * bSuite
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * draw3d.h - lines, letters and small pictures over the scene of b3D and bCad, drawn with OpenGL.  Included once per app.
 */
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
