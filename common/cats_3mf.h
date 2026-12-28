/*
 * Copyright © 2026 Yuichiro Nakada / Project cats-codec
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * cats_3mf.h - 3MF (3D printing), in one header.  C99, needs nothing else.
 *
 * Basic usage:
 *	cats_scene s;
 *	if (cats_3mf_decode(data, size, NULL, &s) == CATS_OK) {
 *		...                                              // see cats_stl.h for what to do with a scene
 *		uint8_t *out; size_t out_size;
 *		if (cats_3mf_encode(&s, NULL, &out, &out_size) == CATS_OK) cats_free(out);
 *		cats_scene_free(&s);
 *	}
 *
 * Reads the core (components, units, base materials), colours and textures of the materials extension and objects
 * spread over several files (production extension, as slicers write them); not beam lattices, slices or encryption.
 * Always written in millimetres with Z up; a scene that does not know its unit is taken to be in millimetres.
 */
#ifndef CATS_3MF_H
#define CATS_3MF_H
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

/* ---- ZIP ---- */
static inline uint32_t cats_3mf__crc(const uint8_t *p, size_t n)
{
  uint32_t t[256], c = 0xFFFFFFFFu;
  for (uint32_t i = 0; i < 256; i++) {
    uint32_t v = i;
    for (int k = 0; k < 8; k++) v = v & 1 ? 0xEDB88320u ^ v >> 1 : v >> 1;
    t[i] = v;
  }
  for (size_t i = 0; i < n; i++) c = t[(c ^ p[i]) & 255] ^ c >> 8;
  return ~c;
}
/* Entry number k: its name.  data: its contents, malloc'd; NULL when they are not wanted.  0 behind the last one. */
static inline int cats_3mf__entry(const uint8_t *z, size_t n, uint32_t k, char name[512], uint8_t **data, size_t *size)
{
  size_t e, cd;
  uint32_t cnt;
  if (n < 22) return 0;
  for (e = n - 22; cats__u32(z + e) != 0x06054b50; e--) if (!e || n - e > 66000) return 0;
  cnt = cats__u16(z + e + 10), cd = cats__u32(z + e + 16);
  if ((cd == 0xFFFFFFFFu || cnt == 0xFFFF) && e >= 20 && cats__u32(z + e - 20) == 0x07064b50) {        /* ZIP64 */
    uint64_t at = cats__u64(z + e - 12);
    if (at + 56 > n || cats__u32(z + at) != 0x06064b50 || cats__u64(z + at + 48) > n) return 0;
    cnt = (uint32_t)cats__u64(z + at + 32), cd = (size_t)cats__u64(z + at + 48);
  }
  if (k >= cnt) return 0;
  for (uint32_t i = 0; cd <= n && n - cd >= 46 && cats__u32(z + cd) == 0x02014b50; i++) {
    const uint8_t *h = z + cd;
    size_t fl = cats__u16(h + 28), xl = cats__u16(h + 30), cl = cats__u16(h + 32);
    uint64_t cs = cats__u32(h + 20), us = cats__u32(h + 24), lo = cats__u32(h + 42);
    if (n - cd < 46 + fl + xl) return 0;
    if (i == k) {
      cats__name(name, 512, (const char *)h + 46, fl);
      if (!data) return 1;
      *data = NULL, *size = 0;
      for (size_t x = 46 + fl; x + 4 <= 46 + fl + xl; x += 4 + cats__u16(h + x + 2)) if (cats__u16(h + x) == 1) {
          size_t y = x + 4, end = 46 + fl + xl;
          if (us == 0xFFFFFFFFu && y + 8 <= end) us = cats__u64(h + y), y += 8;
          if (cs == 0xFFFFFFFFu && y + 8 <= end) cs = cats__u64(h + y), y += 8;
          if (lo == 0xFFFFFFFFu && y + 8 <= end) lo = cats__u64(h + y);
        }
      if (lo > n || n - lo < 30) return 1;
      lo += 30u + cats__u16(z + lo + 26) + cats__u16(z + lo + 28);
      if (lo > n || cs > n - lo) return 1;
      if (cats__u16(h + 10) == 8) *data = cats_inflate(z + lo, (size_t)cs, 0, (size_t)us, us < (uint64_t)1 << 32 && us <= SIZE_MAX / 4 ? (size_t)us : 0, size);
      else if (!cats__u16(h + 10) && (*data = (uint8_t *)malloc((size_t)cs + 1))) memcpy(*data, z + lo, (size_t)cs), (*data)[cs] = 0, *size = (size_t)cs;
      return 1;
    }
    cd += 46 + fl + xl + cl;
  }
  return 0;
}
/* Fixed codes and one place to look back at: quick, and XML shrinks to a fifth */
static inline void cats_3mf__deflate(cats_bytes *b, const uint8_t *p, size_t n)
{
  static const uint16_t lb[] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 }, db[] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
  static const uint8_t lx[] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
  size_t *head = (size_t *)calloc(65536, sizeof *head);
  uint64_t acc = 0;
  int na = 0;
  if (!head) {
    b->err = CATS_ERR_NOMEM;
    return;
  }
#define CATS__OUT(v, k) do { acc |= (uint64_t)(v) << na, na += (k); while (na >= 8) cats_put_u8(b, (unsigned)(acc & 255)), acc >>= 8, na -= 8; } while (0)
#define CATS__SYM(s_) do { int v_ = (s_), l_ = v_ < 144 ? 8 : v_ < 256 ? 9 : v_ < 280 ? 7 : 8, c_ = v_ < 144 ? 0x30 + v_ : v_ < 256 ? 0x190 + v_ - 144 : v_ < 280 ? v_ - 256 : 0xC0 + v_ - 280, r_ = 0; for (int i_ = 0; i_ < l_; i_++) r_ |= (c_ >> i_ & 1) << (l_ - 1 - i_); CATS__OUT(r_, l_); } while (0)
  CATS__OUT(3, 3);
  for (size_t i = 0; i < n && !b->err; ) {
    size_t l = 0, d = 0;
    if (n - i >= 4) {
      uint32_t h = cats__u32(p + i) * 2654435761u >> 16;
      if (head[h] && i - (head[h] - 1) <= 32768) for (d = i - (head[h] - 1); l < 258 && i + l < n && p[i + l] == p[i + l - d]; l++) continue;
      head[h] = i + 1;
    }
    if (l >= 4) {
      int c = 28, r = 0;
      while (lb[c] > l) c--;
      CATS__SYM(257 + c);
      CATS__OUT(l - lb[c], lx[c]);
      for (c = 29; db[c] > d; c--) continue;
      for (int k = 0; k < 5; k++) r |= (c >> k & 1) << (4 - k);
      CATS__OUT(r, 5);
      CATS__OUT(d - db[c], c < 4 ? 0 : c / 2 - 1);
      for (size_t k = 1; k < l && n - i - k >= 4; k += 3) head[cats__u32(p + i + k) * 2654435761u >> 16] = i + k + 1;
      i += l;
    }
    else {
      CATS__SYM(p[i]);
      i++;
    }
  }
  CATS__SYM(256);
  if (na) CATS__OUT(0, 7);
#undef CATS__OUT
#undef CATS__SYM
  free(head);
}
static inline void cats_3mf__add(cats_bytes *z, cats_bytes *dir, const char *name, const void *p, size_t n, int pack)
{
  size_t at = z->n, nl = strlen(name), start;
  uint32_t crc = cats_3mf__crc((const uint8_t *)p, n), cn;
  if (n > 0xFFFFFFF0u) z->err = CATS_ERR_ENCODE;
  cats_put_u32(z, 0x04034b50), cats_put_u16(z, 20), cats_put_u16(z, 0x800), cats_put_u16(z, pack ? 8 : 0), cats_put_u16(z, 0), cats_put_u16(z, 0x5a21);
  cats_put_u32(z, crc), cats_put_u32(z, 0), cats_put_u32(z, (uint32_t)n), cats_put_u16(z, (unsigned)nl), cats_put_u16(z, 0), cats_put(z, name, nl);
  start = z->n;
  if (pack) cats_3mf__deflate(z, (const uint8_t *)p, n);
  else cats_put(z, p, n);
  if (z->n > 0xFFFFFFF0u) z->err = CATS_ERR_ENCODE;
  if (z->err) return;
  cn = (uint32_t)(z->n - start);
  for (int i = 0; i < 4; i++) z->p[at + 18 + (size_t)i] = (uint8_t)(cn >> 8 * i);
  cats_put_u32(dir, 0x02014b50), cats_put_u16(dir, 20), cats_put_u16(dir, 20), cats_put_u16(dir, 0x800), cats_put_u16(dir, pack ? 8 : 0), cats_put_u16(dir, 0), cats_put_u16(dir, 0x5a21);
  cats_put_u32(dir, crc), cats_put_u32(dir, cn), cats_put_u32(dir, (uint32_t)n), cats_put_u16(dir, (unsigned)nl);
  cats_put(dir, NULL, 12), cats_put_u32(dir, (uint32_t)at), cats_put(dir, name, nl);
}

/* ---- reading ---- */
typedef struct cats_3mf__res { int file, id, kind; uint32_t at, n; int32_t mat; } cats_3mf__res;      /* kind: 0 base materials, 1 colours, 2 texture places, 3 a texture, 4 an object */
typedef struct cats_3mf__part { int file, id, file2, id2; double m[12]; } cats_3mf__part;             /* object id2 stands in object id; id -1: on the plate */
typedef struct cats_3mf__in {
  cats_scene *s;
  char (*name)[512];
  cats_3mf__res *res;
  cats_3mf__part *part;
  float *val;                              /* colours: 4, places: 2 */
  uint32_t nfile, cfile, nres, cres, npart, cpart, nval, cval;
  int root;
} cats_3mf__in;
static inline int cats_3mf__same(const char *a, const char *b)
{
  while (*a == '/') a++;
  while (*b == '/') b++;
  for (; *a && (*a | 32) == (*b | 32); a++, b++) continue;
  return !*a && !*b;
}
static inline const cats_3mf__res *cats_3mf__get(const cats_3mf__in *g, int file, int id)
{
  for (uint32_t i = g->nres; i--; ) if (g->res[i].file == file && g->res[i].id == id) return &g->res[i];
  return NULL;
}
static inline void cats_3mf__color(const char *w, float c[4])      /* #RRGGBB[AA] */
{
  unsigned v[4] = { 204, 204, 204, 255 };
  if (*w == '#') for (int i = 0; i < 4 && w[1 + i * 2] && w[2 + i * 2]; i++) {
      char t[3] = { w[1 + i * 2], w[2 + i * 2], 0 };
      v[i] = (unsigned)strtoul(t, NULL, 16);
    }
  for (int i = 0; i < 4; i++) c[i] = i < 3 ? cats_to_linear((float)v[i] / 255) : (float)v[i] / 255;
}
static inline void cats_3mf__place(const cats_xml *x, double m[12])
{
  const char *a, *b;
  double v[12];
  cats_mat_id(m);
  if (!cats_xml_span(x->attr, x->attr_e, "transform", &a, &b)) return;
  for (int i = 0; i < 12; i++) if (!(a = cats_number(a, b, &v[i]))) return;
  for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) m[r * 4 + c] = v[c * 3 + r];
}
static inline int cats_3mf__file(const cats_3mf__in *g, const cats_xml *x, int file)       /* where a component or an item is */
{
  char w[512];
  if (cats_xml_attr(x, "path", w, sizeof w)) for (uint32_t i = 0; i < g->nfile; i++) if (cats_3mf__same(g->name[i], w)) return (int)i;
  return file;
}
static inline void cats_3mf__model(cats_3mf__in *g, int file, const uint8_t *src, size_t n, int pass)      /* pass 0: colours and pictures, 1: the rest */
{
  cats_xml x = { (const char *)src, (const char *)src + n, NULL, NULL, NULL, 0, NULL, NULL, 0, 0 };
  cats_scene *s = g->s;
  int32_t mesh = -1;
  const cats_3mf__res *got = NULL;
  int obj = -1, opid = 0, opi = 0, asked = 0;
  char w[512];
#define CATS__RES(...) do { cats_3mf__res r_ = __VA_ARGS__; if (!cats__room(s, (void **)&g->res, &g->cres, g->nres, 1, sizeof r_)) return; g->res[g->nres++] = r_; } while (0)
  while (!s->err && cats_xml_next(&x)) {
    int id;
    if (x.close) continue;
    if (cats_xml_is(&x, "vertex")) {
      if (pass && mesh >= 0) cats_mesh_vertex(s, mesh, cats_xml_num(&x, "x", 0), cats_xml_num(&x, "y", 0), cats_xml_num(&x, "z", 0));
      continue;
    }
    if (cats_xml_is(&x, "triangle")) {
      uint32_t v[3], at[3], p[3];
      const cats_3mf__res *r;
      int64_t c;
      int32_t mat = -1;
      int bad = 0, pid;
      if (!pass || mesh < 0) continue;
      for (int i = 0; i < 3; i++) {
        double d = cats_xml_num(&x, i == 0 ? "v1" : i == 1 ? "v2" : "v3", -1);
        bad |= !(d >= 0 && d < 4e9);
        v[i] = bad ? 0 : (uint32_t)d;
      }
      pid = (int)cats_xml_num(&x, "pid", opid);
      if (pid != asked) got = cats_3mf__get(g, file, pid), asked = pid;
      r = pid > 0 ? got : NULL;
      for (int i = 0; i < 3; i++) {
        double d = cats_xml_num(&x, i == 0 ? "p1" : i == 1 ? "p2" : "p3", i ? (double)p[0] : opi);
        p[i] = d >= 0 && d < 4e9 ? (uint32_t)d : 0;
      }
      if (r && r->kind == 0 && p[0] < r->n) mat = (int32_t)(r->at + p[0]);
      if (r && r->kind == 2) mat = r->mat;
      if (bad || (c = cats_mesh_face_at(s, mesh, 3, v, mat, 0, at)) < 0 || !r) continue;
      if (r->kind == 1 && cats_mesh_attr(s, mesh, CATS_COLOR)) for (int i = 0; i < 3; i++) if (p[at[i]] < r->n) memcpy(s->mesh[mesh].color + (c + i) * 4, g->val + r->at + (size_t)p[at[i]] * 4, 16);
      if (r->kind == 2 && cats_mesh_attr(s, mesh, CATS_UV)) for (int i = 0; i < 3; i++) if (p[at[i]] < r->n) memcpy(s->mesh[mesh].uv + (c + i) * 2, g->val + r->at + (size_t)p[at[i]] * 2, 8);
      continue;
    }
    id = (int)cats_xml_num(&x, "id", 0);
    if (!pass) {
      cats_3mf__res *last = g->nres ? &g->res[g->nres - 1] : NULL;
      if (cats_xml_is(&x, "basematerials")) CATS__RES({ file, id, 0, s->nmaterial, 0, -1 });
      else if (cats_xml_is(&x, "base") && last && last->kind == 0 && last->file == file) {
        char nm[64];
        int32_t k;
        cats_xml_attr(&x, "name", nm, sizeof nm), cats_xml_attr(&x, "displaycolor", w, sizeof w);
        if ((k = cats_scene_material(s, nm)) >= 0) cats_3mf__color(w, s->material[k].color), last->n++;
      }
      else if (cats_xml_is(&x, "colorgroup")) CATS__RES({ file, id, 1, g->nval, 0, -1 });
      else if (cats_xml_is(&x, "color") && last && last->kind == 1) {
        if (!cats__room(s, (void **)&g->val, &g->cval, g->nval, 4, 4)) return;
        cats_xml_attr(&x, "color", w, sizeof w);
        cats_3mf__color(w, g->val + g->nval);
        g->nval += 4, last->n++;
      }
      else if (cats_xml_is(&x, "texture2d")) {
        cats_xml_attr(&x, "path", w, sizeof w);
        CATS__RES({ file, id, 3, 0, 0, cats_scene_picture(s, strrchr(w, '/') ? strrchr(w, '/') + 1 : w, w, NULL, 0) });
      }
      else if (cats_xml_is(&x, "texture2dgroup")) {
        const cats_3mf__res *t = cats_3mf__get(g, file, (int)cats_xml_num(&x, "texid", 0));
        int32_t k = -1;
        for (uint32_t i = 0; i < s->nmaterial && t && t->kind == 3; i++) if (s->material[i].picture == t->mat) k = (int32_t)i;       /* groups with one picture share a material */
        if (k < 0) k = cats_scene_material(s, "Texture");
        if (k >= 0 && t && t->kind == 3) s->material[k].picture = t->mat, s->material[k].color[0] = s->material[k].color[1] = s->material[k].color[2] = 1;
        CATS__RES({ file, id, 2, g->nval, 0, k });
      }
      else if (cats_xml_is(&x, "tex2coord") && last && last->kind == 2) {
        if (!cats__room(s, (void **)&g->val, &g->cval, g->nval, 2, 4)) return;
        g->val[g->nval++] = (float)cats_xml_num(&x, "u", 0), g->val[g->nval++] = (float)cats_xml_num(&x, "v", 0);
        last->n++;
      }
    }
    else if (cats_xml_is(&x, "model") && file == g->root) {
      cats_xml_attr(&x, "unit", w, sizeof w);
      s->unit = !strcmp(w, "micron") ? 1e-6 : !strcmp(w, "centimeter") ? .01 : !strcmp(w, "inch") ? .0254 : !strcmp(w, "foot") ? .3048 : !strcmp(w, "meter") ? 1 : .001;
    }
    else if (cats_xml_is(&x, "object")) {
      cats_xml_attr(&x, "name", w, sizeof w);
      asked = 0, got = NULL;                                 /* the list may move */
      obj = id, opid = (int)cats_xml_num(&x, "pid", 0), opi = (int)cats_xml_num(&x, "pindex", 0);
      if ((mesh = cats_scene_mesh(s, w)) >= 0) CATS__RES({ file, id, 4, 0, 0, mesh });
    }
    else if (cats_xml_is(&x, "component") || (cats_xml_is(&x, "item") && file == g->root)) {
      int item = cats_xml_is(&x, "item");
      cats_3mf__part q = { file, item ? -1 : obj, cats_3mf__file(g, &x, file), (int)cats_xml_num(&x, "objectid", 0), {0} };
      cats_3mf__place(&x, q.m);
      if (!cats__room(s, (void **)&g->part, &g->cpart, g->npart, 1, sizeof q)) return;
      g->part[g->npart++] = q;
    }
  }
#undef CATS__RES
}
static inline void cats_3mf__stand(cats_3mf__in *g, int file, int id, int32_t parent, int deep)
{
  if (deep > 32) return;
  for (uint32_t i = 0; i < g->npart && g->s->nnode < 200000 && !g->s->err; i++) if (g->part[i].file == file && g->part[i].id == id) {
      const cats_3mf__res *r = cats_3mf__get(g, g->part[i].file2, g->part[i].id2);
      int32_t n;
      if (!r || r->kind != 4) continue;
      n = cats_scene_node(g->s, g->s->mesh[r->mat].name, parent, g->s->mesh[r->mat].nf ? r->mat : -1);
      if (n < 0) return;
      memcpy(g->s->node[n].m, g->part[i].m, sizeof g->part[i].m);
      cats_3mf__stand(g, g->part[i].file2, g->part[i].id2, n, deep + 1);
    }
}
static inline int cats_3mf_decode(const uint8_t *src, size_t n, const cats_scene_io *io, cats_scene *out)
{
  cats_3mf__in g;
  char name[512], root[512] = "3D/3dmodel.model";
  uint8_t *d;
  size_t z;
  int rc = CATS_OK;
  (void)io;
  if (!out) return CATS_ERR_ARG;
  cats_scene_init(out);
  if (!src || n < 22 || memcmp(src, "PK", 2)) return CATS_ERR_FORMAT;
  memset(&g, 0, sizeof g);
  g.s = out, g.root = -1;
  out->up = CATS_UP_Z, out->unit = .001;
  for (uint32_t i = 0; cats_3mf__entry(src, n, i, name, NULL, NULL); i++) {
    size_t l = strlen(name);
    if (cats_3mf__same(name, "_rels/.rels") && cats_3mf__entry(src, n, i, name, &d, &z) && d) {
      cats_xml x = { (const char *)d, (const char *)d + z, NULL, NULL, NULL, 0, NULL, NULL, 0, 0 };
      while (cats_xml_next(&x)) if (cats_xml_is(&x, "Relationship")) {
          cats_xml_attr(&x, "Type", name, sizeof name);
          if (strstr(name, "/3dmodel")) cats_xml_attr(&x, "Target", root, sizeof root);
        }
      free(d);
    }
    else if (l > 6 && cats_3mf__same(name + l - 6, ".model") && cats__room(out, (void **)&g.name, &g.cfile, g.nfile, 1, 512)) memcpy(g.name[g.nfile++], name, 512);
  }
  for (uint32_t i = 0; i < g.nfile; i++) if (cats_3mf__same(g.name[i], root)) g.root = (int)i;
  if (g.root < 0) g.root = g.nfile ? 0 : -1;
  if (g.root < 0) rc = CATS_ERR_FORMAT;
  for (uint32_t i = 0; rc == CATS_OK && cats_3mf__entry(src, n, i, name, NULL, NULL); i++) for (uint32_t k = 0; k < g.nfile; k++) if (!strcmp(name, g.name[k])) {
        if (!cats_3mf__entry(src, n, i, name, &d, &z) || !d) continue;
        cats_3mf__model(&g, (int)k, d, z, 0), cats_3mf__model(&g, (int)k, d, z, 1);
        free(d);
        break;
      }
  for (uint32_t i = 0; out->npicture && cats_3mf__entry(src, n, i, name, NULL, NULL); i++) for (uint32_t k = 0; k < out->npicture; k++) if (!out->picture[k].data && cats_3mf__same(name, out->picture[k].path) && cats_3mf__entry(src, n, i, name, &d, &z)) out->picture[k].data = d, out->picture[k].size = d ? z : 0;
  if (rc == CATS_OK) {
    cats_3mf__stand(&g, g.root, -1, -1, 0);
    if (!out->nnode) for (uint32_t i = 0; i < out->nmesh; i++) if (out->mesh[i].nf) cats_scene_node(out, out->mesh[i].name, -1, (int32_t)i);     /* nothing on the plate: show what there is */
  }
  free(g.name), free(g.res), free(g.part), free(g.val);
  return cats__finish(out, rc);
}

/* ---- writing ---- */
static inline int cats_3mf_encode(const cats_scene *in, const cats_scene_io *io, uint8_t **out, size_t *out_n)
{
  static const char ct[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"model\" ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/><Default Extension=\"png\" ContentType=\"image/png\"/><Default Extension=\"jpg\" ContentType=\"image/jpeg\"/></Types>";
  static const char rel[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Target=\"/3D/3dmodel.model\" Id=\"rel0\" Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/></Relationships>";
  cats_bytes b = { NULL, 0, 0, 0 }, z = { NULL, 0, 0, 0 }, dir = { NULL, 0, 0, 0 }, r = { NULL, 0, 0, 0 }, it = { NULL, 0, 0, 0 };
  double base[12];
  int id = 2, files = 3, *tex;
  char h[64], t[200];
  (void)io;
  if (!in || !out || !out_n) return CATS_ERR_ARG;
  if (!(tex = (int *)calloc((size_t)in->npicture + 1, sizeof *tex))) return CATS_ERR_NOMEM;
  cats_scene_basis(in, CATS_UP_Z, .001, base);
  cats_put_str(&b, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<model unit=\"millimeter\" xml:lang=\"en-US\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\" xmlns:m=\"http://schemas.microsoft.com/3dmanufacturing/material/2015/02\">\n<resources>\n");
  if (in->nmaterial) {
    cats_put_str(&b, "<basematerials id=\"1\">");
    for (uint32_t i = 0; i < in->nmaterial; i++) {
      const cats_material *m = &in->material[i];
      cats_put_str(&b, "<base name=\""), cats_put_xml(&b, *m->name ? m->name : "Material");
      snprintf(h, sizeof h, "\" displaycolor=\"#%02X%02X%02X%02X\"/>", cats__byte(cats_to_srgb(m->color[0])), cats__byte(cats_to_srgb(m->color[1])), cats__byte(cats_to_srgb(m->color[2])), cats__byte(m->color[3]));
      cats_put_str(&b, h);
    }
    cats_put_str(&b, "</basematerials>\n");
  }
  cats_put_str(&r, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
  for (uint32_t i = 0; i < in->npicture; i++) if (cats__picture_ext(&in->picture[i])) {
      const char *x = cats__picture_ext(&in->picture[i]);
      tex[i] = id++;
      snprintf(t, sizeof t, "<m:texture2d id=\"%d\" path=\"/3D/Textures/%d.%s\" contenttype=\"image/%s\"/>\n", tex[i], (int)i, x, *x == 'p' ? "png" : "jpeg");
      cats_put_str(&b, t);
      snprintf(t, sizeof t, "<Relationship Target=\"/3D/Textures/%d.%s\" Id=\"t%d\" Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dtexture\"/>", (int)i, x, (int)i);
      cats_put_str(&r, t);
    }
  cats_put_str(&r, "</Relationships>");
  for (uint32_t i = 0; i < in->nnode && !b.err; i++) if (cats__shown(in, i)) {
      const cats_mesh *m = &in->mesh[in->node[i].mesh];
      uint32_t *tri = (uint32_t *)malloc((size_t)cats_mesh_most(m) * 12), *cnt = (uint32_t *)calloc((size_t)in->nmaterial + 1, 4);
      int *grp = (int *)calloc((size_t)in->nmaterial + 1, sizeof(int)), turn, colors = 0;
      double w[12], p[3];
      if (!tri || !grp || !cnt) {
        free(tri), free(grp), free(cnt);
        b.err = CATS_ERR_NOMEM;
        break;
      }
      cats_scene_world(in, i, w);
      cats_mat_mul(base, w, w);
      turn = cats_mat_det(w) < 0;
      if (m->uv) for (uint32_t k = 0; k < in->nmaterial; k++) {
          int any = 0;
          if (in->material[k].picture < 0 || !tex[in->material[k].picture]) continue;
          for (uint32_t f = 0; f < m->nf; f++) if (m->mat[f] == (int32_t)k) for (uint32_t c = m->face[f]; c < m->face[f + 1]; c++) {
                if (!any) grp[k] = id++, any = 1, cats_put_str(&b, "<m:texture2dgroup id=\""), cats_put_int(&b, grp[k]), cats_put_str(&b, "\" texid=\""), cats_put_int(&b, tex[in->material[k].picture]), cats_put_str(&b, "\">");
                cats_put_str(&b, "<m:tex2coord u=\""), cats_put_num(&b, m->uv[c * (size_t)2], 6), cats_put_str(&b, "\" v=\""), cats_put_num(&b, m->uv[c * (size_t)2 + 1], 6), cats_put_str(&b, "\"/>");
              }
          if (any) cats_put_str(&b, "</m:texture2dgroup>\n");
        }
      if (m->color) {
        colors = id++;
        cats_put_str(&b, "<m:colorgroup id=\""), cats_put_int(&b, colors), cats_put_str(&b, "\">");
        for (size_t c = 0; c < m->nc; c++) {
          snprintf(h, sizeof h, "<m:color color=\"#%02X%02X%02X%02X\"/>", cats__byte(cats_to_srgb(m->color[c * 4])), cats__byte(cats_to_srgb(m->color[c * 4 + 1])), cats__byte(cats_to_srgb(m->color[c * 4 + 2])), cats__byte(m->color[c * 4 + 3]));
          cats_put_str(&b, h);
        }
        cats_put_str(&b, "</m:colorgroup>\n");
      }
      cats_put_str(&b, "<object id=\""), cats_put_int(&b, id), cats_put_str(&b, "\" type=\"model\"");
      if (m->mat[0] >= 0) cats_put_str(&b, " pid=\"1\" pindex=\""), cats_put_int(&b, m->mat[0]), cats_put_str(&b, "\"");
      else if (colors) cats_put_str(&b, " pid=\""), cats_put_int(&b, colors), cats_put_str(&b, "\" pindex=\"0\"");
      cats_put_str(&b, " name=\""), cats_put_xml(&b, *in->node[i].name ? in->node[i].name : m->name), cats_put_str(&b, "\"><mesh><vertices>\n");
      for (uint32_t k = 0; k < m->nv; k++) {
        cats_mat_pt(w, m->pos + (size_t)k * 3, p);
        for (int j = 0; j < 3; j++) cats_put_str(&b, j == 0 ? "<vertex x=\"" : j == 1 ? "\" y=\"" : "\" z=\""), cats_put_num(&b, p[j], 9);
        cats_put_str(&b, "\"/>\n");
      }
      cats_put_str(&b, "</vertices><triangles>\n");
      for (uint32_t f = 0; f < m->nf; f++) {
        int32_t mt = m->mat[f];
        int g = mt >= 0 ? grp[mt] : 0;
        for (uint32_t k = 0, nt = cats_mesh_tris(m, f, tri); k < nt; k++) {
          uint32_t *q = tri + k * 3;
          if (turn) {
            uint32_t x = q[0];
            q[0] = q[2], q[2] = x;
          }
          for (int j = 0; j < 3; j++) cats_put_str(&b, j == 0 ? "<triangle v1=\"" : j == 1 ? "\" v2=\"" : "\" v3=\""), cats_put_int(&b, m->corner[q[j]]);
          if (g || colors) {
            cats_put_str(&b, "\" pid=\""), cats_put_int(&b, g ? g : colors);
            for (int j = 0; j < 3; j++) cats_put_str(&b, j == 0 ? "\" p1=\"" : j == 1 ? "\" p2=\"" : "\" p3=\""), cats_put_int(&b, g ? cnt[mt] + q[j] - m->face[f] : q[j]);
          }
          else if (mt >= 0 && mt != m->mat[0]) cats_put_str(&b, "\" pid=\"1\" p1=\""), cats_put_int(&b, mt);
          cats_put_str(&b, "\"/>\n");
        }
        if (g) cnt[mt] += m->face[f + 1] - m->face[f];
      }
      cats_put_str(&b, "</triangles></mesh></object>\n");
      cats_put_str(&it, "<item objectid=\""), cats_put_int(&it, id++), cats_put_str(&it, "\"/>");
      free(tri), free(grp), free(cnt);
    }
  cats_put_str(&b, "</resources>\n<build>"), cats_put(&b, it.p ? (const char *)it.p : "", it.n), cats_put_str(&b, "</build>\n</model>\n");
  cats_3mf__add(&z, &dir, "[Content_Types].xml", ct, sizeof ct - 1, 0);
  cats_3mf__add(&z, &dir, "_rels/.rels", rel, sizeof rel - 1, 0);
  if (!b.err) cats_3mf__add(&z, &dir, "3D/3dmodel.model", b.p, b.n, 1);
  for (uint32_t i = 0; i < in->npicture; i++) if (tex[i]) {
      if (id >= 0 && !r.err) cats_3mf__add(&z, &dir, "3D/_rels/3dmodel.model.rels", r.p, r.n, 0), files++, id = -1;
      snprintf(t, sizeof t, "3D/Textures/%d.%s", (int)i, cats__picture_ext(&in->picture[i]));
      cats_3mf__add(&z, &dir, t, in->picture[i].data, in->picture[i].size, 0), files++;
    }
  {
    size_t at = z.n;
    if (dir.p) cats_put(&z, dir.p, dir.n);
    cats_put_u32(&z, 0x06054b50), cats_put_u32(&z, 0), cats_put_u16(&z, (unsigned)files), cats_put_u16(&z, (unsigned)files), cats_put_u32(&z, (uint32_t)dir.n), cats_put_u32(&z, (uint32_t)at), cats_put_u16(&z, 0);
  }
  if (b.err || it.err || r.err || dir.err) z.err = CATS_ERR_NOMEM;
  free(b.p), free(dir.p), free(r.p), free(it.p), free(tex);
  return cats__give(&z, out, out_n);
}

#ifdef __cplusplus
}
#endif
#endif
