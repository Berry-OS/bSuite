/*
 * Copyright © 2026 Yuichiro Nakada / Project cats-codec
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * cats_dae.h - COLLADA (.dae), in one header.  C99, needs nothing else.
 *
 * Basic usage:
 *	cats_scene s;
 *	if (cats_dae_decode(data, size, &io, &s) == CATS_OK) {   // io may be NULL: then without textures
 *		...                                              // see cats_stl.h for what to do with a scene
 *		uint8_t *out; size_t out_size;
 *		if (cats_dae_encode(&s, &io, &out, &out_size) == CATS_OK) cats_free(out);     // io writes the textures beside it
 *		cats_scene_free(&s);
 *	}
 *
 * Reads triangles, polygons, polylists, strips and fans with normals, UVs and colours, nodes with every kind of
 * transform but lookat and skew, colours and textures of the common profile, and the meshes below skins as they were
 * made; not animations, splines or physics.
 */
#ifndef CATS_DAE_H
#define CATS_DAE_H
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
/* ==== part: xml ==== tags one after the other; cats_sync.py keeps it equal in all cats_*.h */
#ifndef CATS_XML_API_V1
#define CATS_XML_API_V1
#ifdef __cplusplus
extern "C" {
#endif
typedef struct cats_xml {
  const char *p, *e;                       /* what is left */
  const char *name, *attr, *attr_e;        /* the tag, without its namespace */
  size_t name_n;
  const char *text, *text_e;               /* what stood before the tag */
  int close, empty;                        /* </tag>, <tag/> */
} cats_xml;
static inline int cats_xml_next(cats_xml *x)
{
  for (;;) {
    const char *p, *q;
    x->text = x->p;
    if (!(p = x->p < x->e ? (const char *)memchr(x->p, '<', (size_t)(x->e - x->p)) : NULL) || p + 1 >= x->e) return 0;
    x->text_e = p++;
    if (*p == '!' || *p == '?') {
      const char *end = x->e - p > 3 && !memcmp(p, "!--", 3) ? "-->" : x->e - p > 8 && !memcmp(p, "![CDATA[", 8) ? "]]>" : ">";
      if (!(q = cats__find(p, x->e, end))) return 0;
      x->p = q + strlen(end);
      continue;
    }
    x->close = *p == '/';
    p += x->close;
    for (q = p; q < x->e && *q != '>' && *q != '/' && *q != ' ' && *q != '\t' && *q != '\n' && *q != '\r'; q++) if (*q == ':') p = q + 1;
    x->name = p, x->name_n = (size_t)(q - p), x->attr = q;
    for (char in = 0; q < x->e && (in || *q != '>'); q++) if (in ? *q == in : *q == '"' || *q == '\'') in = in ? 0 : *q;
    if (q >= x->e) return 0;
    x->empty = q > x->attr && q[-1] == '/';
    x->attr_e = q - x->empty;
    x->p = q + 1;
    return 1;
  }
}
static inline int cats_xml_is(const cats_xml *x, const char *w)
{
  return x->name_n == strlen(w) && !memcmp(x->name, w, x->name_n);
}
static inline int cats_xml_span(const char *p, const char *e, const char *key, const char **a, const char **b)     /* an attribute; its namespace does not matter */
{
  size_t n = strlen(key);
  while (p < e) {
    const char *k, *z, *v;
    char q;
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    for (k = p; p < e && *p != '=' && *p != ' ' && *p != '\t' && *p != '\n'; p++) if (*p == ':') k = p + 1;
    z = p;
    while (p < e && *p != '"' && *p != '\'') p++;
    if (p >= e) return 0;
    q = *p++, v = p;
    if (!(p = (const char *)memchr(p, q, (size_t)(e - p)))) return 0;
    if ((size_t)(z - k) == n && !memcmp(k, key, n)) return *a = v, *b = p, 1;
    p++;
  }
  return 0;
}
static inline void cats_xml_copy(char *o, size_t cap, const char *a, const char *b)      /* &amp; and the like become characters */
{
  size_t n = 0;
  for (; a < b && n + 5 < cap; a++) {
    static const char *const w[] = { "&lt;", "&gt;", "&amp;", "&quot;", "&apos;" };
    int hit = 0;
    if (*a == '&') {
      for (int i = 0; i < 5 && !hit; i++) if ((size_t)(b - a) >= strlen(w[i]) && !memcmp(a, w[i], strlen(w[i]))) o[n++] = "<>&\"'"[i], a += strlen(w[i]) - 1, hit = 1;
      if (!hit && b - a > 3 && a[1] == '#') {
        uint32_t c = 0;
        int hex = (a[2] | 32) == 'x';
        const char *p = a + 2 + hex;
        for (; p < b && *p != ';' && c < 0x110000; p++) c = c * (hex ? 16 : 10) + (uint32_t)(*p <= '9' ? *p - '0' : (*p | 32) - 'a' + 10) % 16;
        if (p < b && c && c < 0x110000) {
          if (c < 0x80) o[n++] = (char)c;
          else if (c < 0x800) o[n++] = (char)(0xC0 | c >> 6), o[n++] = (char)(0x80 | (c & 63));
          else if (c < 0x10000) o[n++] = (char)(0xE0 | c >> 12), o[n++] = (char)(0x80 | (c >> 6 & 63)), o[n++] = (char)(0x80 | (c & 63));
          else o[n++] = (char)(0xF0 | c >> 18), o[n++] = (char)(0x80 | (c >> 12 & 63)), o[n++] = (char)(0x80 | (c >> 6 & 63)), o[n++] = (char)(0x80 | (c & 63));
          a = p, hit = 1;
        }
      }
    }
    if (!hit) o[n++] = *a;
  }
  o[n] = 0;
}
static inline int cats_xml_attr(const cats_xml *x, const char *key, char *o, size_t cap)
{
  const char *a, *b;
  *o = 0;
  if (!cats_xml_span(x->attr, x->attr_e, key, &a, &b)) return 0;
  cats_xml_copy(o, cap, a, b);
  return 1;
}
static inline double cats_xml_num(const cats_xml *x, const char *key, double def)
{
  const char *a, *b;
  double v;
  return cats_xml_span(x->attr, x->attr_e, key, &a, &b) && cats_number(a, b, &v) ? v : def;
}
static inline void cats_put_xml(cats_bytes *b, const char *s)      /* text in a file */
{
  for (; *s; s++) if (*s == '<') cats_put_str(b, "&lt;");
    else if (*s == '&') cats_put_str(b, "&amp;");
    else if (*s == '"') cats_put_str(b, "&quot;");
    else if ((unsigned char)*s >= 32) cats_put(b, s, 1);
}
#ifdef __cplusplus
}
#endif
#endif /* CATS_XML_API_V1 */
/* ==== end: xml ==== */
#ifdef __cplusplus
extern "C" {
#endif

/* ---- the file as a tree; 0 is "nothing" ---- */
typedef struct cats_dae__el { const char *name, *attr, *attr_e, *text, *text_e; uint32_t name_n, up, kid, last, next; } cats_dae__el;
typedef struct cats_dae__id { uint32_t hash, el; } cats_dae__id;
typedef struct cats_dae__made { uint32_t geo, bind; int32_t mesh; } cats_dae__made;
typedef struct cats_dae__file {
  cats_scene *s;
  const cats_scene_io *io;
  cats_dae__el *e;
  uint32_t n, cap, nid, cid;
  cats_dae__id *id;
  int32_t *mat;                            /* of each element: the material made from it, + 1 */
  cats_dae__made *made;
  uint32_t nmade, cmade;
} cats_dae__file;
static inline int cats_dae__is(const cats_dae__file *f, uint32_t k, const char *w)
{
  return f->e[k].name_n == strlen(w) && !memcmp(f->e[k].name, w, f->e[k].name_n);
}
static inline uint32_t cats_dae__get(const cats_dae__file *f, uint32_t k, const char *w)
{
  if (k) for (k = f->e[k].kid; k; k = f->e[k].next) if (cats_dae__is(f, k, w)) return k;
  return 0;
}
static inline uint32_t cats_dae__deep(const cats_dae__file *f, uint32_t k, const char *w)      /* anywhere below */
{
  uint32_t i = k ? f->e[k].kid : 0;
  while (i) {
    if (cats_dae__is(f, i, w)) return i;
    if (f->e[i].kid) i = f->e[i].kid;
    else {
      while (i != k && !f->e[i].next) i = f->e[i].up;
      i = i == k ? 0 : f->e[i].next;
    }
  }
  return 0;
}
static inline void cats_dae__attr(const cats_dae__file *f, uint32_t k, const char *key, char *o, size_t cap)
{
  const char *a, *b;
  *o = 0;
  if (k && cats_xml_span(f->e[k].attr, f->e[k].attr_e, key, &a, &b)) cats_xml_copy(o, cap, a, b);
}
static inline double cats_dae__num(const cats_dae__file *f, uint32_t k, const char *key, double def)
{
  const char *a, *b;
  double v;
  return k && cats_xml_span(f->e[k].attr, f->e[k].attr_e, key, &a, &b) && cats_number(a, b, &v) ? v : def;
}
static inline int cats_dae__nums(const cats_dae__file *f, uint32_t k, double *v, int n)
{
  const char *p = f->e[k].text;
  int c = 0;
  if (k) while (c < n && (p = cats_number(p, f->e[k].text_e, &v[c]))) c++;
  return c;
}
static inline uint32_t cats_dae__ref(const cats_dae__file *f, const char *name)      /* "#id" or "id" */
{
  uint32_t a = 0, b = f->nid, h;
  size_t n;
  if (*name == '#') name++;
  if (!(n = strlen(name))) return 0;
  h = cats__hash(name, n);
  while (a < b) {
    uint32_t m = a + (b - a) / 2;
    if (f->id[m].hash < h) a = m + 1;
    else b = m;
  }
  for (; a < f->nid && f->id[a].hash == h; a++) {
    const char *p, *q;
    if (cats_xml_span(f->e[f->id[a].el].attr, f->e[f->id[a].el].attr_e, "id", &p, &q) && (size_t)(q - p) == n && !memcmp(p, name, n)) return f->id[a].el;
  }
  return 0;
}
static inline uint32_t cats_dae__go(const cats_dae__file *f, uint32_t k, const char *key)
{
  char t[256];
  cats_dae__attr(f, k, key, t, sizeof t);
  return cats_dae__ref(f, t);
}
static inline int cats_dae__cmp(const void *a, const void *b)
{
  const cats_dae__id *x = (const cats_dae__id *)a, *y = (const cats_dae__id *)b;
  return x->hash != y->hash ? (x->hash < y->hash ? -1 : 1) : x->el < y->el ? -1 : 1;
}

/* ---- reading ---- */
static inline int32_t cats_dae__material(cats_dae__file *f, uint32_t k)      /* k: <material> */
{
  static const char *const kind[] = { "phong", "blinn", "lambert", "constant" };
  cats_scene *s = f->s;
  uint32_t fx, pr, sh = 0, d, t;
  double c[4] = { .8, .8, .8, 1 }, v;
  char name[512];
  int32_t m;
  if (!k || !cats_dae__is(f, k, "material")) return -1;
  if (f->mat[k]) return f->mat[k] - 1;
  cats_dae__attr(f, k, "name", name, sizeof name);
  if (!*name) cats_dae__attr(f, k, "id", name, sizeof name);
  if ((m = cats_scene_material(s, name)) < 0) return -1;
  f->mat[k] = m + 1;
  fx = cats_dae__go(f, cats_dae__get(f, k, "instance_effect"), "url"), pr = cats_dae__get(f, fx, "profile_COMMON");
  for (int i = 0; i < 4 && !sh; i++) sh = cats_dae__deep(f, pr, kind[i]);
  if (!sh) return m;
  d = cats_dae__get(f, sh, "diffuse");
  if (!d && cats_dae__is(f, sh, "constant")) d = cats_dae__get(f, sh, "emission");
  if (cats_dae__nums(f, cats_dae__get(f, d, "color"), c, 4) >= 3) for (int i = 0; i < 4; i++) s->material[m].color[i] = (float)c[i];
  if (cats_dae__nums(f, cats_dae__get(f, cats_dae__get(f, sh, "emission"), "color"), c, 4) >= 3 && !cats_dae__is(f, sh, "constant")) for (int i = 0; i < 3; i++) s->material[m].emission[i] = (float)c[i];
  if (cats_dae__nums(f, cats_dae__get(f, cats_dae__get(f, sh, "transparency"), "float"), &v, 1) && v > 0) s->material[m].color[3] *= (float)fmin(v, 1);      /* 0 is what some write for "solid" */
  if (cats_dae__nums(f, cats_dae__get(f, cats_dae__get(f, sh, "shininess"), "float"), &v, 1)) s->material[m].roughness = (float)fmin(fmax(1 - sqrt(fmax(v, 0)) / 10, 0), 1);
  if ((t = cats_dae__get(f, d, "texture"))) {
    uint32_t img = 0, i;
    cats_dae__attr(f, t, "texture", name, sizeof name);
    for (int hop = 0; hop < 4 && *name && !img; hop++) {     /* sampler -> surface -> image, or the image at once */
      uint32_t p = 0;
      for (i = pr ? f->e[pr].kid : 0; i && !p; i = f->e[i].next) if (cats_dae__is(f, i, "newparam")) {
          char sid[256];
          cats_dae__attr(f, i, "sid", sid, sizeof sid);
          if (!strcmp(sid, name)) p = i;
        }
      if (p) {
        uint32_t q = cats_dae__deep(f, p, "source");
        if ((i = cats_dae__deep(f, p, "instance_image"))) {
          img = cats_dae__go(f, i, "url");
          break;
        }
        if (!q) q = cats_dae__deep(f, p, "init_from");
        if (!q) break;
        cats__name(name, 256, f->e[q].text, (size_t)(f->e[q].text_e - f->e[q].text));
      }
      else img = cats_dae__ref(f, name);
    }
    if ((i = cats_dae__get(f, img, "init_from"))) {
      const char *a = f->e[i].text, *b = f->e[i].text_e;
      char raw[512];
      size_t w = 0;
      if ((t = cats_dae__get(f, i, "ref"))) a = f->e[t].text, b = f->e[t].text_e;
      cats_xml_copy(raw, sizeof raw, a, b);
      cats__name(name, sizeof name, raw, strlen(raw));
      memcpy(raw, name, sizeof raw);
      for (i = strncmp(raw, "file://", 7) ? 0 : 7; raw[i]; i++) {
        char h[3] = { 0, 0, 0 };
        if (raw[i] == '%' && raw[i + 1] && raw[i + 2]) h[0] = raw[i + 1], h[1] = raw[i + 2], name[w++] = (char)strtol(h, NULL, 16), i += 2;
        else name[w++] = raw[i];
      }
      name[w] = 0;
      s->material[m].picture = cats_scene_picture_file(s, f->io, name);
      s->material[m].color[0] = s->material[m].color[1] = s->material[m].color[2] = 1;
    }
  }
  return m;
}
typedef struct cats_dae__src { double *v; uint32_t n, w; } cats_dae__src;      /* n groups of w numbers */
static inline cats_dae__src cats_dae__source(const cats_dae__file *f, uint32_t k)
{
  cats_dae__src o = { NULL, 0, 3 };
  uint32_t arr = cats_dae__get(f, k, "float_array"), ac = cats_dae__deep(f, k, "accessor"), cap = 0, n = 0;
  const char *p, *e;
  double v, st;
  if (!arr && ac) arr = cats_dae__go(f, ac, "source");
  if (!arr) return o;
  for (p = f->e[arr].text, e = f->e[arr].text_e; (p = cats_number(p, e, &v)) != NULL; ) {
    if (!cats__room(f->s, (void **)&o.v, &cap, n, 1, 8)) break;
    o.v[n++] = v;
  }
  st = cats_dae__num(f, ac, "stride", 3);
  o.w = st >= 1 && st <= 64 ? (uint32_t)st : 1;
  o.n = n / o.w;
  return o;
}
static inline int32_t cats_dae__mesh(cats_dae__file *f, uint32_t geo, uint32_t bind)      /* bind: <bind_material> */
{
  cats_scene *s = f->s;
  uint32_t me = cats_dae__get(f, geo, "mesh"), vs = cats_dae__get(f, me, "vertices"), k, *ix = NULL, cix = 0;
  cats_dae__src pos = { NULL, 0, 3 };
  char name[256], t[256];
  int32_t mesh;
  if (!me) return -1;
  cats_dae__attr(f, geo, "name", name, sizeof name);
  if (!*name) cats_dae__attr(f, geo, "id", name, sizeof name);
  if ((mesh = cats_scene_mesh(s, name)) < 0) return -1;
  for (k = vs ? f->e[vs].kid : 0; k; k = f->e[k].next) {
    cats_dae__attr(f, k, "semantic", t, sizeof t);
    if (!strcmp(t, "POSITION")) pos = cats_dae__source(f, cats_dae__go(f, k, "source"));
  }
  if (pos.w >= 3) for (uint32_t i = 0; i < pos.n; i++) cats_mesh_vertex(s, mesh, pos.v[(size_t)i * pos.w], pos.v[(size_t)i * pos.w + 1], pos.v[(size_t)i * pos.w + 2]);
  free(pos.v);
  for (k = f->e[me].kid; k && !s->err; k = f->e[k].next) {
    int kind = cats_dae__is(f, k, "triangles") ? 0 : cats_dae__is(f, k, "polylist") ? 1 : cats_dae__is(f, k, "polygons") ? 2 : cats_dae__is(f, k, "tristrips") ? 3 : cats_dae__is(f, k, "trifans") ? 4 : -1;
    cats_dae__src src[4];                                    /* normal, uv, colour */
    uint32_t off[4] = { 0, 0, 0, 0 }, st = 1, vc = cats_dae__get(f, k, "vcount"), set = UINT32_MAX;
    const char *vp = vc ? f->e[vc].text : NULL;
    int32_t mat = -1;
    if (kind < 0) continue;
    memset(src, 0, sizeof src);
    cats_dae__attr(f, k, "material", name, sizeof name);
    if (*name && bind) for (uint32_t i = cats_dae__get(f, bind, "technique_common"), j = i ? f->e[i].kid : 0; j; j = f->e[j].next) {
        cats_dae__attr(f, j, "symbol", t, sizeof t);
        if (!strcmp(t, name)) mat = cats_dae__material(f, cats_dae__go(f, j, "target"));
      }
    if (*name && mat < 0) mat = cats_dae__material(f, cats_dae__ref(f, name));
    for (int part = 0; part < 2; part++) for (uint32_t i = part ? (vs ? f->e[vs].kid : 0) : f->e[k].kid; i; i = f->e[i].next) if (cats_dae__is(f, i, "input")) {
          double o = part ? off[3] : cats_dae__num(f, i, "offset", 0);
          uint32_t u = o >= 0 && o < 64 ? (uint32_t)o : 0, x = (uint32_t)fmax(cats_dae__num(f, i, "set", 0), 0);
          int z;
          cats_dae__attr(f, i, "semantic", t, sizeof t);
          if (!part && u + 1 > st) st = u + 1;
          if (!strcmp(t, "VERTEX")) off[3] = u;
          z = !strcmp(t, "NORMAL") ? 0 : !strcmp(t, "TEXCOORD") ? 1 : !strcmp(t, "COLOR") ? 2 : -1;
          if (z < 0 || (z != 1 && src[z].v) || (z == 1 && src[1].v && x >= set)) continue;
          if (z == 1) set = x, free(src[1].v);
          src[z] = cats_dae__source(f, cats_dae__go(f, i, "source")), off[z] = u;
          if (src[z].w < (z == 1 ? 2u : 3u)) free(src[z].v), src[z].v = NULL;
        }
    if (src[0].v) cats_mesh_attr(s, mesh, CATS_NORMAL);
    if (src[1].v) cats_mesh_attr(s, mesh, CATS_UV);
    if (src[2].v) cats_mesh_attr(s, mesh, CATS_COLOR);
    for (uint32_t i = f->e[k].kid; i && !s->err; i = f->e[i].next) {
      uint32_t p = cats_dae__is(f, i, "ph") ? cats_dae__get(f, i, "p") : cats_dae__is(f, i, "p") ? i : 0, n = 0, at = 0, turn = 0;
      const char *q, *e;
      int64_t v;
      if (!p) continue;
      for (q = f->e[p].text, e = f->e[p].text_e; (q = cats_integer(q, e, &v)) != NULL; ) {
        if (!cats__room(s, (void **)&ix, &cix, n, 1, 4)) break;
        ix[n++] = v >= 0 && v < 0xFFFFFFFF ? (uint32_t)v : UINT32_MAX;
      }
      n /= st;
      while (at < n && !s->err) {
        uint32_t c = 3, tmp[64], back[64], *w = tmp, *b = back, first = at;
        int64_t o;
        if (kind == 1) {
          if (!vp || !(vp = cats_integer(vp, f->e[vc].text_e, &v)) || v < 0 || v > n - at) break;
          c = (uint32_t)v;
        }
        else if (kind == 2) c = n;
        if (c > n - at) break;
        if (c > 64) {
          w = (uint32_t *)malloc((size_t)c * 8), b = w ? w + c : NULL;
          if (!w) {
            s->err = CATS_ERR_NOMEM;
            break;
          }
        }
#define CATS__C(z_) (kind == 4 && (z_) == 0 ? 0 : first + (kind == 3 && turn && (z_) ? 3 - (z_) : (z_)))
        for (uint32_t z = 0; z < c; z++) w[z] = ix[(size_t)CATS__C(z) * st + off[3]];
        if ((o = cats_mesh_face_at(s, mesh, c, w, mat, 0, b)) >= 0) {
          cats_mesh *m = &s->mesh[mesh];
          for (uint32_t z = 0; z < m->nc - (uint32_t)o; z++) {
            size_t to = (size_t)o + z, from = (size_t)CATS__C(b[z]) * st;
            uint32_t x;
            if (src[0].v && (x = ix[from + off[0]]) < src[0].n) for (uint32_t y = 0; y < 3; y++) m->normal[to * 3 + y] = (float)src[0].v[(size_t)x * src[0].w + y];
            if (src[1].v && (x = ix[from + off[1]]) < src[1].n) for (uint32_t y = 0; y < 2; y++) m->uv[to * 2 + y] = (float)src[1].v[(size_t)x * src[1].w + y];
            if (src[2].v && (x = ix[from + off[2]]) < src[2].n) for (uint32_t y = 0; y < 4 && y < src[2].w; y++) m->color[to * 4 + y] = y < 3 ? cats_to_linear((float)src[2].v[(size_t)x * src[2].w + y]) : (float)src[2].v[(size_t)x * src[2].w + y];
          }
          if (src[0].v) {
            double fn[3], l;
            cats_mesh_face_normal(m, m->nf - 1, fn);
            l = sqrt(fn[0] * fn[0] + fn[1] * fn[1] + fn[2] * fn[2]);
            for (size_t y = (size_t)o; y < m->nc; y++) if (fn[0] * m->normal[y * 3] + fn[1] * m->normal[y * 3 + 1] + fn[2] * m->normal[y * 3 + 2] < .9998 * l) m->smooth[m->nf - 1] = 1;
          }
        }
#undef CATS__C
        if (w != tmp) free(w);
        if (kind < 3) at += c;
        else at++, turn ^= 1;
        if (kind >= 3 && at + 2 >= n) break;
      }
    }
    for (int z = 0; z < 3; z++) free(src[z].v);
  }
  free(ix);
  return mesh;
}
static inline int cats_dae__same(const cats_dae__file *f, uint32_t a, uint32_t b)      /* do two <bind_material> choose the same? */
{
  char x[256], y[256];
  if (!a || !b) return a == b;
  a = cats_dae__get(f, a, "technique_common"), b = cats_dae__get(f, b, "technique_common");
  for (a = a ? f->e[a].kid : 0, b = b ? f->e[b].kid : 0; a && b; a = f->e[a].next, b = f->e[b].next) for (int i = 0; i < 2; i++) {
      cats_dae__attr(f, a, i ? "symbol" : "target", x, sizeof x), cats_dae__attr(f, b, i ? "symbol" : "target", y, sizeof y);
      if (strcmp(x, y)) return 0;
    }
  return a == b;
}
static inline void cats_dae__stand(cats_dae__file *f, uint32_t k, int32_t parent, int deep)      /* k: <node> */
{
  cats_scene *s = f->s;
  char name[256];
  double m[12], x[12], v[16];
  int32_t me;
  if (deep > 100 || s->nnode > 200000 || s->err) return;
  cats_dae__attr(f, k, "name", name, sizeof name);
  if (!*name) cats_dae__attr(f, k, "id", name, sizeof name);
  if ((me = cats_scene_node(s, name, parent, -1)) < 0) return;
  cats_mat_id(m);
  for (uint32_t i = f->e[k].kid; i; i = f->e[i].next) {
    cats_mat_id(x);
    if (cats_dae__is(f, i, "matrix") && cats_dae__nums(f, i, v, 16) == 16) memcpy(x, v, sizeof x);
    else if (cats_dae__is(f, i, "translate") && cats_dae__nums(f, i, v, 3) == 3) x[3] = v[0], x[7] = v[1], x[11] = v[2];
    else if (cats_dae__is(f, i, "scale") && cats_dae__nums(f, i, v, 3) == 3) x[0] = v[0], x[5] = v[1], x[10] = v[2];
    else if (cats_dae__is(f, i, "rotate") && cats_dae__nums(f, i, v, 4) == 4) {
      double l = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]), a = v[3] * 3.14159265358979323846 / 360, q[4] = { 0, 0, 0, cos(a) }, z[3] = { 0, 0, 0 }, one[3] = { 1, 1, 1 };
      if (l > 0) for (int j = 0; j < 3; j++) q[j] = v[j] / l * sin(a);
      cats_mat_trs(z, q, one, x);
    }
    else continue;
    cats_mat_mul(m, x, m);
  }
  memcpy(s->node[me].m, m, sizeof m);
  for (uint32_t i = f->e[k].kid; i; i = f->e[i].next) {
    if (cats_dae__is(f, i, "node")) cats_dae__stand(f, i, me, deep + 1);
    else if (cats_dae__is(f, i, "instance_node")) {
      uint32_t q = cats_dae__go(f, i, "url");
      if (q && cats_dae__is(f, q, "node")) cats_dae__stand(f, q, me, deep + 1);
    }
    else if (cats_dae__is(f, i, "instance_geometry") || cats_dae__is(f, i, "instance_controller")) {
      uint32_t g = cats_dae__go(f, i, "url"), bind = cats_dae__get(f, i, "bind_material");
      int32_t mesh = -1;
      for (int hop = 0; hop < 4 && g && cats_dae__is(f, g, "controller"); hop++) {
        uint32_t c = cats_dae__get(f, g, "skin");
        g = cats_dae__go(f, c ? c : cats_dae__get(f, g, "morph"), "source");
      }
      if (!g || !cats_dae__is(f, g, "geometry")) continue;
      for (uint32_t z = 0; z < f->nmade && mesh < 0; z++) if (f->made[z].geo == g && cats_dae__same(f, f->made[z].bind, bind)) mesh = f->made[z].mesh;       /* the same shape again */
      if (mesh < 0 && (mesh = cats_dae__mesh(f, g, bind)) >= 0 && cats__room(s, (void **)&f->made, &f->cmade, f->nmade, 1, sizeof *f->made)) f->made[f->nmade].geo = g, f->made[f->nmade].bind = bind, f->made[f->nmade++].mesh = mesh;
      if (mesh < 0) continue;
      if (s->node[me].mesh < 0) s->node[me].mesh = mesh;
      else cats_scene_node(s, s->mesh[mesh].name, me, mesh);
    }
  }
}
static inline int cats_dae_decode(const uint8_t *src, size_t n, const cats_scene_io *io, cats_scene *out)
{
  cats_dae__file f;
  cats_xml x = { (const char *)src, (const char *)src + n, NULL, NULL, NULL, 0, NULL, NULL, 0, 0 };
  uint32_t cur = 0, deep = 0, root, k;
  char t[256];
  int rc = CATS_OK;
  if (!out) return CATS_ERR_ARG;
  cats_scene_init(out);
  if (!src || !cats__find((const char *)src, (const char *)src + (n < 4000 ? n : 4000), "<COLLADA")) return CATS_ERR_FORMAT;
  memset(&f, 0, sizeof f);
  f.s = out, f.io = io;
  if (!cats__room(out, (void **)&f.e, &f.cap, 0, 1, sizeof *f.e)) return CATS_ERR_NOMEM;
  memset(f.e, 0, sizeof *f.e);
  f.n = 1;
  while (cats_xml_next(&x)) {
    const char *a, *b;
    if (x.close) {
      if (cur && !f.e[cur].kid) f.e[cur].text_e = x.text_e;
      if (cur) cur = f.e[cur].up, deep--;
      continue;
    }
    if (deep > 200 || !cats__room(out, (void **)&f.e, &f.cap, f.n, 1, sizeof *f.e)) break;
    k = f.n++;
    memset(&f.e[k], 0, sizeof *f.e);
    f.e[k].name = x.name, f.e[k].name_n = (uint32_t)x.name_n, f.e[k].attr = x.attr, f.e[k].attr_e = x.attr_e, f.e[k].text = f.e[k].text_e = x.p, f.e[k].up = cur;
    if (f.e[cur].last) f.e[f.e[cur].last].next = k;
    else f.e[cur].kid = k;
    f.e[cur].last = k;
    if (cats_xml_span(x.attr, x.attr_e, "id", &a, &b) && b > a && cats__room(out, (void **)&f.id, &f.cid, f.nid, 1, sizeof *f.id)) f.id[f.nid].hash = cats__hash(a, (size_t)(b - a)), f.id[f.nid++].el = k;
    if (!x.empty) cur = k, deep++;
  }
  if (f.nid) qsort(f.id, f.nid, sizeof *f.id, cats_dae__cmp);
  if (!(f.mat = (int32_t *)calloc(f.n, 4))) out->err = CATS_ERR_NOMEM;
  for (root = f.e[0].kid; root && !cats_dae__is(&f, root, "COLLADA"); root = f.e[root].next) continue;
  k = cats_dae__get(&f, root, "asset");
  out->unit = cats_dae__num(&f, cats_dae__get(&f, k, "unit"), "meter", 1);
  if (!(out->unit > 0)) out->unit = 1;
  out->up = CATS_UP_Y;
  if ((k = cats_dae__get(&f, k, "up_axis"))) {
    cats__name(t, sizeof t, f.e[k].text, (size_t)(f.e[k].text_e - f.e[k].text));
    if (!strcmp(t, "Z_UP")) out->up = CATS_UP_Z;
  }
  if (!out->err) {
    k = cats_dae__go(&f, cats_dae__get(&f, cats_dae__get(&f, root, "scene"), "instance_visual_scene"), "url");
    if (!k) k = cats_dae__deep(&f, root, "visual_scene");
    for (k = k ? f.e[k].kid : 0; k; k = f.e[k].next) if (cats_dae__is(&f, k, "node")) cats_dae__stand(&f, k, -1, 0);
    if (!out->nmesh) for (k = cats_dae__get(&f, root, "library_geometries"), k = k ? f.e[k].kid : 0; k; k = f.e[k].next) {      /* nothing stands: show the shapes */
        int32_t m = cats_dae__mesh(&f, k, 0);
        if (m >= 0) cats_scene_node(out, out->mesh[m].name, -1, m);
      }
  }
  free(f.e), free(f.id), free(f.mat), free(f.made);
  return cats__finish(out, rc);
}

/* ---- writing ---- */
static inline void cats_dae__put_source(cats_bytes *b, const char *geo, const char *kind, uint32_t n, int w, const char *names)
{
  char t[400];
  snprintf(t, sizeof t, "</float_array><technique_common><accessor source=\"#%s-%s-array\" count=\"%u\" stride=\"%d\">", geo, kind, (unsigned)n, w);
  cats_put_str(b, t);
  for (int i = 0; i < w; i++) snprintf(t, sizeof t, "<param name=\"%c\" type=\"float\"/>", names[i]), cats_put_str(b, t);
  cats_put_str(b, "</accessor></technique_common></source>\n");
}
static inline int cats_dae_encode(const cats_scene *in, const cats_scene_io *io, uint8_t **out, size_t *out_n)
{
  cats_bytes b = { NULL, 0, 0, 0 };
  char t[600], g[40];
  uint32_t *kid, *next;
  if (!in || !out || !out_n) return CATS_ERR_ARG;
  if (!(kid = (uint32_t *)calloc((size_t)in->nnode * 2 + 1, 4))) return CATS_ERR_NOMEM;
  next = kid + in->nnode;
  cats_put_str(&b, "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<COLLADA xmlns=\"http://www.collada.org/2005/11/COLLADASchema\" version=\"1.4.1\">\n<asset><contributor><authoring_tool>cats_dae</authoring_tool></contributor><created>1970-01-01T00:00:00</created><modified>1970-01-01T00:00:00</modified><unit name=\"unit\" meter=\"");
  cats_put_num(&b, in->unit > 0 ? in->unit : 1, 9);
  cats_put_str(&b, in->up == CATS_UP_Z ? "\"/><up_axis>Z_UP</up_axis></asset>\n" : "\"/><up_axis>Y_UP</up_axis></asset>\n");
  cats_put_str(&b, "<library_images>");
  for (uint32_t i = 0; i < in->npicture; i++) {
    const char *x = cats__picture_ext(&in->picture[i]);
    snprintf(t, sizeof t, "%s", in->picture[i].path);
    if (x && io && io->write) {
      snprintf(t, sizeof t, "%s_%d.%s", io->name ? io->name : "model", (int)i, x);
      io->write(io->user, t, in->picture[i].data, in->picture[i].size);
    }
    cats_put_str(&b, "<image id=\"image"), cats_put_int(&b, i), cats_put_str(&b, "\"><init_from>"), cats_put_xml(&b, t), cats_put_str(&b, "</init_from></image>\n");
  }
  cats_put_str(&b, "</library_images>\n<library_effects>");
  for (uint32_t i = 0; i < in->nmaterial; i++) {
    const cats_material *m = &in->material[i];
    double c[4] = { m->color[0], m->color[1], m->color[2], 1 }, e[4] = { m->emission[0], m->emission[1], m->emission[2], 1 };
    snprintf(t, sizeof t, "<effect id=\"effect%u\"><profile_COMMON>", (unsigned)i), cats_put_str(&b, t);
    if (m->picture >= 0) snprintf(t, sizeof t, "<newparam sid=\"surface\"><surface type=\"2D\"><init_from>image%d</init_from></surface></newparam><newparam sid=\"sampler\"><sampler2D><source>surface</source></sampler2D></newparam>", (int)m->picture), cats_put_str(&b, t);
    cats_put_str(&b, "<technique sid=\"common\"><phong><emission><color>"), cats_put_nums(&b, e, 4, 6), cats_put_str(&b, "</color></emission><diffuse>");
    if (m->picture >= 0) cats_put_str(&b, "<texture texture=\"sampler\" texcoord=\"UVMap\"/>");
    else cats_put_str(&b, "<color>"), cats_put_nums(&b, c, 4, 6), cats_put_str(&b, "</color>");
    cats_put_str(&b, "</diffuse><shininess><float>"), cats_put_num(&b, pow((1 - m->roughness) * 10, 2), 6), cats_put_str(&b, "</float></shininess>");
    if (m->color[3] < 1) cats_put_str(&b, "<transparent opaque=\"A_ONE\"><color>1 1 1 1</color></transparent><transparency><float>"), cats_put_num(&b, m->color[3], 6), cats_put_str(&b, "</float></transparency>");
    cats_put_str(&b, "</phong></technique></profile_COMMON></effect>\n");
  }
  cats_put_str(&b, "</library_effects>\n<library_materials>");
  for (uint32_t i = 0; i < in->nmaterial; i++) {
    snprintf(t, sizeof t, "<material id=\"material%u\" name=\"", (unsigned)i), cats_put_str(&b, t), cats_put_xml(&b, in->material[i].name);
    snprintf(t, sizeof t, "\"><instance_effect url=\"#effect%u\"/></material>\n", (unsigned)i), cats_put_str(&b, t);
  }
  cats_put_str(&b, "</library_materials>\n<library_geometries>");
  for (uint32_t i = 0; i < in->nmesh && !b.err; i++) {
    cats_mesh with = in->mesh[i], *m = &with;
    float *own = NULL;
    if (!m->nf) continue;
    if (!m->normal) m->normal = own = cats_mesh_normals(m);
    snprintf(g, sizeof g, "mesh%u", (unsigned)i);
    cats_put_str(&b, "<geometry id=\""), cats_put_str(&b, g), cats_put_str(&b, "\" name=\""), cats_put_xml(&b, m->name), cats_put_str(&b, "\"><mesh>\n");
#define CATS__SRC(kind, n_) snprintf(t, sizeof t, "<source id=\"%s-%s\"><float_array id=\"%s-%s-array\" count=\"%llu\">", g, kind, g, kind, (unsigned long long)(n_)), cats_put_str(&b, t)
    CATS__SRC("pos", (uint64_t)m->nv * 3);
    for (uint32_t k = 0; k < m->nv; k++) cats_put_nums(&b, m->pos + (size_t)k * 3, 3, 9), cats_put(&b, " ", 1);
    cats_dae__put_source(&b, g, "pos", m->nv, 3, "XYZ");
    if (m->normal) {
      CATS__SRC("normal", (uint64_t)m->nc * 3);
      for (size_t k = 0; k < (size_t)m->nc * 3; k++) cats_put_num(&b, m->normal[k], 6), cats_put(&b, " ", 1);
      cats_dae__put_source(&b, g, "normal", m->nc, 3, "XYZ");
    }
    if (m->uv) {
      CATS__SRC("uv", (uint64_t)m->nc * 2);
      for (size_t k = 0; k < (size_t)m->nc * 2; k++) cats_put_num(&b, m->uv[k], 7), cats_put(&b, " ", 1);
      cats_dae__put_source(&b, g, "uv", m->nc, 2, "ST");
    }
    if (m->color) {
      CATS__SRC("color", (uint64_t)m->nc * 4);
      for (size_t k = 0; k < (size_t)m->nc * 4; k++) cats_put_num(&b, k % 4 == 3 ? m->color[k] : cats_to_srgb(m->color[k]), 6), cats_put(&b, " ", 1);
      cats_dae__put_source(&b, g, "color", m->nc, 4, "RGBA");
    }
#undef CATS__SRC
    snprintf(t, sizeof t, "<vertices id=\"%s-vertices\"><input semantic=\"POSITION\" source=\"#%s-pos\"/></vertices>\n", g, g), cats_put_str(&b, t);
    for (int32_t mt = -1; mt < (int32_t)in->nmaterial; mt++) {
      uint32_t cnt = 0;
      for (uint32_t f = 0; f < m->nf; f++) cnt += m->mat[f] == mt;
      if (!cnt) continue;
      if (mt >= 0) snprintf(t, sizeof t, "<polylist material=\"m%d\" count=\"%u\"><input semantic=\"VERTEX\" source=\"#%s-vertices\" offset=\"0\"/>", (int)mt, (unsigned)cnt, g);
      else snprintf(t, sizeof t, "<polylist count=\"%u\"><input semantic=\"VERTEX\" source=\"#%s-vertices\" offset=\"0\"/>", (unsigned)cnt, g);
      cats_put_str(&b, t);
      if (m->normal) snprintf(t, sizeof t, "<input semantic=\"NORMAL\" source=\"#%s-normal\" offset=\"1\"/>", g), cats_put_str(&b, t);
      if (m->uv) snprintf(t, sizeof t, "<input semantic=\"TEXCOORD\" source=\"#%s-uv\" offset=\"1\" set=\"0\"/>", g), cats_put_str(&b, t);
      if (m->color) snprintf(t, sizeof t, "<input semantic=\"COLOR\" source=\"#%s-color\" offset=\"1\" set=\"0\"/>", g), cats_put_str(&b, t);
      cats_put_str(&b, "<vcount>");
      for (uint32_t f = 0; f < m->nf; f++) if (m->mat[f] == mt) cats_put_int(&b, m->face[f + 1] - m->face[f]), cats_put(&b, " ", 1);
      cats_put_str(&b, "</vcount><p>");
      for (uint32_t f = 0; f < m->nf; f++) if (m->mat[f] == mt) for (uint32_t c = m->face[f]; c < m->face[f + 1]; c++) {
            cats_put_int(&b, m->corner[c]), cats_put(&b, " ", 1);
            if (m->normal || m->uv || m->color) cats_put_int(&b, c), cats_put(&b, " ", 1);
          }
      cats_put_str(&b, "</p></polylist>\n");
    }
    free(own);
    cats_put_str(&b, "</mesh></geometry>\n");
  }
  cats_put_str(&b, "</library_geometries>\n<library_visual_scenes><visual_scene id=\"scene\" name=\"scene\">\n");
  for (uint32_t i = in->nnode; i--; ) if (in->node[i].parent >= 0) next[i] = kid[in->node[i].parent], kid[in->node[i].parent] = i + 1;
  for (uint32_t r = 0; r < in->nnode; r++) if (in->node[r].parent < 0) for (uint32_t i = r;;) {
        const cats_node *q = &in->node[i];
        double w[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
        memcpy(w, q->m, 12 * sizeof(double));
        snprintf(t, sizeof t, "<node id=\"node%u\" name=\"", (unsigned)i), cats_put_str(&b, t), cats_put_xml(&b, q->name), cats_put_str(&b, "\" type=\"NODE\"><matrix sid=\"transform\">"), cats_put_nums(&b, w, 16, 12), cats_put_str(&b, "</matrix>");
        if (cats__shown(in, i)) {
          const cats_mesh *m = &in->mesh[q->mesh];
          int any = 0;
          uint8_t *used = (uint8_t *)calloc((size_t)in->nmaterial + 1, 1);
          if (!used) b.err = CATS_ERR_NOMEM;
          else for (uint32_t f = 0; f < m->nf; f++) if (m->mat[f] >= 0) used[m->mat[f]] = 1;
          snprintf(t, sizeof t, "<instance_geometry url=\"#mesh%d\">", (int)q->mesh), cats_put_str(&b, t);
          for (uint32_t k = 0; k < in->nmaterial && used; k++) if (used[k]) {
              if (!any++) cats_put_str(&b, "<bind_material><technique_common>");
              snprintf(t, sizeof t, "<instance_material symbol=\"m%u\" target=\"#material%u\"><bind_vertex_input semantic=\"UVMap\" input_semantic=\"TEXCOORD\" input_set=\"0\"/></instance_material>", (unsigned)k, (unsigned)k), cats_put_str(&b, t);
            }
          cats_put_str(&b, any ? "</technique_common></bind_material></instance_geometry>" : "</instance_geometry>");
          free(used);
        }
        if (kid[i]) {
          i = kid[i] - 1;
          continue;
        }
        for (;;) {                                           /* up again until there is a next one */
          cats_put_str(&b, "</node>\n");
          if (i == r || next[i]) break;
          i = (uint32_t)in->node[i].parent;
        }
        if (i == r) break;
        i = next[i] - 1;
      }
  cats_put_str(&b, "</visual_scene></library_visual_scenes>\n<scene><instance_visual_scene url=\"#scene\"/></scene>\n</COLLADA>\n");
  free(kid);
  return cats__give(&b, out, out_n);
}

#ifdef __cplusplus
}
#endif
#endif
