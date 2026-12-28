/*
 * Copyright © 2026 Yuichiro Nakada / Project cats-codec
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * test_cats.c - all the cats_*.h of 3D formats: what is written comes back, and damaged files do no harm.
 *
 *	cc -g -fsanitize=address,undefined test_cats.c -o test_cats -lm && ./test_cats [model files, to damage them as well]
 */
#include "cats_stl.h"
#include "cats_obj.h"
#include "cats_ply.h"
#include "cats_off.h"
#include "cats_3mf.h"
#include "cats_gltf.h"
#include "cats_fbx.h"
#include "cats_dae.h"
#include "cats_3ds.h"
#include "cats_blend.h"
#include <stdio.h>

typedef int (*dec_t)(const uint8_t *, size_t, const cats_scene_io *, cats_scene *);
typedef int (*enc_t)(const cats_scene *, const cats_scene_io *, uint8_t **, size_t *);
enum { TREE = 1, POLY = 2, MATS = 4, TEX = 8, UV = 16, SMOOTH = 32, UNIT = 64, MODS = 128, COL = 256, METAL = 512 };      /* what a format keeps */
static const struct { const char *ext; dec_t dec; enc_t enc; int keeps; } fmt[] = {
  { "stl", cats_stl_decode, cats_stl_encode, 0 }, { "obj", cats_obj_decode, cats_obj_encode, POLY | MATS | TEX | UV | SMOOTH | UNIT | METAL }, { "ply", cats_ply_decode, cats_ply_encode, POLY }, { "off", cats_off_decode, cats_off_encode, POLY },
  { "3mf", cats_3mf_decode, cats_3mf_encode, MATS | TEX | UV | UNIT }, { "glb", cats_gltf_decode, cats_glb_encode, TREE | MATS | TEX | UV | SMOOTH | UNIT | COL | METAL }, { "gltf", cats_gltf_decode, cats_gltf_encode, TREE | MATS | TEX | UV | SMOOTH | UNIT | COL | METAL },
  { "fbx", cats_fbx_decode, cats_fbx_encode, TREE | POLY | MATS | TEX | UV | SMOOTH | UNIT | COL }, { "dae", cats_dae_decode, cats_dae_encode, TREE | POLY | MATS | TEX | UV | SMOOTH | UNIT | COL }, { "blend", cats_blend_decode, cats_blend_encode, TREE | POLY | MATS | TEX | UV | SMOOTH | UNIT | MODS | COL | METAL },
  { "3ds", cats_3ds_decode, NULL, 0 } };
#define NFMT (sizeof fmt / sizeof *fmt)

static int bad, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { bad++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* files next to a model, in memory */
typedef struct { char name[8][64]; uint8_t *p[8]; size_t n[8]; int c; } box_t;
static int box_write(void *u, const char *path, const void *d, size_t n)
{
  box_t *b = (box_t *)u;
  if (b->c == 8) return 0;
  snprintf(b->name[b->c], 64, "%s", path);
  if (!(b->p[b->c] = (uint8_t *)malloc(n + 1))) return 0;
  memcpy(b->p[b->c], d, n), b->n[b->c++] = n;
  return 1;
}
static uint8_t *box_read(void *u, const char *path, size_t *n)
{
  box_t *b = (box_t *)u;
  for (int i = 0; i < b->c; i++) if (!strcmp(b->name[i], path)) {
      uint8_t *p = (uint8_t *)malloc(b->n[i] + 1);
      if (p) memcpy(p, b->p[i], b->n[i]), *n = b->n[i];
      return p;
    }
  return NULL;
}
static void box_free(box_t *b) { for (int i = 0; i < b->c; i++) free(b->p[i]); b->c = 0; }

static const uint8_t png[] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 1, 0, 0, 0, 1, 8, 2, 0, 0, 0, 0x90, 0x77, 0x53, 0xDE, 0, 0, 0, 12, 'I', 'D', 'A', 'T', 8, 0xD7, 0x63, 0xF8, 0xCF, 0xC0, 0, 0, 3, 1, 1, 0, 0x18, 0xDD, 0x8D, 0xB0, 0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82 };
static void sample(cats_scene *s)      /* an L-shaped prism (hollow faces) with two materials, and a smooth box as its child */
{
  static const double L[6][2] = { { 0, 0 }, { 3, 0 }, { 3, 1 }, { 1, 1 }, { 1, 2 }, { 0, 2 } }, t[3] = { 4, -2, 1 }, sc[3] = { 1, 2, .5 }, q[4] = { .5, .5, .5, .5 };
  static const uint32_t cube[6][4] = { { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 } };
  uint8_t *d = (uint8_t *)malloc(sizeof png);
  int32_t a, b, m, n, p;
  uint32_t v[6];
  cats_scene_init(s), s->up = CATS_UP_Z, s->unit = 1;
  a = cats_scene_material(s, "赤 \"red\" & <1>"), b = cats_scene_material(s, "tex");
  s->material[a].color[0] = .8f, s->material[a].color[1] = .1f, s->material[a].color[2] = .05f, s->material[a].metallic = .25f, s->material[a].roughness = .3f;
  memcpy(d, png, sizeof png);
  p = cats_scene_picture(s, "pic", "pic.png", d, sizeof png);
  s->material[b].picture = p, s->material[b].color[0] = s->material[b].color[1] = s->material[b].color[2] = 1;
  m = cats_scene_mesh(s, "L"), cats_mesh_attr(s, m, CATS_UV), cats_mesh_attr(s, m, CATS_COLOR);
  for (int i = 0; i < 12; i++) cats_mesh_vertex(s, m, L[i % 6][0], L[i % 6][1], i / 6);
  for (uint32_t i = 0; i < 6; i++) v[i] = 5 - i;
  cats_mesh_face(s, m, 6, v, a, 0);
  for (uint32_t i = 0; i < 6; i++) v[i] = 6 + i;
  cats_mesh_face(s, m, 6, v, b, 0);
  for (uint32_t i = 0; i < 6; i++) {
    uint32_t w[4] = { i, (i + 1) % 6, (i + 1) % 6 + 6, i + 6 };
    cats_mesh_face(s, m, 4, w, i % 2 ? a : b, 0);
  }
  for (uint32_t c = 0; c < s->mesh[m].nc; c++) s->mesh[m].uv[c * 2] = (float)(c % 4) / 4, s->mesh[m].uv[c * 2 + 1] = (float)(c % 3) / 4, s->mesh[m].color[c * 4] = (float)(c % 5) / 5;
  n = cats_scene_node(s, "L 形", -1, m);
  cats_mat_trs(t, q, sc, s->node[n].m);
  m = cats_scene_mesh(s, "box");
  for (int i = 0; i < 8; i++) cats_mesh_vertex(s, m, i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : -1);
  for (int i = 0; i < 6; i++) cats_mesh_face(s, m, 4, cube[i], a, 1);
  n = cats_scene_node(s, "child", n, m), s->node[n].m[3] = 5, s->node[n].m[0] = -1;      /* turned inside out by its matrix */
  s->node[n].mirror = 2, s->node[n].mirror_merge = .01, s->node[n].subdiv = 1;
}
static double measure(const cats_scene *s, double lo[3], double hi[3], uint32_t *faces)      /* the volume with the real side out */
{
  double vol = 0;
  *faces = 0;
  for (int k = 0; k < 3; k++) lo[k] = 1e300, hi[k] = -1e300;
  for (uint32_t i = 0; i < s->nnode; i++) if (cats__shown(s, i)) {
      const cats_mesh *m = &s->mesh[s->node[i].mesh];
      double w[12], p[3][3], v = 0;
      uint32_t *t = (uint32_t *)malloc((size_t)cats_mesh_most(m) * 12);
      cats_scene_world(s, i, w);
      for (uint32_t k = 0; k < m->nv; k++) {
        cats_mat_pt(w, m->pos + (size_t)k * 3, p[0]);
        for (int z = 0; z < 3; z++) lo[z] = fmin(lo[z], p[0][z]), hi[z] = fmax(hi[z], p[0][z]);
      }
      for (uint32_t f = 0; f < m->nf; f++) for (uint32_t k = 0, n = cats_mesh_tris(m, f, t); k < n; k++) {
          for (int z = 0; z < 3; z++) cats_mat_pt(w, m->pos + (size_t)m->corner[t[k * 3 + (uint32_t)z]] * 3, p[z]);
          v += (p[0][0] * (p[1][1] * p[2][2] - p[1][2] * p[2][1]) + p[0][1] * (p[1][2] * p[2][0] - p[1][0] * p[2][2]) + p[0][2] * (p[1][0] * p[2][1] - p[1][1] * p[2][0])) / 6;
        }
      vol += cats_mat_det(w) < 0 ? -v : v, *faces += m->nf;
      free(t);
    }
  return vol;
}
static const cats_mesh *textured(const cats_scene *s, int32_t *mat)
{
  for (uint32_t i = 0; i < s->nmesh; i++) for (uint32_t f = 0; f < s->mesh[i].nf; f++) if ((*mat = s->mesh[i].mat[f]) >= 0 && s->material[*mat].picture >= 0) return &s->mesh[i];
  return NULL;
}
static void round_trip(size_t k)
{
  cats_scene a, b;
  box_t box = { { { 0 } }, { NULL }, { 0 }, 0 };
  cats_scene_io io = { &box, "model", box_read, box_write };
  uint8_t *p = NULL;
  size_t n = 0;
  double l0[3], h0[3], l1[3], h1[3], v0, v1;
  uint32_t f0, f1;
  const char *e = fmt[k].ext;
  int keeps = fmt[k].keeps, rc;
  sample(&a), v0 = measure(&a, l0, h0, &f0);
  CHECK(fabs(v0 - 12) < 1e-9 && f0 == 14, "sample: %g, %u faces", v0, (unsigned)f0);      /* 4 * (1 * 2 * .5) and 8 * 1 */
  rc = fmt[k].enc(&a, &io, &p, &n);
  CHECK(rc == CATS_OK && p && n, "%s: writing gives %d", e, rc);
  rc = p ? fmt[k].dec(p, n, &io, &b) : 1;
  CHECK(rc == CATS_OK, "%s: reading gives %d", e, rc);
  if (!rc) {
    int32_t m = -1;
    const cats_mesh *t;
    CHECK(!(keeps & UNIT) == !(b.unit > 0 && b.up != CATS_UP_UNKNOWN), "%s: unit %g, up %d", e, b.unit, b.up);
    cats_scene_convert(&b, CATS_UP_Z, 1);
    v1 = measure(&b, l1, h1, &f1);
    CHECK(fabs(v1 - v0) < 1e-3, "%s: volume %g, not %g", e, v1, v0);
    for (int i = 0; i < 3; i++) CHECK(fabs(l0[i] - l1[i]) < 1e-3 && fabs(h0[i] - h1[i]) < 1e-3, "%s: axis %d from %g to %g, not %g to %g", e, i, l1[i], h1[i], l0[i], h0[i]);
    CHECK(f1 == (keeps & POLY ? 14 : 32), "%s: %u faces", e, (unsigned)f1);
    if (keeps & TREE) {
      int up = 0;
      for (uint32_t i = 0; i < b.nnode; i++) if (!strcmp(b.node[i].name, "child")) up = b.node[i].parent >= 0 && !strcmp(b.node[b.node[i].parent].name, "L 形");
      CHECK(up, "%s: the parent is lost", e);
    }
    if (keeps & MATS) {
      int hit = 0;
      for (uint32_t i = 0; i < b.nmaterial; i++) hit |= fabs(b.material[i].color[0] - .8) < .01 && fabs(b.material[i].color[1] - .1) < .01 && fabs(b.material[i].color[2] - .05) < .01 && (!(keeps & METAL) || (fabs(b.material[i].metallic - .25) < .01 && fabs(b.material[i].roughness - .3) < .01));
      CHECK(hit, "%s: the red material is lost", e);
    }
    if (keeps & TEX) {
      t = textured(&b, &m);
      CHECK(t && b.picture[b.material[m].picture].size == sizeof png && !memcmp(b.picture[b.material[m].picture].data, png, sizeof png), "%s: the picture is lost", e);
      CHECK(t && t->uv, "%s: no UVs", e);
      if (t && t->uv) {
        double most = 0;
        for (uint32_t c = 0; c < t->nc; c++) most = fmax(most, t->uv[c * 2]);
        CHECK(fabs(most - .75) < 1e-4, "%s: UVs up to %g", e, most);
      }
      if (t && keeps & COL) {
        double most = 0;
        for (uint32_t c = 0; c < t->nc && t->color; c++) most = fmax(most, t->color[c * 4]);
        CHECK(fabs(most - .8) < .01, "%s: colours up to %g", e, most);
      }
    }
    if (keeps & SMOOTH) {
      uint32_t s = 0;
      for (uint32_t i = 0; i < b.nmesh; i++) for (uint32_t f = 0; f < b.mesh[i].nf; f++) s += b.mesh[i].smooth[f] != 0;
      CHECK(s == (keeps & POLY ? 6 : 12), "%s: %u smooth faces", e, (unsigned)s);
    }
    if (keeps & MODS) {
      int hit = 0;
      for (uint32_t i = 0; i < b.nnode; i++) hit |= b.node[i].mirror == 2 && b.node[i].subdiv == 1 && fabs(b.node[i].mirror_merge - .01) < 1e-6;
      CHECK(hit, "%s: the modifiers are lost", e);
    }
    cats_scene_free(&b);
  }
  free(p), box_free(&box), cats_scene_free(&a);
}
static void parts(void)      /* what the headers share */
{
  cats_scene s;
  double lo[3], hi[3], v;
  uint32_t f;
  sample(&s);
  CHECK(cats_scene_mirror(&s, 1) == CATS_OK, "mirror");
  v = measure(&s, lo, hi, &f);
  CHECK(fabs(v - 4 - 16) < 1e-9 && f == 20, "mirrored: volume %g, %u faces", v, (unsigned)f);
  cats_scene_convert(&s, CATS_UP_Y, .001);
  v = measure(&s, lo, hi, &f);
  CHECK(fabs(v * 1e-9 - 20) < 1e-6, "in millimetres: %g", v);
  cats_scene_free(&s);
}

/* a 3DS file by hand: a tetrahedron with a material and UVs */
static void ck(cats_bytes *b, unsigned id, const cats_bytes *in) { cats_put_u16(b, id), cats_put_u32(b, (uint32_t)in->n + 6), cats_put(b, in->p, in->n); }
static void wrap(cats_bytes *b, unsigned id) { cats_bytes o = { NULL, 0, 0, 0 }; ck(&o, id, b); free(b->p); *b = o; }
static uint8_t *make_3ds(size_t *n)
{
  static const float p[4][3] = { { 0, 0, 0 }, { 6, 0, 0 }, { 0, 6, 0 }, { 0, 0, 6 } };
  static const uint16_t t[4][3] = { { 0, 2, 1 }, { 0, 1, 3 }, { 0, 3, 2 }, { 1, 2, 3 } };
  cats_bytes all = { NULL, 0, 0, 0 }, tri = all, x = all, fa = all, mat = all;
  cats_put_u16(&x, 4);
  for (int i = 0; i < 12; i++) cats_put_f32(&x, p[i / 3][i % 3]);
  wrap(&x, 0x4110), cats_put(&tri, x.p, x.n), free(x.p), memset(&x, 0, sizeof x);
  cats_put_u16(&x, 4);
  for (int i = 0; i < 8; i++) cats_put_f32(&x, i / 8.);
  wrap(&x, 0x4140), cats_put(&tri, x.p, x.n), free(x.p), memset(&x, 0, sizeof x);
  cats_put_u16(&fa, 4);
  for (int i = 0; i < 4; i++) cats_put_u16(&fa, t[i][0]), cats_put_u16(&fa, t[i][1]), cats_put_u16(&fa, t[i][2]), cats_put_u16(&fa, 7);
  cats_put(&x, "blue", 5), cats_put_u16(&x, 2), cats_put_u16(&x, 0), cats_put_u16(&x, 2);
  wrap(&x, 0x4130), cats_put(&fa, x.p, x.n), free(x.p), memset(&x, 0, sizeof x);
  wrap(&fa, 0x4120), cats_put(&tri, fa.p, fa.n), free(fa.p);
  wrap(&tri, 0x4100), cats_put(&x, "tetra", 6), cats_put(&x, tri.p, tri.n), free(tri.p), wrap(&x, 0x4000);
  cats_put(&mat, "blue", 5), wrap(&mat, 0xA000);
  { cats_bytes c = { NULL, 0, 0, 0 }; cats_put_u8(&c, 0), cats_put_u8(&c, 0), cats_put_u8(&c, 255), wrap(&c, 0x0011), wrap(&c, 0xA020), cats_put(&mat, c.p, c.n), free(c.p); }
  wrap(&mat, 0xAFFF), cats_put(&all, mat.p, mat.n), cats_put(&all, x.p, x.n), free(mat.p), free(x.p);
  wrap(&all, 0x3D3D), wrap(&all, 0x4D4D);
  *n = all.n;
  return all.p;
}
static void three_ds(void)
{
  size_t n;
  uint8_t *p = make_3ds(&n);
  cats_scene s;
  double lo[3], hi[3], v;
  uint32_t f;
  int rc = cats_3ds_decode(p, n, NULL, &s);
  CHECK(rc == CATS_OK, "3ds: %d", rc);
  if (!rc) {
    v = measure(&s, lo, hi, &f);
    CHECK(fabs(v - 36) < 1e-6 && f == 4 && s.up == CATS_UP_Z, "3ds: volume %g, %u faces", v, (unsigned)f);
    CHECK(s.nmaterial == 1 && s.material[0].color[2] > .99 && s.material[0].color[0] < .01 && s.mesh[0].uv && s.mesh[0].mat[0] == 0 && s.mesh[0].mat[1] < 0, "3ds: material");
    cats_scene_free(&s);
  }
  free(p);
}

static uint32_t seed = 12345;
static uint32_t rnd(void) { return seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5; }
static void damage(size_t k, const uint8_t *src, size_t n, int times)      /* only the sanitizers and a crash can fail here */
{
  for (int i = 0; i < times; i++) {
    size_t cut = i % 4 == 0 ? rnd() % (n + 1) : n;
    uint8_t *p = (uint8_t *)malloc(cut ? cut : 1);            /* exactly as long, so that reading past it shows */
    cats_scene s;
    memcpy(p, src, cut);
    for (uint32_t j = i % 4 ? 1 + rnd() % 8 : 0; j && cut; j--) {
      size_t at = rnd() % (i % 3 ? cut : cut < 600 ? cut : 600);
      static const uint8_t odd[] = { 0, 1, 0x7F, 0x80, 0xFF, '-', '9', 'e' };
      p[at] = i & 1 ? odd[rnd() % 8] : (uint8_t)rnd();
      if (i % 5 == 0) for (size_t z = 1; z < 4 && at + z < cut; z++) p[at + z] = 0xFF;
    }
    if (fmt[k].dec(p, cut, NULL, &s) == CATS_OK) {
      uint8_t *o = NULL;
      size_t on;
      for (uint32_t a = 0; a < s.nmesh; a++) for (uint32_t c = 0; c < s.mesh[a].nc; c++) if (s.mesh[a].corner[c] >= s.mesh[a].nv) {
            CHECK(0, "%s: a corner without a vertex", fmt[k].ext);
            break;
          }
      if (i % 8 == 1 && s.nmesh < 1000 && fmt[(size_t)i / 8 % (NFMT - 1)].enc(&s, NULL, &o, &on) == CATS_OK) free(o);      /* what is odd in it must not hurt a writer either */
      cats_scene_free(&s);
    }
    free(p);
  }
}
static uint8_t *load(const char *path, size_t *n)
{
  FILE *f = fopen(path, "rb");
  uint8_t *p = NULL;
  long l;
  if (!f) return NULL;
  if (!fseek(f, 0, SEEK_END) && (l = ftell(f)) >= 0 && !fseek(f, 0, SEEK_SET) && (p = (uint8_t *)malloc((size_t)l + 1))) *n = fread(p, 1, (size_t)l, f);
  fclose(f);
  return p;
}
int main(int argc, char **argv)
{
  if (getenv("CATS_SEED")) seed = (uint32_t)atoi(getenv("CATS_SEED")) * 2654435769u | 1;      /* other damage */
  for (size_t k = 0; k < NFMT; k++) if (fmt[k].enc) round_trip(k);
  parts(), three_ds();
  for (size_t k = 0; k < NFMT; k++) {
    cats_scene s;
    uint8_t *p = NULL;
    size_t n = 0;
    sample(&s);
    if (fmt[k].enc) fmt[k].enc(&s, NULL, &p, &n);
    else p = make_3ds(&n);
    if (p) damage(k, p, n, k == 9 ? 600 : 2000);
    free(p), cats_scene_free(&s);
  }
  for (int i = 1; i < argc; i++) {
    const char *e = strrchr(argv[i], '.');
    size_t n = 0;
    uint8_t *p = load(argv[i], &n);
    for (size_t k = 0; k < NFMT && p && e; k++) if (!strcmp(e + 1, fmt[k].ext)) {
        cats_scene s;
        int rc = fmt[k].dec(p, n, NULL, &s);
        CHECK(rc == CATS_OK, "%s: %d", argv[i], rc);
        if (!rc) cats_scene_free(&s);
        damage(k, p, n, n < 1 << 20 ? 300 : 20);
      }
    CHECK(p != NULL, "%s: cannot be read", argv[i]);
    free(p);
  }
  printf("%d checks, %d failed\n", checks, bad);
  return bad != 0;
}
