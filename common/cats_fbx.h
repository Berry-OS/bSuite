/*
 * Copyright © 2026 Yuichiro Nakada / Project cats-codec
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * cats_fbx.h - FBX, in one header.  C99, needs nothing else.
 *
 * Basic usage:
 *	cats_scene s;
 *	if (cats_fbx_decode(data, size, &io, &s) == CATS_OK) {   // io may be NULL: then without textures in other files
 *		...                                              // see cats_stl.h for what to do with a scene
 *		uint8_t *out; size_t out_size;
 *		if (cats_fbx_encode(&s, NULL, &out, &out_size) == CATS_OK) cats_free(out);
 *		cats_scene_free(&s);
 *	}
 *
 * Reads binary and text files of the versions 6.x and 7.x: meshes with normals, UVs, colours and materials, nodes with
 * all their pivots, textures of the diffuse colour, also those inside of the file; not animations, skins (the mesh
 * stands as it was made), NURBS or cameras.  Writes binary 7.4 with Y up.
 */
#ifndef CATS_FBX_H
#define CATS_FBX_H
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

/* ---- the file: nodes in a row, 0 is "nothing" ---- */
typedef struct cats_fbx__prop { char type; const uint8_t *p; size_t n; double v; int64_t i; } cats_fbx__prop;      /* n(umber), S(tring), a(rray in a text), or the letter of a binary array */
typedef struct cats_fbx__node { const char *name; uint32_t name_n, prop, nprop, kid, last, next; } cats_fbx__node;
typedef struct cats_fbx__file {
  cats_scene *s;
  const uint8_t *src, *e;
  cats_fbx__node *node;
  cats_fbx__prop *prop;
  uint32_t nnode, cnode, nprop, cprop;
  int old;                                 /* 6.x: names instead of numbers */
} cats_fbx__file;
static inline uint32_t cats_fbx__add(cats_fbx__file *f, uint32_t parent, const char *name, size_t n)
{
  cats_fbx__node *q;
  uint32_t k = f->nnode;
  if (!cats__room(f->s, (void **)&f->node, &f->cnode, k, 1, sizeof *f->node)) return 0;
  q = &f->node[k];
  memset(q, 0, sizeof *q);
  q->name = name, q->name_n = (uint32_t)n, q->prop = f->nprop;
  if (f->node[parent].last) f->node[f->node[parent].last].next = k;
  else f->node[parent].kid = k;
  f->node[parent].last = k;
  return f->nnode++;
}
static inline int cats_fbx__add_prop(cats_fbx__file *f, uint32_t node, cats_fbx__prop q)
{
  if (!cats__room(f->s, (void **)&f->prop, &f->cprop, f->nprop, 1, sizeof q)) return 0;
  f->prop[f->nprop++] = q;
  f->node[node].nprop++;
  return 1;
}
static inline int cats_fbx__binary(cats_fbx__file *f, uint32_t parent, size_t at, size_t end, int wide, int deep)
{
  size_t head = wide ? 25 : 13, n = (size_t)(f->e - f->src);
  while (at + head <= end) {
    const uint8_t *p = f->src + at;
    uint64_t stop = wide ? cats__u64(p) : cats__u32(p), np = wide ? cats__u64(p + 8) : cats__u32(p + 4), pl = wide ? cats__u64(p + 16) : cats__u32(p + 8);
    uint32_t k;
    size_t q = at + head + p[head - 1];
    if (!stop) return 1;
    if (stop > n || stop <= at || q > stop || pl > stop - q || deep > 40) return 0;
    if (!(k = cats_fbx__add(f, parent, (const char *)p + head, p[head - 1]))) return 0;
    for (const uint8_t *r = f->src + q, *re = r + pl; np && r < re; np--) {
      cats_fbx__prop x = { 'n', NULL, 0, 0, 0 };
      char t = (char)*r++;
      size_t l = (size_t)(re - r), w = t == 'C' || t == 'B' ? 1 : t == 'Y' ? 2 : t == 'I' || t == 'F' ? 4 : t == 'D' || t == 'L' ? 8 : 0;
      if (w) {
        if (l < w) return 0;
        x.i = w == 1 ? r[0] : w == 2 ? (int16_t)cats__u16(r) : w == 4 ? (int32_t)cats__u32(r) : (int64_t)cats__u64(r);
        x.v = t == 'F' ? cats__f32(r) : t == 'D' ? cats__f64(r) : (double)x.i;
        if (t == 'F' || t == 'D') x.i = fabs(x.v) < 1e18 ? (int64_t)x.v : 0;
        r += w;
      }
      else if (t == 'S' || t == 'R') {
        if (l < 4 || (x.n = cats__u32(r)) > l - 4) return 0;
        x.type = 'S', x.p = r + 4;
        r += 4 + x.n;
      }
      else if (t && strchr("fdlibc", t)) {
        if (l < 12 || (x.n = cats__u32(r + 8)) > l - 12) {                     /* the length of a plain one may be missing */
          if (l < 12 || cats__u32(r + 4)) return 0;
          x.n = (size_t)cats__u32(r) * (t == 'd' || t == 'l' ? 8 : t == 'b' || t == 'c' ? 1 : 4);
          if (x.n > l - 12) return 0;
        }
        x.type = t, x.p = r;
        r += 12 + x.n;
        x.n += 12;
      }
      else return 0;
      if (!cats_fbx__add_prop(f, k, x)) return 0;
    }
    if (q + pl < stop && !cats_fbx__binary(f, k, q + (size_t)pl, (size_t)stop, wide, deep + 1)) return 0;
    at = (size_t)stop;
  }
  return 1;
}
static inline const uint8_t *cats_fbx__blank(const uint8_t *p, const uint8_t *e, int lines)
{
  for (; p < e; p++) {
    if (*p == ';') while (p < e && *p != '\n') p++;
    if (p >= e || !(*p == ' ' || *p == '\t' || *p == '\r' || (lines && *p == '\n'))) break;
  }
  return p;
}
static inline const uint8_t *cats_fbx__text(cats_fbx__file *f, uint32_t parent, const uint8_t *p, int deep)       /* behind the }, or NULL */
{
  const uint8_t *e = f->e;
  if (deep > 40) return NULL;
  for (;;) {
    const uint8_t *a = p = cats_fbx__blank(p, e, 1);
    uint32_t k;
    int more = 1;
    if (p >= e) return deep ? NULL : p;
    if (*p == '}') return p + 1;
    while (p < e && *p != ':' && *p != '\n' && *p != '{') p++;
    if (p >= e || *p != ':') return NULL;
    if (!(k = cats_fbx__add(f, parent, (const char *)a, (size_t)(p - a)))) return NULL;
    for (p++; more; ) {
      cats_fbx__prop x = { 'n', NULL, 0, 0, 0 };
      p = cats_fbx__blank(p, e, 0);
      more = 0;
      if (p >= e || *p == '\n' || *p == '{' || *p == '}') break;
      if (*p == '"') {
        const uint8_t *q = (const uint8_t *)memchr(p + 1, '"', (size_t)(e - p - 1));
        if (!q) return NULL;
        x.type = 'S', x.p = p + 1, x.n = (size_t)(q - p - 1);
        p = q + 1;
      }
      else if (*p == '*') {                                  /* *12 { a: 1,2,... } */
        const uint8_t *q = (const uint8_t *)memchr(p, '{', (size_t)(e - p)), *z;
        if (!q || !(z = (const uint8_t *)memchr(q, '}', (size_t)(e - q)))) return NULL;
        while (q < z && *q != ':') q++;
        x.type = 'a', x.p = q < z ? q + 1 : z, x.n = (size_t)(z - x.p);
        p = z + 1;
      }
      else {
        const char *q = cats_number((const char *)p, (const char *)e, &x.v);
        const uint8_t *w = p;
        if (q && *p != 'I' && *p != 'N' && *p != 'i' && *p != 'n') p = (const uint8_t *)q, cats_integer((const char *)w, (const char *)e, &x.i);
        else {                                               /* a word: T, Y, Shading */
          while (p < e && *p != ',' && *p != '\n' && *p != '{' && *p != ' ' && *p != '\r') p++;
          x.type = 'S', x.p = w, x.n = (size_t)(p - w);
          if (p == w) return NULL;
        }
      }
      if (!cats_fbx__add_prop(f, k, x)) return NULL;
      p = cats_fbx__blank(p, e, 0);
      if (p < e && *p == ',') p = cats_fbx__blank(p + 1, e, 1), more = 1;
      else if (p < e && *p == '\n') {                        /* long lists go on with a comma in the next line */
        const uint8_t *q = cats_fbx__blank(p, e, 1);
        if (q < e && *q == ',') p = q + 1, more = 1;
      }
    }
    if (p < e && *p == '{' && !(p = cats_fbx__text(f, k, p + 1, deep + 1))) return NULL;
  }
}
static inline int cats_fbx__is(const cats_fbx__file *f, uint32_t k, const char *w)
{
  return f->node[k].name_n == strlen(w) && !memcmp(f->node[k].name, w, f->node[k].name_n);
}
static inline uint32_t cats_fbx__get(const cats_fbx__file *f, uint32_t k, const char *w)
{
  if (k) for (k = f->node[k].kid; k; k = f->node[k].next) if (cats_fbx__is(f, k, w)) return k;
  return 0;
}
static inline const cats_fbx__prop *cats_fbx__p(const cats_fbx__file *f, uint32_t k, uint32_t i)
{
  return k && i < f->node[k].nprop ? &f->prop[f->node[k].prop + i] : NULL;
}
static inline int cats_fbx__eq(const cats_fbx__prop *p, const char *w)
{
  return p && p->type == 'S' && p->n == strlen(w) && !memcmp(p->p, w, p->n);
}
static inline double *cats_fbx__list(const cats_fbx__file *f, uint32_t k, uint32_t *n)      /* all numbers of a node; malloc'd or NULL */
{
  const cats_fbx__prop *p = cats_fbx__p(f, k, 0);
  double *o = NULL;
  *n = 0;
  if (!p) return NULL;
  if (p->type == 'a') {
    const char *q = (const char *)p->p, *e = q + p->n;
    uint32_t cap = 0;
    double v;
    while (q && q < e && (q = cats_number(q, e, &v))) {
      if (!cats__room(f->s, (void **)&o, &cap, *n, 1, 8)) break;
      o[(*n)++] = v;
      while (q < e && (*q == ',' || *q == ' ' || *q == '\n' || *q == '\r' || *q == '\t')) q++;
    }
  }
  else if (p->type == 'n') {
    if (!(o = (double *)malloc((size_t)f->node[k].nprop * 8))) f->s->err = CATS_ERR_NOMEM;
    else for (; *n < f->node[k].nprop; ++*n) o[*n] = p[*n].v;
  }
  else if (p->type != 'S') {
    size_t w = p->type == 'd' || p->type == 'l' ? 8 : p->type == 'b' || p->type == 'c' ? 1 : 4, len = p->n - 12;
    uint32_t cnt = cats__u32(p->p);
    const uint8_t *q = p->p + 12;
    uint8_t *t = NULL;
    if (cats__u32(p->p + 4)) q = t = cats_inflate(q, len, 1, cnt * w, cnt * w, &len);
    if (q && len / w < cnt) cnt = (uint32_t)(len / w);
    if (q && (o = (double *)malloc((size_t)cnt * 8 + 8))) for (; *n < cnt; ++*n, q += w) o[*n] = p->type == 'd' ? cats__f64(q) : p->type == 'f' ? cats__f32(q) : p->type == 'l' ? (double)(int64_t)cats__u64(q) : w == 1 ? *q : (int32_t)cats__u32(q);
    free(t);
  }
  return o;
}
/* a value among the properties of an object; 0 when it is not there */
static inline int cats_fbx__value(const cats_fbx__file *f, uint32_t k, const char *key, double *v, uint32_t n)
{
  uint32_t l = cats_fbx__get(f, k, "Properties70"), at = 4;
  if (!l) l = cats_fbx__get(f, k, "Properties60"), at = 3;
  if (l) for (l = f->node[l].kid; l; l = f->node[l].next) if (cats_fbx__eq(cats_fbx__p(f, l, 0), key)) {
        const cats_fbx__prop *p = cats_fbx__p(f, l, at + n - 1);
        if (!p) return 0;
        for (uint32_t i = 0; i < n; i++) {
          p = cats_fbx__p(f, l, at + i);
          if (p->type != 'n') return 0;
          v[i] = p->v;
        }
        return 1;
      }
  return 0;
}
static inline int64_t cats_fbx__id(const cats_fbx__prop *p)
{
  uint64_t h = 1469598103934665603u;
  if (!p) return 0;
  if (p->type == 'n') return p->i;
  for (size_t i = 0; i < p->n; i++) h = (h ^ p->p[i]) * 1099511628211u;
  return p->n == 12 && !memcmp(p->p, "Model::Scene", 12) ? 0 : (int64_t)h;
}
static inline void cats_fbx__name(const cats_fbx__file *f, uint32_t k, char o[64])      /* "Cube\0\1Model" or "Model::Cube" */
{
  const cats_fbx__prop *p = cats_fbx__p(f, k, f->old ? 0 : 1);
  const char *a, *b, *q;
  *o = 0;
  if (!p || p->type != 'S') return;
  a = (const char *)p->p, b = a + p->n;
  if ((q = (const char *)memchr(a, 0, p->n))) b = q;
  else if ((q = cats__find(a, b, "::"))) a = q + 2;
  cats__name(o, 64, a, (size_t)(b - a));
}
static inline void cats_fbx__path(const cats_fbx__file *f, uint32_t k, char o[512])
{
  static const char *const w[] = { "RelativeFilename", "FileName", "Filename" };
  *o = 0;
  for (int i = 0; i < 3 && !*o; i++) {
    const cats_fbx__prop *p = cats_fbx__p(f, cats_fbx__get(f, k, w[i]), 0);
    if (p && p->type == 'S') cats__name(o, 512, (const char *)p->p, p->n);
  }
}

/* ---- reading ---- */
typedef struct cats_fbx__obj { int64_t id; uint32_t node; int32_t to; char kind; } cats_fbx__obj;        /* M(odel), G(eometry), m(aterial), T(exture), V(ideo) */
typedef struct cats_fbx__link { int32_t a, b; uint32_t node; } cats_fbx__link;                           /* a belongs to b; -1: the scene */
static inline int cats_fbx__cmp(const void *a, const void *b)
{
  const cats_fbx__obj *x = (const cats_fbx__obj *)a, *y = (const cats_fbx__obj *)b;
  return x->id < y->id ? -1 : x->id > y->id ? 1 : x->node < y->node ? -1 : x->node > y->node;
}
static inline int32_t cats_fbx__find(const cats_fbx__obj *o, uint32_t n, int64_t id)
{
  uint32_t a = 0, b = n;
  while (a < b) {
    uint32_t m = a + (b - a) / 2;
    if (o[m].id < id) a = m + 1;
    else b = m;
  }
  return a < n && o[a].id == id ? (int32_t)a : -1;
}
static inline void cats_fbx__turn(const double deg[3], int order, double m[12])
{
  static const char o[6][4] = { "012", "021", "120", "102", "201", "210" };
  cats_mat_id(m);
  for (int i = 0; i < 3; i++) {                              /* the first letter turns first */
    int ax = o[order < 0 || order > 5 ? 0 : order][i] - '0', a = (ax + 1) % 3, b = (ax + 2) % 3;
    double r[12], w = deg[ax] * 3.14159265358979323846 / 180, c = cos(w), s = sin(w);
    if (deg[ax] == 0) continue;
    if (fmod(deg[ax], 90) == 0) c = round(c), s = round(s);
    cats_mat_id(r);
    r[a * 4 + a] = r[b * 4 + b] = c, r[a * 4 + b] = -s, r[b * 4 + a] = s;
    cats_mat_mul(r, m, m);
  }
}
static inline void cats_fbx__shift(double m[12], const double v[3], double k)      /* m times a move */
{
  double t[12];
  cats_mat_id(t);
  for (int i = 0; i < 3; i++) t[i * 4 + 3] = v[i] * k;
  cats_mat_mul(m, t, m);
}
static inline void cats_fbx__local(const cats_fbx__file *f, uint32_t k, double m[12], double geo[12], int *has_geo)
{
  double t[3] = {0}, r[3] = {0}, s[3] = { 1, 1, 1 }, ro[3] = {0}, rp[3] = {0}, pre[3] = {0}, post[3] = {0}, so[3] = {0}, sp[3] = {0}, gt[3] = {0}, gr[3] = {0}, gs[3] = { 1, 1, 1 }, ord = 0, x[12];
  cats_fbx__value(f, k, "Lcl Translation", t, 3), cats_fbx__value(f, k, "Lcl Rotation", r, 3), cats_fbx__value(f, k, "Lcl Scaling", s, 3);
  cats_fbx__value(f, k, "RotationOffset", ro, 3), cats_fbx__value(f, k, "RotationPivot", rp, 3), cats_fbx__value(f, k, "PreRotation", pre, 3), cats_fbx__value(f, k, "PostRotation", post, 3);
  cats_fbx__value(f, k, "ScalingOffset", so, 3), cats_fbx__value(f, k, "ScalingPivot", sp, 3), cats_fbx__value(f, k, "RotationOrder", &ord, 1);
  *has_geo = cats_fbx__value(f, k, "GeometricTranslation", gt, 3) + cats_fbx__value(f, k, "GeometricRotation", gr, 3) + cats_fbx__value(f, k, "GeometricScaling", gs, 3);
  cats_mat_id(m);
  cats_fbx__shift(m, t, 1), cats_fbx__shift(m, ro, 1), cats_fbx__shift(m, rp, 1);
  cats_fbx__turn(pre, 0, x), cats_mat_mul(m, x, m);
  cats_fbx__turn(r, (int)ord, x), cats_mat_mul(m, x, m);
  cats_fbx__turn(post, 0, x), cats_mat_inv(x, x), cats_mat_mul(m, x, m);
  cats_fbx__shift(m, rp, -1), cats_fbx__shift(m, so, 1), cats_fbx__shift(m, sp, 1);
  cats_mat_id(x), x[0] = s[0], x[5] = s[1], x[10] = s[2], cats_mat_mul(m, x, m);
  cats_fbx__shift(m, sp, -1);
  cats_mat_id(geo), cats_fbx__shift(geo, gt, 1);
  cats_fbx__turn(gr, 0, x), cats_mat_mul(geo, x, geo);
  cats_mat_id(x), x[0] = gs[0], x[5] = gs[1], x[10] = gs[2], cats_mat_mul(geo, x, geo);
  if (*has_geo) {
    cats_mat_id(x);
    *has_geo = memcmp(x, geo, sizeof x) != 0;
  }
}
typedef struct cats_fbx__layer { double *v; double *ix; uint32_t n, ni; int by; } cats_fbx__layer;       /* by: 0 corner, 1 vertex, 2 face, 3 one for all */
static inline cats_fbx__layer cats_fbx__layer_get(const cats_fbx__file *f, uint32_t geo, const char *kind, const char *val, const char *idx)
{
  cats_fbx__layer l = { NULL, NULL, 0, 0, 0 };
  uint32_t k = cats_fbx__get(f, geo, kind);
  const cats_fbx__prop *p = cats_fbx__p(f, cats_fbx__get(f, k, "MappingInformationType"), 0);
  if (!k) return l;
  l.by = cats_fbx__eq(p, "ByVertice") || cats_fbx__eq(p, "ByVertex") ? 1 : cats_fbx__eq(p, "ByPolygon") ? 2 : cats_fbx__eq(p, "AllSame") ? 3 : cats_fbx__eq(p, "ByEdge") ? 4 : 0;
  l.v = cats_fbx__list(f, cats_fbx__get(f, k, val), &l.n);
  if (idx && l.v && !cats_fbx__eq(cats_fbx__p(f, cats_fbx__get(f, k, "ReferenceInformationType"), 0), "Direct")) l.ix = cats_fbx__list(f, cats_fbx__get(f, k, idx), &l.ni);
  return l;
}
static inline const double *cats_fbx__at(const cats_fbx__layer *l, uint32_t corner, uint32_t vert, uint32_t face, uint32_t w)
{
  double i = l->by == 0 ? corner : l->by == 1 ? vert : l->by == 2 ? face : 0;
  if (!l->v || l->by == 4) return NULL;
  if (l->ix) {
    if (i >= l->ni) return NULL;
    i = l->ix[(uint32_t)i];
  }
  return i >= 0 && (i + 1) * w <= l->n ? l->v + (size_t)i * w : NULL;
}
static inline int32_t cats_fbx__mesh(const cats_fbx__file *f, uint32_t geo, const char *name, const int32_t *mats, uint32_t nmats)
{
  cats_scene *s = f->s;
  uint32_t nv, ni, a = 0, face = 0, ci = 0, *idx = NULL, *at = NULL, c2 = 0;
  double *v = cats_fbx__list(f, cats_fbx__get(f, geo, "Vertices"), &nv), *p = cats_fbx__list(f, cats_fbx__get(f, geo, "PolygonVertexIndex"), &ni);
  cats_fbx__layer nr = cats_fbx__layer_get(f, geo, "LayerElementNormal", "Normals", "NormalsIndex"), uv = cats_fbx__layer_get(f, geo, "LayerElementUV", "UV", "UVIndex"), co = cats_fbx__layer_get(f, geo, "LayerElementColor", "Colors", "ColorIndex"), sm = cats_fbx__layer_get(f, geo, "LayerElementSmoothing", "Smoothing", NULL), mt = cats_fbx__layer_get(f, geo, "LayerElementMaterial", "Materials", NULL);
  int32_t mesh = v && p ? cats_scene_mesh(s, name) : -1;
  if (mesh >= 0) {
    for (uint32_t i = 0; i + 2 < nv; i += 3) cats_mesh_vertex(s, mesh, v[i], v[i + 1], v[i + 2]);
    if (nr.v) cats_mesh_attr(s, mesh, CATS_NORMAL);
    if (uv.v) cats_mesh_attr(s, mesh, CATS_UV);
    if (co.v) cats_mesh_attr(s, mesh, CATS_COLOR);
    for (uint32_t i = 0; i < ni && !s->err; i++) {
      const double *q;
      uint32_t n = i + 1 - a, m;
      int64_t c;
      if (p[i] >= 0) continue;                               /* the last corner is written as ~v */
      if (!cats__room(s, (void **)&idx, &ci, 0, n, 4) || !cats__room(s, (void **)&at, &c2, 0, n, 4)) break;
      for (uint32_t k = 0; k < n; k++) {
        double x = k == n - 1 ? -p[a + k] - 1 : p[a + k];
        idx[k] = x < 4e9 ? (uint32_t)x : UINT32_MAX;
      }
      q = cats_fbx__at(&mt, a, 0, face, 1);
      m = q && *q >= 0 && *q < nmats ? (uint32_t)*q : 0;
      if ((c = cats_mesh_face_at(s, mesh, n, idx, nmats ? mats[m] : -1, 0, at)) >= 0) {
        cats_mesh *o = &s->mesh[mesh];
        for (uint32_t k = 0; k < o->nc - (uint32_t)c; k++) {
          size_t to = (size_t)c + k;
          uint32_t from = a + at[k], vx = o->corner[to];
          if ((q = cats_fbx__at(&nr, from, vx, face, 3))) for (int z = 0; z < 3; z++) o->normal[to * 3 + (size_t)z] = (float)q[z];
          if ((q = cats_fbx__at(&uv, from, vx, face, 2))) for (int z = 0; z < 2; z++) o->uv[to * 2 + (size_t)z] = (float)q[z];
          if ((q = cats_fbx__at(&co, from, vx, face, 4))) for (int z = 0; z < 4; z++) o->color[to * 4 + (size_t)z] = z < 3 ? cats_to_linear((float)q[z]) : (float)q[z];
        }
        if (sm.by == 2 && (q = cats_fbx__at(&sm, a, 0, face, 1))) o->smooth[o->nf - 1] = *q != 0;
        else if (nr.v) {
          double fn[3], l;
          cats_mesh_face_normal(o, o->nf - 1, fn);
          l = sqrt(fn[0] * fn[0] + fn[1] * fn[1] + fn[2] * fn[2]);
          for (size_t y = (size_t)c; y < o->nc; y++) if (fn[0] * o->normal[y * 3] + fn[1] * o->normal[y * 3 + 1] + fn[2] * o->normal[y * 3 + 2] < .9998 * l) o->smooth[o->nf - 1] = 1;
        }
      }
      a = i + 1, face++;
    }
  }
  free(v), free(p), free(idx), free(at);
  free(nr.v), free(nr.ix), free(uv.v), free(uv.ix), free(co.v), free(co.ix), free(sm.v), free(mt.v);
  return mesh;
}
static inline void cats_fbx__material(const cats_fbx__file *f, uint32_t k, cats_material *m)
{
  double c[3], v;
  if (cats_fbx__value(f, k, "DiffuseColor", c, 3) || cats_fbx__value(f, k, "Diffuse", c, 3)) for (int i = 0; i < 3; i++) m->color[i] = (float)c[i];
  if (cats_fbx__value(f, k, "DiffuseFactor", &v, 1) && v > 0 && v < 1) for (int i = 0; i < 3; i++) m->color[i] *= (float)v;
  if (cats_fbx__value(f, k, "EmissiveColor", c, 3) || cats_fbx__value(f, k, "Emissive", c, 3)) {
    if (!cats_fbx__value(f, k, "EmissiveFactor", &v, 1)) v = 1;
    for (int i = 0; i < 3; i++) m->emission[i] = (float)(c[i] * v);
  }
  if (cats_fbx__value(f, k, "Opacity", &v, 1)) m->color[3] = (float)v;
  else if (cats_fbx__value(f, k, "TransparencyFactor", &v, 1)) m->color[3] = v >= 0 && v < 1 ? (float)(1 - v) : 1;   /* 1 is what programs write that do not know better */
  if (cats_fbx__value(f, k, "Shininess", &v, 1) || cats_fbx__value(f, k, "ShininessExponent", &v, 1)) m->roughness = (float)fmin(fmax(1 - sqrt(fmax(v, 0)) / 10, 0), 1);
  if (cats_fbx__value(f, k, "ReflectionFactor", &v, 1)) m->metallic = (float)fmin(fmax(v, 0), 1);
}
static inline int cats_fbx_decode(const uint8_t *src, size_t n, const cats_scene_io *io, cats_scene *out)
{
  cats_fbx__file f;
  cats_fbx__obj *o = NULL;
  cats_fbx__link *l = NULL;
  uint32_t no = 0, co = 0, nl = 0, cl = 0, top = 0, gs = 0, objects = 0, conn = 0, ver = 0;
  double v = 0;
  int rc = CATS_OK;
  if (!out) return CATS_ERR_ARG;
  cats_scene_init(out);
  if (!src || n < 30) return CATS_ERR_FORMAT;
  memset(&f, 0, sizeof f);
  f.s = out, f.src = src, f.e = src + n;
  if (!cats__room(out, (void **)&f.node, &f.cnode, 0, 1, sizeof *f.node)) return CATS_ERR_NOMEM;
  memset(f.node, 0, sizeof *f.node);
  f.nnode = 1;
  if (!memcmp(src, "Kaydara FBX Binary  ", 20)) {
    ver = cats__u32(src + 23);
    if (!cats_fbx__binary(&f, 0, 27, n, ver >= 7500, 0)) rc = CATS_ERR_DECODE;
  }
  else if (cats__find((const char *)src, (const char *)src + (n < 4000 ? n : 4000), "FBXHeaderExtension")) {
    if (!cats_fbx__text(&f, 0, src, 0)) rc = CATS_ERR_DECODE;
  }
  else rc = CATS_ERR_FORMAT;
  if (f.node[0].kid && rc == CATS_ERR_DECODE) rc = CATS_OK;                    /* cut off: what there is */
  for (top = f.node[0].kid; top; top = f.node[top].next) {
    if (cats_fbx__is(&f, top, "FBXHeaderExtension")) {
      const cats_fbx__prop *p = cats_fbx__p(&f, cats_fbx__get(&f, top, "FBXVersion"), 0);
      if (p) ver = (uint32_t)p->i;
    }
    else if (cats_fbx__is(&f, top, "GlobalSettings")) gs = top;
    else if (cats_fbx__is(&f, top, "Objects")) objects = top;
    else if (cats_fbx__is(&f, top, "Connections")) conn = top;
  }
  f.old = ver < 7000;
  if (!gs) gs = cats_fbx__get(&f, objects, "GlobalSettings");
  out->up = cats_fbx__value(&f, gs, "UpAxis", &v, 1) && v == 2 ? CATS_UP_Z : CATS_UP_Y;
  out->unit = cats_fbx__value(&f, gs, "UnitScaleFactor", &v, 1) && v > 0 ? v / 100 : .01;
  if (rc == CATS_OK && objects) for (uint32_t k = f.node[objects].kid; k; k = f.node[k].next) {
      static const char *const w[] = { "Model", "Geometry", "Material", "Texture", "Video" };
      for (int i = 0; i < 5; i++) if (cats_fbx__is(&f, k, w[i]) && cats__room(out, (void **)&o, &co, no, 2, sizeof *o)) {
          cats_fbx__obj q = { cats_fbx__id(cats_fbx__p(&f, k, 0)), k, -1, "MGmTV"[i] };
          if (!i && f.node[k].nprop > 2 && (cats_fbx__eq(&f.prop[f.node[k].prop + 2], "Line") || cats_fbx__eq(&f.prop[f.node[k].prop + 2], "NurbsCurve"))) out->skipped++;
          o[no++] = q;
        }
    }
  if (no) qsort(o, no, sizeof *o, cats_fbx__cmp);
  if (conn) for (uint32_t k = f.node[conn].kid; k; k = f.node[k].next) if (cats__room(out, (void **)&l, &cl, nl, 1, sizeof *l)) {
        cats_fbx__link q = { cats_fbx__find(o, no, cats_fbx__id(cats_fbx__p(&f, k, 1))), cats_fbx__find(o, no, cats_fbx__id(cats_fbx__p(&f, k, 2))), k };
        if (q.a >= 0) l[nl++] = q;
      }
  for (uint32_t i = 0; i < no && !out->err; i++) if (o[i].kind == 'm') {
      char name[64];
      cats_fbx__name(&f, o[i].node, name);
      if ((o[i].to = cats_scene_material(out, name)) >= 0) cats_fbx__material(&f, o[i].node, &out->material[o[i].to]);
    }
    else if (o[i].kind == 'M') {
      char name[64];
      cats_fbx__name(&f, o[i].node, name);
      o[i].to = cats_scene_node(out, name, -1, -1);
    }
  for (uint32_t i = 0; i < nl && !out->err; i++) {           /* textures: first their pictures, then who wears them */
    const cats_fbx__obj *a = &o[l[i].a], *b = l[i].b >= 0 ? &o[l[i].b] : NULL;
    if (a->kind == 'V' && b && b->kind == 'T' && b->to < 0) {
      const cats_fbx__prop *p = cats_fbx__p(&f, cats_fbx__get(&f, a->node, "Content"), 0);
      char path[512];
      uint8_t *d;
      cats_fbx__path(&f, a->node, path);
      if (p && p->type == 'S' && p->n > 16 && (d = (uint8_t *)malloc(p->n))) {
        const char *q = path;
        for (const char *z = path; *z; z++) if (*z == '/' || *z == '\\') q = z + 1;
        memcpy(d, p->p, p->n);
        o[l[i].b].to = cats_scene_picture(out, q, path, d, p->n);
      }
    }
  }
  for (uint32_t i = 0; i < nl && !out->err; i++) {
    cats_fbx__obj *a = &o[l[i].a], *b = l[i].b >= 0 ? &o[l[i].b] : NULL;
    const cats_fbx__prop *p = cats_fbx__p(&f, l[i].node, 3);
    if (a->kind != 'T' || !b || b->kind != 'm' || b->to < 0 || (p && !cats_fbx__eq(p, "DiffuseColor") && !cats_fbx__eq(p, "Maya|baseColor") && !cats_fbx__eq(p, "3dsMax|Parameters|base_color_map"))) continue;
    if (a->to < 0) {
      char path[512];
      cats_fbx__path(&f, a->node, path);
      a->to = cats_scene_picture_file(out, io, path);
    }
    if (a->to >= 0) {
      cats_material *m = &out->material[b->to];              /* it is there instead of the colour */
      m->picture = a->to, m->color[0] = m->color[1] = m->color[2] = 1;
    }
  }
  {
    uint32_t *start = (uint32_t *)calloc((size_t)no + 2, 4), *list = (uint32_t *)malloc(((size_t)nl + 1) * 4);
    struct cats_fbx__made { uint32_t geo, at, n; int32_t mesh; } *made = NULL;
    int32_t *mats = NULL;
    uint32_t nmade = 0, cmade = 0, nmats = 0, cmats = 0;
    if (!start || !list) out->err = CATS_ERR_NOMEM;
    else {                                                   /* what hangs on each object, in the order of the file */
      for (uint32_t i = 0; i < nl; i++) if (l[i].b >= 0) start[l[i].b + 2]++;
      for (uint32_t i = 2; i < no + 2; i++) start[i] += start[i - 1];
      for (uint32_t i = 0; i < nl; i++) if (l[i].b >= 0) list[start[l[i].b + 1]++] = i;
    }
    for (uint32_t i = 0; i < no && !out->err; i++) if (o[i].kind == 'M' && o[i].to >= 0) {
        uint32_t geo = f.old && cats_fbx__get(&f, o[i].node, "Vertices") ? o[i].node : 0, at = nmats, same = 0;
        int32_t x = o[i].to, mesh = -1;
        double m[12], g[12];
        char name[64];
        int has;
        cats_fbx__local(&f, o[i].node, m, g, &has);
        memcpy(out->node[x].m, m, sizeof m);
        if (cats_fbx__value(&f, o[i].node, "Visibility", &v, 1) && v == 0) out->node[x].hidden = 1;
        for (uint32_t k = start[i]; k < start[i + 1]; k++) {
          const cats_fbx__obj *a = &o[l[list[k]].a];
          if (a->kind == 'M' && a->to >= 0 && a->to != x) out->node[a->to].parent = x;
          else if (a->kind == 'G' && !geo && cats_fbx__get(&f, a->node, "PolygonVertexIndex")) geo = a->node;
          else if (a->kind == 'm' && cats__room(out, (void **)&mats, &cmats, nmats, 1, 4)) mats[nmats++] = a->to;
        }
        if (!geo) {
          nmats = at;
          continue;
        }
        for (same = 0; same < nmade; same++) if (made[same].geo == geo && made[same].n == nmats - at && (nmats == at || !memcmp(mats + made[same].at, mats + at, (size_t)(nmats - at) * 4))) break;
        if (same < nmade) mesh = made[same].mesh, nmats = at;
        else {
          cats_fbx__name(&f, geo, name);
          if (!*name) memcpy(name, out->node[x].name, 64);
          mesh = cats_fbx__mesh(&f, geo, name, mats ? mats + at : NULL, nmats - at);
          if (cats__room(out, (void **)&made, &cmade, nmade, 1, sizeof *made)) made[nmade].geo = geo, made[nmade].at = at, made[nmade].n = nmats - at, made[nmade++].mesh = mesh;
        }
        if (has && mesh >= 0) {                              /* moved for itself, without its children */
          memcpy(name, out->node[x].name, 64);
          int32_t y = cats_scene_node(out, name, x, mesh);
          if (y >= 0) memcpy(out->node[y].m, g, sizeof g), out->node[y].hidden = out->node[x].hidden;
        }
        else out->node[x].mesh = mesh;
      }
    free(start), free(list), free(made), free(mats);
  }
  free(o), free(l), free(f.node), free(f.prop);
  return cats__finish(out, rc);
}

/* ---- writing ---- */
typedef struct cats_fbx__out { cats_bytes b; size_t at[16]; uint32_t np[16]; int kids[16], deep; } cats_fbx__out;
static inline void cats_fbx__patch(cats_fbx__out *o, size_t at, uint64_t v)
{
  if (v > 0xFFFFFFFFu) o->b.err = CATS_ERR_ENCODE;
  if (!o->b.err) for (int i = 0; i < 4; i++) o->b.p[at + (size_t)i] = (uint8_t)(v >> 8 * i);
}
static inline void cats_fbx__props_end(cats_fbx__out *o)     /* before the first child, or at the end */
{
  int d = o->deep;
  if (!d || o->kids[d]) return;
  o->kids[d] = 1;
  cats_fbx__patch(o, o->at[d] + 4, o->np[d]);
  cats_fbx__patch(o, o->at[d] + 8, o->b.n - o->at[d] - 13 - (o->b.err ? 0 : o->b.p[o->at[d] + 12]));
}
static inline void cats_fbx__open(cats_fbx__out *o, const char *name)
{
  cats_fbx__props_end(o);
  o->deep++;
  o->at[o->deep] = o->b.n, o->np[o->deep] = 0, o->kids[o->deep] = 0;
  cats_put(&o->b, NULL, 12), cats_put_u8(&o->b, (unsigned)strlen(name)), cats_put_str(&o->b, name);
}
static inline void cats_fbx__close(cats_fbx__out *o)
{
  int d = o->deep, kids = o->kids[d];
  cats_fbx__props_end(o);
  if (kids || !o->np[d]) cats_put(&o->b, NULL, 13);
  cats_fbx__patch(o, o->at[d], o->b.n);
  o->deep--;
}
static inline void cats_fbx__s(cats_fbx__out *o, const char *s) { o->np[o->deep]++, cats_put_u8(&o->b, 'S'), cats_put_u32(&o->b, (uint32_t)strlen(s)), cats_put_str(&o->b, s); }
static inline void cats_fbx__i(cats_fbx__out *o, int32_t v) { o->np[o->deep]++, cats_put_u8(&o->b, 'I'), cats_put_u32(&o->b, (uint32_t)v); }
static inline void cats_fbx__l(cats_fbx__out *o, int64_t v) { o->np[o->deep]++, cats_put_u8(&o->b, 'L'), cats_put_u64(&o->b, (uint64_t)v); }
static inline void cats_fbx__d(cats_fbx__out *o, double v) { o->np[o->deep]++, cats_put_u8(&o->b, 'D'), cats_put_f64(&o->b, v); }
static inline void cats_fbx__arr(cats_fbx__out *o, char type, uint32_t n) { o->np[o->deep]++, cats_put_u8(&o->b, (unsigned char)type), cats_put_u32(&o->b, n), cats_put_u32(&o->b, 0), cats_put_u32(&o->b, n * (type == 'd' ? 8u : 4u)); }
static inline void cats_fbx__obj_open(cats_fbx__out *o, const char *kind, int64_t id, const char *name, const char *cls, const char *sub)
{
  uint32_t n = (uint32_t)strlen(name), c = (uint32_t)strlen(cls);
  cats_fbx__open(o, kind), cats_fbx__l(o, id);
  o->np[o->deep]++, cats_put_u8(&o->b, 'S'), cats_put_u32(&o->b, n + 2 + c), cats_put(&o->b, name, n), cats_put(&o->b, "\0\1", 2), cats_put(&o->b, cls, c);
  cats_fbx__s(o, sub);
}
static inline void cats_fbx__one_s(cats_fbx__out *o, const char *k, const char *v) { cats_fbx__open(o, k), cats_fbx__s(o, v), cats_fbx__close(o); }
static inline void cats_fbx__one_i(cats_fbx__out *o, const char *k, int32_t v) { cats_fbx__open(o, k), cats_fbx__i(o, v), cats_fbx__close(o); }
static inline void cats_fbx__p70(cats_fbx__out *o, const char *key, const char *t1, const char *t2, const char *fl, const double *v, int n, int whole)
{
  cats_fbx__open(o, "P"), cats_fbx__s(o, key), cats_fbx__s(o, t1), cats_fbx__s(o, t2), cats_fbx__s(o, fl);
  for (int i = 0; i < n; i++) if (whole) cats_fbx__i(o, (int32_t)v[i]);
    else cats_fbx__d(o, v[i]);
  cats_fbx__close(o);
}
static inline void cats_fbx__layer_open(cats_fbx__out *o, const char *kind, const char *by, const char *ref)
{
  cats_fbx__open(o, kind), cats_fbx__i(o, 0);
  cats_fbx__one_i(o, "Version", 101), cats_fbx__one_s(o, "Name", ""), cats_fbx__one_s(o, "MappingInformationType", by), cats_fbx__one_s(o, "ReferenceInformationType", ref);
}
static inline void cats_fbx__geometry(cats_fbx__out *o, const cats_mesh *m, int64_t id, const double base[12], const double inv[12], const int32_t *slot)
{
  static const char *const la[] = { "LayerElementNormal", "LayerElementUV", "LayerElementColor", "LayerElementSmoothing", "LayerElementMaterial" };
  double p[3];
  cats_fbx__obj_open(o, "Geometry", id, m->name, "Geometry", "Mesh");
  cats_fbx__one_i(o, "GeometryVersion", 124);
  cats_fbx__open(o, "Vertices"), cats_fbx__arr(o, 'd', m->nv * 3);
  for (uint32_t i = 0; i < m->nv; i++) {
    cats_mat_pt(base, m->pos + (size_t)i * 3, p);
    for (int k = 0; k < 3; k++) cats_put_f64(&o->b, p[k]);
  }
  cats_fbx__close(o);
  cats_fbx__open(o, "PolygonVertexIndex"), cats_fbx__arr(o, 'i', m->nc);
  for (uint32_t f = 0; f < m->nf; f++) for (uint32_t c = m->face[f]; c < m->face[f + 1]; c++) cats_put_u32(&o->b, c + 1 == m->face[f + 1] ? ~m->corner[c] : m->corner[c]);
  cats_fbx__close(o);
  if (m->normal) {
    cats_fbx__layer_open(o, la[0], "ByPolygonVertex", "Direct"), cats_fbx__open(o, "Normals"), cats_fbx__arr(o, 'd', m->nc * 3);
    for (uint32_t c = 0; c < m->nc; c++) {
      float q[3];
      cats_mat_normal(inv, m->normal + (size_t)c * 3, q);
      for (int k = 0; k < 3; k++) cats_put_f64(&o->b, q[k]);
    }
    cats_fbx__close(o), cats_fbx__close(o);
  }
  if (m->uv) {
    cats_fbx__layer_open(o, la[1], "ByPolygonVertex", "IndexToDirect"), cats_fbx__open(o, "UV"), cats_fbx__arr(o, 'd', m->nc * 2);
    for (size_t c = 0; c < (size_t)m->nc * 2; c++) cats_put_f64(&o->b, m->uv[c]);
    cats_fbx__close(o), cats_fbx__open(o, "UVIndex"), cats_fbx__arr(o, 'i', m->nc);
    for (uint32_t c = 0; c < m->nc; c++) cats_put_u32(&o->b, c);
    cats_fbx__close(o), cats_fbx__close(o);
  }
  if (m->color) {
    cats_fbx__layer_open(o, la[2], "ByPolygonVertex", "IndexToDirect"), cats_fbx__open(o, "Colors"), cats_fbx__arr(o, 'd', m->nc * 4);
    for (size_t c = 0; c < (size_t)m->nc * 4; c++) cats_put_f64(&o->b, c % 4 == 3 ? m->color[c] : cats_to_srgb(m->color[c]));
    cats_fbx__close(o), cats_fbx__open(o, "ColorIndex"), cats_fbx__arr(o, 'i', m->nc);
    for (uint32_t c = 0; c < m->nc; c++) cats_put_u32(&o->b, c);
    cats_fbx__close(o), cats_fbx__close(o);
  }
  cats_fbx__layer_open(o, la[3], "ByPolygon", "Direct"), cats_fbx__open(o, "Smoothing"), cats_fbx__arr(o, 'i', m->nf);
  for (uint32_t f = 0; f < m->nf; f++) cats_put_u32(&o->b, m->smooth[f]);
  cats_fbx__close(o), cats_fbx__close(o);
  cats_fbx__layer_open(o, la[4], "ByPolygon", "IndexToDirect"), cats_fbx__open(o, "Materials"), cats_fbx__arr(o, 'i', m->nf);
  for (uint32_t f = 0; f < m->nf; f++) cats_put_u32(&o->b, m->mat[f] >= 0 ? (uint32_t)slot[m->mat[f]] : 0);
  cats_fbx__close(o), cats_fbx__close(o);
  cats_fbx__open(o, "Layer"), cats_fbx__i(o, 0), cats_fbx__one_i(o, "Version", 100);
  for (int i = 0; i < 5; i++) if (i > 2 || (i == 0 && m->normal) || (i == 1 && m->uv) || (i == 2 && m->color)) cats_fbx__open(o, "LayerElement"), cats_fbx__one_s(o, "Type", la[i]), cats_fbx__one_i(o, "TypedIndex", 0), cats_fbx__close(o);
  cats_fbx__close(o);
  cats_fbx__close(o);
}
static inline void cats_fbx__link_put(cats_fbx__out *o, int64_t a, int64_t b, const char *prop)
{
  cats_fbx__open(o, "C"), cats_fbx__s(o, prop ? "OP" : "OO"), cats_fbx__l(o, a), cats_fbx__l(o, b);
  if (prop) cats_fbx__s(o, prop);
  cats_fbx__close(o);
}
static inline int cats_fbx_encode(const cats_scene *in, const cats_scene_io *io, uint8_t **out, size_t *out_n)
{
  static const uint8_t id[] = { 0x28, 0xb3, 0x2a, 0xeb, 0xb6, 0x24, 0xcc, 0xc2, 0xbf, 0xc8, 0xb0, 0x2a, 0xa9, 0x2b, 0xfc, 0xf1 }, foot[] = { 0xfa, 0xbc, 0xab, 0x09, 0xd0, 0xc8, 0xd4, 0x66, 0xb1, 0x76, 0xfb, 0x83, 0x1c, 0xf7, 0x26, 0x7e }, end[] = { 0xf8, 0x5a, 0x8c, 0x6a, 0xde, 0xf5, 0xd9, 0x7e, 0xec, 0xe9, 0x0c, 0xe3, 0x75, 0x8f, 0x29, 0x0b };
  static const struct { const char *k; double v; } gs[] = { { "UpAxis", 1 }, { "UpAxisSign", 1 }, { "FrontAxis", 2 }, { "FrontAxisSign", 1 }, { "CoordAxis", 0 }, { "CoordAxisSign", 1 }, { "OriginalUpAxis", 1 }, { "OriginalUpAxisSign", 1 } };
  const int64_t G = 1000000000, N = 2000000000, M = 3000000000, T = 4000000000, V = 5000000000;
  cats_fbx__out o;
  double base[12], inv[12], unit;
  int32_t *slot;
  uint32_t pics = 0;
  (void)io;
  if (!in || !out || !out_n) return CATS_ERR_ARG;
  if (!(slot = (int32_t *)malloc(((size_t)in->nmaterial + 1) * 4))) return CATS_ERR_NOMEM;
  memset(&o, 0, sizeof o);
  cats_scene_basis(in, CATS_UP_Y, .01, base), cats_mat_inv(base, inv);         /* centimetres, as everybody expects */
  unit = 1;
  cats_put(&o.b, "Kaydara FBX Binary  \0\x1a\0", 23), cats_put_u32(&o.b, 7400);
  cats_fbx__open(&o, "FBXHeaderExtension"), cats_fbx__one_i(&o, "FBXHeaderVersion", 1003), cats_fbx__one_i(&o, "FBXVersion", 7400), cats_fbx__one_i(&o, "EncryptionType", 0), cats_fbx__one_s(&o, "Creator", "cats_fbx"), cats_fbx__close(&o);
  cats_fbx__open(&o, "FileId"), o.np[1]++, cats_put_u8(&o.b, 'R'), cats_put_u32(&o.b, 16), cats_put(&o.b, id, 16), cats_fbx__close(&o);
  cats_fbx__one_s(&o, "CreationTime", "1970-01-01 10:00:00:000"), cats_fbx__one_s(&o, "Creator", "cats_fbx");
  cats_fbx__open(&o, "GlobalSettings"), cats_fbx__one_i(&o, "Version", 1000), cats_fbx__open(&o, "Properties70");
  for (int i = 0; i < 8; i++) cats_fbx__p70(&o, gs[i].k, "int", "Integer", "", &gs[i].v, 1, 1);
  cats_fbx__p70(&o, "UnitScaleFactor", "double", "Number", "", &unit, 1, 0), cats_fbx__p70(&o, "OriginalUnitScaleFactor", "double", "Number", "", &unit, 1, 0);
  cats_fbx__close(&o), cats_fbx__close(&o);
  cats_fbx__open(&o, "Documents"), cats_fbx__one_i(&o, "Count", 1);
  cats_fbx__open(&o, "Document"), cats_fbx__l(&o, 999999999), cats_fbx__s(&o, "Scene"), cats_fbx__s(&o, "Scene");
  cats_fbx__open(&o, "RootNode"), cats_fbx__l(&o, 0), cats_fbx__close(&o), cats_fbx__close(&o), cats_fbx__close(&o);
  cats_fbx__open(&o, "References"), cats_fbx__close(&o);
  for (uint32_t i = 0; i < in->npicture; i++) pics += cats__picture_ext(&in->picture[i]) != NULL;
  cats_fbx__open(&o, "Definitions"), cats_fbx__one_i(&o, "Version", 100), cats_fbx__one_i(&o, "Count", (int32_t)(1 + in->nmesh + in->nnode + in->nmaterial + 2 * pics));
  for (int i = 0; i < 6; i++) {
    static const char *const w[] = { "GlobalSettings", "Geometry", "Model", "Material", "Texture", "Video" };
    uint32_t c = i == 0 ? 1 : i == 1 ? in->nmesh : i == 2 ? in->nnode : i == 3 ? in->nmaterial : pics;
    if (c) cats_fbx__open(&o, "ObjectType"), cats_fbx__s(&o, w[i]), cats_fbx__one_i(&o, "Count", (int32_t)c), cats_fbx__close(&o);
  }
  cats_fbx__close(&o);
  cats_fbx__open(&o, "Objects");
  for (uint32_t i = 0; i < in->nmesh && !o.b.err; i++) {
    int32_t k = 0;
    int used = 0;
    for (uint32_t z = 0; z < in->nnode; z++) used |= in->node[z].mesh == (int32_t)i && cats__shown(in, z);
    if (!used) continue;
    for (uint32_t z = 0; z < in->nmaterial; z++) slot[z] = 0;
    for (uint32_t f = 0; f < in->mesh[i].nf; f++) if (in->mesh[i].mat[f] >= 0) slot[in->mesh[i].mat[f]] = 1;
    for (uint32_t z = 0; z < in->nmaterial; z++) if (slot[z]) slot[z] = k++;
    cats_fbx__geometry(&o, &in->mesh[i], G + i, base, inv, slot);
  }
  for (uint32_t i = 0; i < in->nnode; i++) {
    double m[12], t[3], q[4], s[3], r[3], x[12], one = 1, zero = 0;
    cats_mat_mul(base, in->node[i].m, m), cats_mat_mul(m, inv, m);
    cats_mat_split(m, t, q, s);
    s[0] = s[0] ? s[0] : 1e-9, s[1] = s[1] ? s[1] : 1e-9, s[2] = s[2] ? s[2] : 1e-9;
    cats_mat_trs(t, q, s, x);
    for (int k = 0; k < 12; k++) if (k % 4 != 3) x[k] /= s[k % 4];
    r[1] = asin(fmin(fmax(-x[8], -1), 1));
    if (fabs(x[8]) < .9999999) r[0] = atan2(x[9], x[10]), r[2] = atan2(x[4], x[0]);
    else r[0] = atan2(-x[6], x[5]), r[2] = 0;
    for (int k = 0; k < 3; k++) r[k] *= 180 / 3.14159265358979323846;
    cats_fbx__obj_open(&o, "Model", N + i, in->node[i].name, "Model", cats__shown(in, i) ? "Mesh" : "Null");
    cats_fbx__one_i(&o, "Version", 232), cats_fbx__open(&o, "Properties70");
    cats_fbx__p70(&o, "Lcl Translation", "Lcl Translation", "", "A", t, 3, 0), cats_fbx__p70(&o, "Lcl Rotation", "Lcl Rotation", "", "A", r, 3, 0), cats_fbx__p70(&o, "Lcl Scaling", "Lcl Scaling", "", "A", s, 3, 0);
    cats_fbx__p70(&o, "DefaultAttributeIndex", "int", "Integer", "", &zero, 1, 1), cats_fbx__p70(&o, "InheritType", "enum", "", "", &one, 1, 1);
    cats_fbx__close(&o);
    cats_fbx__one_s(&o, "Culling", "CullingOff"), cats_fbx__close(&o);
  }
  for (uint32_t i = 0; i < in->nmaterial; i++) {
    const cats_material *m = &in->material[i];
    double c[3] = { m->color[0], m->color[1], m->color[2] }, e[3], big = fmax(1, fmax(m->emission[0], fmax(m->emission[1], m->emission[2]))), tr = 1 - m->color[3], op = m->color[3], sh = pow((1 - m->roughness) * 10, 2), re = m->metallic, one = 1;
    for (int k = 0; k < 3; k++) e[k] = m->emission[k] / big;
    cats_fbx__obj_open(&o, "Material", M + i, *m->name ? m->name : "Material", "Material", "");
    cats_fbx__one_i(&o, "Version", 102), cats_fbx__one_s(&o, "ShadingModel", "Phong"), cats_fbx__one_i(&o, "MultiLayer", 0), cats_fbx__open(&o, "Properties70");
    cats_fbx__p70(&o, "DiffuseColor", "Color", "", "A", c, 3, 0), cats_fbx__p70(&o, "DiffuseFactor", "Number", "", "A", &one, 1, 0);
    cats_fbx__p70(&o, "EmissiveColor", "Color", "", "A", e, 3, 0), cats_fbx__p70(&o, "EmissiveFactor", "Number", "", "A", &big, 1, 0);
    cats_fbx__p70(&o, "TransparencyFactor", "Number", "", "A", &tr, 1, 0), cats_fbx__p70(&o, "Opacity", "Number", "", "A", &op, 1, 0);
    cats_fbx__p70(&o, "Shininess", "Number", "", "A", &sh, 1, 0), cats_fbx__p70(&o, "ShininessExponent", "Number", "", "A", &sh, 1, 0), cats_fbx__p70(&o, "ReflectionFactor", "Number", "", "A", &re, 1, 0);
    cats_fbx__close(&o), cats_fbx__close(&o);
  }
  for (uint32_t i = 0; i < in->npicture; i++) if (cats__picture_ext(&in->picture[i])) {
      const cats_picture *p = &in->picture[i];
      char file[100];
      snprintf(file, sizeof file, "texture_%d.%s", (int)i, cats__picture_ext(p));
      cats_fbx__obj_open(&o, "Video", V + i, *p->name ? p->name : file, "Video", "Clip");
      cats_fbx__one_s(&o, "Type", "Clip"), cats_fbx__open(&o, "Properties70"), cats_fbx__open(&o, "P"), cats_fbx__s(&o, "Path"), cats_fbx__s(&o, "KString"), cats_fbx__s(&o, "XRefUrl"), cats_fbx__s(&o, ""), cats_fbx__s(&o, file), cats_fbx__close(&o), cats_fbx__close(&o);
      cats_fbx__one_i(&o, "UseMipMap", 0), cats_fbx__one_s(&o, "Filename", file), cats_fbx__one_s(&o, "RelativeFilename", file);
      cats_fbx__open(&o, "Content"), o.np[o.deep]++, cats_put_u8(&o.b, 'R'), cats_put_u32(&o.b, (uint32_t)p->size), cats_put(&o.b, p->data, p->size), cats_fbx__close(&o), cats_fbx__close(&o);
      cats_fbx__obj_open(&o, "Texture", T + i, *p->name ? p->name : file, "Texture", "");
      cats_fbx__one_s(&o, "Type", "TextureVideoClip"), cats_fbx__one_i(&o, "Version", 202), cats_fbx__one_s(&o, "FileName", file), cats_fbx__one_s(&o, "RelativeFilename", file), cats_fbx__close(&o);
    }
  cats_fbx__close(&o);
  cats_fbx__open(&o, "Connections");
  for (uint32_t i = 0; i < in->nnode; i++) {
    cats_fbx__link_put(&o, N + i, in->node[i].parent >= 0 ? N + in->node[i].parent : 0, NULL);
    if (!cats__shown(in, i)) continue;
    cats_fbx__link_put(&o, G + in->node[i].mesh, N + i, NULL);
    for (uint32_t z = 0; z < in->nmaterial; z++) slot[z] = 0;
    for (uint32_t f = 0; f < in->mesh[in->node[i].mesh].nf; f++) if (in->mesh[in->node[i].mesh].mat[f] >= 0) slot[in->mesh[in->node[i].mesh].mat[f]] = 1;
    for (uint32_t z = 0; z < in->nmaterial; z++) if (slot[z]) cats_fbx__link_put(&o, M + z, N + i, NULL);
  }
  for (uint32_t i = 0; i < in->npicture; i++) if (cats__picture_ext(&in->picture[i])) cats_fbx__link_put(&o, V + i, T + i, NULL);
  for (uint32_t i = 0; i < in->nmaterial; i++) if (in->material[i].picture >= 0 && cats__picture_ext(&in->picture[in->material[i].picture])) cats_fbx__link_put(&o, T + in->material[i].picture, M + i, "DiffuseColor");
  cats_fbx__close(&o);
  cats_fbx__open(&o, "Takes"), cats_fbx__one_s(&o, "Current", ""), cats_fbx__close(&o);
  cats_put(&o.b, NULL, 13), cats_put(&o.b, foot, 16), cats_put(&o.b, NULL, 4), cats_put(&o.b, NULL, 16 - (o.b.n & 15));
  cats_put_u32(&o.b, 7400), cats_put(&o.b, NULL, 120), cats_put(&o.b, end, 16);
  free(slot);
  return cats__give(&o.b, out, out_n);
}

#ifdef __cplusplus
}
#endif
#endif
