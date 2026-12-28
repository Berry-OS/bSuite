/*
 * Copyright © 2026 Yuichiro Nakada / Project cats-codec
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * cats_blend.h - Blender files, in one header.  C99, needs nothing else, not even Blender.
 *
 * Basic usage:
 *	cats_scene s;
 *	if (cats_blend_decode(data, size, &io, &s) == CATS_OK) { // io may be NULL: then without textures in other files
 *		...                                              // see cats_stl.h for what to do with a scene
 *		uint8_t *out; size_t out_size;
 *		if (cats_blend_encode(&s, NULL, &out, &out_size) == CATS_OK) cats_free(out);
 *		cats_scene_free(&s);
 *	}
 *
 * Reads the files of all versions from 2.4 to 5.x, plain, gzip and Zstandard, 32 and 64 bits, both byte orders: mesh
 * objects with their parents, materials (Principled, Diffuse and Emission nodes, or the colours of old ones), UVs,
 * colours and textures, also packed ones.  A mirror and a subdivision modifier are passed on in the node; no other
 * modifier is applied.  Objects outside of the visible collections come as hidden.  Curves, text and the like are
 * counted in skipped.  Poses of armatures are not computed, except where an older file has stored the result.
 */
#ifndef CATS_BLEND_H
#define CATS_BLEND_H
/* ==== part: mesh ==== the same in every cats_*.h model codec; cats_sync.py keeps it so
 * What every decoder gives and every encoder takes: polygon meshes, placed by a tree of nodes, with materials
 * and pictures.  Normals, UVs and colours belong to corners.  Every codec has the same two functions:
 *	int cats_X_decode(const uint8_t *src, size_t n, const cats_scene_io *io, cats_scene *out);
 *	int cats_X_encode(const cats_scene *in, const cats_scene_io *io, uint8_t **out, size_t *out_n);
 * io reaches the files next to the model (.mtl, .bin, textures); NULL: do without them.  After an error *out is
 * empty.  Damaged input gives an error or a part of the model, never an access outside of a buffer.
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#ifdef __cplusplus
extern "C" {
#endif
/* ---- common cats API (identical in every cats_*.h; defined once) ---- */
#ifndef CATS_COMMON_API_V1
#define CATS_COMMON_API_V1
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
enum {
  CATS_OK = 0,
  CATS_ERR_ARG = -1,
  CATS_ERR_FORMAT = -2,      /* input is not this format */
  CATS_ERR_DECODE = -3,      /* corrupt or unsupported stream */
  CATS_ERR_ENCODE = -4,
  CATS_ERR_NOMEM = -5,
  CATS_ERR_UNSUPPORTED = -6  /* this codec has no encoder/decoder */
};
/* RGBA, 8 bits per channel, row-major, no padding. pixels are malloc'd. */
typedef struct cats_image {
  unsigned width, height;
  uint8_t *rgba;
} cats_image;
/* Interleaved signed PCM. bits = significant bits per sample (8..32). */
typedef struct cats_audio {
  size_t frames;
  unsigned channels, sample_rate, bits;
  int32_t *pcm;
} cats_audio;
/* Encoder options; 0 selects the codec default. NULL is accepted. */
typedef struct cats_options {
  int quality;   /* image: JPEG 1-100; audio: Vorbis 0-10 */
  int bitrate;   /* audio, bits per second (MP3) */
} cats_options;
static inline void cats_free(void *p)
{
  free(p);
}
static inline void cats_image_free(cats_image *im)
{
  if (im) {
    free(im->rgba);
    memset(im, 0, sizeof *im);
  }
}
static inline void cats_audio_free(cats_audio *au)
{
  if (au) {
    free(au->pcm);
    memset(au, 0, sizeof *au);
  }
}
static inline int cats__image_alloc(cats_image *im, unsigned w, unsigned h)
{
  memset(im, 0, sizeof *im);
  if (!w || !h || w > 65535u || h > 65535u) {
    return CATS_ERR_FORMAT;
  }
  im->rgba = (uint8_t *)calloc((size_t)w * h, 4);
  if (!im->rgba) {
    return CATS_ERR_NOMEM;
  }
  im->width = w;
  im->height = h;
  return CATS_OK;
}
/* expand 1..4 channel samples to RGBA */
static inline void cats__expand_rgba(cats_image *im, const uint8_t *src, unsigned ch)
{
  size_t i, n = (size_t)im->width * im->height;
  for (i = 0; i < n; i++) {
    uint8_t *d = im->rgba + i * 4;
    const uint8_t *s = src + i * ch;
    if (ch < 3) {
      d[0] = d[1] = d[2] = s[0];
      d[3] = ch == 2 ? s[1] : 255;
    } else {
      d[0] = s[0];
      d[1] = s[1];
      d[2] = s[2];
      d[3] = ch == 4 ? s[3] : 255;
    }
  }
}
static inline int cats__has_alpha(const cats_image *im)
{
  size_t i, n = (size_t)im->width * im->height;
  for (i = 0; i < n; i++) {
    if (im->rgba[i * 4 + 3] != 255) {
      return 1;
    }
  }
  return 0;
}
static inline uint8_t *cats__pack_rgb(const cats_image *im)
{
  size_t i, n = (size_t)im->width * im->height;
  uint8_t *o = (uint8_t *)malloc(n * 3 + 1);
  if (!o) {
    return NULL;
  }
  for (i = 0; i < n; i++) {
    o[i * 3] = im->rgba[i * 4];
    o[i * 3 + 1] = im->rgba[i * 4 + 1];
    o[i * 3 + 2] = im->rgba[i * 4 + 2];
  }
  return o;
}
typedef struct cats__buf {
  uint8_t *b;
  size_t n, cap;
} cats__buf;
static inline int cats__buf_sink(void *u, const uint8_t *p, size_t n)
{
  cats__buf *o = (cats__buf *)u;
  if (o->n + n > o->cap) {
    size_t c = o->cap ? o->cap : 4096;
    uint8_t *t;
    while (c < o->n + n) {
      c *= 2;
    }
    t = (uint8_t *)realloc(o->b, c);
    if (!t) {
      return -1;
    }
    o->b = t;
    o->cap = c;
  }
  memcpy(o->b + o->n, p, n);
  o->n += n;
  return 0;
}
/* interleaved int32 (any bit depth) -> malloc'd int16 */
static inline int16_t *cats__audio_s16(const cats_audio *a)
{
  size_t i, n = a->frames * a->channels;
  int16_t *o = (int16_t *)malloc(n * sizeof *o + 2);
  if (!o) {
    return NULL;
  }
  for (i = 0; i < n; i++) {
    int32_t v = a->pcm[i];
    if (a->bits > 16) {
      v = (int32_t)(((int64_t)v + (1LL << (a->bits - 17))) >> (a->bits - 16));
      if (v > 32767) {
        v = 32767;
      }
    } else if (a->bits < 16) {
      v *= 1 << (16 - a->bits);
    }
    o[i] = (int16_t)v;
  }
  return o;
}
/* malloc'd int16 -> cats_audio (takes a copy) */
static inline int cats__audio_from_s16(cats_audio *a, const int16_t *p, size_t frames, unsigned ch, unsigned rate)
{
  size_t i, n = frames * ch;
  memset(a, 0, sizeof *a);
  a->pcm = (int32_t *)malloc(n * sizeof(int32_t) + 4);
  if (!a->pcm) {
    return CATS_ERR_NOMEM;
  }
  for (i = 0; i < n; i++) {
    a->pcm[i] = p[i];
  }
  a->frames = frames;
  a->channels = ch;
  a->sample_rate = rate;
  a->bits = 16;
  return CATS_OK;
}
#endif /* CATS_COMMON_API_V1 */
#ifndef CATS_MESH_API_V1
#define CATS_MESH_API_V1
/* ---- the scene ---- */
typedef struct cats_mesh {
  char name[64];
  uint32_t nv, nf, nc;       /* vertices, faces, corners */
  double *pos;               /* 3 per vertex */
  uint32_t *face;            /* face f has the corners face[f] .. face[f + 1] - 1, counterclockwise from outside */
  uint32_t *corner;          /* the vertex of a corner */
  int32_t *mat;              /* per face: a material of the scene, or -1 */
  uint8_t *smooth;           /* per face */
  float *uv;                 /* 2 per corner, (0, 0) lower left; or NULL */
  float *normal;             /* 3 per corner; or NULL */
  float *color;              /* 4 per corner, linear; or NULL */
  uint32_t cap_v, cap_f, cap_c;
} cats_mesh;
typedef struct cats_material {
  char name[64];
  float color[4];            /* linear, with alpha */
  float metallic, roughness, emission[3];
  int32_t picture;           /* the texture of the colour, or -1 */
} cats_material;
typedef struct cats_picture {
  char name[64], path[512];  /* path: as the model has it */
  uint8_t *data;             /* a file (png, jpeg, ...); NULL when it was not found */
  size_t size;
} cats_picture;
typedef struct cats_node {
  char name[64];
  int32_t parent, mesh;      /* or -1 */
  double m[12];              /* 3 rows of 4: to the parent */
  uint8_t hidden;
  uint8_t mirror;            /* what the format leaves to a modifier: copies across x (1), y (2), z (4) of the node */
  uint8_t subdiv;            /* Catmull-Clark steps */
  double mirror_merge;       /* vertices nearer than this to the mirror become one with their copy; 0: they stay two */
} cats_node;
enum { CATS_UP_UNKNOWN, CATS_UP_Y, CATS_UP_Z };
typedef struct cats_scene {
  cats_mesh *mesh;
  cats_node *node;
  cats_material *material;
  cats_picture *picture;
  uint32_t nmesh, nnode, nmaterial, npicture;
  uint32_t cap_mesh, cap_node, cap_material, cap_picture;
  int up;
  double unit;               /* metres; 0: the file does not say */
  uint32_t skipped;          /* objects of kinds that are no meshes (curves, text, ...) */
  int err;                   /* the first error while building; it stays */
} cats_scene;
/* Files next to the model.  name: the model's own name without extension, for files written beside it */
typedef struct cats_scene_io {
  void *user;
  const char *name;
  uint8_t *(*read)(void *user, const char *path, size_t *n);     /* malloc'd, or NULL */
  int (*write)(void *user, const char *path, const void *p, size_t n);
} cats_scene_io;

/* ---- building ---- */
/* room for `more` further elements of `size` bytes */
static inline int cats__room(cats_scene *s, void **p, uint32_t *cap, uint32_t n, uint32_t more, size_t size)
{
  uint64_t want = (uint64_t)n + more, c = *cap;
  void *q;
  if (want <= c) return 1;
  c = c + c / 2 + 16;
  if (c < want) c = want;
  if (c > 0x7FFFFFF0u || c > SIZE_MAX / size || !(q = realloc(*p, (size_t)c * size))) {
    if (!s->err) s->err = CATS_ERR_NOMEM;
    return 0;
  }
  memset((char *)q + (size_t)*cap * size, 0, ((size_t)c - *cap) * size);
  *p = q;
  *cap = (uint32_t)c;
  return 1;
}
static inline void cats__name(char *o, size_t cap, const char *s, size_t n)    /* cut between characters */
{
  while (n && (*s == ' ' || *s == '\t')) s++, n--;
  while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == 0)) n--;
  if (n > cap - 1) {
    n = cap - 1;
    while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
  }
  memmove(o, s, n);
  o[n] = 0;
  for (size_t i = 0; i < n; i++) if ((unsigned char)o[i] < 32) o[i] = ' ';
}
static inline void cats_scene_init(cats_scene *s)
{
  memset(s, 0, sizeof *s);
}
static inline void cats_scene_free(cats_scene *s)
{
  if (!s) return;
  for (uint32_t i = 0; i < s->nmesh; i++) {
    cats_mesh *m = &s->mesh[i];
    free(m->pos), free(m->face), free(m->corner), free(m->mat), free(m->smooth), free(m->uv), free(m->normal), free(m->color);
  }
  for (uint32_t i = 0; i < s->npicture; i++) free(s->picture[i].data);
  free(s->mesh), free(s->node), free(s->material), free(s->picture);
  memset(s, 0, sizeof *s);
}
/* These return the index of the new element, or -1.  They may move the others: keep numbers, not pointers. */
static inline int32_t cats_scene_mesh(cats_scene *s, const char *name)
{
  if (!cats__room(s, (void **)&s->mesh, &s->cap_mesh, s->nmesh, 1, sizeof *s->mesh)) return -1;
  if (name) cats__name(s->mesh[s->nmesh].name, 64, name, strlen(name));
  return (int32_t)s->nmesh++;
}
static inline int32_t cats_scene_node(cats_scene *s, const char *name, int32_t parent, int32_t mesh)
{
  cats_node *n;
  if (!cats__room(s, (void **)&s->node, &s->cap_node, s->nnode, 1, sizeof *s->node)) return -1;
  n = &s->node[s->nnode];
  if (name) cats__name(n->name, 64, name, strlen(name));
  n->parent = parent, n->mesh = mesh;
  n->m[0] = n->m[5] = n->m[10] = 1;
  return (int32_t)s->nnode++;
}
static inline int32_t cats_scene_material(cats_scene *s, const char *name)
{
  cats_material *m;
  if (!cats__room(s, (void **)&s->material, &s->cap_material, s->nmaterial, 1, sizeof *s->material)) return -1;
  m = &s->material[s->nmaterial];
  if (name) cats__name(m->name, 64, name, strlen(name));
  m->color[0] = m->color[1] = m->color[2] = .8f, m->color[3] = 1, m->roughness = .5f, m->picture = -1;
  return (int32_t)s->nmaterial++;
}
static inline int32_t cats_scene_picture(cats_scene *s, const char *name, const char *path, uint8_t *data, size_t n)      /* takes data */
{
  if (!cats__room(s, (void **)&s->picture, &s->cap_picture, s->npicture, 1, sizeof *s->picture)) {
    free(data);
    return -1;
  }
  cats__name(s->picture[s->npicture].name, 64, name ? name : "", name ? strlen(name) : 0);
  cats__name(s->picture[s->npicture].path, 512, path ? path : "", path ? strlen(path) : 0);
  s->picture[s->npicture].data = data, s->picture[s->npicture].size = data ? n : 0;
  return (int32_t)s->npicture++;
}
/* a picture in a file next to the model; the same path gives the same one */
static inline int32_t cats_scene_picture_file(cats_scene *s, const cats_scene_io *io, const char *path)
{
  const char *b = path, *q;
  char p[512];
  uint8_t *d = NULL;
  size_t n = 0, i;
  cats__name(p, sizeof p, path, strlen(path));
  if (!*p) return -1;
  for (i = 0; i < s->npicture; i++) if (!strcmp(s->picture[i].path, p)) return (int32_t)i;
  for (q = b = p; *q; q++) if (*q == '/' || *q == '\\') b = q + 1;
  if (io && io->read) {
    if (!(d = io->read(io->user, p, &n)) && strchr(p, '\\')) {                 /* from a Windows computer */
      char t[512];
      memcpy(t, p, sizeof t);
      for (char *c = t; *c; c++) if (*c == '\\') *c = '/';
      d = io->read(io->user, t, &n);
    }
    if (!d && b != p) d = io->read(io->user, b, &n);                          /* or simply beside the model */
  }
  return cats_scene_picture(s, b, p, d, n);
}
static inline int64_t cats_mesh_vertex(cats_scene *s, int32_t mesh, double x, double y, double z)
{
  cats_mesh *m = &s->mesh[mesh];
  double *p;
  if (!cats__room(s, (void **)&m->pos, &m->cap_v, m->nv, 1, 3 * sizeof(double))) return -1;
  p = m->pos + (size_t)m->nv * 3;
  p[0] = isfinite(x) ? x : 0, p[1] = isfinite(y) ? y : 0, p[2] = isfinite(z) ? z : 0;
  return m->nv++;
}
enum { CATS_UV = 1, CATS_NORMAL = 2, CATS_COLOR = 4 };
static inline int cats_mesh_attr(cats_scene *s, int32_t mesh, int what)        /* room for them, also at the corners that are there: 0 (colours: 1) */
{
  cats_mesh *m = &s->mesh[mesh];
  size_t c = m->cap_c ? m->cap_c : 1;
  if (what & CATS_UV && !m->uv && !(m->uv = (float *)calloc(c, 8))) s->err = CATS_ERR_NOMEM;
  if (what & CATS_NORMAL && !m->normal && !(m->normal = (float *)calloc(c, 12))) s->err = CATS_ERR_NOMEM;
  if (what & CATS_COLOR && !m->color) {
    if (!(m->color = (float *)calloc(c, 16))) s->err = CATS_ERR_NOMEM;
    else for (size_t i = 0; i < c * 4; i++) m->color[i] = 1;
  }
  return !s->err;
}
/* A face; its first corner, or -1 when it has fewer than 3 different corners or names a vertex that is not there.
 * A vertex named twice in a row counts once, so corners may move up: see `at` (n entries, or NULL): which v a corner has. */
static inline int64_t cats_mesh_face_at(cats_scene *s, int32_t mesh, uint32_t n, const uint32_t *v, int32_t mat, int smooth, uint32_t *at)
{
  cats_mesh *m = &s->mesh[mesh];
  uint32_t k = 0, c0 = m->nc, cf = m->cap_f, cm = m->cap_f, cs = m->cap_f, cc = m->cap_c;
  if (n < 3 || n > 1u << 24) return -1;
  for (uint32_t i = 0; i < n; i++) if (v[i] >= m->nv) return -1;
  if (m->nc + (uint64_t)n > m->cap_c || !m->corner) {
    uint32_t c = cc, *caps = &m->cap_c, t;
    if (!cats__room(s, (void **)&m->corner, &c, m->nc, n, 4)) return -1;
#define CATS__GROW(p, w) if (m->p) { void *q = realloc(m->p, (size_t)c * (w)); if (!q) { s->err = CATS_ERR_NOMEM; return -1; } m->p = (float *)q; memset((char *)q + (size_t)cc * (w), 0, (size_t)(c - cc) * (w)); }
    CATS__GROW(uv, 8)
    CATS__GROW(normal, 12)
    CATS__GROW(color, 16)
#undef CATS__GROW
    if (m->color) for (t = cc; t < c; t++) m->color[t * (size_t)4] = m->color[t * (size_t)4 + 1] = m->color[t * (size_t)4 + 2] = m->color[t * (size_t)4 + 3] = 1;
    *caps = c;
  }
  if (!cats__room(s, (void **)&m->mat, &cm, m->nf, 2, 4) || !cats__room(s, (void **)&m->smooth, &cs, m->nf, 2, 1) || !cats__room(s, (void **)&m->face, &cf, m->nf, 2, 4)) return -1;
  m->cap_f = cf;
  for (uint32_t i = 0; i < n; i++) {
    if (k ? v[i] == m->corner[c0 + k - 1] : 0) continue;
    if (i == n - 1 && k && v[i] == m->corner[c0]) continue;
    if (at) at[k] = i;
    m->corner[c0 + k++] = v[i];
  }
  if (k < 3) return -1;
  m->face[m->nf] = c0;
  m->mat[m->nf] = mat, m->smooth[m->nf] = (uint8_t)!!smooth;
  m->face[++m->nf] = m->nc = c0 + k;
  return c0;
}
static inline int64_t cats_mesh_face(cats_scene *s, int32_t mesh, uint32_t n, const uint32_t *v, int32_t mat, int smooth)
{
  return cats_mesh_face_at(s, mesh, n, v, mat, smooth, NULL);
}
static inline void cats__mesh_drop(cats_scene *s)      /* the last one */
{
  cats_mesh *m = &s->mesh[--s->nmesh];
  free(m->pos), free(m->face), free(m->corner), free(m->mat), free(m->smooth), free(m->uv), free(m->normal), free(m->color);
  memset(m, 0, sizeof *m);
}
/* what a decoder returns; without any face there is nothing to return */
static inline int cats__finish(cats_scene *s, int rc)
{
  uint32_t f = 0;
  if (rc == CATS_OK) rc = s->err;
  for (uint32_t i = 0; i < s->nmesh; i++) f |= s->mesh[i].nf;
  if (rc == CATS_OK && !f) rc = CATS_ERR_DECODE;
  for (uint32_t i = 0; i < s->nnode; i++) {              /* no rings, nobody missing */
    cats_node *n = &s->node[i];
    uint32_t k = 0;
    if (n->parent >= (int32_t)s->nnode || n->parent < 0) n->parent = -1;
    if (n->mesh >= (int32_t)s->nmesh || n->mesh < 0) n->mesh = -1;
    for (int32_t p = n->parent; p >= 0 && p < (int32_t)s->nnode; p = s->node[p].parent) if (p == (int32_t)i || ++k > s->nnode) {
        n->parent = -1;
        break;
      }
    for (k = 0; k < 12; k++) if (!isfinite(n->m[k])) n->m[k] = k % 5 == 0;
  }
  for (uint32_t i = 0; i < s->nmesh; i++) for (uint32_t k = 0; k < s->mesh[i].nf; k++) if (s->mesh[i].mat[k] >= (int32_t)s->nmaterial) s->mesh[i].mat[k] = -1;
  for (uint32_t i = 0; i < s->nmaterial; i++) if (s->material[i].picture >= (int32_t)s->npicture) s->material[i].picture = -1;
  if (rc != CATS_OK) cats_scene_free(s);
  return rc;
}

/* ---- equal corners become one vertex ---- */
typedef struct cats_weld {
  uint32_t *slot, cap;
} cats_weld;
static inline uint32_t cats__hash(const void *p, size_t n)
{
  const uint8_t *b = (const uint8_t *)p;
  uint64_t h = 0x9E3779B97F4A7C15u, w;
  for (; n >= 8; b += 8, n -= 8) memcpy(&w, b, 8), h = (h ^ w) * 0xFF51AFD7ED558CCDu, h ^= h >> 32;
  if (n) w = 0, memcpy(&w, b, n), h = (h ^ w) * 0xFF51AFD7ED558CCDu, h ^= h >> 32;
  return (uint32_t)(h ^ h >> 29);
}
static inline int64_t cats_mesh_vertex_weld(cats_scene *s, int32_t mesh, cats_weld *w, double x, double y, double z)
{
  cats_mesh *m = &s->mesh[mesh];
  double p[3];
  uint32_t h;
  int64_t i;
  p[0] = isfinite(x) ? x + 0. : 0, p[1] = isfinite(y) ? y + 0. : 0, p[2] = isfinite(z) ? z + 0. : 0;     /* no -0 */
  if ((uint64_t)m->nv * 2 >= w->cap) {
    uint32_t c = w->cap ? w->cap * 2 : 1024, *t = c ? (uint32_t *)calloc(c, 4) : NULL;
    if (!t) {
      s->err = CATS_ERR_NOMEM;
      return -1;
    }
    for (uint32_t k = 0; k < m->nv; k++) {
      for (h = cats__hash(m->pos + (size_t)k * 3, 24) & (c - 1); t[h]; h = (h + 1) & (c - 1)) continue;
      t[h] = k + 1;
    }
    free(w->slot);
    w->slot = t, w->cap = c;
  }
  for (h = cats__hash(p, 24) & (w->cap - 1); w->slot[h]; h = (h + 1) & (w->cap - 1)) if (!memcmp(m->pos + (size_t)(w->slot[h] - 1) * 3, p, 24)) return w->slot[h] - 1;
  if ((i = cats_mesh_vertex(s, mesh, p[0], p[1], p[2])) >= 0) w->slot[h] = (uint32_t)i + 1;
  return i;
}

/* ---- places ---- */
static inline void cats_mat_mul(const double a[12], const double b[12], double o[12])     /* first b, then a */
{
  double t[12];
  for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) t[r * 4 + c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c] + (c == 3 ? a[r * 4 + 3] : 0);
  memcpy(o, t, sizeof t);
}
static inline void cats_mat_id(double m[12])
{
  for (int i = 0; i < 12; i++) m[i] = i % 5 == 0;
}
static inline double cats_mat_det(const double m[12])
{
  return m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) + m[2] * (m[4] * m[9] - m[5] * m[8]);
}
static inline int cats_mat_inv(const double m[12], double o[12])
{
  double d = cats_mat_det(m), t[12];
  if (!(fabs(d) > 1e-300)) {
    cats_mat_id(o);
    return 0;
  }
  for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) {
      int a = (c + 1) % 3, b = (c + 2) % 3, e = (r + 1) % 3, f = (r + 2) % 3;
      t[r * 4 + c] = (m[a * 4 + e] * m[b * 4 + f] - m[a * 4 + f] * m[b * 4 + e]) / d;
    }
  for (int r = 0; r < 3; r++) t[r * 4 + 3] = -(t[r * 4] * m[3] + t[r * 4 + 1] * m[7] + t[r * 4 + 2] * m[11]);
  memcpy(o, t, sizeof t);
  return 1;
}
static inline void cats_mat_pt(const double m[12], const double *p, double o[3])
{
  double x = p[0], y = p[1], z = p[2];
  for (int r = 0; r < 3; r++) o[r] = m[r * 4] * x + m[r * 4 + 1] * y + m[r * 4 + 2] * z + m[r * 4 + 3];
}
/* a normal goes through the inverse of the matrix, turned over */
static inline void cats_mat_normal(const double inv[12], const float *n, float o[3])
{
  double t[3], l;
  for (int c = 0; c < 3; c++) t[c] = inv[c] * n[0] + inv[4 + c] * n[1] + inv[8 + c] * n[2];
  l = sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
  for (int c = 0; c < 3; c++) o[c] = l > 0 ? (float)(t[c] / l) : 0;
}
static inline void cats_mat_trs(const double t[3], const double q[4], const double s[3], double m[12])      /* q: x y z w */
{
  double x = q[0], y = q[1], z = q[2], w = q[3], l = x * x + y * y + z * z + w * w, k = l > 0 ? 2 / l : 0;
  double r[9] = { 1 - k * (y * y + z * z), k * (x * y - z * w), k * (x * z + y * w), k * (x * y + z * w), 1 - k * (x * x + z * z), k * (y * z - x * w), k * (x * z - y * w), k * (y * z + x * w), 1 - k * (x * x + y * y) };
  for (int i = 0; i < 3; i++) {
    for (int j = 0; j < 3; j++) m[i * 4 + j] = r[i * 3 + j] * s[j];
    m[i * 4 + 3] = t[i];
  }
}
static inline void cats_mat_split(const double m[12], double t[3], double q[4], double s[3])      /* what is slanted is lost */
{
  double r[9], tr;
  for (int c = 0; c < 3; c++) {
    s[c] = sqrt(m[c] * m[c] + m[4 + c] * m[4 + c] + m[8 + c] * m[8 + c]);
    t[c] = m[c * 4 + 3];
  }
  if (cats_mat_det(m) < 0) s[0] = -s[0];
  for (int i = 0; i < 9; i++) r[i] = s[i % 3] != 0 ? m[i / 3 * 4 + i % 3] / s[i % 3] : i % 4 == 0;
  tr = r[0] + r[4] + r[8];
  if (tr > 0) {
    double k = sqrt(tr + 1) * 2;
    q[3] = k / 4, q[0] = (r[7] - r[5]) / k, q[1] = (r[2] - r[6]) / k, q[2] = (r[3] - r[1]) / k;
  }
  else {
    int i = r[4] > r[0] ? 1 : 0, j, l;
    double k;
    if (r[8] > r[i * 4]) i = 2;
    j = (i + 1) % 3, l = (i + 2) % 3;
    k = sqrt(fmax(1 + r[i * 4] - r[j * 4] - r[l * 4], 1e-30)) * 2;
    q[i] = k / 4, q[3] = (r[l * 3 + j] - r[j * 3 + l]) / k, q[j] = (r[j * 3 + i] + r[i * 3 + j]) / k, q[l] = (r[l * 3 + i] + r[i * 3 + l]) / k;
  }
}
static inline void cats_scene_world(const cats_scene *s, uint32_t node, double m[12])
{
  int32_t p = s->node[node].parent;
  memcpy(m, s->node[node].m, 12 * sizeof(double));
  for (uint32_t k = 0; p >= 0 && k < s->nnode; k++, p = s->node[p].parent) cats_mat_mul(s->node[p].m, m, m);
}
/* what takes the coordinates of the scene to other ones; what the scene does not know stays as it is */
static inline void cats_scene_basis(const cats_scene *s, int up, double unit, double m[12])
{
  double k = s->unit > 0 && unit > 0 ? s->unit / unit : 1;
  cats_mat_id(m);
  if (s->up == CATS_UP_Y && up == CATS_UP_Z) m[5] = 0, m[6] = -1, m[9] = 1, m[10] = 0;
  if (s->up == CATS_UP_Z && up == CATS_UP_Y) m[5] = 0, m[6] = 1, m[9] = -1, m[10] = 0;
  for (int i = 0; i < 12; i++) if (i % 4 != 3) m[i] *= k;
}
static inline void cats_scene_convert(cats_scene *s, int up, double unit)       /* points and nodes; no node gets a turn or a scale from it */
{
  double b[12], inv[12];
  cats_scene_basis(s, up, unit, b);
  cats_mat_inv(b, inv);
  if (up != CATS_UP_UNKNOWN) s->up = up;
  if (unit > 0) s->unit = unit;
  if (b[0] == 1 && b[5] == 1) return;
  for (uint32_t i = 0; i < s->nmesh; i++) {
    cats_mesh *m = &s->mesh[i];
    for (uint32_t k = 0; k < m->nv; k++) cats_mat_pt(b, m->pos + (size_t)k * 3, m->pos + (size_t)k * 3);
    if (m->normal) for (uint32_t k = 0; k < m->nc; k++) cats_mat_normal(inv, m->normal + (size_t)k * 3, m->normal + (size_t)k * 3);
  }
  for (uint32_t i = 0; i < s->nnode; i++) {
    cats_node *n = &s->node[i];
    cats_mat_mul(b, n->m, n->m), cats_mat_mul(n->m, inv, n->m);
    n->mirror_merge *= fabs(cats_mat_det(b)) > 0 ? cbrt(fabs(cats_mat_det(b))) : 1;
    if (b[5] == 0) n->mirror = (uint8_t)((n->mirror & 1) | (n->mirror & 2) << 1 | (n->mirror & 4) >> 1);
  }
}

/* Without the nodes that neither have a mesh nor carry one: bones, lights, cameras. */
static inline void cats_scene_prune(cats_scene *s)
{
  int32_t *to = s->nnode ? (int32_t *)calloc(s->nnode, sizeof *to) : NULL, n = 0;
  if (!to) return;
  for (uint32_t i = 0; i < s->nnode; i++) if (s->node[i].mesh >= 0 && s->mesh[s->node[i].mesh].nf) for (int32_t p = (int32_t)i; p >= 0 && !to[p]; p = s->node[p].parent) to[p] = 1;
  for (uint32_t i = 0; i < s->nnode; i++) to[i] = to[i] ? n++ : -1;
  for (uint32_t i = 0; i < s->nnode; i++) if (to[i] >= 0) {
      cats_node t = s->node[i];
      if (t.parent >= 0) t.parent = to[t.parent];
      s->node[to[i]] = t;
    }
  s->nnode = (uint32_t)n;
  free(to);
}

/* ---- faces ---- */
static inline void cats_mesh_face_normal(const cats_mesh *m, uint32_t f, double n[3])      /* its length is twice the area */
{
  uint32_t a = m->face[f], b = m->face[f + 1];
  const double *o = m->pos + (size_t)m->corner[a] * 3;
  n[0] = n[1] = n[2] = 0;
  for (uint32_t i = a + 1; i + 1 < b; i++) {
    const double *p = m->pos + (size_t)m->corner[i] * 3, *q = m->pos + (size_t)m->corner[i + 1] * 3;
    double u[3] = { p[0] - o[0], p[1] - o[1], p[2] - o[2] }, v[3] = { q[0] - o[0], q[1] - o[1], q[2] - o[2] };
    n[0] += u[1] * v[2] - u[2] * v[1], n[1] += u[2] * v[0] - u[0] * v[2], n[2] += u[0] * v[1] - u[1] * v[0];
  }
}
/* Corners of the n - 2 triangles of a face, 3 each; hollow outlines are cut along their ears.  t: room for 3 * (n - 2).
 * The number of triangles. */
static inline uint32_t cats_mesh_tris(const cats_mesh *m, uint32_t f, uint32_t *t)
{
  uint32_t a = m->face[f], n = m->face[f + 1] - a, k = 0, left = n, *ring, stuck = 0, i = 0;
  double nn[3];
  int ax, u, v, hollow = 0;
  if (n < 3) return 0;
  if (n == 3) {
    t[0] = a, t[1] = a + 1, t[2] = a + 2;
    return 1;
  }
  cats_mesh_face_normal(m, f, nn);
  ax = fabs(nn[0]) > fabs(nn[1]) ? (fabs(nn[0]) > fabs(nn[2]) ? 0 : 2) : fabs(nn[1]) > fabs(nn[2]) ? 1 : 2;
  u = (ax + 1) % 3, v = (ax + 2) % 3;
  if (nn[ax] < 0) ax = u, u = v, v = ax;
#define CATS__P(c) (m->pos + (size_t)m->corner[a + (c)] * 3)
#define CATS__X(p, q, r) (((q)[u] - (p)[u]) * ((r)[v] - (p)[v]) - ((q)[v] - (p)[v]) * ((r)[u] - (p)[u]))
  for (i = 0; i < n && !hollow; i++) hollow = CATS__X(CATS__P(i), CATS__P((i + 1) % n), CATS__P((i + 2) % n)) < 0;
  if (!hollow || n > 4096 || !(ring = (uint32_t *)malloc(n * sizeof *ring))) {
    for (i = 0; i + 2 < n; i++) t[k++] = a, t[k++] = a + i + 1, t[k++] = a + i + 2;
    return n - 2;
  }
  for (i = 0; i < n; i++) ring[i] = i;
  for (i = 0; left > 3; ) {
    uint32_t p = ring[(i + left - 1) % left], q = ring[i % left], r = ring[(i + 1) % left];
    int ear = CATS__X(CATS__P(p), CATS__P(q), CATS__P(r)) > 0;
    for (uint32_t j = 0; j < left && ear; j++) {
      uint32_t w = ring[j];
      if (w == p || w == q || w == r) continue;
      if (CATS__X(CATS__P(p), CATS__P(q), CATS__P(w)) >= 0 && CATS__X(CATS__P(q), CATS__P(r), CATS__P(w)) >= 0 && CATS__X(CATS__P(r), CATS__P(p), CATS__P(w)) >= 0) ear = 0;
    }
    if (ear || stuck > left) {
      i %= left;
      t[k++] = a + p, t[k++] = a + q, t[k++] = a + r;
      memmove(ring + i, ring + i + 1, (left - i - 1) * sizeof *ring);
      left--, stuck = 0;
      if (i) i--;
    }
    else i = (i + 1) % left, stuck++;
  }
  t[k++] = a + ring[0], t[k++] = a + ring[1], t[k++] = a + ring[2];
  free(ring);
#undef CATS__P
#undef CATS__X
  return n - 2;
}
static inline uint32_t cats_mesh_most(const cats_mesh *m)      /* corners of the largest face */
{
  uint32_t n = 3;
  for (uint32_t f = 0; f < m->nf; f++) if (m->face[f + 1] - m->face[f] > n) n = m->face[f + 1] - m->face[f];
  return n;
}
static inline float *cats_mesh_normals(const cats_mesh *m)      /* 3 per corner, from the smooth flags; malloc'd.  NULL: every face is flat (or no memory) */
{
  double *v = NULL, n[3], l;
  float *o = NULL;
  uint32_t f = 0;
  while (f < m->nf && !m->smooth[f]) f++;
  if (f == m->nf || !(v = (double *)calloc((size_t)m->nv * 3, sizeof *v)) || !(o = (float *)malloc((size_t)m->nc * 3 * sizeof *o))) {
    free(v);
    return NULL;
  }
  for (f = 0; f < m->nf; f++) if (m->smooth[f]) {
      cats_mesh_face_normal(m, f, n);
      for (uint32_t c = m->face[f]; c < m->face[f + 1]; c++) for (size_t k = 0; k < 3; k++) v[(size_t)m->corner[c] * 3 + k] += n[k];
    }
  for (f = 0; f < m->nf; f++) for (uint32_t c = m->face[f]; c < m->face[f + 1]; c++) {
      const double *q = v + (size_t)m->corner[c] * 3;
      if (!m->smooth[f] || q[0] * q[0] + q[1] * q[1] + q[2] * q[2] == 0) cats_mesh_face_normal(m, f, n), q = n;
      l = sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
      for (size_t k = 0; k < 3; k++) o[(size_t)c * 3 + k] = l > 0 ? (float)(q[k] / l) : k == 2;
    }
  free(v);
  return o;
}
static inline int cats_mesh_flip(cats_mesh *m)      /* the other side is out */
{
  for (uint32_t f = 0; f < m->nf; f++) for (uint32_t a = m->face[f], b = m->face[f + 1]; a + 1 < b; a++, b--) {
      uint32_t t = m->corner[a];
      m->corner[a] = m->corner[b - 1], m->corner[b - 1] = t;
#define CATS__SWAP(p, w) if (m->p) for (size_t i_ = 0; i_ < (w); i_++) { float x_ = m->p[a * (size_t)(w) + i_]; m->p[a * (size_t)(w) + i_] = m->p[(b - 1) * (size_t)(w) + i_], m->p[(b - 1) * (size_t)(w) + i_] = x_; }
      CATS__SWAP(uv, 2)
      CATS__SWAP(normal, 3)
      CATS__SWAP(color, 4)
#undef CATS__SWAP
    }
  if (m->normal) for (size_t i = 0; i < (size_t)m->nc * 3; i++) m->normal[i] = -m->normal[i];
  return 1;
}
/* The mirror of a node becomes a part of a mesh of its own, for programs without such a modifier. */
static inline int cats_scene_mirror(cats_scene *s, uint32_t node)
{
  int bits = s->node[node].mirror, src = s->node[node].mesh, dst;
  double eps = s->node[node].mirror_merge;
  s->node[node].mirror = 0;
  if (!bits || src < 0) return CATS_OK;
  for (int ax = 0; ax < 3; ax++) if (bits >> ax & 1) {
      uint32_t *tmp, most = cats_mesh_most(&s->mesh[src]), *map = (uint32_t *)malloc(((size_t)s->mesh[src].nv + 1) * 4), *twin = (uint32_t *)malloc(((size_t)s->mesh[src].nv + 1) * 4);
      tmp = (uint32_t *)malloc((size_t)most * 8);
      dst = cats_scene_mesh(s, s->mesh[src].name);
      if (!map || !twin || !tmp || dst < 0) {
        free(map), free(twin), free(tmp);
        return s->err = CATS_ERR_NOMEM;
      }
      const cats_mesh *q = &s->mesh[src];
      cats_mesh_attr(s, dst, (q->uv ? CATS_UV : 0) | (q->normal ? CATS_NORMAL : 0) | (q->color ? CATS_COLOR : 0));
      for (uint32_t i = 0; i < q->nv; i++) {
        double p[3];
        memcpy(p, q->pos + (size_t)i * 3, sizeof p);
        int one = fabs(p[ax]) <= eps && eps > 0;
        if (one) p[ax] = 0;
        map[i] = (uint32_t)cats_mesh_vertex(s, dst, p[0], p[1], p[2]);
        p[ax] = -p[ax];
        twin[i] = one ? map[i] : (uint32_t)cats_mesh_vertex(s, dst, p[0], p[1], p[2]);
      }
      for (int side = 0; side < 2; side++) for (uint32_t f = 0; f < q->nf && !s->err; f++) {
          uint32_t a = q->face[f], n = q->face[f + 1] - a, *at = tmp + most;
          int64_t c;
          int flat = side;
          for (uint32_t i = 0; i < n; i++) {
            tmp[i] = (side ? twin : map)[q->corner[a + (side ? n - 1 - i : i)]];
            flat &= twin[q->corner[a + i]] == map[q->corner[a + i]];
          }
          if (flat || (c = cats_mesh_face_at(s, dst, n, tmp, q->mat[f], q->smooth[f], at)) < 0) continue;
          for (uint32_t i = 0; i < s->mesh[dst].nc - (uint32_t)c; i++) {
            size_t to = (size_t)c + i, from = a + (side ? n - 1 - at[i] : at[i]);
            if (q->uv) memcpy(s->mesh[dst].uv + to * 2, q->uv + from * 2, 8);
            if (q->color) memcpy(s->mesh[dst].color + to * 4, q->color + from * 4, 16);
            if (q->normal) {
              memcpy(s->mesh[dst].normal + to * 3, q->normal + from * 3, 12);
              if (side) s->mesh[dst].normal[to * 3 + (size_t)ax] *= -1;
            }
          }
        }
      free(map), free(twin), free(tmp);
      src = dst;
    }
  s->node[node].mesh = src;
  return s->err;
}

/* ---- numbers and bytes ---- */
static inline uint32_t cats__u16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static inline uint32_t cats__u32(const uint8_t *p) { return cats__u16(p) | cats__u16(p + 2) << 16; }
static inline uint64_t cats__u64(const uint8_t *p) { return cats__u32(p) | (uint64_t)cats__u32(p + 4) << 32; }
static inline float cats__f32(const uint8_t *p) { uint32_t u = cats__u32(p); float f; memcpy(&f, &u, 4); return f; }
static inline double cats__f64(const uint8_t *p) { uint64_t u = cats__u64(p); double f; memcpy(&f, &u, 8); return f; }
static inline float cats_to_linear(float c) { return c <= .04045f ? c / 12.92f : powf((c + .055f) / 1.055f, 2.4f); }
static inline float cats_to_srgb(float c) { return c <= .0031308f ? c * 12.92f : 1.055f * powf(c, 1 / 2.4f) - .055f; }
static inline unsigned cats__byte(float c) { return c <= 0 || c != c ? 0 : c >= 1 ? 255 : (unsigned)(c * 255 + .5f); }
/* Past blanks; the number there and the place after it, or NULL.  Always with a point, whatever the locale. */
static inline const char *cats_number(const char *p, const char *e, double *v)
{
  static const double T[] = { 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
  uint64_t m = 0;
  int neg = 0, x = 0, any = 0, dig = 0;
  double r;
  while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
  if (p < e && (*p == '-' || *p == '+')) neg = *p++ == '-';
  for (; p < e && *p >= '0' && *p <= '9'; p++, any = 1) if (dig < 18) m = m * 10 + (uint64_t)(*p - '0'), dig += m != 0;
    else if (x < 100000) x++;
  if (p < e && *p == '.') for (p++; p < e && *p >= '0' && *p <= '9'; p++, any = 1) if (dig < 18 && x > -100000) m = m * 10 + (uint64_t)(*p - '0'), dig += m != 0, x--;
  if (!any) {
    if (e - p >= 3 && ((p[0] | 32) == 'n' || (p[0] | 32) == 'i')) {        /* nan, inf: a hole in the data */
      while (p < e && ((*p | 32) >= 'a' && (*p | 32) <= 'z')) p++;
      *v = 0;
      return p;
    }
    return NULL;
  }
  if (p + 1 < e && (*p | 32) == 'e') {
    const char *q = p + 1;
    int n = 0, k = 0;
    if (*q == '-' || *q == '+') n = *q++ == '-';
    if (q < e && *q >= '0' && *q <= '9') {
      for (; q < e && *q >= '0' && *q <= '9'; q++) if (k < 10000) k = k * 10 + (*q - '0');
      p = q, x += n ? -k : k;
    }
  }
  r = (double)m;
  if (x > 0) r = x <= 22 ? r * T[x] : r * pow(10, x);
  else if (x < 0) r = x >= -22 ? r / T[-x] : x > -300 ? r / pow(10, -x) : r / 1e300 / pow(10, -x - 300);
  *v = neg ? -r : r;
  return p;
}
static inline const char *cats_integer(const char *p, const char *e, int64_t *v)
{
  int neg = 0;
  int64_t r = 0;
  while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
  if (p < e && (*p == '-' || *p == '+')) neg = *p++ == '-';
  if (p >= e || *p < '0' || *p > '9') return NULL;
  for (; p < e && *p >= '0' && *p <= '9'; p++) if (r < (int64_t)1 << 58) r = r * 10 + (*p - '0');
  *v = neg ? -r : r;
  return p;
}
static inline const char *cats__find(const char *p, const char *e, const char *w)
{
  size_t n = strlen(w);
  if (!p) return NULL;
  for (; (size_t)(e - p) >= n && p < e; p++) {
    if (!(p = (const char *)memchr(p, *w, (size_t)(e - p))) || (size_t)(e - p) < n) return NULL;
    if (!memcmp(p, w, n)) return p;
  }
  return NULL;
}
typedef struct cats_bytes {
  uint8_t *p;
  size_t n, cap;
  int err;
} cats_bytes;
static inline int cats_put(cats_bytes *b, const void *p, size_t n)      /* p NULL: zeros */
{
  if (b->err) return 0;
  if (n > b->cap - b->n || !b->p) {
    size_t c = b->n + n + (b->n + n) / 2 + 256;
    uint8_t *q = c > n ? (uint8_t *)realloc(b->p, c) : NULL;
    if (!q) return b->err = CATS_ERR_NOMEM, 0;
    b->p = q, b->cap = c;
  }
  if (p) memcpy(b->p + b->n, p, n);
  else memset(b->p + b->n, 0, n);
  b->n += n;
  return 1;
}
static inline void cats_put_str(cats_bytes *b, const char *s) { cats_put(b, s, strlen(s)); }
static inline void cats_put_u8(cats_bytes *b, unsigned v) { uint8_t t = (uint8_t)v; cats_put(b, &t, 1); }
static inline void cats_put_u16(cats_bytes *b, unsigned v) { uint8_t t[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; cats_put(b, t, 2); }
static inline void cats_put_u32(cats_bytes *b, uint32_t v) { uint8_t t[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) }; cats_put(b, t, 4); }
static inline void cats_put_u64(cats_bytes *b, uint64_t v) { cats_put_u32(b, (uint32_t)v), cats_put_u32(b, (uint32_t)(v >> 32)); }
static inline void cats_put_f32(cats_bytes *b, double v) { float f = (float)v; uint32_t u; memcpy(&u, &f, 4); cats_put_u32(b, u); }
static inline void cats_put_f64(cats_bytes *b, double v) { uint64_t u; memcpy(&u, &v, 8); cats_put_u64(b, u); }
static inline void cats_put_int(cats_bytes *b, int64_t v)
{
  char t[24];
  int i = 24;
  uint64_t u = v < 0 ? 0 - (uint64_t)v : (uint64_t)v;
  do t[--i] = (char)('0' + u % 10); while (u /= 10);
  if (v < 0) t[--i] = '-';
  cats_put(b, t + i, (size_t)(24 - i));
}
static inline void cats_put_num(cats_bytes *b, double v, int digits)
{
  char t[40];
  int n;
  if (v == floor(v) && fabs(v) < 1e6) {
    cats_put_int(b, (int64_t)v);
    return;
  }
  n = snprintf(t, sizeof t, "%.*g", digits, isfinite(v) ? v : 0);
  for (int i = 0; i < n; i++) if (t[i] == ',') t[i] = '.';
  cats_put(b, t, (size_t)n);
}
static inline void cats_put_nums(cats_bytes *b, const double *v, int n, int digits)       /* with blanks between them */
{
  for (int i = 0; i < n; i++) {
    if (i) cats_put(b, " ", 1);
    cats_put_num(b, v[i], digits);
  }
}
static inline int cats__give(cats_bytes *b, uint8_t **out, size_t *n)      /* what an encoder returns */
{
  if (b->err) {
    free(b->p);
    *out = NULL, *n = 0;
    return b->err;
  }
  *out = b->p, *n = b->n;
  return CATS_OK;
}
/* which nodes an encoder writes as meshes */
static inline int cats__shown(const cats_scene *s, uint32_t i)
{
  return s->node[i].mesh >= 0 && !s->node[i].hidden && s->mesh[s->node[i].mesh].nf;
}
static inline const char *cats__picture_ext(const cats_picture *p)      /* NULL: neither png nor jpeg */
{
  return p->size > 8 && !memcmp(p->data, "\x89PNG", 4) ? "png" : p->size > 8 && !memcmp(p->data, "\xff\xd8", 2) ? "jpg" : NULL;
}
#endif /* CATS_MESH_API_V1 */
#ifdef __cplusplus
}
#endif
/* ==== end: mesh ==== */
/* ==== part: inflate ==== deflate streams, raw, zlib and gzip; cats_sync.py keeps it equal in all cats_*.h */
#ifndef CATS_INFLATE_API_V1
#define CATS_INFLATE_API_V1
#ifdef __cplusplus
extern "C" {
#endif
typedef struct cats_inf__tab { uint16_t fast[1024], count[16], sym[288]; } cats_inf__tab;     /* fast: length << 12 | symbol + 1, below 10 bits */
typedef struct cats_inf__in { const uint8_t *p, *e; uint64_t b; int n, over; } cats_inf__in;
static inline void cats_inf__fill(cats_inf__in *s)
{
  while (s->n <= 56) {
    if (s->p < s->e) s->b |= (uint64_t)*s->p++ << s->n;
    else if (++s->over > 16) return;
    s->n += 8;
  }
}
static inline uint32_t cats_inf__bits(cats_inf__in *s, int n)
{
  uint32_t v;
  if (s->n < n) cats_inf__fill(s);
  v = (uint32_t)(s->b & (((uint64_t)1 << n) - 1));
  s->b >>= n, s->n -= n;
  return v;
}
static inline int cats_inf__build(cats_inf__tab *t, const uint8_t *len, int n)
{
  uint16_t at[16];
  int code = 0, left = 1;
  memset(t, 0, sizeof *t);
  for (int i = 0; i < n; i++) t->count[len[i]]++;
  t->count[0] = 0;
  at[1] = 0;
  for (int i = 1; i < 16; i++) {
    left = left * 2 - t->count[i];
    if (left < 0) return 0;
    if (i < 15) at[i + 1] = (uint16_t)(at[i] + t->count[i]);
  }
  for (int i = 0; i < n; i++) if (len[i]) t->sym[at[len[i]]++] = (uint16_t)i;
  for (int l = 1, k = 0; l <= 10; l++, code <<= 1) for (int i = 0; i < t->count[l]; i++, code++, k++) {
      int r = 0;
      for (int b = 0; b < l; b++) r |= (code >> b & 1) << (l - 1 - b);
      for (; r < 1024; r += 1 << l) t->fast[r] = (uint16_t)(l << 12 | (t->sym[k] + 1));
    }
  return 1;
}
static inline int cats_inf__sym(cats_inf__in *s, const cats_inf__tab *t)
{
  int f, code = 0, first = 0, at = 0;
  if (s->n < 16) cats_inf__fill(s);
  if ((f = t->fast[s->b & 1023])) {
    s->b >>= f >> 12, s->n -= f >> 12;
    return (f & 4095) - 1;
  }
  for (int l = 1; l < 16; l++) {
    code |= (int)(s->b >> (l - 1) & 1);
    if (code - first < t->count[l]) {
      s->b >>= l, s->n -= l;
      return t->sym[at + code - first];
    }
    at += t->count[l], first = (first + t->count[l]) << 1, code <<= 1;
  }
  return -1;
}
/* wrap: 0 raw, 1 zlib, 2 gzip.  hint: the size to expect, or 0.  A malloc'd buffer with a 0 behind it, or NULL; never longer than max. */
static inline uint8_t *cats_inflate(const uint8_t *src, size_t n, int wrap, size_t hint, size_t max, size_t *out_n)
{
  static const uint16_t lb[] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 }, db[] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
  static const uint8_t lx[] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 }, order[] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
  cats_inf__in s = { src, src + n, 0, 0, 0 };
  cats_inf__tab *t;
  uint8_t *o = NULL, len[320];
  size_t at = 0, cap = hint && hint <= max && hint / 1100 <= n ? hint : n * 3 < max ? n * 3 : max;
  int last = 0, ok = 0;
  *out_n = 0;
  if (wrap == 1) {
    if (n < 6 || (src[0] & 15) != 8 || (src[0] * 256 + src[1]) % 31 || src[1] & 32) return NULL;
    s.p += 2;
  }
  if (wrap == 2) {
    int f = n >= 18 ? src[3] : 0;
    if (n < 18 || src[0] != 0x1f || src[1] != 0x8b || src[2] != 8) return NULL;
    s.p += 10;
    if (f & 4) s.p = (size_t)(s.e - s.p) > 2u + s.p[0] + s.p[1] * 256u ? s.p + 2 + s.p[0] + s.p[1] * 256 : s.e;
    for (int k = 8; k <= 16; k *= 2) if (f & k) {
        while (s.p < s.e && *s.p) s.p++;
        if (s.p < s.e) s.p++;
      }
    if (f & 2) s.p += s.e - s.p > 2 ? 2 : 0;
  }
  if (!(t = (cats_inf__tab *)malloc(2 * sizeof *t)) || !(o = (uint8_t *)malloc(cap + 1))) goto done;
#define CATS__MORE(k) do { if ((k) > cap - at) { size_t c_ = cap + cap / 2 + (k) + 4096; uint8_t *q_; if ((k) > max - at) goto done; if (c_ > max) c_ = max; if (!(q_ = (uint8_t *)realloc(o, c_ + 1))) goto done; o = q_, cap = c_; } } while (0)
  while (!last) {
    int kind;
    last = (int)cats_inf__bits(&s, 1), kind = (int)cats_inf__bits(&s, 2);
    if (s.over > 8 || kind == 3) goto done;
    if (kind == 0) {
      uint32_t k;
      cats_inf__bits(&s, s.n & 7);
      k = cats_inf__bits(&s, 16);
      if ((cats_inf__bits(&s, 16) ^ k) != 0xFFFF) goto done;
      CATS__MORE(k);
      for (; k && s.n >= 8; k--) o[at++] = (uint8_t)cats_inf__bits(&s, 8);
      if ((size_t)(s.e - s.p) < k || s.over > 8) goto done;
      if (k) memcpy(o + at, s.p, k), s.b = 0;
      s.p += k, at += k;
      continue;
    }
    if (kind == 1) {
      for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
      cats_inf__build(t, len, 288);
      memset(len, 5, 30);
      cats_inf__build(t + 1, len, 30);
    }
    else {
      int nl = (int)cats_inf__bits(&s, 5) + 257, nd = (int)cats_inf__bits(&s, 5) + 1, nc = (int)cats_inf__bits(&s, 4) + 4, i = 0;
      memset(len, 0, 19);
      for (i = 0; i < nc; i++) len[order[i]] = (uint8_t)cats_inf__bits(&s, 3);
      if (!cats_inf__build(t, len, 19)) goto done;
      for (i = 0; i < nl + nd; ) {
        int c = cats_inf__sym(&s, t), k = 1, v = c;
        if (c < 0 || s.over > 8 || (c == 16 && !i)) goto done;
        if (c == 16) v = len[i - 1], k = 3 + (int)cats_inf__bits(&s, 2);
        else if (c == 17) v = 0, k = 3 + (int)cats_inf__bits(&s, 3);
        else if (c == 18) v = 0, k = 11 + (int)cats_inf__bits(&s, 7);
        if (i + k > nl + nd) goto done;
        while (k--) len[i++] = (uint8_t)v;
      }
      if (nl > 286 || !cats_inf__build(t, len, nl) || !cats_inf__build(t + 1, len + nl, nd)) goto done;
    }
    for (;;) {
      int c = cats_inf__sym(&s, t);
      if (c < 256) {
        if (c < 0 || s.over > 8) goto done;
        CATS__MORE(1);
        o[at++] = (uint8_t)c;
      }
      else if (c == 256) break;
      else {
        uint32_t l, d;
        if ((c -= 257) > 28) goto done;
        l = lb[c] + cats_inf__bits(&s, lx[c]);
        if ((c = cats_inf__sym(&s, t + 1)) < 0 || c > 29) goto done;
        d = db[c] + cats_inf__bits(&s, c < 4 ? 0 : c / 2 - 1);
        if (d > at || s.over > 8) goto done;
        CATS__MORE(l);
        if (d >= l) memcpy(o + at, o + at - d, l), at += l;
        else for (; l; l--, at++) o[at] = o[at - d];
      }
    }
  }
  ok = 1;
done:
#undef CATS__MORE
  free(t);
  if (!ok) {
    free(o);
    return NULL;
  }
  o[at] = 0;
  *out_n = at;
  return o;
}
#ifdef __cplusplus
}
#endif
#endif /* CATS_INFLATE_API_V1 */
/* ==== end: inflate ==== */
#ifdef __cplusplus
extern "C" {
#endif

/* ---- Zstandard (RFC 8878), without dictionaries ---- */
typedef struct cats_zst__rev { const uint8_t *p; int64_t len, bit; } cats_zst__rev;      /* read from the end; bit: how many are left, below 0 when too many were taken */
typedef struct cats_zst__cell { uint8_t sym, bits; uint16_t base; } cats_zst__cell;
typedef struct cats_zst__fse { cats_zst__cell c[512]; int log; } cats_zst__fse;         /* log -1: none yet */
typedef struct cats_zst__dec { uint8_t huf_sym[2048], huf_bits[2048], *lit; int huf_log; cats_zst__fse t[3]; uint32_t rep[3]; } cats_zst__dec;
static inline int cats_zst__open(cats_zst__rev *r, const uint8_t *p, size_t n)
{
  int k = 7;
  if (!n || !p[n - 1]) return 0;
  while (!(p[n - 1] >> k)) k--;
  r->p = p, r->len = (int64_t)n, r->bit = (int64_t)n * 8 - 8 + k;
  return 1;
}
static inline uint32_t cats_zst__peek(const cats_zst__rev *r, int n)      /* n <= 32; zeros before the start */
{
  int64_t at = r->bit - n, b;
  uint64_t v = 0;
  if (at < 0) {
    if (r->bit <= 0) return 0;
    return cats_zst__peek(r, (int)r->bit) << -at;
  }
  b = at >> 3;
  if (b + 8 <= r->len) v = cats__u64(r->p + b);
  else for (int i = 0; b + i < r->len; i++) v |= (uint64_t)r->p[b + i] << 8 * i;
  return (uint32_t)(v >> (at & 7) & (((uint64_t)1 << n) - 1));
}
static inline uint32_t cats_zst__take(cats_zst__rev *r, int n)
{
  uint32_t v = n ? cats_zst__peek(r, n) : 0;
  r->bit -= n;
  return v;
}
static inline int cats_zst__table(cats_zst__fse *t, const int16_t *prob, int n, int log)
{
  int size = 1 << log, high = size - 1, step = (size >> 1) + (size >> 3) + 3, at = 0;
  uint16_t next[256];
  t->log = log;
  for (int s = 0; s < n; s++) {
    next[s] = (uint16_t)(prob[s] < 0 ? 1 : prob[s]);
    if (prob[s] == -1) t->c[high--].sym = (uint8_t)s;
  }
  for (int s = 0; s < n; s++) for (int i = 0; i < prob[s]; i++) {
      t->c[at].sym = (uint8_t)s;
      do at = (at + step) & (size - 1); while (at > high);
    }
  if (at) return 0;
  for (int i = 0; i < size; i++) {
    int x = next[t->c[i].sym]++, k = 0;
    while (x >> (k + 1)) k++;
    t->c[i].bits = (uint8_t)(log - k), t->c[i].base = (uint16_t)((x << (log - k)) - size);
  }
  return 1;
}
static inline size_t cats_zst__probs(cats_zst__fse *t, const uint8_t *p, size_t n, int most, int max_log)      /* bytes used, or 0 */
{
  int16_t prob[256];
  int log, left, s = 0;
  size_t bit = 4;
#define CATS__BITS(k) (((bit >> 3 < n ? p[bit >> 3] : 0u) | (uint32_t)((bit >> 3) + 1 < n ? p[(bit >> 3) + 1] : 0u) << 8 | (uint32_t)((bit >> 3) + 2 < n ? p[(bit >> 3) + 2] : 0u) << 16) >> (bit & 7) & ((1u << (k)) - 1))
  if (!n) return 0;
  log = (p[0] & 15) + 5, left = 1 << log;
  if (log > max_log) return 0;
  while (left > 0 && s <= most) {
    int k = 0, v, low;
    while (1 << k < left + 2) k++;
    v = (int)CATS__BITS(k);
    low = (1 << k) - 1 - (left + 1);
    if ((v & ((1 << (k - 1)) - 1)) < low) v &= (1 << (k - 1)) - 1, bit += (size_t)k - 1;
    else {
      if (v >= 1 << (k - 1)) v -= low;
      bit += (size_t)k;
    }
    v--;
    left -= v < 0 ? -v : v;
    prob[s++] = (int16_t)v;
    if (!v) for (int r = 3; r == 3; ) {
        r = (int)CATS__BITS(2), bit += 2;
        for (int i = 0; i < r && s <= most; i++) prob[s++] = 0;
        if (bit >> 3 > n) return 0;
      }
  }
#undef CATS__BITS
  bit = (bit + 7) >> 3;
  return left || bit > n || !cats_zst__table(t, prob, s, log) ? 0 : bit;
}
static inline size_t cats_zst__huffman(cats_zst__dec *d, const uint8_t *p, size_t n)
{
  uint8_t w[256];
  int cnt = 0, log = 0, at = 0;
  uint32_t sum = 0, left;
  size_t used;
  if (!n) return 0;
  if (p[0] >= 128) {
    cnt = p[0] - 127, used = 1 + ((size_t)cnt + 1) / 2;
    if (used > n) return 0;
    for (int i = 0; i < cnt; i++) w[i] = i & 1 ? p[1 + i / 2] & 15 : p[1 + i / 2] >> 4;
  }
  else {
    cats_zst__fse *t = (cats_zst__fse *)malloc(sizeof *t);
    cats_zst__rev r;
    size_t h;
    used = 1 + (size_t)p[0];
    if (!t || used > n || !(h = cats_zst__probs(t, p + 1, p[0], 255, 6)) || !cats_zst__open(&r, p + 1 + h, p[0] - h)) {
      free(t);
      return 0;
    }
    {
      uint32_t s[2];
      s[0] = cats_zst__take(&r, t->log), s[1] = cats_zst__take(&r, t->log);
      for (int k = 0; r.bit >= 0 && cnt < 254; k ^= 1) {
        const cats_zst__cell *c = &t->c[s[k]];
        w[cnt++] = c->sym;
        s[k] = c->base + cats_zst__take(&r, c->bits);
        if (r.bit < 0) w[cnt++] = t->c[s[k ^ 1]].sym;
      }
    }
    free(t);
  }
  for (int i = 0; i < cnt; i++) {
    if (w[i] > 11) return 0;
    sum += w[i] ? 1u << (w[i] - 1) : 0;
  }
  if (!sum) return 0;
  while (1u << log <= sum) log++;
  left = (1u << log) - sum;
  if (log > 11 || left & (left - 1)) return 0;
  for (w[cnt] = 1; left > 1; left >>= 1) w[cnt]++;
  cnt++;
  d->huf_log = log;
  for (int k = 1; k <= log; k++) for (int s = 0; s < cnt; s++) if (w[s] == k) for (int i = 0; i < 1 << (k - 1); i++, at++) {
          if (at >= 1 << log) return 0;
          d->huf_sym[at] = (uint8_t)s, d->huf_bits[at] = (uint8_t)(log + 1 - k);
        }
  return used;
}
static inline int cats_zst__stream(const cats_zst__dec *d, const uint8_t *p, size_t n, uint8_t *o, size_t size)
{
  cats_zst__rev r;
  if (!cats_zst__open(&r, p, n)) return 0;
  for (size_t i = 0; i < size; i++) {
    uint32_t v = cats_zst__peek(&r, d->huf_log);
    o[i] = d->huf_sym[v], r.bit -= d->huf_bits[v];
  }
  return r.bit == 0;
}
static inline int cats_zst__block(cats_zst__dec *d, const uint8_t *p, size_t n, cats_bytes *o, size_t start)
{
  static const int16_t dl[] = { 4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1 }, dof[] = { 1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1 };
  static const int16_t dm[] = { 1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1 };
  static const uint32_t lb[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32, 40, 48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536 };
  static const uint8_t lx[] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
  static const uint32_t mb[] = { 35, 37, 39, 41, 43, 47, 51, 59, 67, 83, 99, 131, 259, 515, 1027, 2051, 4099, 8195, 16387, 32771, 65539 };
  static const uint8_t mx[] = { 1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
  int kind, sf;
  size_t size, comp = 0, h, nseq, lp = 0;
  const uint8_t *e = p + n;
  if (n < 2) return 0;
  kind = p[0] & 3, sf = p[0] >> 2 & 3;
  if (kind < 2) {
    h = sf == 1 ? 2 : sf == 3 ? 3 : 1;
    if (n < h) return 0;
    size = h == 1 ? p[0] >> 3 : h == 2 ? cats__u16(p) >> 4 : (cats__u16(p) | (uint32_t)p[2] << 16) >> 4;
    p += h;
    if (size > 131072 || (size_t)(e - p) < (kind ? 1 : size)) return 0;
    if (kind) memset(d->lit, *p++, size);
    else memcpy(d->lit, p, size), p += size;
  }
  else {
    uint64_t v = 0;
    int b = sf < 2 ? 10 : sf == 2 ? 14 : 18;
    h = sf < 2 ? 3 : (size_t)sf + 2;
    if (n < h) return 0;
    for (size_t i = 0; i < h; i++) v |= (uint64_t)p[i] << 8 * i;
    size = v >> 4 & ((1u << b) - 1), comp = v >> (4 + b) & ((1u << b) - 1);
    p += h;
    if (size > 131072 || comp > (size_t)(e - p)) return 0;
    h = 0;
    if (kind == 2 && !(h = cats_zst__huffman(d, p, comp))) return 0;
    if (!d->huf_log) return 0;
    if (!sf) {
      if (!cats_zst__stream(d, p + h, comp - h, d->lit, size)) return 0;
    }
    else {
      size_t each = (size + 3) / 4, at = h + 6;
      if (comp < h + 6 || each * 3 > size) return 0;
      for (int i = 0; i < 4; i++) {
        size_t l = i < 3 ? cats__u16(p + h + i * 2) : comp - at;
        if (at > comp || l > comp - at || !cats_zst__stream(d, p + at, l, d->lit + each * (size_t)i, i < 3 ? each : size - each * 3)) return 0;
        at += l;
      }
    }
    p += comp;
  }
  if (p >= e) return 0;
  nseq = *p++;
  if (nseq >= 128) {
    if (e - p < (nseq == 255 ? 2 : 1)) return 0;
    if (nseq == 255) nseq = cats__u16(p) + 0x7F00u, p += 2;
    else nseq = ((nseq - 128) << 8) + *p++;
  }
  if (nseq) {
    static const int most[] = { 35, 31, 52 }, mlog[] = { 9, 8, 9 }, plog[] = { 6, 5, 6 };
    cats_zst__rev r;
    uint32_t s[3];
    int mode;
    if (p >= e) return 0;
    mode = *p++;
    for (int i = 0; i < 3; i++) {
      int m = mode >> (6 - 2 * i) & 3;
      if (m == 0) cats_zst__table(&d->t[i], i == 0 ? dl : i == 1 ? dof : dm, i == 0 ? 36 : i == 1 ? 29 : 53, plog[i]);
      else if (m == 1) {
        if (p >= e || *p > most[i]) return 0;
        d->t[i].log = 0, d->t[i].c[0].sym = *p++, d->t[i].c[0].bits = 0, d->t[i].c[0].base = 0;
      }
      else if (m == 2) {
        if (!(h = cats_zst__probs(&d->t[i], p, (size_t)(e - p), most[i], mlog[i]))) return 0;
        p += h;
      }
      else if (d->t[i].log < 0) return 0;
    }
    if (!cats_zst__open(&r, p, (size_t)(e - p))) return 0;
    for (int i = 0; i < 3; i++) s[i] = cats_zst__take(&r, d->t[i].log);
    for (size_t q = 0; q < nseq; q++) {
      const cats_zst__cell *cl = &d->t[0].c[s[0]], *co = &d->t[1].c[s[1]], *cm = &d->t[2].c[s[2]];
      uint32_t off = (1u << co->sym) + cats_zst__take(&r, co->sym), ml, ll;
      uint8_t *w;
      ml = cm->sym < 32 ? cm->sym + 3u : mb[cm->sym - 32] + cats_zst__take(&r, mx[cm->sym - 32]);
      ll = lb[cl->sym] + cats_zst__take(&r, lx[cl->sym]);
      if (off > 3) off -= 3, d->rep[2] = d->rep[1], d->rep[1] = d->rep[0], d->rep[0] = off;
      else {
        uint32_t k = off - (ll != 0);
        off = k < 3 ? d->rep[k] : d->rep[0] - 1;
        if (k > 1) d->rep[2] = d->rep[1];
        if (k) d->rep[1] = d->rep[0], d->rep[0] = off;
      }
      if (q + 1 < nseq) {
        s[0] = cl->base + cats_zst__take(&r, cl->bits);
        s[2] = cm->base + cats_zst__take(&r, cm->bits);
        s[1] = co->base + cats_zst__take(&r, co->bits);
      }
      if (r.bit < 0 || ll > size - lp || !cats_put(o, d->lit + lp, ll) || !off || off > o->n - start) return 0;
      lp += ll;
      h = o->n;
      if (!cats_put(o, NULL, ml)) return 0;
      w = o->p + h;
      if (off >= ml) memcpy(w, w - off, ml);
      else for (uint32_t i = 0; i < ml; i++) w[i] = w[(size_t)i - off];
    }
  }
  return cats_put(o, d->lit + lp, size - lp);
}
static inline uint8_t *cats_unzstd(const uint8_t *p, size_t n, size_t max, size_t *out_n)      /* all frames; malloc'd or NULL */
{
  cats_bytes o = { NULL, 0, 0, 0 };
  const uint8_t *e = p + n;
  cats_zst__dec *d = (cats_zst__dec *)malloc(sizeof *d);
  int ok = d != NULL;
  *out_n = 0;
  if (d) d->lit = (uint8_t *)malloc(131072 + 8);
  if (ok) ok = d->lit != NULL;
  while (ok && e - p >= 8) {
    uint32_t magic = cats__u32(p);
    size_t start = o.n;
    int h, last = 0, sum;
    if ((magic & 0xFFFFFFF0u) == 0x184D2A50) {
      uint32_t l = cats__u32(p + 4);
      if (l > (size_t)(e - p) - 8) break;
      p += 8 + l;
      continue;
    }
    if (magic != 0xFD2FB528) {
      ok = 0;
      break;
    }
    h = p[4], sum = h >> 2 & 1;
    if (h & 3 && p[5 + !(h >> 5 & 1)]) ok = 0;               /* a dictionary */
    p += 5 + !(h >> 5 & 1) + (h & 3 ? 1 << ((h & 3) - 1) : 0) + (h >> 6 ? 1 << (h >> 6) : h >> 5 & 1);
    d->huf_log = 0, d->rep[0] = 1, d->rep[1] = 4, d->rep[2] = 8;
    for (int i = 0; i < 3; i++) d->t[i].log = -1;
    while (ok && !last) {
      uint32_t b, l;
      if (e - p < 3) {
        ok = 0;
        break;
      }
      b = cats__u16(p) | (uint32_t)p[2] << 16, last = (int)(b & 1), l = b >> 3, p += 3;
      h = (int)(b >> 1 & 3);
      if (h == 3 || (size_t)(e - p) < (h == 1 ? 1 : l) || (h == 1 && l > 131072) || o.n > max) ok = 0;
      else if (h == 0) ok = cats_put(&o, p, l), p += l;
      else if (h == 1) {
        if ((ok = cats_put(&o, NULL, l))) memset(o.p + o.n - l, *p, l);
        p++;
      }
      else ok = cats_zst__block(d, p, l, &o, start), p += l;
    }
    if (sum) p += e - p >= 4 ? 4 : e - p;
  }
  if (d) free(d->lit);
  free(d);
  if (!ok || !cats_put(&o, "", 1)) {
    free(o.p);
    return NULL;
  }
  *out_n = o.n - 1;
  return o.p;
}

/* ---- blocks and what is in them: every file brings the layout of its structs ---- */
typedef struct cats_blend__block { uint64_t old; const uint8_t *p; size_t n; int st; uint32_t own; } cats_blend__block;
typedef struct cats_blend__struct { int type; uint32_t field, n; } cats_blend__struct;
typedef struct cats_blend__field { const char *name; uint32_t name_n; int type, off, size, count, ptr; } cats_blend__field;
typedef struct cats_blend__file {
  cats_scene *s;
  const cats_scene_io *io;
  cats_blend__block *b;                    /* sorted by their old address */
  cats_blend__struct *st;
  cats_blend__field *f;
  const char **type;
  uint32_t nb, cb, nst, cst, nf, cf, ntype, ctype;
  int wide, big, version;
} cats_blend__file;
typedef struct cats_blend__ref { const uint8_t *p; int st; uint32_t own; } cats_blend__ref;      /* a struct somewhere in a block; p NULL: none.  own: the data-block (object, mesh, ...) it belongs to */
static inline uint64_t cats_blend__uint(const cats_blend__file *f, const uint8_t *p, int n)
{
  uint64_t v = 0;
  for (int i = 0; i < n; i++) v |= (uint64_t)p[f->big ? n - 1 - i : i] << 8 * i;
  return v;
}
static inline float cats_blend__float(const cats_blend__file *f, const uint8_t *p)
{
  uint32_t u = (uint32_t)cats_blend__uint(f, p, 4);
  float v;
  memcpy(&v, &u, 4);
  return isfinite(v) ? v : 0;
}
static inline int cats_blend__cmp(const void *a, const void *b)
{
  const cats_blend__block *x = (const cats_blend__block *)a, *y = (const cats_blend__block *)b;
  return x->old != y->old ? (x->old < y->old ? -1 : 1) : x->p < y->p ? -1 : x->p > y->p;
}
static inline const cats_blend__block *cats_blend__find(const cats_blend__file *f, uint32_t own, uint64_t old)      /* addresses come more than once: what belongs to the same data-block goes first, then data-blocks */
{
  uint32_t a = 0, b = f->nb;
  while (a < b) {
    uint32_t m = a + (b - a) / 2;
    if (f->b[m].old < old) a = m + 1;
    else b = m;
  }
  if (!old || a >= f->nb || f->b[a].old != old) return NULL;
  for (b = a; b < f->nb && b - a < 100000 && f->b[b].old == old; b++) if (f->b[b].own == own) return &f->b[b];
  for (b = a; b < f->nb && b - a < 100000 && f->b[b].old == old; b++) if (f->b[b].own >> 31) return &f->b[b];
  return &f->b[a];
}
static inline size_t cats_blend__len(const cats_blend__block *b)         /* of the text in a block */
{
  const void *z = b->n ? memchr(b->p, 0, b->n) : NULL;
  return z ? (size_t)((const uint8_t *)z - b->p) : b->n;
}
static inline int cats_blend__struct_of(const cats_blend__file *f, const char *name)
{
  for (uint32_t i = 0; i < f->nst; i++) if (!strcmp(f->type[f->st[i].type], name)) return (int)i;
  return -1;
}
static inline const char *cats_blend__kind(const cats_blend__file *f, cats_blend__ref r)
{
  return r.p ? f->type[f->st[r.st].type] : "";
}
static inline const cats_blend__field *cats_blend__get(const cats_blend__file *f, int st, const char *key)
{
  size_t n = strlen(key);
  if (st >= 0) for (uint32_t i = 0; i < f->st[st].n; i++) {
      const cats_blend__field *q = &f->f[f->st[st].field + i];
      if (q->name_n == n && !memcmp(q->name, key, n)) return q;
    }
  return NULL;
}
static inline int cats_blend__size(const cats_blend__file *f, int st)
{
  const cats_blend__field *q = st >= 0 && f->st[st].n ? &f->f[f->st[st].field + f->st[st].n - 1] : NULL;
  return q ? q->off + q->size * q->count : 0;
}
static inline uint64_t cats_blend__ptr(const cats_blend__file *f, cats_blend__ref r, const char *key, int i)
{
  const cats_blend__field *q = r.p ? cats_blend__get(f, r.st, key) : NULL;
  return q && q->ptr && i < q->count ? cats_blend__uint(f, r.p + q->off + i * q->size, q->size) : 0;
}
static inline double cats_blend__num(const cats_blend__file *f, cats_blend__ref r, const char *key, int i, double def)
{
  const cats_blend__field *q = r.p ? cats_blend__get(f, r.st, key) : NULL;
  const char *t;
  const uint8_t *p;
  uint64_t v;
  if (!q || q->ptr || i >= q->count) return def;
  t = f->type[q->type], p = r.p + q->off + i * q->size;
  if (!strcmp(t, "float")) return cats_blend__float(f, p);
  if (q->size > 8) return def;
  v = cats_blend__uint(f, p, q->size);
  if (!strcmp(t, "double")) {
    double d;
    memcpy(&d, &v, 8);
    return isfinite(d) ? d : 0;
  }
  if (*t == 'u' || q->size == 8) return (double)v;
  return q->size == 1 ? (double)(int8_t)v : q->size == 2 ? (double)(int16_t)v : (double)(int32_t)v;
}
static inline int cats_blend__int(const cats_blend__file *f, cats_blend__ref r, const char *key, int def)
{
  return (int)cats_blend__num(f, r, key, 0, def);
}
static inline int cats_blend__has(const cats_blend__file *f, cats_blend__ref r, const char *key)
{
  return r.p && cats_blend__get(f, r.st, key) != NULL;
}
static inline cats_blend__ref cats_blend__sub(const cats_blend__file *f, cats_blend__ref r, const char *key)      /* a struct inside of a struct */
{
  const cats_blend__field *q = r.p ? cats_blend__get(f, r.st, key) : NULL;
  cats_blend__ref o = { NULL, 0, 0 };
  if (q && !q->ptr && (o.st = cats_blend__struct_of(f, f->type[q->type])) >= 0) o.p = r.p + q->off, o.own = r.own;
  return o;
}
static inline cats_blend__ref cats_blend__at(const cats_blend__file *f, uint32_t own, uint64_t old, const char *kind)      /* the struct a pointer leads to; kind: what it is when the block does not say, or NULL */
{
  const cats_blend__block *b = cats_blend__find(f, own, old);
  cats_blend__ref o = { NULL, 0, 0 };
  int st;
  if (!b) return o;
  st = kind ? cats_blend__struct_of(f, kind) : b->st;
  if (st < 0 || st >= (int)f->nst || !cats_blend__size(f, st) || (size_t)cats_blend__size(f, st) > b->n) return o;
  o.p = b->p, o.st = st, o.own = b->own;
  return o;
}
static inline cats_blend__ref cats_blend__follow(const cats_blend__file *f, cats_blend__ref r, const char *key)
{
  return cats_blend__at(f, r.own, cats_blend__ptr(f, r, key, 0), NULL);
}
static inline cats_blend__ref cats_blend__first(const cats_blend__file *f, cats_blend__ref r, const char *key)      /* of a ListBase */
{
  return cats_blend__follow(f, cats_blend__sub(f, r, key), "first");
}
static inline cats_blend__ref cats_blend__next(const cats_blend__file *f, cats_blend__ref r)
{
  if (!cats_blend__has(f, r, "next") && cats_blend__has(f, r, "modifier")) r = cats_blend__sub(f, r, "modifier");
  return cats_blend__follow(f, r, "next");
}
static inline void cats_blend__text(const cats_blend__file *f, cats_blend__ref r, const char *key, char *o, size_t cap)
{
  const cats_blend__field *q = r.p ? cats_blend__get(f, r.st, key) : NULL;
  size_t n = 0;
  *o = 0;
  if (!q || q->ptr) return;
  while (n < (size_t)q->count && r.p[(size_t)q->off + n]) n++;
  cats__name(o, cap, (const char *)r.p + q->off, n);
}
static inline void cats_blend__id(const cats_blend__file *f, cats_blend__ref r, char o[64])      /* without the two letters */
{
  char t[300];
  cats_blend__text(f, cats_blend__sub(f, r, "id"), "name", t, sizeof t);
  cats__name(o, 64, strlen(t) > 2 ? t + 2 : "", strlen(t) > 2 ? strlen(t) - 2 : 0);
}
static inline int cats_blend__dna(cats_blend__file *f, const uint8_t *p, size_t n)
{
  const uint8_t *q = p, *e = p + n, *len = NULL;
  const char **name = NULL;
  uint32_t nname = 0, cname = 0, ok = 0;
  int psize = f->wide ? 8 : 4;
#define CATS__TAG(w) do { while ((q - p) & 3) q++; if (e - q < 8 || memcmp(q, w, 4)) goto done; q += 4; } while (0)
  if (n < 16 || memcmp(p, "SDNA", 4)) return 0;
  q += 4;
  for (int part = 0; part < 2; part++) {
    uint32_t k;
    if (part) CATS__TAG("TYPE");
    else CATS__TAG("NAME");
    k = (uint32_t)cats_blend__uint(f, q, 4), q += 4;
    for (uint32_t i = 0; i < k; i++) {
      const uint8_t *z = (const uint8_t *)memchr(q, 0, (size_t)(e - q));
      if (!z || !cats__room(f->s, part ? (void **)&f->type : (void **)&name, part ? &f->ctype : &cname, i, 1, sizeof *name)) goto done;
      if (part) f->type[i] = (const char *)q, f->ntype = i + 1;
      else name[i] = (const char *)q, nname = i + 1;
      q = z + 1;
    }
  }
  CATS__TAG("TLEN");
  len = q;
  if ((size_t)(e - q) < (size_t)f->ntype * 2) goto done;
  q += (size_t)f->ntype * 2;
  CATS__TAG("STRC");
  {
    uint32_t k = (uint32_t)cats_blend__uint(f, q, 4);
    q += 4;
    for (uint32_t i = 0; i < k; i++) {
      cats_blend__struct s;
      int off = 0;
      if (e - q < 4) goto done;
      s.type = (int)cats_blend__uint(f, q, 2), s.n = (uint32_t)cats_blend__uint(f, q + 2, 2), s.field = f->nf, q += 4;
      if (s.type >= (int)f->ntype || (size_t)(e - q) < (size_t)s.n * 4 || !cats__room(f->s, (void **)&f->st, &f->cst, f->nst, 1, sizeof s) || !cats__room(f->s, (void **)&f->f, &f->cf, f->nf, s.n, sizeof *f->f)) goto done;
      for (uint32_t j = 0; j < s.n; j++, q += 4) {
        uint32_t ty = (uint32_t)cats_blend__uint(f, q, 2), nm = (uint32_t)cats_blend__uint(f, q + 2, 2);
        cats_blend__field x;
        const char *c, *b;
        int64_t cnt = 1;
        if (ty >= f->ntype || nm >= nname) goto done;
        c = name[nm];
        x.ptr = *c == '*' || *c == '(';
        while (*c == '*' || *c == '(') c++;
        for (b = c; *b && *b != '[' && *b != ')'; b++) continue;
        x.name = c, x.name_n = (uint32_t)(b - c), x.type = (int)ty;
        for (; *b; b++) if (*b == '[') cnt *= atoi(b + 1);
        x.size = x.ptr ? psize : (int)cats_blend__uint(f, len + ty * 2, 2);
        if (cnt < 0 || cnt * x.size > 1 << 24 || off + cnt * x.size > 1 << 26) goto done;
        x.count = (int)cnt, x.off = off;
        off += (int)cnt * x.size;
        f->f[f->nf++] = x;
      }
      f->st[f->nst++] = s;
    }
  }
  ok = 1;
done:
#undef CATS__TAG
  free((void *)name);
  return (int)ok && f->nst;
}

/* ---- meshes ---- */
enum { CATS_BLEND__F2, CATS_BLEND__F3, CATS_BLEND__I32, CATS_BLEND__BOOL, CATS_BLEND__BYTES, CATS_BLEND__F4 };
typedef struct cats_blend__arr { const uint8_t *p; size_t n, step; int kind; } cats_blend__arr;      /* n values, step bytes apart (0: one for all) */
static inline cats_blend__arr cats_blend__raw(const cats_blend__file *f, uint32_t own, uint64_t old, size_t step, int kind, double want)
{
  const cats_blend__block *b = cats_blend__find(f, own, old);
  cats_blend__arr a = { NULL, 0, step, kind };
  if (b && step && want > 0) a.p = b->p, a.n = b->n / step < want ? b->n / step : (size_t)want;
  return a;
}
/* One of the lists of numbers a mesh has.  where: 0 vertices, 2 faces, 3 corners.  name NULL: the UVs or colours that are shown (what) */
static inline cats_blend__arr cats_blend__attr(const cats_blend__file *f, cats_blend__ref me, int where, const char *name, int what, double n)
{
  static const char *const dom[] = { "vdata", "edata", "pdata", "ldata" };
  cats_blend__arr none = { NULL, 0, 0, 0 };
  cats_blend__ref st = cats_blend__sub(f, me, "attribute_storage"), cd = cats_blend__sub(f, me, dom[where]), l;
  char t[128], want[128] = "";
  int i, k, best = -1, act = 0;
  if (!name) {
    const cats_blend__block *b = cats_blend__find(f, me.own, cats_blend__ptr(f, me, what == CATS_UV ? "default_uv_map_attribute" : "active_color_attribute", 0));
    if (b) cats__name(want, sizeof want, (const char *)b->p, cats_blend__len(b));
  }
  if ((l = cats_blend__follow(f, st, "dna_attributes")).p) {               /* 5.x */
    static const signed char kinds[] = { CATS_BLEND__BOOL, -1, -1, CATS_BLEND__I32, -1, -1, CATS_BLEND__F2, CATS_BLEND__F3, -1, CATS_BLEND__BYTES, CATS_BLEND__F4 };
    static const uint8_t sizes[] = { 8, 12, 4, 1, 4, 16 };
    const cats_blend__block *b = cats_blend__find(f, st.own, cats_blend__ptr(f, st, "dna_attributes", 0));
    int size = cats_blend__size(f, l.st), cnt = cats_blend__int(f, st, "dna_attributes_num", 0);
    cats_blend__ref hit = { NULL, 0, 0 };
    for (i = 0; i < cnt && ((size_t)i + 1) * (size_t)size <= b->n; i++) {
      const cats_blend__block *nb;
      l.p = b->p + (size_t)i * (size_t)size;
      k = cats_blend__int(f, l, "data_type", -1);
      if (k < 0 || k > 10 || kinds[k] < 0 || cats_blend__int(f, l, "domain", -1) != where || !(nb = cats_blend__find(f, l.own, cats_blend__ptr(f, l, "name", 0)))) continue;
      cats__name(t, sizeof t, (const char *)nb->p, cats_blend__len(nb));
      if (name ? !strcmp(t, name) : *t != '.' && (what == CATS_UV ? k == 6 : k == 9 || k == 10) && (!hit.p || !strcmp(t, want))) hit = l;
    }
    if (hit.p) {
      cats_blend__ref d = cats_blend__follow(f, hit, "data");
      int kind = kinds[cats_blend__int(f, hit, "data_type", 0)];
      cats_blend__arr a = cats_blend__raw(f, d.own, cats_blend__ptr(f, d, "data", 0), sizes[kind], kind, n);
      if (cats_blend__int(f, hit, "storage_type", 0) == 1 || cats_blend__int(f, d, "is_single", 0)) a.step = 0, a.n = a.p ? (size_t)n : 0;
      if (a.p) return a;
    }
  }
  if ((l = cats_blend__follow(f, cd, "layers")).p) {
    const cats_blend__block *b = cats_blend__find(f, cd.own, cats_blend__ptr(f, cd, "layers", 0));
    int size = cats_blend__size(f, l.st), cnt = cats_blend__int(f, cd, "totlayer", 0), seen = 0;
    for (i = 0; i < cnt && ((size_t)i + 1) * (size_t)size <= b->n; i++) {
      l.p = b->p + (size_t)i * (size_t)size;
      k = cats_blend__int(f, l, "type", -1);
      cats_blend__text(f, l, "name", t, sizeof t);
      if (name ? strcmp(t, name) != 0 : what == CATS_UV ? k != 16 && k != 49 : k != 17 && k != 47) continue;
      if (!name && *t == '.') continue;                      /* selections and the like */
      if (best < 0) act = *want && what == CATS_COLOR ? -1 : cats_blend__int(f, l, "active_rnd", 0);
      if (best < 0 || (act >= 0 ? seen == act : !strcmp(t, want))) best = i;
      seen++;
    }
    if (best >= 0) {
      l.p = b->p + (size_t)best * (size_t)size;
      k = cats_blend__int(f, l, "type", -1);
      if (k == 16) return cats_blend__raw(f, l.own, cats_blend__ptr(f, l, "data", 0), 12, CATS_BLEND__F2, n);                /* MLoopUV: with a flag behind */
      if (k == 49) return cats_blend__raw(f, l.own, cats_blend__ptr(f, l, "data", 0), 8, CATS_BLEND__F2, n);
      if (k == 48) return cats_blend__raw(f, l.own, cats_blend__ptr(f, l, "data", 0), 12, CATS_BLEND__F3, n);
      if (k == 11) return cats_blend__raw(f, l.own, cats_blend__ptr(f, l, "data", 0), 4, CATS_BLEND__I32, n);
      if (k == 50) return cats_blend__raw(f, l.own, cats_blend__ptr(f, l, "data", 0), 1, CATS_BLEND__BOOL, n);
      if (k == 17) return cats_blend__raw(f, l.own, cats_blend__ptr(f, l, "data", 0), 4, CATS_BLEND__BYTES, n);
      if (k == 47) return cats_blend__raw(f, l.own, cats_blend__ptr(f, l, "data", 0), 16, CATS_BLEND__F4, n);
    }
  }
  return none;
}
static inline float cats_blend__val(const cats_blend__file *f, const cats_blend__arr *a, size_t i, int k)
{
  return i < a->n ? cats_blend__float(f, a->p + i * a->step + k * 4) : 0;
}
static inline int32_t cats_blend__ival(const cats_blend__file *f, const cats_blend__arr *a, size_t i, int32_t def)
{
  return i < a->n ? (int32_t)cats_blend__uint(f, a->p + i * a->step, 4) : def;
}
static inline int32_t cats_blend__mesh(const cats_blend__file *f, cats_blend__ref me, const int32_t *mats, int nmats)
{
  cats_scene *s = f->s;
  double nv = fmax(cats_blend__num(f, me, "totvert", 0, cats_blend__num(f, me, "verts_num", 0, 0)), 0), np = fmax(cats_blend__num(f, me, "totpoly", 0, cats_blend__num(f, me, "faces_num", 0, 0)), 0), nc = fmax(cats_blend__num(f, me, "totloop", 0, cats_blend__num(f, me, "corners_num", 0, 0)), 0);
  cats_blend__arr pos = cats_blend__attr(f, me, 0, "position", 0, nv), cv = cats_blend__attr(f, me, 3, ".corner_vert", 0, nc), mi, sharp, uv, col, vcol = { NULL, 0, 0, 0 };
  cats_blend__ref mp = cats_blend__follow(f, me, "mpoly"), ml = cats_blend__follow(f, me, "mloop"), mv = cats_blend__follow(f, me, "mvert"), mf = cats_blend__follow(f, me, "mface");
  uint64_t off = cats_blend__ptr(f, me, "poly_offset_indices", 0);
  cats_blend__arr of, vpos;
  uint32_t *idx = NULL, *at = NULL, ci = 0, ca = 0;
  char name[64];
  int32_t mesh;
  cats_blend__id(f, me, name);
  if ((mesh = cats_scene_mesh(s, name)) < 0) return -1;
  if (!off) off = cats_blend__ptr(f, me, "face_offset_indices", 0);
  of = cats_blend__raw(f, me.own, off, 4, CATS_BLEND__I32, np + 1);
  mp = cats_blend__at(f, me.own, cats_blend__ptr(f, me, "mpoly", 0), "MPoly"), ml = cats_blend__at(f, me.own, cats_blend__ptr(f, me, "mloop", 0), "MLoop");
  mv = cats_blend__at(f, me.own, cats_blend__ptr(f, me, "mvert", 0), "MVert"), mf = cats_blend__at(f, me.own, cats_blend__ptr(f, me, "mface", 0), "MFace");
  vpos = pos;
  if (!pos.p && mv.p) vpos = cats_blend__raw(f, me.own, cats_blend__ptr(f, me, "mvert", 0), (size_t)cats_blend__size(f, mv.st), CATS_BLEND__F3, nv);      /* co is first */
  for (size_t i = 0; i < vpos.n && !s->err; i++) cats_mesh_vertex(s, mesh, cats_blend__val(f, &vpos, i, 0), cats_blend__val(f, &vpos, i, 1), cats_blend__val(f, &vpos, i, 2));
  if (of.p || mp.p) {
    const cats_blend__field *q[4] = { NULL, NULL, NULL, NULL };
    cats_blend__arr poly = { NULL, 0, 0, 0 }, loop = { NULL, 0, 0, 0 };
    int voff = 0;
    if (!of.p) {
      static const char *const w[] = { "loopstart", "totloop", "mat_nr", "flag" };
      poly = cats_blend__raw(f, me.own, cats_blend__ptr(f, me, "mpoly", 0), (size_t)cats_blend__size(f, mp.st), 0, np);
      for (int i = 0; i < 4; i++) q[i] = cats_blend__get(f, mp.st, w[i]);
      if (!q[0] || !q[1]) poly.n = 0;
    }
    if (!cv.p && ml.p) {
      const cats_blend__field *v = cats_blend__get(f, ml.st, "v");
      loop = cats_blend__raw(f, me.own, cats_blend__ptr(f, me, "mloop", 0), (size_t)cats_blend__size(f, ml.st), CATS_BLEND__I32, nc);
      voff = v ? v->off : 0;
      if (loop.p) cv = loop, cv.p += voff;
    }
    mi = cats_blend__attr(f, me, 2, "material_index", 0, np), sharp = cats_blend__attr(f, me, 2, "sharp_face", 0, np);
    uv = cats_blend__attr(f, me, 3, NULL, CATS_UV, nc), col = cats_blend__attr(f, me, 3, NULL, CATS_COLOR, nc);
    if (!col.p) vcol = cats_blend__attr(f, me, 0, NULL, CATS_COLOR, nv);
    if (uv.p) cats_mesh_attr(s, mesh, CATS_UV);
    if (col.p || vcol.p) cats_mesh_attr(s, mesh, CATS_COLOR);
    for (size_t i = 0; i < (size_t)np && !s->err; i++) {
      int64_t a, c, o;
      int32_t m = 0;
      int smooth;
      if (of.p) a = cats_blend__ival(f, &of, i, -1), c = cats_blend__ival(f, &of, i + 1, -1) - a, smooth = !(i < sharp.n && sharp.p[i * sharp.step]);
      else {
        const uint8_t *p = poly.p + i * poly.step;
        if (i >= poly.n) break;
        a = (int32_t)cats_blend__uint(f, p + q[0]->off, 4), c = (int32_t)cats_blend__uint(f, p + q[1]->off, 4);
        if (q[2]) m = (int16_t)cats_blend__uint(f, p + q[2]->off, 2);
        smooth = q[3] ? p[q[3]->off] & 1 : 0;
        if (sharp.p) smooth = !(i < sharp.n && sharp.p[i * sharp.step]);
      }
      if (mi.p) m = cats_blend__ival(f, &mi, i, 0);
      if (a < 0 || c < 3 || c > (int64_t)cv.n - a) continue;
      if (!cats__room(s, (void **)&idx, &ci, 0, (uint32_t)c, 4) || !cats__room(s, (void **)&at, &ca, 0, (uint32_t)c, 4)) break;
      for (int64_t k = 0; k < c; k++) idx[k] = (uint32_t)cats_blend__ival(f, &cv, (size_t)(a + k), -1);
      if ((o = cats_mesh_face_at(s, mesh, (uint32_t)c, idx, nmats ? mats[m < 0 || m >= nmats ? 0 : m] : -1, smooth, at)) < 0) continue;
      for (uint32_t k = 0; k < s->mesh[mesh].nc - (uint32_t)o; k++) {
        const cats_mesh *x = &s->mesh[mesh];
        size_t to = (size_t)o + k, from = (size_t)a + at[k], j = col.p ? from : x->corner[to];
        const cats_blend__arr *v = col.p ? &col : &vcol;
        if (uv.p) x->uv[to * 2] = cats_blend__val(f, &uv, from, 0), x->uv[to * 2 + 1] = cats_blend__val(f, &uv, from, 1);
        if (v->p && j < v->n) for (int z = 0; z < 4; z++) x->color[to * 4 + (size_t)z] = v->kind == CATS_BLEND__F4 ? cats_blend__val(f, v, j, z) : z < 3 ? cats_to_linear(v->p[j * v->step + (size_t)z] / 255.f) : v->p[j * v->step + 3] / 255.f;
      }
    }
  }
  else if (mf.p) {                                           /* before 2.63: three or four corners */
    size_t size = (size_t)cats_blend__size(f, mf.st);
    cats_blend__arr fa = cats_blend__raw(f, me.own, cats_blend__ptr(f, me, "mface", 0), size, 0, cats_blend__num(f, me, "totface", 0, 0)), tf = { NULL, 0, 0, 0 };
    cats_blend__ref x = cats_blend__at(f, me.own, cats_blend__ptr(f, me, "mtface", 0), "MTFace"), v1 = mf;
    if (x.p) tf = cats_blend__raw(f, me.own, cats_blend__ptr(f, me, "mtface", 0), (size_t)cats_blend__size(f, x.st), 0, (double)fa.n);         /* uv[4][2] is first */
    if (tf.p) cats_mesh_attr(s, mesh, CATS_UV);
    for (size_t i = 0; i < fa.n && !s->err; i++) {
      static const char *const w[] = { "v1", "v2", "v3", "v4" };
      uint32_t v[4], b[4], n;
      int64_t o;
      int m;
      v1.p = fa.p + i * size;
      for (int k = 0; k < 4; k++) v[k] = (uint32_t)cats_blend__num(f, v1, w[k], 0, 0);
      n = v[3] ? 4 : 3, m = cats_blend__int(f, v1, "mat_nr", 0);
      if ((o = cats_mesh_face_at(s, mesh, n, v, nmats ? mats[m < 0 || m >= nmats ? 0 : m] : -1, cats_blend__int(f, v1, "flag", 0) & 1, b)) < 0) continue;
      if (i < tf.n) for (uint32_t k = 0; k < s->mesh[mesh].nc - (uint32_t)o; k++) for (uint32_t z = 0; z < 2; z++) s->mesh[mesh].uv[((size_t)o + k) * 2 + z] = cats_blend__float(f, tf.p + i * tf.step + (b[k] * 2 + z) * 4);
    }
  }
  free(idx), free(at);
  return mesh;
}

/* ---- materials ---- */
static inline int32_t cats_blend__image(const cats_blend__file *f, cats_blend__ref im)
{
  char path[1100], name[64];
  cats_blend__ref pk = cats_blend__follow(f, im, "packedfile"), l;
  const cats_blend__block *b;
  const char *p = path;
  if (strcmp(cats_blend__kind(f, im), "Image")) return -1;
  cats_blend__text(f, im, "name", path, sizeof path);
  if (!*path) cats_blend__text(f, im, "filepath", path, sizeof path);
  cats_blend__id(f, im, name);
  if (!pk.p && (l = cats_blend__first(f, im, "packedfiles")).p) pk = cats_blend__follow(f, l, "packedfile");
  if (p[0] == '/' && p[1] == '/') p += 2;                    /* from where the file is */
  if (pk.p && (b = cats_blend__find(f, pk.own, cats_blend__ptr(f, pk, "data", 0)))) {
    double n = cats_blend__num(f, pk, "size", 0, 0);
    size_t k = n > 0 && n < (double)b->n ? (size_t)n : b->n;
    uint8_t *d;
    for (uint32_t i = 0; i < f->s->npicture; i++) if (!strcmp(f->s->picture[i].name, name) && f->s->picture[i].size == k) return (int32_t)i;
    if ((d = (uint8_t *)malloc(k + 1))) memcpy(d, b->p, k);
    return cats_scene_picture(f->s, name, p, d, k);
  }
  return *p ? cats_scene_picture_file(f->s, f->io, p) : -1;
}
static inline cats_blend__ref cats_blend__socket(const cats_blend__file *f, cats_blend__ref node, const char *key)
{
  cats_blend__ref k = cats_blend__first(f, node, "inputs");
  char t[64];
  for (int i = 0; k.p && i < 500; i++, k = cats_blend__next(f, k)) {
    cats_blend__text(f, k, "name", t, sizeof t);
    if (!strcmp(t, key)) return k;
  }
  k.p = NULL;
  return k;
}
static inline int cats_blend__value(const cats_blend__file *f, cats_blend__ref sock, float *v, int n)
{
  cats_blend__ref d = cats_blend__follow(f, sock, "default_value");
  if (!cats_blend__has(f, d, "value")) return 0;
  for (int i = 0; i < n; i++) v[i] = (float)cats_blend__num(f, d, "value", i, v[i]);
  return 1;
}
static inline cats_blend__ref cats_blend__source(const cats_blend__file *f, cats_blend__ref tree, cats_blend__ref node, cats_blend__ref sock, int deep)      /* the picture node that feeds a socket, over whatever lies between */
{
  cats_blend__ref none = { NULL, 0, 0 }, l = cats_blend__first(f, tree, "links"), r;
  char t[64];
  if (deep > 12) return none;
  for (int i = 0; l.p && i < 5000; i++, l = cats_blend__next(f, l)) {
    if (cats_blend__follow(f, l, "tonode").p != node.p || (sock.p && cats_blend__follow(f, l, "tosock").p != sock.p)) continue;
    r = cats_blend__follow(f, l, "fromnode");
    cats_blend__text(f, r, "idname", t, sizeof t);
    if (!strcmp(t, "ShaderNodeTexImage")) return r;
    if (r.p && (r = cats_blend__source(f, tree, r, none, deep + 1)).p) return r;
  }
  return none;
}
static inline void cats_blend__material(const cats_blend__file *f, cats_blend__ref ma, int32_t to)
{
  cats_material m = f->s->material[to];
  cats_blend__ref tree = cats_blend__follow(f, ma, "nodetree"), n, best = { NULL, 0, 0 }, k;
  int rank = 0, nodes = tree.p && (cats_blend__int(f, ma, "use_nodes", 1) || f->version >= 500);
  float v[4];
  char t[64];
  m.color[0] = (float)cats_blend__num(f, ma, "r", 0, .8), m.color[1] = (float)cats_blend__num(f, ma, "g", 0, .8), m.color[2] = (float)cats_blend__num(f, ma, "b", 0, .8);
  m.color[3] = (float)cats_blend__num(f, ma, cats_blend__has(f, ma, "a") ? "a" : "alpha", 0, 1);
  if (cats_blend__has(f, ma, "a")) m.roughness = (float)cats_blend__num(f, ma, "roughness", 0, .5), m.metallic = (float)cats_blend__num(f, ma, "metallic", 0, 0);
  else if (cats_blend__num(f, ma, "emit", 0, 0) > 0) for (int i = 0; i < 3; i++) m.emission[i] = m.color[i] * (float)cats_blend__num(f, ma, "emit", 0, 0);
  if (nodes) for (int i = 0; i < 5000 && (i ? (n = cats_blend__next(f, n)).p : (n = cats_blend__first(f, tree, "nodes")).p); i++) {
      int r;
      cats_blend__text(f, n, "idname", t, sizeof t);
      r = !strcmp(t, "ShaderNodeBsdfPrincipled") ? 9 : !strcmp(t, "ShaderNodeBsdfDiffuse") ? 8 : !strcmp(t, "ShaderNodeEmission") ? 7 : !strncmp(t, "ShaderNodeBsdf", 14) ? 6 : 0;
      if (r > rank) best = n, rank = r;
    }
  if (best.p) {
    m.color[3] = 1, memset(m.emission, 0, sizeof m.emission);
    k = cats_blend__socket(f, best, rank == 9 ? "Base Color" : "Color");
    v[3] = 1;
    if (cats_blend__value(f, k, v, 3)) memcpy(m.color, v, 12);
    n = cats_blend__source(f, tree, best, k, 0);
    if (n.p) {
      m.picture = cats_blend__image(f, cats_blend__follow(f, n, "id"));
      if (m.picture >= 0) m.color[0] = m.color[1] = m.color[2] = 1;
    }
    v[0] = m.roughness, cats_blend__value(f, cats_blend__socket(f, best, "Roughness"), v, 1), m.roughness = v[0];
    v[0] = rank == 9 ? m.metallic : 0, cats_blend__value(f, cats_blend__socket(f, best, "Metallic"), v, 1), m.metallic = v[0];
    v[0] = 1, cats_blend__value(f, cats_blend__socket(f, best, "Alpha"), v, 1), m.color[3] = v[0];
    if (rank == 9) {
      v[0] = v[1] = v[2] = 0, v[3] = 1;
      k = cats_blend__socket(f, best, "Emission Color");
      cats_blend__value(f, k.p ? k : cats_blend__socket(f, best, "Emission"), v, 3), cats_blend__value(f, cats_blend__socket(f, best, "Emission Strength"), v + 3, 1);
      for (int i = 0; i < 3; i++) m.emission[i] = v[i] * v[3];
    }
    if (rank == 7) {
      v[0] = 1, cats_blend__value(f, cats_blend__socket(f, best, "Strength"), v, 1);
      for (int i = 0; i < 3; i++) m.emission[i] = m.color[i] * v[0];
    }
  }
  else for (int i = 0; i < 18 && m.picture < 0; i++) {       /* textures as they were before nodes */
      cats_blend__ref mt = cats_blend__at(f, ma.own, cats_blend__ptr(f, ma, "mtex", i), NULL);
      if (mt.p && cats_blend__int(f, mt, "mapto", 1) & 1 && (m.picture = cats_blend__image(f, cats_blend__follow(f, cats_blend__follow(f, mt, "tex"), "ima"))) >= 0) m.color[0] = m.color[1] = m.color[2] = 1;
    }
  f->s->material[to] = m;
}

/* ---- objects ---- */
static inline void cats_blend__mat4(const cats_blend__file *f, cats_blend__ref r, const char *key, double m[12])      /* columns one after the other */
{
  for (int i = 0; i < 12; i++) m[i] = cats_blend__num(f, r, key, i % 4 * 4 + i / 4, i % 5 == 0);
}
static inline void cats_blend__turn(const cats_blend__file *f, cats_blend__ref ob, int mode, int delta, double m[12])
{
  static const char o[7][4] = { "012", "012", "021", "102", "120", "201", "210" };
  double q[4], z[3] = { 0, 0, 0 }, one[3] = { 1, 1, 1 };
  if (mode == 0) {
    for (int i = 0; i < 4; i++) q[(i + 3) % 4] = cats_blend__num(f, ob, delta ? "dquat" : "quat", i, i == 0);
    if (q[0] == 0 && q[1] == 0 && q[2] == 0 && q[3] == 0) q[3] = 1;
    cats_mat_trs(z, q, one, m);
  }
  else if (mode == -1) {
    double a = cats_blend__num(f, ob, delta ? "drotAngle" : "rotAngle", 0, 0) / 2, l = 0;
    for (int i = 0; i < 3; i++) q[i] = cats_blend__num(f, ob, delta ? "drotAxis" : "rotAxis", i, 0), l += q[i] * q[i];
    for (int i = 0; i < 3; i++) q[i] = l > 0 ? q[i] / sqrt(l) * sin(a) : 0;
    q[3] = cos(a);
    cats_mat_trs(z, q, one, m);
  }
  else {
    cats_mat_id(m);
    for (int i = 0; i < 3; i++) {
      int ax = o[mode < 1 || mode > 6 ? 1 : mode][i] - '0', a = (ax + 1) % 3, b = (ax + 2) % 3;
      double w = cats_blend__num(f, ob, delta ? "drot" : "rot", ax, 0), r[12];
      cats_mat_id(r);
      r[a * 4 + a] = r[b * 4 + b] = cos(w), r[a * 4 + b] = -sin(w), r[b * 4 + a] = sin(w);
      cats_mat_mul(r, m, m);
    }
  }
}
static inline cats_blend__ref cats_blend__bone(const cats_blend__file *f, cats_blend__ref l, const char *key, const char *name, int deep)
{
  cats_blend__ref b = cats_blend__first(f, l, key), r;
  char t[64];
  for (int i = 0; b.p && deep < 200 && i < 5000; i++, b = cats_blend__next(f, b)) {
    cats_blend__text(f, b, "name", t, sizeof t);
    if (!strcmp(t, name)) return b;
    if ((r = cats_blend__bone(f, b, "childbase", name, deep + 1)).p) return r;
  }
  b.p = NULL;
  return b;
}
static inline void cats_blend__local(const cats_blend__file *f, cats_blend__ref ob, cats_blend__ref up, double m[12])      /* seen from the parent */
{
  double x[12], w[12];
  const char *size = cats_blend__has(f, ob, "size") ? "size" : "scale";
  if (cats_blend__has(f, ob, "obmat")) {                     /* until 4.0 the result is there, with everything that moves it */
    cats_blend__mat4(f, ob, "obmat", m);
    if (fabs(cats_mat_det(m)) > 1e-30) {
      if (!up.p) return;
      cats_blend__mat4(f, up, "obmat", x);
      if (cats_mat_inv(x, x)) {
        cats_mat_mul(x, m, m);
        return;
      }
    }
  }
  cats_mat_id(m);
  for (int i = 0; i < 3; i++) m[i * 4 + 3] = cats_blend__num(f, ob, "loc", i, 0) + cats_blend__num(f, ob, "dloc", i, 0);
  cats_blend__turn(f, ob, cats_blend__int(f, ob, "rotmode", 1), 1, x), cats_mat_mul(m, x, m);
  cats_blend__turn(f, ob, cats_blend__int(f, ob, "rotmode", 1), 0, x), cats_mat_mul(m, x, m);
  cats_mat_id(x);
  for (int i = 0; i < 3; i++) x[i * 5] = cats_blend__num(f, ob, size, i, 1) * cats_blend__num(f, ob, "dscale", i, 1);
  cats_mat_mul(m, x, m);
  if (!up.p) return;
  cats_blend__mat4(f, ob, "parentinv", x), cats_mat_mul(x, m, m);
  if (cats_blend__int(f, ob, "partype", 0) == 7) {           /* the end of a bone, at rest */
    char t[64];
    cats_blend__ref b;
    cats_blend__text(f, ob, "parsubstr", t, sizeof t);
    b = cats_blend__bone(f, cats_blend__follow(f, up, "data"), "bonebase", t, 0);
    if (b.p) {
      cats_blend__mat4(f, b, "arm_mat", w), cats_mat_id(x);
      x[7] = cats_blend__num(f, b, "length", 0, 0);
      cats_mat_mul(w, x, w), cats_mat_mul(w, m, m);
    }
  }
}
typedef struct cats_blend__obj { uint64_t old; cats_blend__ref r; int32_t node; int seen; } cats_blend__obj;
static inline int cats_blend__objcmp(const void *a, const void *b)
{
  const cats_blend__obj *x = (const cats_blend__obj *)a, *y = (const cats_blend__obj *)b;
  return x->old < y->old ? -1 : x->old > y->old;
}
static inline cats_blend__obj *cats_blend__obj_at(cats_blend__obj *o, uint32_t n, uint64_t old)
{
  uint32_t a = 0, b = n;
  while (a < b) {
    uint32_t m = a + (b - a) / 2;
    if (o[m].old < old) a = m + 1;
    else b = m;
  }
  return old && a < n && o[a].old == old ? &o[a] : NULL;
}
static inline void cats_blend__see(const cats_blend__file *f, cats_blend__ref l, cats_blend__obj *o, uint32_t n, int deep, int *left)      /* what is in a layer collection and its children */
{
  for (; l.p && deep < 60 && --*left > 0; l = cats_blend__next(f, l)) {
    cats_blend__ref c = cats_blend__follow(f, l, "collection"), g;
    int fl = cats_blend__int(f, l, "flag", 0);
    if (!(fl & (1 << 4 | 1 << 7)) && !(cats_blend__int(f, c, "flag", 0) & 1)) {     /* excluded, hidden with the eye, hidden in all views */
      g = cats_blend__first(f, c, "gobject");
      for (int k = 0; g.p && k < 1000000; k++, g = cats_blend__next(f, g)) {
        cats_blend__obj *q = cats_blend__obj_at(o, n, cats_blend__ptr(f, g, "ob", 0));
        if (q) q->seen = 1;
      }
      cats_blend__see(f, cats_blend__first(f, l, "layer_collections"), o, n, deep + 1, left);
    }
  }
}
static inline int cats_blend__read(cats_blend__file *f, const uint8_t *src, size_t n)
{
  size_t at = 12, head;
  int large = 0, any = 0, dna = -1;
  cats_blend__obj *o = NULL;
  uint32_t no = 0, co = 0, own = 0;
  if (n < 12 || memcmp(src, "BLENDER", 7)) return CATS_ERR_FORMAT;
  if (src[7] >= '0' && src[7] <= '9') {                      /* 5.x: BLENDER17-01v0500 */
    size_t h = (size_t)(src[7] - '0') * 10 + (size_t)(src[8] - '0');
    if (h < 17 || h > n) return CATS_ERR_FORMAT;
    f->wide = 1, f->big = src[12] == 'V', f->version = (src[13] - '0') * 1000 + (src[14] - '0') * 100 + (src[15] - '0') * 10 + src[16] - '0';
    large = 1, at = h;
  }
  else f->wide = src[7] == '-', f->big = src[8] == 'V', f->version = (src[9] - '0') * 100 + (src[10] - '0') * 10 + src[11] - '0';
  head = large ? 32 : f->wide ? 24 : 20;
  while (n - at >= head) {
    const uint8_t *p = src + at;
    cats_blend__block b;
    uint64_t len;
    int id = !p[2] && !p[3];
    if (large) b.st = (int)cats_blend__uint(f, p + 4, 4), b.old = cats_blend__uint(f, p + 8, 8), len = cats_blend__uint(f, p + 16, 8);
    else {
      int w = f->wide ? 8 : 4;
      len = cats_blend__uint(f, p + 4, 4), b.old = cats_blend__uint(f, p + 8, w), b.st = (int)cats_blend__uint(f, p + 8 + w, 4);
    }
    if (!memcmp(p, "ENDB", 4) || len > n - at - head) break;
    b.p = p + head, b.n = (size_t)len;
    if (id || memcmp(p, "DATA", 4)) own = (f->nb & 0x7FFFFFFF) | (uint32_t)id << 31;
    b.own = own;
    if (!memcmp(p, "DNA1", 4)) dna = cats_blend__dna(f, b.p, b.n);
    else if (!cats__room(f->s, (void **)&f->b, &f->cb, f->nb, 1, sizeof b)) return CATS_ERR_NOMEM;
    else f->b[f->nb++] = b;
    at += head + (size_t)len;
  }
  if (dna != 1) return CATS_ERR_DECODE;
  if (f->nb) qsort(f->b, f->nb, sizeof *f->b, cats_blend__cmp);
  for (uint32_t i = 0; i < f->nb; i++) if (!memcmp(f->b[i].p - head, "OB\0\0", 4)) {
      cats_blend__obj q;
      memset(&q, 0, sizeof q);
      q.old = f->b[i].old, q.r = cats_blend__at(f, f->b[i].own, q.old, "Object"), q.node = -1;
      if (q.r.p && (!no || o[no - 1].old != q.old) && cats__room(f->s, (void **)&o, &co, no, 1, sizeof q)) o[no++] = q;
    }
  f->s->up = CATS_UP_Z, f->s->unit = 1;
  {                                                          /* the scene that was open: what can be seen, and the unit */
    cats_blend__ref sc = { NULL, 0, 0 }, l;
    for (uint32_t i = 0; i < f->nb; i++) if (!memcmp(f->b[i].p - head, "GLOB", 4)) sc = cats_blend__follow(f, cats_blend__at(f, f->b[i].own, f->b[i].old, "FileGlobal"), "curscene");
    for (uint32_t i = 0; i < f->nb && !sc.p; i++) if (!memcmp(f->b[i].p - head, "SC\0\0", 4)) sc = cats_blend__at(f, f->b[i].own, f->b[i].old, "Scene");
    l = cats_blend__sub(f, sc, "unit");
    if (l.p) f->s->unit = cats_blend__int(f, l, "system", 0) ? cats_blend__num(f, l, "scale_length", 0, 1) : 0;       /* without a system, lengths are just numbers */
    if (!(f->s->unit >= 0)) f->s->unit = 1;
    if ((l = cats_blend__first(f, sc, "view_layers")).p) {
      int left = 200000;
      cats_blend__see(f, cats_blend__first(f, l, "layer_collections"), o, no, 0, &left);
      l = cats_blend__first(f, l, "object_bases");
      for (uint32_t i = 0; l.p && i < 1000000; i++, l = cats_blend__next(f, l)) {            /* put out of sight with the eye */
        cats_blend__obj *q = cats_blend__int(f, l, "flag", 0) >> 8 & 1 ? cats_blend__obj_at(o, no, cats_blend__ptr(f, l, "object", 0)) : NULL;
        if (q) q->seen = 0;
      }
    }
    else if ((l = cats_blend__first(f, sc, "base")).p) {     /* layers, until 2.7 */
      uint32_t lay = (uint32_t)cats_blend__num(f, sc, "lay", 0, -1);
      for (uint32_t i = 0; l.p && i < 1000000; i++, l = cats_blend__next(f, l)) {
        cats_blend__obj *q = cats_blend__obj_at(o, no, cats_blend__ptr(f, l, "object", 0));
        if (q && (uint32_t)(int64_t)cats_blend__num(f, l, "lay", 0, -1) & lay) q->seen = 1;
      }
    }
  }
  for (uint32_t i = 0; i < no; i++) {
    int k = cats_blend__int(f, o[i].r, "type", 0);
    if (cats_blend__int(f, o[i].r, cats_blend__has(f, o[i].r, "visibility_flag") ? "visibility_flag" : "restrictflag", 0) & 1) o[i].seen = 0;
    any |= o[i].seen && k == 1;
    if (o[i].seen && k >= 2 && k <= 5) f->s->skipped++;
  }
  for (uint32_t i = 0; i < no; i++) {
    char name[64];
    cats_blend__id(f, o[i].r, name);
    if ((o[i].node = cats_scene_node(f->s, name, -1, -1)) >= 0 && any) f->s->node[o[i].node].hidden = !o[i].seen;
  }
  {
    typedef struct { uint64_t mesh; uint32_t at; int n; int32_t to; } made_t;
    typedef struct { uint64_t old; int32_t to; } mat_t;
    made_t *made = NULL;
    mat_t *mt = NULL;
    int32_t *mats = NULL;
    uint32_t nmade = 0, cmade = 0, nmt = 0, cmt = 0, nm = 0, cm = 0;
    for (uint32_t i = 0; i < no && !f->s->err; i++) {
      cats_blend__ref ob = o[i].r, me, none = { NULL, 0, 0 }, md;
      cats_blend__obj *up = cats_blend__obj_at(o, no, cats_blend__ptr(f, ob, "parent", 0));
      uint64_t dp = cats_blend__ptr(f, ob, "data", 0);
      const cats_blend__block *a, *b;
      const uint8_t *bits;
      int cnt, w = f->wide ? 8 : 4;
      uint32_t from = nm, k;
      cats_blend__local(f, ob, up ? up->r : none, f->s->node[o[i].node].m);
      if (up) f->s->node[o[i].node].parent = up->node;
      if (cats_blend__int(f, ob, "type", 0) != 1 || !(me = cats_blend__at(f, ob.own, dp, "Mesh")).p) continue;
      cnt = cats_blend__int(f, me, "totcol", 0);
      a = cats_blend__find(f, me.own, cats_blend__ptr(f, me, "mat", 0)), b = cats_blend__find(f, ob.own, cats_blend__ptr(f, ob, "mat", 0));
      bits = cats_blend__find(f, ob.own, cats_blend__ptr(f, ob, "matbits", 0)) ? cats_blend__find(f, ob.own, cats_blend__ptr(f, ob, "matbits", 0))->p : NULL;
      if (bits && cats_blend__find(f, ob.own, cats_blend__ptr(f, ob, "matbits", 0))->n < (size_t)(cnt > 0 ? cnt : 0)) bits = NULL;
      for (int z = 0; z < cnt && z < 32767; z++) {
        const cats_blend__block *q = (bits ? bits[z] : z < 16 && cats_blend__int(f, ob, "colbits", 0) >> z & 1) && b && b->n >= ((size_t)z + 1) * (size_t)w ? b : a;
        uint64_t old = q && q->n >= ((size_t)z + 1) * (size_t)w ? cats_blend__uint(f, q->p + z * w, w) : 0;
        cats_blend__ref ma = cats_blend__at(f, ob.own, old, "Material");
        int32_t to = -1;
        for (k = 0; k < nmt && ma.p; k++) if (mt[k].old == old) to = mt[k].to;
        if (ma.p && to < 0) {
          char name[64];
          cats_blend__id(f, ma, name);
          if ((to = cats_scene_material(f->s, name)) >= 0) cats_blend__material(f, ma, to);
          if (cats__room(f->s, (void **)&mt, &cmt, nmt, 1, sizeof *mt)) mt[nmt].old = old, mt[nmt++].to = to;
        }
        if (cats__room(f->s, (void **)&mats, &cm, nm, 1, 4)) mats[nm++] = to;
      }
      for (k = 0; k < nmade; k++) if (made[k].mesh == dp && made[k].n == (int)(nm - from) && (nm == from || !memcmp(mats + made[k].at, mats + from, (size_t)(nm - from) * 4))) break;
      if (k == nmade) {
        int32_t to = cats_blend__mesh(f, me, mats ? mats + from : NULL, (int)(nm - from));
        if (!cats__room(f->s, (void **)&made, &cmade, nmade, 1, sizeof *made)) break;
        made[nmade].mesh = dp, made[nmade].at = from, made[nmade].n = (int)(nm - from), made[nmade++].to = to;
      }
      else nm = from;
      f->s->node[o[i].node].mesh = made[k].to;
      for (md = cats_blend__first(f, ob, "modifiers"), k = 0; md.p && k < 200; k++, md = cats_blend__next(f, md)) {
        cats_node *q = &f->s->node[o[i].node];
        if (!(cats_blend__int(f, cats_blend__sub(f, md, "modifier"), "mode", 1) & 1)) continue;          /* switched off */
        if (!strcmp(cats_blend__kind(f, md), "MirrorModifierData") && !cats_blend__ptr(f, md, "mirror_ob", 0)) {
          int fl = cats_blend__int(f, md, "flag", 0);
          if (f->version < 250 && !(fl & 0x38)) fl |= 8 << cats_blend__int(f, md, "axis", 0);
          q->mirror = (uint8_t)(fl >> 3 & 7), q->mirror_merge = fl & 128 ? 0 : fmax(cats_blend__num(f, md, "tolerance", 0, 0), 1e-9);
        }
        else if (!strcmp(cats_blend__kind(f, md), "SubsurfModifierData")) q->subdiv = (uint8_t)fmin(fmax(cats_blend__int(f, md, "levels", 0), 0), 6);
      }
    }
    free(made), free(mt), free(mats);
  }
  free(o);
  cats_scene_prune(f->s);
  return CATS_OK;
}
static inline int cats_blend_decode(const uint8_t *src, size_t n, const cats_scene_io *io, cats_scene *out)
{
  cats_blend__file f;
  uint8_t *d = NULL;
  size_t max = n < SIZE_MAX / 1100 ? n * 1100 : SIZE_MAX / 2;
  int rc;
  if (!out) return CATS_ERR_ARG;
  cats_scene_init(out);
  if (!src || n < 12) return CATS_ERR_FORMAT;
  if (sizeof max > 4 && max > (size_t)-1 / 2) max = (size_t)-1 / 2;
  if (src[0] == 0x1f && src[1] == 0x8b) d = cats_inflate(src, n, 2, cats__u32(src + n - 4), max, &n);
  else if (cats__u32(src) == 0xFD2FB528) d = cats_unzstd(src, n, (size_t)-1 / 4, &n);
  else if (memcmp(src, "BLENDER", 7)) return CATS_ERR_FORMAT;
  if (!d && memcmp(src, "BLENDER", 7)) return CATS_ERR_DECODE;
  memset(&f, 0, sizeof f);
  f.s = out, f.io = io;
  rc = cats_blend__read(&f, d ? d : src, n);
  free(f.b), free(f.st), free(f.f), free((void *)f.type), free(d);
  return cats__finish(out, rc);
}

/* ---- writing: a file of version 2.93, which that one and all later ones open ---- */
/* The structs and fields that are filled in; Blender takes what is missing as 0.  Pointers have 8 bytes, everything is on its place without gaps. */
static const char *const cats_blend__layout[] = {
  "Link Link *next,Link *prev", "ListBase void *first,void *last",
  "ID void *next,void *prev,ID *newid,Library *lib,char name[66],short flag,int tag,int us,int icon_id",
  "Library ID id,char name[1024]",                           /* not used, but Blender 5 stops without it */
  "FileGlobal char subvstr[4],short subversion,short minversion,short minsubversion,char _pad[6],bScreen *curscreen,Scene *curscene,ViewLayer *cur_view_layer,int fileflags,int globalf,char filename[1024]",
  "CollectionObject CollectionObject *next,CollectionObject *prev,Object *ob", "Collection ID id,ListBase gobject,ListBase children,short flag,char _pad[6]",
  "ViewLayer ViewLayer *next,ViewLayer *prev,char name[64],short flag,char _pad[6],ListBase object_bases,ListBase layer_collections,int layflag,int passflag,float pass_alpha_threshold,int samples",
  "UnitSettings float scale_length,char system,char system_rotation,short flag,char length_unit,char mass_unit,char time_unit,char temperature_unit,char _pad[4]",
  "ColorManagedViewSettings int flag,char _pad[4],char look[64],char view_transform[64],float exposure,float gamma,void *curve_mapping", "ColorManagedDisplaySettings char display_device[64]", "ColorManagedColorspaceSettings char name[64]",
  "RenderData int cfra,int sfra,int efra,float framelen,int frame_step,short size,short frs_sec,int xsch,int ysch,float xasp,float yasp,float frs_sec_base,int scemode,int mode,float dither_intensity,char pic[1024],char engine[32]",
  "ToolSettings float vgroup_weight,float doublimit,char automerge,char object_flag,char selectmode,char unwrapper,float uvcalc_margin,float proportional_size,float select_thresh",
  "Scene ID id,Object *camera,World *world,int lay,int layact,ToolSettings *toolsettings,RenderData r,UnitSettings unit,ColorManagedViewSettings view_settings,ColorManagedDisplaySettings display_settings,ColorManagedColorspaceSettings sequencer_colorspace_settings,ListBase view_layers,Collection *master_collection",
  "ModifierData ModifierData *next,ModifierData *prev,int type,int mode,int stackindex,short flag,short ui_expand_flag,char name[64]",
  "SubsurfModifierData ModifierData modifier,short subdivType,short levels,short renderLevels,short flags,short uv_smooth,short quality,short boundary_smooth,char _pad[2]",
  "MirrorModifierData ModifierData modifier,short axis,short flag,float tolerance,float bisect_threshold,float uv_offset[2],float uv_offset_copy[2],char _pad[4],Object *mirror_ob",
  "Object ID id,short type,short partype,char _pad[4],Object *parent,void *data,ListBase modifiers,Material **mat,char *matbits,int totcol,int actcol,float loc[3],float dloc[3],float size[3],float dsize[3],float dscale[3],float rot[3],float drot[3],float quat[4],float dquat[4],float rotAxis[3],float drotAxis[3],float rotAngle,float drotAngle,float obmat[4][4],float parentinv[4][4],float constinv[4][4],int lay,short rotmode,char dt,char empty_drawtype,float empty_drawsize,short restrictflag,char _pad1[2],float col[4]",
  "CustomDataLayer int type,int offset,int flag,int active,int active_rnd,int active_clone,int active_mask,int uid,char name[64],void *data", "CustomData CustomDataLayer *layers,int typemap[51],int totlayer,int maxlayer,int totsize",
  "MVert float co[3],short no[3],char flag,char bweight", "MEdge int v1,int v2,char crease,char bweight,short flag", "MPoly int loopstart,int totloop,short mat_nr,char flag,char _pad", "MLoop int v,int e", "MLoopUV float uv[2],int flag", "MLoopCol uchar r,uchar g,uchar b,uchar a",
  "Mesh ID id,Material **mat,MPoly *mpoly,MLoop *mloop,MLoopUV *mloopuv,MLoopCol *mloopcol,MVert *mvert,MEdge *medge,CustomData vdata,CustomData edata,CustomData fdata,CustomData pdata,CustomData ldata,int totvert,int totedge,int totface,int totselect,int totpoly,int totloop,int act_face,float loc[3],float size[3],short texflag,short flag,float smoothresh,float remesh_voxel_size,char symmetry,char _pad,short totcol,char cd_flag,char _pad1[7]",
  "PackedFile int size,int seek,void *data", "ImagePackedFile ImagePackedFile *next,ImagePackedFile *prev,PackedFile *packedfile,char filepath[1024]", "ImageTile ImageTile *next,ImageTile *prev,int tile_number,char _pad[4],char label[64]",
  "Image ID id,char name[1024],int flag,short source,short type,PackedFile *packedfile,ListBase packedfiles,int gen_x,int gen_y,float aspx,float aspy,ColorManagedColorspaceSettings colorspace_settings,char alpha_mode,char _pad,char eye,char views_format,int active_tile_index,ListBase tiles,ListBase views",
  "ImageUser Scene *scene,int framenr,int frames,int offset,int sfra,char _pad[2],short flag,int tile", "TexMapping float loc[3],float rot[3],float size[3],int flag,char projx,char projy,char projz,char mapping,int type,float mat[4][4],float min[3],float max[3],Object *ob",
  "ColorMapping float bright,float contrast,float saturation,int flag,float blend_color[3],float blend_factor,int blend_type,char _pad[4]", "NodeTexBase TexMapping tex_mapping,ColorMapping color_mapping",
  "NodeTexImage NodeTexBase base,ImageUser iuser,int color_space,int projection,float projection_blend,int interpolation,int extension,char _pad[4]",
  "bNodeSocketValueFloat int subtype,float value,float min,float max", "bNodeSocketValueVector int subtype,float value[3],float min,float max", "bNodeSocketValueRGBA float value[4]", "bNodeSocketValue int value",
  "bNodeSocket bNodeSocket *next,bNodeSocket *prev,char identifier[64],char name[64],short type,short flag,short limit,short in_out,char idname[64],void *default_value,bNodeLink *link",
  "bNodeLink bNodeLink *next,bNodeLink *prev,bNode *fromnode,bNode *tonode,bNodeSocket *fromsock,bNodeSocket *tosock,int flag,char _pad[4]",
  "bNode bNode *next,bNode *prev,char name[64],int flag,short type,short custom1,short custom2,char _pad[6],ListBase inputs,ListBase outputs,ID *id,void *storage,float locx,float locy,float width,float height,char idname[64]",
  "bNodeTree ID id,char idname[64],ListBase nodes,ListBase links,int type,int flag",
  "Material ID id,short flag,char blend_method,char blend_shadow,float r,float g,float b,float a,float specr,float specg,float specb,float spec,float roughness,float metallic,float alpha_threshold,char use_nodes,char pr_type,short index,bNodeTree *nodetree", NULL
};
typedef struct cats_blend__out { cats_bytes b; cats_blend__file f; cats_scene tmp; uint64_t old; } cats_blend__out;
typedef struct cats_blend__at_t { size_t at; int st; } cats_blend__at_t;
enum { CATS_BLEND__OB = 1, CATS_BLEND__ME, CATS_BLEND__MA, CATS_BLEND__IM, CATS_BLEND__CO, CATS_BLEND__ANY };
static inline uint64_t cats_blend__addr(int kind, uint64_t i) { return ((uint64_t)kind << 40) + (i + 1) * 64; }
static inline uint32_t cats_blend__word(char *all, uint32_t *n, const char *w, size_t k)      /* its number in a list of texts; a new one goes to the end */
{
  uint32_t i = 0;
  char *p = all;
  for (; i < *n; i++, p += strlen(p) + 1) if (strlen(p) == k && !memcmp(p, w, k)) return i;
  memcpy(p, w, k), p[k] = 0;
  return (*n)++;
}
static inline void cats_blend__make_dna(cats_bytes *o)
{
  static const char *const basic[] = { "char", "uchar", "short", "ushort", "int", "long", "ulong", "float", "double", "int64_t", "uint64_t", "void" };
  static const uint8_t len[] = { 1, 1, 2, 2, 4, 8, 8, 4, 8, 8, 8, 0 };
  char *types = (char *)malloc(16384), *names = (char *)malloc(16384);
  uint16_t size[400];
  uint32_t nt = 0, nn = 0, ns = 0;
  cats_bytes s = { NULL, 0, 0, 0 };
  memset(size, 0, sizeof size);
  if (!types || !names) o->err = CATS_ERR_NOMEM;
  else {
    for (int i = 0; i < 12; i++) size[cats_blend__word(types, &nt, basic[i], strlen(basic[i]))] = len[i];
    for (; cats_blend__layout[ns]; ns++) {
      const char *p = cats_blend__layout[ns], *q = strchr(p, ' ');
      uint32_t me = cats_blend__word(types, &nt, p, (size_t)(q - p)), k = 0, bytes = 0;
      size_t at = s.n;
      cats_put_u16(&s, me), cats_put_u16(&s, 0);
      while (q && *q) {
        const char *a = q + 1, *n = strchr(a, ' '), *z = strchr(a, ',');
        uint32_t t, cnt = 1;
        if (!z) z = a + strlen(a);
        t = cats_blend__word(types, &nt, a, (size_t)(n - a)), n++;
        for (const char *c = n; c < z; c++) if (*c == '[') cnt *= (uint32_t)atoi(c + 1);
        cats_put_u16(&s, t), cats_put_u16(&s, cats_blend__word(names, &nn, n, (size_t)(z - n)));
        bytes += cnt * (*n == '*' ? 8 : size[t]), k++;
        q = z;
      }
      size[me] = (uint16_t)bytes;
      if (!s.err) s.p[at + 2] = (uint8_t)k;
    }
    for (int part = 0; part < 2; part++) {
      const char *p = part ? types : names;
      cats_put_str(o, part ? "TYPE" : "SDNANAME"), cats_put_u32(o, part ? nt : nn);
      for (uint32_t i = 0; i < (part ? nt : nn); i++, p += strlen(p) + 1) cats_put(o, p, strlen(p) + 1);
      cats_put(o, NULL, (0 - o->n) & 3);
    }
    cats_put_str(o, "TLEN");
    for (uint32_t i = 0; i < nt; i++) cats_put_u16(o, size[i]);
    cats_put(o, NULL, (0 - o->n) & 3);
    cats_put_str(o, "STRC"), cats_put_u32(o, ns), cats_put(o, s.p, s.n);
    if (s.err) o->err = s.err;
  }
  free(types), free(names), free(s.p);
}
static inline cats_blend__at_t cats_blend__put(cats_blend__out *o, const char *code, const char *kind, uint64_t old, size_t count)      /* a block of zeros */
{
  cats_blend__at_t a;
  size_t n;
  a.st = cats_blend__struct_of(&o->f, kind);
  n = (size_t)cats_blend__size(&o->f, a.st) * count;
  cats_put(&o->b, code, strlen(code)), cats_put(&o->b, NULL, 4 - strlen(code));
  if (n > 0x7FFFFFFF) o->b.err = CATS_ERR_ARG;
  cats_put_u32(&o->b, (uint32_t)n), cats_put_u64(&o->b, old), cats_put_u32(&o->b, (uint32_t)a.st), cats_put_u32(&o->b, (uint32_t)count);
  a.at = o->b.n;
  if (!o->b.err) cats_put(&o->b, NULL, n);
  return a;
}
static inline void cats_blend__put_raw(cats_blend__out *o, uint64_t old, const void *p, size_t n)
{
  cats_put_str(&o->b, "DATA");
  if (n > 0x7FFFFFF0) o->b.err = CATS_ERR_ARG;
  cats_put_u32(&o->b, (uint32_t)((n + 3) & ~(size_t)3)), cats_put_u64(&o->b, old), cats_put_u32(&o->b, 0), cats_put_u32(&o->b, 1);
  cats_put(&o->b, p, n), cats_put(&o->b, NULL, (0 - n) & 3);
}
static inline uint8_t *cats_blend__place(cats_blend__out *o, cats_blend__at_t a, const char *path, int i, const cats_blend__field **what)      /* path: "a.b" for b in the struct a */
{
  char w[64];
  const char *dot;
  while ((dot = strchr(path, '.'))) {
    const cats_blend__field *q;
    cats__name(w, sizeof w, path, (size_t)(dot - path));
    if (!(q = cats_blend__get(&o->f, a.st, w))) break;
    a.at += (size_t)q->off, a.st = cats_blend__struct_of(&o->f, o->f.type[q->type]), path = dot + 1;
  }
  *what = cats_blend__get(&o->f, a.st, path);
  if (o->b.err) return NULL;
  if (!*what || i >= (*what)->count) {
    o->b.err = CATS_ERR_ARG;
    return NULL;
  }
  return o->b.p + a.at + (*what)->off + i * (*what)->size;
}
static inline void cats_blend__num_to(cats_blend__out *o, cats_blend__at_t a, const char *path, int i, double v)
{
  const cats_blend__field *q;
  uint8_t *p = cats_blend__place(o, a, path, i, &q);
  uint64_t u;
  float f = (float)v;
  uint32_t fu;
  if (!p) return;
  memcpy(&fu, &f, 4);
  u = !q->ptr && !strcmp(o->f.type[q->type], "float") ? fu : v < 0 ? (uint64_t)(int64_t)v : (uint64_t)v;
  for (int k = 0; k < q->size; k++) p[k] = (uint8_t)(u >> 8 * k);
}
static inline void cats_blend__nums_to(cats_blend__out *o, cats_blend__at_t a, const char *path, const double *v, int n)
{
  for (int i = 0; i < n; i++) cats_blend__num_to(o, a, path, i, v[i]);
}
static inline void cats_blend__ptr_to(cats_blend__out *o, cats_blend__at_t a, const char *path, uint64_t v)
{
  const cats_blend__field *q;
  uint8_t *p = cats_blend__place(o, a, path, 0, &q);
  if (p) for (int k = 0; k < 8; k++) p[k] = (uint8_t)(v >> 8 * k);
}
static inline void cats_blend__text_to(cats_blend__out *o, cats_blend__at_t a, const char *path, const char *s)
{
  const cats_blend__field *q;
  uint8_t *p = cats_blend__place(o, a, path, 0, &q);
  if (p) cats__name((char *)p, (size_t)q->count, s, strlen(s));
}
static inline void cats_blend__list_to(cats_blend__out *o, cats_blend__at_t a, const char *path, uint64_t first, uint64_t last)
{
  char w[64];
  snprintf(w, sizeof w, "%s.first", path), cats_blend__ptr_to(o, a, w, first);
  snprintf(w, sizeof w, "%s.last", path), cats_blend__ptr_to(o, a, w, last);
}
static inline void cats_blend__id_to(cats_blend__out *o, cats_blend__at_t a, const char *two, const char *name, uint32_t number, uint32_t users)      /* names must differ: number */
{
  char t[96], k[16] = "", part[64];
  if (number) snprintf(k, sizeof k, ".%03u", number);
  cats__name(part, sizeof part - strlen(k), *name ? name : "Object", strlen(*name ? name : "Object"));
  snprintf(t, sizeof t, "%s%s%s", two, part, k);
  cats_blend__text_to(o, a, "id.name", t), cats_blend__num_to(o, a, "id.us", 0, users);
}
#define CATS__SAME_NAMES(list, count, i, r) do { (r) = 0; for (uint32_t z_ = 0; z_ < (i) && (i) < 20000; z_++) if (!strcmp((list)[z_].name, (list)[i].name)) (r)++; if ((i) >= 20000) (r) = (i); } while (0)
static inline uint64_t cats_blend__new(cats_blend__out *o) { return cats_blend__addr(CATS_BLEND__ANY, o->old++); }

typedef struct cats_blend__pin { const char *id, *name; char type; float v[3]; } cats_blend__pin;      /* type: f float, u 0 .. 1, c colour, v vector, s shader */
typedef struct cats_blend__pins { uint64_t old, in, out; } cats_blend__pins;      /* a node and its first sockets */
static inline void cats_blend__sockets(cats_blend__out *o, const cats_blend__pin *p, int n, int out, uint64_t first, int linked)      /* linked: bit i */
{
  for (int i = 0; i < n; i++) {
    int t = p[i].type;
    uint64_t val = first + (uint64_t)(n + i) * 64;
    cats_blend__at_t s = cats_blend__put(o, "DATA", "bNodeSocket", first + (uint64_t)i * 64, 1);
    if (i + 1 < n) cats_blend__ptr_to(o, s, "next", first + (uint64_t)(i + 1) * 64);
    if (i) cats_blend__ptr_to(o, s, "prev", first + (uint64_t)(i - 1) * 64);
    cats_blend__text_to(o, s, "identifier", p[i].id), cats_blend__text_to(o, s, "name", p[i].name);
    cats_blend__num_to(o, s, "type", 0, t == 'v' ? 1 : t == 'c' ? 2 : t == 's' ? 3 : 0), cats_blend__num_to(o, s, "flag", 0, linked >> i & 1 ? 4 : 0);
    cats_blend__num_to(o, s, "limit", 0, out ? 4095 : 1), cats_blend__num_to(o, s, "in_out", 0, out ? 2 : 1);
    cats_blend__text_to(o, s, "idname", t == 'v' ? "NodeSocketVector" : t == 'c' ? "NodeSocketColor" : t == 's' ? "NodeSocketShader" : t == 'u' ? "NodeSocketFloatFactor" : "NodeSocketFloat");
    if (t == 's') continue;
    cats_blend__ptr_to(o, s, "default_value", val);
    s = cats_blend__put(o, "DATA", t == 'v' ? "bNodeSocketValueVector" : t == 'c' ? "bNodeSocketValueRGBA" : "bNodeSocketValueFloat", val, 1);
    for (int k = 0; k < (t == 'v' || t == 'c' ? 3 : 1); k++) cats_blend__num_to(o, s, "value", k, p[i].v[k]);
    if (t == 'c') cats_blend__num_to(o, s, "value", 3, 1);
    else cats_blend__num_to(o, s, "min", 0, t == 'v' ? -1e4 : 0), cats_blend__num_to(o, s, "max", 0, t == 'u' ? 1 : 1e4);
    if (t == 'u') cats_blend__num_to(o, s, "subtype", 0, 15);
  }
}
static inline void cats_blend__material_to(cats_blend__out *o, const cats_scene *in, uint32_t i, uint32_t users)
{
  const cats_material *m = &in->material[i];
  const float *c = m->color, *e = m->emission;
  int pic = m->picture >= 0 && cats__picture_ext(&in->picture[m->picture]) != NULL, nn = pic ? 3 : 2;
  const cats_blend__pin bsdf[] = {
    { "Base Color", "Base Color", 'c', { c[0], c[1], c[2] } }, { "Subsurface", "Subsurface", 'u', { 0, 0, 0 } }, { "Subsurface Radius", "Subsurface Radius", 'v', { 1, .2f, .1f } }, { "Subsurface Color", "Subsurface Color", 'c', { .8f, .8f, .8f } },
    { "Metallic", "Metallic", 'u', { m->metallic, 0, 0 } }, { "Specular", "Specular", 'u', { .5f, 0, 0 } }, { "Specular Tint", "Specular Tint", 'u', { 0, 0, 0 } }, { "Roughness", "Roughness", 'u', { m->roughness, 0, 0 } }, { "Anisotropic", "Anisotropic", 'u', { 0, 0, 0 } },
    { "Anisotropic Rotation", "Anisotropic Rotation", 'u', { 0, 0, 0 } }, { "Sheen", "Sheen", 'u', { 0, 0, 0 } }, { "Sheen Tint", "Sheen Tint", 'u', { .5f, 0, 0 } }, { "Clearcoat", "Clearcoat", 'u', { 0, 0, 0 } }, { "Clearcoat Roughness", "Clearcoat Roughness", 'u', { .03f, 0, 0 } },
    { "IOR", "IOR", 'f', { 1.45f, 0, 0 } }, { "Transmission", "Transmission", 'u', { 0, 0, 0 } }, { "Transmission Roughness", "Transmission Roughness", 'u', { 0, 0, 0 } }, { "Emission", "Emission", 'c', { e[0], e[1], e[2] } }, { "Emission Strength", "Emission Strength", 'f', { 1, 0, 0 } },
    { "Alpha", "Alpha", 'u', { c[3], 0, 0 } }, { "Normal", "Normal", 'v', { 0, 0, 0 } }, { "Clearcoat Normal", "Clearcoat Normal", 'v', { 0, 0, 0 } }, { "Tangent", "Tangent", 'v', { 0, 0, 0 } } }, bout[] = { { "BSDF", "BSDF", 's', { 0, 0, 0 } } };
  static const cats_blend__pin oin[] = { { "Surface", "Surface", 's', { 0, 0, 0 } }, { "Volume", "Volume", 's', { 0, 0, 0 } }, { "Displacement", "Displacement", 'v', { 0, 0, 0 } } }, tin[] = { { "Vector", "Vector", 'v', { 0, 0, 0 } } }, tout[] = { { "Color", "Color", 'c', { 0, 0, 0 } }, { "Alpha", "Alpha", 'f', { 0, 0, 0 } } };
  const struct { const char *name, *idname; int type; const cats_blend__pin *in; int nin; const cats_blend__pin *out; int nout, x, y, w, lin; } nd[3] = { { "Principled BSDF", "ShaderNodeBsdfPrincipled", 193, bsdf, 23, bout, 1, 10, 300, 240, pic }, { "Material Output", "ShaderNodeOutputMaterial", 124, oin, 3, NULL, 0, 300, 300, 140, 1 }, { "Image Texture", "ShaderNodeTexImage", 143, tin, 1, tout, 2, -300, 300, 240, 0 } };
  uint64_t tree = cats_blend__new(o), link[2], store = cats_blend__new(o);
  cats_blend__pins at[3];
  cats_blend__at_t a = cats_blend__put(o, "MA", "Material", cats_blend__addr(CATS_BLEND__MA, i), 1);
  uint32_t dup;
  CATS__SAME_NAMES(in->material, in->nmaterial, i, dup);
  cats_blend__id_to(o, a, "MA", *m->name ? m->name : "Material", dup, users);
  cats_blend__num_to(o, a, "r", 0, c[0]), cats_blend__num_to(o, a, "g", 0, c[1]), cats_blend__num_to(o, a, "b", 0, c[2]), cats_blend__num_to(o, a, "a", 0, c[3]);
  cats_blend__num_to(o, a, "specr", 0, 1), cats_blend__num_to(o, a, "specg", 0, 1), cats_blend__num_to(o, a, "specb", 0, 1), cats_blend__num_to(o, a, "spec", 0, .5);
  cats_blend__num_to(o, a, "roughness", 0, m->roughness), cats_blend__num_to(o, a, "metallic", 0, m->metallic), cats_blend__num_to(o, a, "alpha_threshold", 0, .5);
  cats_blend__num_to(o, a, "blend_method", 0, c[3] < 1 ? 5 : 0), cats_blend__num_to(o, a, "blend_shadow", 0, 1), cats_blend__num_to(o, a, "use_nodes", 0, 1), cats_blend__num_to(o, a, "pr_type", 0, 1);
  cats_blend__ptr_to(o, a, "nodetree", tree);
  for (int k = 0; k < nn; k++) {
    at[k].old = cats_blend__new(o), at[k].in = cats_blend__addr(CATS_BLEND__ANY, o->old), o->old += (uint64_t)nd[k].nin * 2;
    at[k].out = cats_blend__addr(CATS_BLEND__ANY, o->old), o->old += (uint64_t)nd[k].nout * 2;
  }
  link[0] = cats_blend__new(o), link[1] = cats_blend__new(o);
  a = cats_blend__put(o, "DATA", "bNodeTree", tree, 1);
  cats_blend__text_to(o, a, "id.name", "NTShader Nodetree"), cats_blend__num_to(o, a, "id.us", 0, 1), cats_blend__num_to(o, a, "id.flag", 0, 1 << 10);
  cats_blend__text_to(o, a, "idname", "ShaderNodeTree");
  cats_blend__list_to(o, a, "nodes", at[0].old, at[nn - 1].old), cats_blend__list_to(o, a, "links", link[0], link[pic]);
  for (int k = 0; k < nn; k++) {
    a = cats_blend__put(o, "DATA", "bNode", at[k].old, 1);
    if (k + 1 < nn) cats_blend__ptr_to(o, a, "next", at[k + 1].old);
    if (k) cats_blend__ptr_to(o, a, "prev", at[k - 1].old);
    cats_blend__text_to(o, a, "name", nd[k].name), cats_blend__text_to(o, a, "idname", nd[k].idname), cats_blend__num_to(o, a, "type", 0, nd[k].type);
    cats_blend__num_to(o, a, "flag", 0, 0x10002 | (k == 1 ? 64 : 0));    /* ready, with its options shown; the output that counts */
    if (k == 0) cats_blend__num_to(o, a, "custom1", 0, 2);
    cats_blend__num_to(o, a, "locx", 0, nd[k].x), cats_blend__num_to(o, a, "locy", 0, nd[k].y), cats_blend__num_to(o, a, "width", 0, nd[k].w), cats_blend__num_to(o, a, "height", 0, 100);
    cats_blend__list_to(o, a, "inputs", at[k].in, at[k].in + (uint64_t)(nd[k].nin - 1) * 64);
    if (nd[k].nout) cats_blend__list_to(o, a, "outputs", at[k].out, at[k].out + (uint64_t)(nd[k].nout - 1) * 64);
    if (k == 2) cats_blend__ptr_to(o, a, "id", cats_blend__addr(CATS_BLEND__IM, (uint64_t)m->picture)), cats_blend__ptr_to(o, a, "storage", store);
    cats_blend__sockets(o, nd[k].in, nd[k].nin, 0, at[k].in, nd[k].lin);
    if (nd[k].nout) cats_blend__sockets(o, nd[k].out, nd[k].nout, 1, at[k].out, 1);
    if (k == 2) {
      a = cats_blend__put(o, "DATA", "NodeTexImage", store, 1);
      for (int j = 0; j < 3; j++) cats_blend__num_to(o, a, "base.tex_mapping.size", j, 1), cats_blend__num_to(o, a, "base.tex_mapping.max", j, 1);
      for (int j = 0; j < 4; j++) cats_blend__num_to(o, a, "base.tex_mapping.mat", j * 5, 1);
      cats_blend__num_to(o, a, "base.tex_mapping.projx", 0, 1), cats_blend__num_to(o, a, "base.tex_mapping.projy", 0, 2), cats_blend__num_to(o, a, "base.tex_mapping.projz", 0, 3), cats_blend__num_to(o, a, "base.tex_mapping.type", 0, 1);
      cats_blend__num_to(o, a, "base.color_mapping.bright", 0, 1), cats_blend__num_to(o, a, "base.color_mapping.contrast", 0, 1), cats_blend__num_to(o, a, "base.color_mapping.saturation", 0, 1);
      cats_blend__num_to(o, a, "iuser.frames", 0, 1), cats_blend__num_to(o, a, "iuser.sfra", 0, 1);
    }
  }
  for (int k = 0; k <= pic; k++) {                           /* shader -> output, picture -> colour */
    a = cats_blend__put(o, "DATA", "bNodeLink", link[k], 1);
    if (k < pic) cats_blend__ptr_to(o, a, "next", link[1]);
    if (k) cats_blend__ptr_to(o, a, "prev", link[0]);
    cats_blend__ptr_to(o, a, "fromnode", at[k ? 2 : 0].old), cats_blend__ptr_to(o, a, "fromsock", at[k ? 2 : 0].out);
    cats_blend__ptr_to(o, a, "tonode", at[k ? 0 : 1].old), cats_blend__ptr_to(o, a, "tosock", at[k ? 0 : 1].in);
    cats_blend__num_to(o, a, "flag", 0, 2);
  }
}
static inline void cats_blend__picture_to(cats_blend__out *o, const cats_scene *in, uint32_t i, uint32_t users)
{
  const cats_picture *p = &in->picture[i];
  uint64_t ipf = cats_blend__new(o), pf = cats_blend__new(o), data = cats_blend__new(o), tile = cats_blend__new(o);
  cats_blend__at_t a = cats_blend__put(o, "IM", "Image", cats_blend__addr(CATS_BLEND__IM, i), 1);
  char path[600];
  uint32_t dup;
  const char *s = strrchr(p->path, '/'), *x = cats__picture_ext(p);
  CATS__SAME_NAMES(in->picture, in->npicture, i, dup);
  cats_blend__id_to(o, a, "IM", *p->name ? p->name : "Image", dup, users);
  s = s ? s + 1 : p->path;
  if (*s) snprintf(path, sizeof path, "//%s", s);
  else snprintf(path, sizeof path, "//image%u.%s", i, x ? x : "png");
  cats_blend__text_to(o, a, "name", path);
  cats_blend__num_to(o, a, "source", 0, 1), cats_blend__num_to(o, a, "aspx", 0, 1), cats_blend__num_to(o, a, "aspy", 0, 1), cats_blend__num_to(o, a, "gen_x", 0, 1024), cats_blend__num_to(o, a, "gen_y", 0, 1024);
  cats_blend__text_to(o, a, "colorspace_settings.name", "sRGB");
  cats_blend__list_to(o, a, "packedfiles", ipf, ipf), cats_blend__list_to(o, a, "tiles", tile, tile);
  a = cats_blend__put(o, "DATA", "ImagePackedFile", ipf, 1), cats_blend__ptr_to(o, a, "packedfile", pf), cats_blend__text_to(o, a, "filepath", path);
  a = cats_blend__put(o, "DATA", "PackedFile", pf, 1), cats_blend__num_to(o, a, "size", 0, (double)p->size), cats_blend__ptr_to(o, a, "data", data);
  cats_blend__put_raw(o, data, p->data, p->size);
  a = cats_blend__put(o, "DATA", "ImageTile", tile, 1), cats_blend__num_to(o, a, "tile_number", 0, 1001);
}
static inline uint64_t cats_blend__layer(cats_blend__out *o, cats_blend__at_t me, const char *dom, int n, uint64_t layers)      /* n layers in a list of the mesh */
{
  char w[64];
  snprintf(w, sizeof w, "%s.layers", dom), cats_blend__ptr_to(o, me, w, n ? layers : 0);
  snprintf(w, sizeof w, "%s.totlayer", dom), cats_blend__num_to(o, me, w, 0, n);
  snprintf(w, sizeof w, "%s.maxlayer", dom), cats_blend__num_to(o, me, w, 0, n);
  snprintf(w, sizeof w, "%s.typemap", dom);
  for (int i = 0; i < 51; i++) cats_blend__num_to(o, me, w, i, -1);
  return layers;
}
static inline void cats_blend__layer_to(cats_blend__out *o, cats_blend__at_t a, int i, int type, const char *name, uint64_t data)
{
  a.at += (size_t)i * (size_t)cats_blend__size(&o->f, a.st);
  cats_blend__num_to(o, a, "type", 0, type), cats_blend__text_to(o, a, "name", name), cats_blend__ptr_to(o, a, "data", data);
}
static inline void cats_blend__mesh_to(cats_blend__out *o, const cats_scene *in, uint32_t i, uint32_t users, const double b[12])
{
  const cats_mesh *m = &in->mesh[i];
  uint32_t cap = 16, ne = 0, *hash, *edge, *loop, *slot, *mats, nmat = 0, dup;
  uint64_t p[8], lay[4];
  double *no = (double *)calloc((size_t)m->nv + 1, 24);
  cats_bytes *o_ = &o->b;
  cats_blend__at_t a, l;
  int x = 0;
  while (cap < m->nc * 2 && cap < 1u << 31) cap *= 2;
  hash = (uint32_t *)calloc(cap, 4), edge = (uint32_t *)malloc(((size_t)m->nc + 1) * 8), loop = (uint32_t *)malloc(((size_t)m->nc + 1) * 4);
  slot = (uint32_t *)calloc((size_t)in->nmaterial + 2, 4), mats = (uint32_t *)malloc(((size_t)in->nmaterial + 2) * 4);
  if (!no || !hash || !edge || !loop || !slot || !mats) {
    o_->err = CATS_ERR_NOMEM;
    goto done;
  }
  for (uint32_t f = 0; f < m->nf; f++) {
    double n[3], k;
    uint32_t c0 = m->face[f], c1 = m->face[f + 1], ma = m->mat[f] < 0 ? in->nmaterial : (uint32_t)m->mat[f];
    cats_mesh_face_normal(m, f, n);
    if (!slot[ma] && nmat < 32767) mats[nmat++] = ma, slot[ma] = nmat;
    for (uint32_t c = c0; c < c1; c++) {
      uint32_t u = m->corner[c], v = m->corner[c + 1 < c1 ? c + 1 : c0], lo = u < v ? u : v, hi = u < v ? v : u, h = (lo * 0x9E3779B1u ^ hi * 0x85EBCA77u);
      for (k = 0; k < 3; k++) no[u * (size_t)3 + (size_t)k] += n[(int)k];
      for (h = (h ^ h >> 15) & (cap - 1); hash[h] && (edge[(hash[h] - 1) * (size_t)2] != lo || edge[(hash[h] - 1) * (size_t)2 + 1] != hi); h = (h + 1) & (cap - 1)) continue;
      if (!hash[h]) edge[ne * (size_t)2] = lo, edge[ne * (size_t)2 + 1] = hi, hash[h] = ++ne;
      loop[c] = hash[h] - 1;
    }
  }
  if (nmat == 1 && mats[0] == in->nmaterial) nmat = 0;       /* no materials at all */
  for (int k = 0; k < 8; k++) p[k] = cats_blend__new(o);
  for (int k = 0; k < 4; k++) lay[k] = cats_blend__addr(CATS_BLEND__ANY, o->old), o->old += 4;
  a = cats_blend__put(o, "ME", "Mesh", cats_blend__addr(CATS_BLEND__ME, i), 1);
  CATS__SAME_NAMES(in->mesh, in->nmesh, i, dup);
  cats_blend__id_to(o, a, "ME", *m->name ? m->name : "Mesh", dup, users);
  cats_blend__num_to(o, a, "totvert", 0, m->nv), cats_blend__num_to(o, a, "totedge", 0, ne), cats_blend__num_to(o, a, "totpoly", 0, m->nf), cats_blend__num_to(o, a, "totloop", 0, m->nc);
  for (int k = 0; k < 3; k++) cats_blend__num_to(o, a, "size", k, 1);
  cats_blend__num_to(o, a, "texflag", 0, 1), cats_blend__num_to(o, a, "smoothresh", 0, .5235988), cats_blend__num_to(o, a, "remesh_voxel_size", 0, .1), cats_blend__num_to(o, a, "totcol", 0, nmat), cats_blend__num_to(o, a, "act_face", 0, -1);
  if (nmat) cats_blend__ptr_to(o, a, "mat", p[0]);
  if (m->nv) cats_blend__ptr_to(o, a, "mvert", p[1]);
  if (ne) cats_blend__ptr_to(o, a, "medge", p[2]);
  if (m->nf) cats_blend__ptr_to(o, a, "mpoly", p[3]), cats_blend__ptr_to(o, a, "mloop", p[4]);
  if (m->nf && m->uv) cats_blend__ptr_to(o, a, "mloopuv", p[5]);
  if (m->nf && m->color) cats_blend__ptr_to(o, a, "mloopcol", p[6]);
  cats_blend__layer(o, a, "vdata", m->nv > 0, lay[0]), cats_blend__layer(o, a, "edata", ne > 0, lay[1]), cats_blend__layer(o, a, "fdata", 0, 0);
  cats_blend__layer(o, a, "pdata", m->nf > 0, lay[2]), cats_blend__layer(o, a, "ldata", m->nf ? 1 + (m->uv != NULL) + (m->color != NULL) : 0, lay[3]);
  if (nmat) {
    cats_bytes t = { NULL, 0, 0, 0 };
    for (uint32_t k = 0; k < nmat; k++) cats_put_u64(&t, mats[k] < in->nmaterial ? cats_blend__addr(CATS_BLEND__MA, mats[k]) : 0);
    if (t.err) o_->err = t.err;
    cats_blend__put_raw(o, p[0], t.p, t.n), free(t.p);
  }
  if (m->nv) {
    l = cats_blend__put(o, "DATA", "CustomDataLayer", lay[0], 1), cats_blend__layer_to(o, l, 0, 0, "", p[1]);
    l = cats_blend__put(o, "DATA", "MVert", p[1], m->nv);
    if (!o_->err) o_->n = l.at;
    for (uint32_t v = 0; v < m->nv; v++) {
      double q[3], *n = no + (size_t)v * 3, t[3], len;
      cats_mat_pt(b, m->pos + (size_t)v * 3, q);
      for (int k = 0; k < 3; k++) t[k] = b[k * 4] * n[0] + b[k * 4 + 1] * n[1] + b[k * 4 + 2] * n[2];
      len = sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
      for (int k = 0; k < 3; k++) cats_put_f32(o_, q[k]);
      for (int k = 0; k < 3; k++) cats_put_u16(o_, (uint16_t)(int16_t)(len > 0 ? t[k] / len * 32767 : k == 2 ? 32767 : 0));
      cats_put_u16(o_, 0);
    }
  }
  if (ne) {
    l = cats_blend__put(o, "DATA", "CustomDataLayer", lay[1], 1), cats_blend__layer_to(o, l, 0, 3, "", p[2]);
    l = cats_blend__put(o, "DATA", "MEdge", p[2], ne);
    if (!o_->err) o_->n = l.at;
    for (uint32_t e = 0; e < ne; e++) cats_put_u32(o_, edge[e * (size_t)2]), cats_put_u32(o_, edge[e * (size_t)2 + 1]), cats_put_u16(o_, 0), cats_put_u16(o_, 2 | 32);
  }
  if (m->nf) {
    l = cats_blend__put(o, "DATA", "CustomDataLayer", lay[2], 1), cats_blend__layer_to(o, l, 0, 25, "", p[3]);
    l = cats_blend__put(o, "DATA", "MPoly", p[3], m->nf);
    if (!o_->err) o_->n = l.at;
    for (uint32_t f = 0; f < m->nf; f++) {
      uint32_t s = slot[m->mat[f] < 0 ? in->nmaterial : (uint32_t)m->mat[f]];
      cats_put_u32(o_, m->face[f]), cats_put_u32(o_, m->face[f + 1] - m->face[f]), cats_put_u16(o_, s && nmat ? s - 1 : 0), cats_put_u16(o_, m->smooth[f] != 0);
    }
    l = cats_blend__put(o, "DATA", "CustomDataLayer", lay[3], (size_t)1 + (m->uv != NULL) + (m->color != NULL));
    cats_blend__layer_to(o, l, x++, 26, "", p[4]);
    if (m->uv) cats_blend__layer_to(o, l, x++, 16, "UVMap", p[5]);
    if (m->color) cats_blend__layer_to(o, l, x++, 17, "Color", p[6]);
    l = cats_blend__put(o, "DATA", "MLoop", p[4], m->nc);
    if (!o_->err) o_->n = l.at;
    for (uint32_t c = 0; c < m->nc; c++) cats_put_u32(o_, m->corner[c]), cats_put_u32(o_, loop[c]);
    if (m->uv) {
      l = cats_blend__put(o, "DATA", "MLoopUV", p[5], m->nc);
      if (!o_->err) o_->n = l.at;
      for (uint32_t c = 0; c < m->nc; c++) cats_put_f32(o_, m->uv[c * (size_t)2]), cats_put_f32(o_, m->uv[c * (size_t)2 + 1]), cats_put_u32(o_, 0);
    }
    if (m->color) {
      l = cats_blend__put(o, "DATA", "MLoopCol", p[6], m->nc);
      if (!o_->err) o_->n = l.at;
      for (uint32_t c = 0; c < m->nc; c++) for (uint32_t k = 0; k < 4; k++) cats_put_u8(o_, cats__byte(k < 3 ? cats_to_srgb(m->color[(size_t)c * 4 + k]) : m->color[(size_t)c * 4 + k]));
    }
  }
done:
  free(no), free(hash), free(edge), free(loop), free(slot), free(mats);
}
static inline void cats_blend__modifiers(cats_blend__out *o, const cats_node *n, uint64_t first)      /* the mirror first, then the subdivision */
{
  int two = n->mirror && n->subdiv;
  for (int k = 0; k < 2; k++) if (k ? n->subdiv : n->mirror) {
      cats_blend__at_t a = cats_blend__put(o, "DATA", k ? "SubsurfModifierData" : "MirrorModifierData", k && two ? first + 64 : first, 1);
      if (two) cats_blend__ptr_to(o, a, k ? "modifier.prev" : "modifier.next", k ? first : first + 64);
      cats_blend__num_to(o, a, "modifier.type", 0, k ? 1 : 5), cats_blend__num_to(o, a, "modifier.mode", 0, 7), cats_blend__num_to(o, a, "modifier.ui_expand_flag", 0, 1), cats_blend__text_to(o, a, "modifier.name", k ? "Subdivision" : "Mirror");
      if (k) cats_blend__num_to(o, a, "levels", 0, n->subdiv), cats_blend__num_to(o, a, "renderLevels", 0, n->subdiv), cats_blend__num_to(o, a, "flags", 0, 4), cats_blend__num_to(o, a, "quality", 0, 3), cats_blend__num_to(o, a, "uv_smooth", 0, 3);
      else cats_blend__num_to(o, a, "flag", 0, (n->mirror & 7) << 3 | (n->mirror_merge > 0 ? 0 : 128)), cats_blend__num_to(o, a, "tolerance", 0, n->mirror_merge > 0 ? n->mirror_merge : .001);
    }
}
static inline int cats_blend_encode(const cats_scene *in, const cats_scene_io *io, uint8_t **out, size_t *out_n)
{
  static const double id4[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
  cats_blend__out o;
  cats_bytes dna = { NULL, 0, 0, 0 };
  uint32_t *use, *um, *ui, dup;
  double b[12], back[12];
  cats_blend__at_t a;
  uint64_t scene, master, layer, tool;
  (void)io;
  if (!in || !out || !out_n) return CATS_ERR_ARG;
  *out = NULL, *out_n = 0;
  memset(&o, 0, sizeof o);
  cats_scene_init(&o.tmp), o.f.s = &o.tmp, o.f.wide = 1;
  cats_blend__make_dna(&dna);
  if (dna.err || !cats_blend__dna(&o.f, dna.p, dna.n)) {
    int rc = dna.err ? dna.err : o.tmp.err ? o.tmp.err : CATS_ERR_ENCODE;
    free(dna.p), free(o.f.st), free(o.f.f), free((void *)o.f.type);
    return rc;
  }
  use = (uint32_t *)calloc((size_t)in->nmesh + 1, 4), um = (uint32_t *)calloc((size_t)in->nmaterial + 1, 4), ui = (uint32_t *)calloc((size_t)in->npicture + 1, 4);
  if (!use || !um || !ui) o.b.err = CATS_ERR_NOMEM;
  cats_scene_basis(in, CATS_UP_Z, 1, b);
  if (!cats_mat_inv(b, back)) cats_mat_id(b), cats_mat_id(back);
  scene = cats_blend__new(&o), master = cats_blend__new(&o), layer = cats_blend__new(&o), tool = cats_blend__new(&o);
  cats_put_str(&o.b, "BLENDER-v293");
  a = cats_blend__put(&o, "GLOB", "FileGlobal", cats_blend__new(&o), 1);
  cats_blend__text_to(&o, a, "subvstr", "  18"), cats_blend__num_to(&o, a, "subversion", 0, 18), cats_blend__num_to(&o, a, "minversion", 0, 280);
  cats_blend__ptr_to(&o, a, "curscene", scene), cats_blend__ptr_to(&o, a, "cur_view_layer", layer);
  a = cats_blend__put(&o, "SC", "Scene", scene, 1);
  cats_blend__text_to(&o, a, "id.name", "SCScene"), cats_blend__num_to(&o, a, "id.us", 0, 1);
  cats_blend__ptr_to(&o, a, "toolsettings", tool), cats_blend__ptr_to(&o, a, "master_collection", master), cats_blend__list_to(&o, a, "view_layers", layer, layer);
  cats_blend__num_to(&o, a, "lay", 0, 1), cats_blend__num_to(&o, a, "layact", 0, 1);
  cats_blend__num_to(&o, a, "r.cfra", 0, 1), cats_blend__num_to(&o, a, "r.sfra", 0, 1), cats_blend__num_to(&o, a, "r.efra", 0, 250), cats_blend__num_to(&o, a, "r.framelen", 0, 1), cats_blend__num_to(&o, a, "r.frame_step", 0, 1), cats_blend__num_to(&o, a, "r.size", 0, 100);
  cats_blend__num_to(&o, a, "r.frs_sec", 0, 24), cats_blend__num_to(&o, a, "r.frs_sec_base", 0, 1), cats_blend__num_to(&o, a, "r.xsch", 0, 1920), cats_blend__num_to(&o, a, "r.ysch", 0, 1080), cats_blend__num_to(&o, a, "r.xasp", 0, 1), cats_blend__num_to(&o, a, "r.yasp", 0, 1);
  cats_blend__num_to(&o, a, "r.scemode", 0, 1), cats_blend__num_to(&o, a, "r.dither_intensity", 0, 1), cats_blend__text_to(&o, a, "r.pic", "/tmp/"), cats_blend__text_to(&o, a, "r.engine", "BLENDER_EEVEE");
  cats_blend__num_to(&o, a, "unit.scale_length", 0, 1), cats_blend__num_to(&o, a, "unit.system", 0, 1);
  cats_blend__text_to(&o, a, "view_settings.look", "None"), cats_blend__text_to(&o, a, "view_settings.view_transform", "Standard"), cats_blend__num_to(&o, a, "view_settings.gamma", 0, 1);
  cats_blend__text_to(&o, a, "display_settings.display_device", "sRGB"), cats_blend__text_to(&o, a, "sequencer_colorspace_settings.name", "sRGB");
  a = cats_blend__put(&o, "DATA", "ToolSettings", tool, 1);
  cats_blend__num_to(&o, a, "vgroup_weight", 0, 1), cats_blend__num_to(&o, a, "doublimit", 0, .001), cats_blend__num_to(&o, a, "selectmode", 0, 1), cats_blend__num_to(&o, a, "uvcalc_margin", 0, .001), cats_blend__num_to(&o, a, "proportional_size", 0, 1), cats_blend__num_to(&o, a, "select_thresh", 0, .01);
  a = cats_blend__put(&o, "DATA", "ViewLayer", layer, 1);
  cats_blend__text_to(&o, a, "name", "ViewLayer"), cats_blend__num_to(&o, a, "flag", 0, 3), cats_blend__num_to(&o, a, "layflag", 0, 0x7FFF), cats_blend__num_to(&o, a, "passflag", 0, 1), cats_blend__num_to(&o, a, "pass_alpha_threshold", 0, .5);
  a = cats_blend__put(&o, "DATA", "Collection", master, 1);
  cats_blend__text_to(&o, a, "id.name", "GRMaster Collection"), cats_blend__num_to(&o, a, "id.flag", 0, 1 << 10), cats_blend__num_to(&o, a, "flag", 0, 1 << 5);
  if (in->nnode) cats_blend__list_to(&o, a, "gobject", cats_blend__addr(CATS_BLEND__CO, 0), cats_blend__addr(CATS_BLEND__CO, in->nnode - 1));
  for (uint32_t i = 0; i < in->nnode; i++) {
    a = cats_blend__put(&o, "DATA", "CollectionObject", cats_blend__addr(CATS_BLEND__CO, i), 1);
    if (i + 1 < in->nnode) cats_blend__ptr_to(&o, a, "next", cats_blend__addr(CATS_BLEND__CO, i + 1));
    if (i) cats_blend__ptr_to(&o, a, "prev", cats_blend__addr(CATS_BLEND__CO, i - 1));
    cats_blend__ptr_to(&o, a, "ob", cats_blend__addr(CATS_BLEND__OB, i));
  }
  for (uint32_t i = 0; i < in->nnode && !o.b.err; i++) {
    const cats_node *n = &in->node[i];
    double m[12], t[3], q[4], s[3], x[12], w[16], off = 0, big = 0;
    cats_mat_mul(b, n->m, m), cats_mat_mul(m, back, m);
    a = cats_blend__put(&o, "OB", "Object", cats_blend__addr(CATS_BLEND__OB, i), 1);
    CATS__SAME_NAMES(in->node, in->nnode, i, dup);
    cats_blend__id_to(&o, a, "OB", n->name, dup, 1);
    if (n->mesh >= 0) use[n->mesh]++, cats_blend__num_to(&o, a, "type", 0, 1), cats_blend__ptr_to(&o, a, "data", cats_blend__addr(CATS_BLEND__ME, (uint64_t)n->mesh));
    if (n->parent >= 0) cats_blend__ptr_to(&o, a, "parent", cats_blend__addr(CATS_BLEND__OB, (uint64_t)n->parent));
    cats_mat_split(m, t, q, s), cats_mat_trs(t, q, s, x);
    for (int k = 0; k < 12; k++) off = fmax(off, k % 4 < 3 ? fabs(x[k] - m[k]) : 0), big = fmax(big, k % 4 < 3 ? fabs(m[k]) : 0);
    cats_blend__nums_to(&o, a, "parentinv", id4, 16), cats_blend__nums_to(&o, a, "constinv", id4, 16);
    if (n->parent >= 0 && off > big * 1e-6) {                /* slanted: only this matrix can hold it */
      for (int k = 0; k < 16; k++) w[k] = k % 4 < 3 ? m[k % 4 * 4 + k / 4] : k == 15;
      cats_blend__nums_to(&o, a, "parentinv", w, 16);
      cats_mat_id(m), cats_mat_split(m, t, q, s);
    }
    cats_blend__nums_to(&o, a, "loc", t, 3), cats_blend__nums_to(&o, a, "size", s, 3);
    cats_blend__num_to(&o, a, "quat", 0, q[3]), cats_blend__num_to(&o, a, "dquat", 0, 1), cats_blend__num_to(&o, a, "rotAxis", 1, 1), cats_blend__num_to(&o, a, "drotAxis", 1, 1);
    for (int k = 0; k < 3; k++) cats_blend__num_to(&o, a, "quat", k + 1, q[k]), cats_blend__num_to(&o, a, "dscale", k, 1), cats_blend__num_to(&o, a, "dsize", k, 0);
    for (int k = 0; k < 4; k++) cats_blend__num_to(&o, a, "col", k, 1);
    cats_scene_world(in, i, x), cats_mat_mul(b, x, x), cats_mat_mul(x, back, x);
    for (int k = 0; k < 16; k++) w[k] = k % 4 < 3 ? x[k % 4 * 4 + k / 4] : k == 15;
    cats_blend__nums_to(&o, a, "obmat", w, 16);
    cats_blend__num_to(&o, a, "lay", 0, 1), cats_blend__num_to(&o, a, "dt", 0, 5), cats_blend__num_to(&o, a, "empty_drawtype", 0, 2), cats_blend__num_to(&o, a, "empty_drawsize", 0, 1), cats_blend__num_to(&o, a, "restrictflag", 0, n->hidden ? 5 : 0);
    if (n->mirror || n->subdiv) {
      cats_node t2 = *n;
      uint64_t first = cats_blend__new(&o);
      double u[3];
      cats_blend__new(&o);
      t2.mirror = 0;
      for (int k = 0; k < 3; k++) if (n->mirror >> k & 1) for (int r = 0; r < 3; r++) u[r] = fabs(b[r * 4 + k]), t2.mirror |= (uint8_t)(u[r] > 1e-9 * fabs(cats_mat_det(b)) && u[r] > .5 * cbrt(fabs(cats_mat_det(b))) ? 1 << r : 0);
      t2.mirror_merge *= cbrt(fabs(cats_mat_det(b)));
      cats_blend__list_to(&o, a, "modifiers", first, n->mirror && n->subdiv ? first + 64 : first);
      cats_blend__modifiers(&o, &t2, first);
    }
  }
  for (uint32_t i = 0; i < in->nmesh && !o.b.err; i++) if (use[i]) {
      uint32_t seen = 0xFFFFFFFF;
      for (uint32_t f = 0; f < in->mesh[i].nf; f++) if (in->mesh[i].mat[f] >= 0 && (uint32_t)in->mesh[i].mat[f] != seen) um[seen = (uint32_t)in->mesh[i].mat[f]]++;
      cats_blend__mesh_to(&o, in, i, use[i], b);
    }
  for (uint32_t i = 0; i < in->nmaterial && !o.b.err; i++) if (um[i]) {
      cats_blend__material_to(&o, in, i, 1);
      if (in->material[i].picture >= 0 && cats__picture_ext(&in->picture[in->material[i].picture])) ui[in->material[i].picture]++;
    }
  for (uint32_t i = 0; i < in->npicture && !o.b.err; i++) if (ui[i]) cats_blend__picture_to(&o, in, i, ui[i]);
  if (dna.n & 3) cats_put(&dna, NULL, (0 - dna.n) & 3);
  cats_put_str(&o.b, "DNA1"), cats_put_u32(&o.b, (uint32_t)dna.n), cats_put_u64(&o.b, cats_blend__new(&o)), cats_put_u32(&o.b, 0), cats_put_u32(&o.b, 1), cats_put(&o.b, dna.p, dna.n);
  cats_put_str(&o.b, "ENDB"), cats_put(&o.b, NULL, 20);
  free(dna.p), free(o.f.st), free(o.f.f), free((void *)o.f.type), free(use), free(um), free(ui);
  return cats__give(&o.b, out, out_n);
}
#undef CATS__SAME_NAMES

#ifdef __cplusplus
}
#endif
#endif
