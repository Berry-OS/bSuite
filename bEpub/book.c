/*
 * bEpub
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * book.c - the engine of bEpub, see book.h.  File contents are untrusted: every reader is bounded.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "book.h"
#include "../common/tr.h"
#include <setjmp.h>
#include <stdlib.h>
/* stb_truetype trusts the fonts it is given, and those in a book come from anywhere.  So the reader has its own copy, in
 * which a failed check leaves the font instead of the program (font_fail), and looks at the glyphs before it does. */
static jmp_buf g_jump;
static int g_armed;
static void font_fail(void) {
  if (!g_armed) abort();
  g_armed = 0;
  longjmp(g_jump, 1);
}
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STBTT_assert(x) ((x) ? (void)0 : font_fail())
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#undef STB_TRUETYPE_IMPLEMENTATION
#define STB_NO_TRUETYPE
#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvg.h"
#include "nanosvgrast.h"
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
#include "../common/stb.h"
#include "../common/buf.h"
#include "../common/text.h"

#define COUNT(a) ((int)(sizeof(a) / sizeof *(a)))
#define CLAMP(v, a, b) ((v) < (a) ? (a) : (v) > (b) ? (b) : (v))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
/* room for one more in a growing array */
#define GROW(p, n, cap) ((n) < (cap) ? (void)0 : (void)((p) = xrealloc((p), sizeof *(p) * (size_t)((cap) = (cap) ? (cap) * 2 : 16))))

static char *dup_n(const char *s, size_t n) {
  char *p = xrealloc(NULL, n + 1);
  memcpy(p, s, n);
  p[n] = 0;
  return p;
}
static char *dup_s(const char *s) {
  return dup_n(s, strlen(s));
}
static int is_cjk(uint32_t c) {
  return (c >= 0x2E80 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F) ||
         (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0x20000 && c <= 0x3FFFF);
}
static int is_ws(int c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

/* ════════════════════ names to numbers ════════════════════ */
typedef struct {
  const char *k;
  int n, v;
} MapE;
typedef struct {
  MapE *e;
  int cap, n;
} Map;                                                       /* the names belong to someone else */
static uint32_t hash(const char *s, int n) {
  uint32_t h = 2166136261u;
  while (n--) h = (h ^ (unsigned char) * s++) * 16777619u;
  return h ^ h >> 15;
}
static int map_get(const Map *m, const char *k, int n) {
  uint32_t i;
  if (!m->cap) return -1;
  for (i = hash(k, n) & (uint32_t)(m->cap - 1); m->e[i].k; i = (i + 1) & (uint32_t)(m->cap - 1)) if (m->e[i].n == n && !memcmp(m->e[i].k, k, (size_t)n)) return m->e[i].v;
  return -1;
}
static void map_put(Map *m, const char *k, int n, int v) {   /* the first one of a name stays */
  uint32_t i;
  if (m->n * 2 >= m->cap) {
    Map o = *m;
    m->cap = o.cap ? o.cap * 2 : 64;
    m->n = 0;
    m->e = xalloc(sizeof *m->e * (size_t)m->cap);
    for (int j = 0; j < o.cap; j++) if (o.e[j].k) map_put(m, o.e[j].k, o.e[j].n, o.e[j].v);
    free(o.e);
  }
  for (i = hash(k, n) & (uint32_t)(m->cap - 1); m->e[i].k; i = (i + 1) & (uint32_t)(m->cap - 1)) if (m->e[i].n == n && !memcmp(m->e[i].k, k, (size_t)n)) return;
  m->e[i] = (MapE) {
    k, n, v
  };
  m->n++;
}

/* ════════════════════ the archive ════════════════════ */
typedef struct {
  uint32_t off, packed, size;
  uint16_t method;
} Ent;
typedef struct Rule Rule;
typedef struct Sheet Sheet;
typedef struct Face Face;
typedef struct {
  Face *face;
  int glyph;
  float adv;
  uint8_t sb, si;
} GRef;
static GRef glyph_of(int font, int b, int i, uint32_t cp);
typedef struct {                                             /* a font of the book, from @font-face */
  char *fam, *path;
  int b, i, tried;
  Face *f;
  unsigned char *data;
} Web;
typedef struct {                                             /* a value of font-family */
  char *s;
  int seen, base, web[12], n;                                /* base: Mincho or Gothic; seen: the fonts known when it was looked up, + 1 */
} Fams;
typedef struct {
  char *path;
  int adobe;
} Obf;
typedef struct Pack {
  const unsigned char *d;
  size_t n;
  Ent *e;
  int ne;
  Map names, parts;                                          /* entries; path -> part */
  Sheet *sheet;
  int nsheet, csheet;
  Chap *kept[5];                                             /* the parts in memory, the last used first */
  Web *web;
  Fams *fams;
  Obf *obf;                                                  /* fonts whose first bytes are scrambled */
  int nweb, cweb, nfams, cfams, nobf, cobf;
  char *uid, *uuid;                                          /* what they are scrambled with */
} Pack;
static unsigned rd16(const unsigned char *p) {
  return p[0] | (unsigned)p[1] << 8;
}
static uint32_t rd32(const unsigned char *p) {
  return rd16(p) | (uint32_t)rd16(p + 2) << 16;
}
static int zip_index(Pack *z) {
  size_t e, cd;
  int i, n;
  if (z->n < 22) return 0;
  for (e = z->n - 22; rd32(z->d + e) != 0x06054b50; e--) if (!e || z->n - e > 66000) return 0;
  n = (int)rd16(z->d + e + 10);
  cd = rd32(z->d + e + 16);
  z->e = xalloc(sizeof *z->e * (size_t)(n + 1));
  for (i = 0; i < n && cd <= z->n - 46 && rd32(z->d + cd) == 0x02014b50; i++) {
    const unsigned char *h = z->d + cd;
    size_t fl = rd16(h + 28);
    if (fl > z->n - cd - 46) break;
    z->e[i] = (Ent) {
      rd32(h + 42), rd32(h + 20), rd32(h + 24), (uint16_t)rd16(h + 10)
    };
    map_put(&z->names, (const char *)h + 46, (int)fl, i);
    cd += 46 + fl + rd16(h + 30) + rd16(h + 32);
    if (cd > z->n || z->n < 46) break;
  }
  return z->ne = i;
}
static unsigned char *zip_read(const Pack *z, const char *name, size_t *out) {   /* followed by a 0 */
  int i = map_get(&z->names, name, (int)strlen(name)), len;
  size_t off;
  unsigned char *d;
  *out = 0;
  if (i < 0) return NULL;
  const Ent *e = &z->e[i];
  if (e->off > z->n || z->n - e->off < 30 || e->size > 200u << 20) return NULL;
  off = e->off + 30 + rd16(z->d + e->off + 26) + rd16(z->d + e->off + 28);
  if (off > z->n || e->packed > z->n - off) return NULL;
  if (e->method == 0) {
    *out = e->packed;
    return (unsigned char *)dup_n((const char *)z->d + off, e->packed);
  }
  if (e->method != 8) return NULL;
  d = xrealloc(NULL, (size_t)e->size + 1);                   /* the declared size is the limit */
  len = stbi_zlib_decode_noheader_buffer((char *)d, (int)e->size, (const char *)z->d + off, (int)e->packed);
  if (len < 0) {
    free(d);
    return NULL;
  }
  d[len] = 0;
  *out = (size_t)len;
  return d;
}
static char *utf8_of(unsigned char *d, size_t n) {           /* takes a text file of the archive */
  if (n >= 2 && ((d[0] == 0xFF && d[1] == 0xFE) || (d[0] == 0xFE && d[1] == 0xFF))) {
    Buf o = {0};
    int le = d[0] == 0xFF;
    char t[4];
    buf_str(&o, "");
    for (size_t i = 2; i + 1 < n; i += 2) {
      uint32_t c = le ? rd16(d + i) : (uint32_t)d[i] << 8 | d[i + 1];
      if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
        uint32_t l = le ? rd16(d + i + 2) : (uint32_t)d[i + 2] << 8 | d[i + 3];
        c = 0x10000 + ((c - 0xD800) << 10) + ((l - 0xDC00) & 0x3FF);
        i += 2;
      }
      if (c) buf_add(&o, t, (size_t)u8_put(t, c));
    }
    free(d);
    return o.p;
  }
  if (n >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) memmove(d, d + 3, n - 2);
  return (char *)d;
}
static char *zip_text(const Pack *z, const char *name) {
  size_t n;
  unsigned char *d = zip_read(z, name, &n);
  return d ? utf8_of(d, n) : NULL;
}
/* A link inside the archive: the folder of base and href, percent-decoded, "." and ".." resolved.  frag: what is
 * behind the "#", or NULL. */
static void href_path(char *o, size_t cap, const char *base, const char *href, const char **frag) {
  char t[1400];
  size_t n = 0;
  const char *h = href, *s = strrchr(base, '/');
  if (frag) {
    *frag = strchr(href, '#');
    if (*frag && !*++*frag) *frag = NULL;
  }
  if (!*h || *h == '#') {
    snprintf(o, cap, "%s", base);
    return;
  }
  if (*h == '/') h++;
  else if (s) {
    n = MIN((size_t)(s - base + 1), (size_t)700);
    memcpy(t, base, n);
  }
  for (; *h && *h != '#' && *h != '?' && n + 1 < sizeof t; h++) {
    unsigned v;
    if (*h == '%' && h[1] && h[2] && sscanf(h + 1, "%2x", &v) == 1 && v) {
      t[n++] = (char)v;
      h += 2;
    } else t[n++] = *h;
  }
  t[n] = 0;
  n = 0;
  for (h = t; *h;) {
    size_t l = strcspn(h, "/");
    if (l == 2 && h[0] == '.' && h[1] == '.') {
      if (n) n--;
      while (n && o[n - 1] != '/') n--;
    } else if (l && !(l == 1 && *h == '.') && n + l + 2 < cap) {
      memcpy(o + n, h, l);
      n += l;
      if (h[l]) o[n++] = '/';
    }
    h += l + (h[l] == '/');
  }
  o[n] = 0;
}

/* ════════════════════ XML and XHTML ════════════════════ */
enum { X_END, X_OPEN, X_CLOSE, X_TEXT };
typedef struct {
  const char *p;
  char tag[24];                                              /* lower case, without its prefix */
  const char *a, *ae;                                        /* the attributes; or the text */
  int self, raw;                                             /* raw: text of a CDATA section */
} Xml;
static int xml_next(Xml *x) {
  for (;;) {
    const char *p = x->p, *q, *e;
    int n = 0, close;
    x->self = x->raw = 0;
    if (!*p) return X_END;
    if (*p != '<') {
      x->a = p;
      x->p = x->ae = p + strcspn(p, "<");
      return X_TEXT;
    }
    if (!strncmp(p, "<!--", 4)) {
      q = strstr(p + 4, "-->");
      x->p = q ? q + 3 : p + strlen(p);
      continue;
    }
    if (!strncmp(p, "<![CDATA[", 9)) {
      q = strstr(p, "]]>");
      x->a = p + 9;
      x->ae = q ? q : p + strlen(p);
      x->p = q ? q + 3 : x->ae;
      x->raw = 1;
      return X_TEXT;
    }
    if (p[1] == '!' || p[1] == '?') {
      int deep = 0;
      for (q = p + 1; *q && (*q != '>' || deep); q++) deep += (*q == '[') - (*q == ']' && deep);
      x->p = *q ? q + 1 : q;
      continue;
    }
    close = p[1] == '/';
    q = p + 1 + close;
    if (!((*q | 32) >= 'a' && (*q | 32) <= 'z') && *q != '_') {   /* a stray "<" */
      x->a = p;
      x->p = x->ae = p + 1 + strcspn(p + 1, "<");
      return X_TEXT;
    }
    for (; *q && !is_ws(*q) && *q != '>' && *q != '/'; q++) {
      if (*q == ':') n = 0;
      else if (n < 23) x->tag[n++] = (char)(*q >= 'A' && *q <= 'Z' ? *q + 32 : *q);
    }
    x->tag[n] = 0;
    for (e = q; *e && *e != '>'; e++) if (*e == '"' || *e == '\'') {
        const char *z = strchr(e + 1, *e);
        if (!z) break;
        e = z;
      }
    if (*e != '>') e = q + strcspn(q, ">");
    x->a = q;
    x->ae = e;
    x->self = !close && e > q && e[-1] == '/';
    x->p = *e ? e + 1 : e;
    return close ? X_CLOSE : X_OPEN;
  }
}
static uint32_t entity(const char **s, const char *end) {    /* at a "&" */
  static const struct {
    const char *n;
    uint16_t c;
  } t[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 0xA0}, {"hellip", 0x2026}, {"mdash", 0x2014}, {"ndash", 0x2013}, {"lsquo", 0x2018}, {"rsquo", 0x2019},
    {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"laquo", 0xAB}, {"raquo", 0xBB}, {"copy", 0xA9}, {"reg", 0xAE}, {"trade", 0x2122}, {"middot", 0xB7}, {"bull", 0x2022}, {"times", 0xD7}, {"divide", 0xF7}, {"deg", 0xB0},
    {"eacute", 0xE9}, {"egrave", 0xE8}, {"agrave", 0xE0}, {"aacute", 0xE1}, {"ccedil", 0xE7}, {"ntilde", 0xF1}, {"ouml", 0xF6}, {"uuml", 0xFC}, {"auml", 0xE4}, {"szlig", 0xDF}, {"oacute", 0xF3}, {"iacute", 0xED},
    {"uacute", 0xFA}, {"ensp", 0x2002}, {"emsp", 0x2003}, {"thinsp", 0x2009}, {"zwnj", 0x200C}, {"zwj", 0x200D}, {"shy", 0xAD}, {"larr", 0x2190}, {"uarr", 0x2191}, {"rarr", 0x2192}, {"darr", 0x2193}, {"sect", 0xA7}, {"para", 0xB6}
  };
  const char *p = *s + 1;
  size_t n = 0;
  while (p + n < end && n < 12 && p[n] != ';' && !is_ws(p[n]) && p[n] != '&') n++;
  if (p + n < end && p[n] == ';') {
    if (*p == '#') {
      unsigned long v = (p[1] | 32) == 'x' ? strtoul(p + 2, NULL, 16) : strtoul(p + 1, NULL, 10);
      *s = p + n + 1;
      return v && v < 0x110000 && !(v >= 0xD800 && v < 0xE000) ? (uint32_t)v : 0xFFFD;
    }
    for (int i = 0; i < COUNT(t); i++) if (strlen(t[i].n) == n && !memcmp(t[i].n, p, n)) {
        *s = p + n + 1;
        return t[i].c;
      }
  }
  *s = p;
  return '&';
}
static uint32_t text_next(const char **s, const char *end, int raw) {
  if (*s >= end) return 0;
  if (**s == '&' && !raw) return entity(s, end);
  const char *was = *s;
  uint32_t c = (uint32_t)u8_get(s);
  if (*s > end) *s = end;
  if (*s == was) ++*s;
  return c ? c : 0xFFFD;
}
/* the value of an attribute, which may have a prefix; 0: there is none */
static int attr_at(const Xml *x, const char *name, const char **v, const char **ve) {
  const char *p = x->a;
  size_t nl = strlen(name);
  while (p < x->ae) {
    const char *n, *ne;
    while (p < x->ae && (is_ws(*p) || *p == '/')) p++;
    for (n = p; p < x->ae && *p != '=' && !is_ws(*p) && *p != '/'; p++) if (*p == ':') n = p + 1;
    ne = p;
    while (p < x->ae && is_ws(*p)) p++;
    if (p >= x->ae || *p != '=') {
      if (p == ne && p < x->ae && ne == n) p++;
      continue;
    }
    for (p++; p < x->ae && is_ws(*p);) p++;
    if (p >= x->ae) break;
    char q = *p == '"' || *p == '\'' ? *p++ : 0;
    *v = p;
    while (p < x->ae && (q ? *p != q : !is_ws(*p))) p++;
    *ve = p;
    if (p < x->ae && q) p++;
    if ((size_t)(ne - n) == nl && !memcmp(n, name, nl)) return 1;
  }
  return 0;
}
static int attr(const Xml *x, const char *name, char *o, size_t cap) {
  const char *v, *e;
  size_t n = 0;
  *o = 0;
  if (!attr_at(x, name, &v, &e)) return 0;
  while (v < e && n + 5 < cap) n += (size_t)u8_put(o + n, text_next(&v, e, 0));
  o[n] = 0;
  return 1;
}
static int word_in(const char *list, const char *e, const char *w) {   /* "a b c" contains w */
  size_t n = strlen(w);
  while (list < e) {
    const char *s;
    while (list < e && is_ws(*list)) list++;
    for (s = list; list < e && !is_ws(*list);) list++;
    if ((size_t)(list - s) == n && !memcmp(s, w, n)) return 1;
  }
  return 0;
}
/* the text up to the end of the element x is at, on one line without spaces at the ends (free) */
static char *text_in(Xml *x) {
  Buf o = {0};
  int deep = 1, ev, skip = 0;
  char t[4];
  buf_str(&o, "");
  while (deep && (ev = xml_next(x))) {
    if (ev == X_TEXT && !skip) {
      const char *p = x->a;
      while (p < x->ae) {
        uint32_t c = text_next(&p, x->ae, x->raw);
        if (is_ws((int)c)) {
          if (o.n && o.p[o.n - 1] != ' ') buf_str(&o, " ");
        } else buf_add(&o, t, (size_t)u8_put(t, c));
      }
    } else if (ev == X_OPEN && !x->self) {
      deep++;
      if (!skip && (!strcmp(x->tag, "rt") || !strcmp(x->tag, "rp"))) skip = deep;
    } else if (ev == X_CLOSE) {
      if (skip == deep) skip = 0;
      deep--;
    }
  }
  while (o.n && o.p[o.n - 1] == ' ') o.p[--o.n] = 0;
  return o.p;
}

/* ════════════════════ style sheets ════════════════════ */
/* What of CSS shapes a text that is read: direction, letters, alignment, indents, margins and page breaks. Colours,
 * line heights and typefaces are the reader's. */
enum { P_WM = 1, P_FS, P_BOLD, P_ITALIC, P_ALIGN, P_INDENT, P_MT, P_MR, P_MB, P_ML, P_PT, P_PR, P_PB, P_PL, P_TCY, P_EMPH, P_VA, P_NONE, P_BB, P_BA, P_LINE, P_LIST, P_PRE, P_W, P_H, P_FONT, P_BORDER };
enum { AL_JUST, AL_START, AL_CENTER, AL_END };
typedef struct {
  uint8_t prop, unit;                                        /* unit: 0 a number or em, 1 rem, 2 percent */
  float v;
} Decl;
typedef struct {
  const char *tag, *id, *cls[4];                             /* of the sheet's text */
  uint8_t ntag, nid, ncls[4], child;
} Comp;
struct Rule {
  Comp c[5];                                                 /* the last one is the element itself */
  uint8_t nc;
  int spec, d0, d1, next;
};
struct Sheet {
  char *path, *src;
  Rule *r;
  int n, cap;
  Decl *d;
  int nd, cd;
  Pack *z;
  int any, tab[128];                                         /* rules by class, id or tag of the element, 1 based */
};
static int css_len(const char *v, Decl *d) {
  char *e;
  float x = strtof(v, &e);
  if (e == v || !(x > -1000 && x < 1000)) return 0;
  d->unit = 0;
  if (*e == '%') d->unit = 2;
  else if (!strncmp(e, "rem", 3)) d->unit = 1;
  else if (!strncmp(e, "px", 2)) d->unit = 1, x /= 16;
  else if (!strncmp(e, "pt", 2)) d->unit = 1, x /= 12;
  else if (!strncmp(e, "mm", 2)) d->unit = 1, x *= .236f;
  else if (!strncmp(e, "cm", 2)) d->unit = 1, x *= 2.36f;
  else if (!strncmp(e, "in", 2)) d->unit = 1, x *= 6;
  else if (!strncmp(e, "ex", 2)) x /= 2;
  else if (*e == 'v') d->unit = 2;
  else if (strncmp(e, "em", 2) && x != 0) return 0;
  d->v = x;
  return 1;
}
static void sheet_decl(Sheet *s, int prop, int unit, float v) {
  GROW(s->d, s->nd, s->cd);
  s->d[s->nd++] = (Decl) {
    (uint8_t)prop, (uint8_t)unit, v
  };
}
static int fams_id(Pack *z, const char *v) {                 /* 1 based */
  int i;
  for (i = 0; i < z->nfams; i++) if (!strcmp(z->fams[i].s, v)) return i + 1;
  if (z->nfams >= 4000) return 0;
  GROW(z->fams, z->nfams, z->cfams);
  z->fams[z->nfams] = (Fams) {
    .s = dup_s(v)
  };
  return ++z->nfams;
}
/* the declarations of "{...}" or of a style attribute */
static void css_decls(Sheet *s, const char *p, const char *end) {
  while (p < end) {
    char k[40], v[160];
    size_t n = 0;
    const char *e = p, *c;
    Decl d = {0};
    while (e < end && *e != ';') e++;
    for (c = p; c < e && *c != ':'; c++) if (!is_ws(*c) && n < sizeof k - 1) k[n++] = (char)(*c | (*c >= 'A' && *c <= 'Z' ? 32 : 0));
    k[n] = 0;
    n = 0;
    for (c += c < e; c < e && is_ws(*c);) c++;
    for (; c < e && *c != '!' && n < sizeof v - 1; c++) v[n++] = (char)(*c | (*c >= 'A' && *c <= 'Z' ? 32 : 0));
    while (n && is_ws(v[n - 1])) n--;
    v[n] = 0;
    p = e + 1;
    const char *q = !strncmp(k, "-epub-", 6) ? k + 6 : !strncmp(k, "-webkit-", 8) ? k + 8 : k;
#define IS(x) (!strcmp(q, x))
    if (!*v || !strcmp(v, "inherit")) continue;
    if (IS("writing-mode")) sheet_decl(s, P_WM, 0, !strncmp(v, "vertical", 8) || !strncmp(v, "tb", 2) ? WM_VERTICAL : WM_HORIZONTAL);
    else if (IS("font-size")) {
      static const char *const nm[] = { "xx-small", "x-small", "small", "medium", "large", "x-large", "xx-large" };
      static const float sz[] = { .6f, .75f, .89f, 1, 1.2f, 1.5f, 2 };
      if (!strcmp(v, "smaller")) sheet_decl(s, P_FS, 0, .83f);
      else if (!strcmp(v, "larger")) sheet_decl(s, P_FS, 0, 1.2f);
      else if (css_len(v, &d)) sheet_decl(s, P_FS, d.unit == 1, d.unit == 2 ? d.v / 100 : d.v);
      else for (int i = 0; i < COUNT(nm); i++) if (!strcmp(v, nm[i])) sheet_decl(s, P_FS, 1, sz[i]);
    }
    else if (IS("font-family")) sheet_decl(s, P_FONT, 0, s->z ? (float)fams_id(s->z, v) : 0);
    else if (!strncmp(q, "border", 6) && !strstr(q, "radius") && !strstr(q, "collapse") && !strstr(q, "spacing") && !strstr(q, "color")) sheet_decl(s, P_BORDER, 0, strcmp(v, "0") && strncmp(v, "none", 4) && strncmp(v, "0 ", 2) && strncmp(v, "0px", 3) && strncmp(v, "hidden", 6));
    else if (IS("font-weight")) sheet_decl(s, P_BOLD, 0, !strncmp(v, "bold", 4) || atoi(v) >= 600);
    else if (IS("font-style")) sheet_decl(s, P_ITALIC, 0, *v == 'i' || *v == 'o');
    else if (IS("text-align")) sheet_decl(s, P_ALIGN, 0, *v == 'c' ? AL_CENTER : *v == 'r' || *v == 'e' ? AL_END : *v == 'j' ? AL_JUST : AL_START);
    else if (IS("text-indent")) {
      if (css_len(v, &d)) sheet_decl(s, P_INDENT, d.unit, d.v);
    }
    else if (IS("text-combine") || IS("text-combine-upright") || IS("text-combine-horizontal")) sheet_decl(s, P_TCY, 0, strcmp(v, "none") != 0);
    else if (IS("text-emphasis-style") || IS("text-emphasis")) sheet_decl(s, P_EMPH, 0, !strncmp(v, "none", 4) ? 0 : strstr(v, "sesame") ? 1 : strstr(v, "circle") ? 3 : 2);
    else if (IS("vertical-align")) sheet_decl(s, P_VA, 0, !strcmp(v, "super") ? 1 : !strcmp(v, "sub") ? -1 : 0);
    else if (IS("display")) sheet_decl(s, P_NONE, 0, !strcmp(v, "none"));
    else if (IS("page-break-before") || IS("break-before")) sheet_decl(s, P_BB, 0, strcmp(v, "auto") && strncmp(v, "avoid", 5));
    else if (IS("page-break-after") || IS("break-after")) sheet_decl(s, P_BA, 0, strcmp(v, "auto") && strncmp(v, "avoid", 5));
    else if (IS("text-decoration") || IS("text-decoration-line")) sheet_decl(s, P_LINE, 0, strstr(v, "underline") || strstr(v, "overline") ? 1 : strstr(v, "through") ? 2 : 0);
    else if (IS("list-style") || IS("list-style-type")) sheet_decl(s, P_LIST, 0, !strstr(v, "none"));
    else if (IS("white-space")) sheet_decl(s, P_PRE, 0, !strncmp(v, "pre", 3));
    else if (IS("width") || IS("height")) {
      if (css_len(v, &d)) sheet_decl(s, *q == 'w' ? P_W : P_H, d.unit, d.v);
    }
    else if (!strncmp(q, "margin", 6) || !strncmp(q, "padding", 7)) {
      int base = *q == 'm' ? P_MT : P_PT, i, nv = 0;
      static const char *const side[] = { "-top", "-right", "-bottom", "-left" };
      const char *t = q + (*q == 'm' ? 6 : 7);
      Decl f[4];
      for (c = v; *c && nv < 4;) {
        f[nv] = (Decl) {
          0
        };
        css_len(c, &f[nv++]);                                /* "auto" counts as 0 */
        c += strcspn(c, " \t\n");
        c += strspn(c, " \t\n");
      }
      if (!*t) for (i = 0; i < 4; i++) {
          const Decl *g = &f[nv == 1 ? 0 : nv == 2 ? i & 1 : nv == 3 ? (i == 3 ? 1 : i) : i];
          sheet_decl(s, base + i, g->unit, g->v);
        }
      else for (i = 0; i < 4; i++) if (!strcmp(t, side[i])) sheet_decl(s, base + i, f[0].unit, f[0].v);
    }
#undef IS
  }
}
static int css_name(int c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c & 0x80;
}
static int css_sel(Rule *r, const char *p, const char *e) {  /* 0: something this reader does not look at */
  Comp *c = r->c;
  memset(r, 0, sizeof *r);
  while (p < e && is_ws(*p)) p++;
  while (e > p && is_ws(e[-1])) e--;
  if (p == e) return 0;
  while (p < e) {
    if (is_ws(*p) || *p == '>') {
      int child = 0;
      while (p < e && (is_ws(*p) || *p == '>')) child |= *p++ == '>';
      if (c == r->c + 4 || (p < e && (*p == '+' || *p == '~'))) return 0;
      (++c)->child = (uint8_t)child;
      continue;
    }
    if (*p == '*') {
      p++;
      continue;
    }
    char k = *p == '.' || *p == '#' ? *p++ : 0;
    const char *s = p;
    while (p < e && css_name((unsigned char) * p)) p++;
    if (p == s || p - s > 200) return 0;
    if (!k) c->tag = s, c->ntag = (uint8_t)(p - s), r->spec++;
    else if (k == '#') c->id = s, c->nid = (uint8_t)(p - s), r->spec += 10000;
    else {
      int i = 0;
      while (i < 4 && c->cls[i]) i++;
      if (i == 4) return 0;
      c->cls[i] = s;
      c->ncls[i] = (uint8_t)(p - s);
      r->spec += 100;
    }
  }
  r->nc = (uint8_t)(c - r->c + 1);
  return 1;
}
static void css_parse(Pack *z, Sheet *s, const char *p, const char *path, int deep);
static void css_file(Pack *z, Sheet *s, const char *path, int deep) {
  char *t = zip_text(z, path), *a, *b;
  if (!t) return;
  for (a = t; (a = strstr(a, "/*"));) {                      /* comments become spaces, so nothing has to look for them */
    b = strstr(a + 2, "*/");
    b = b ? b + 2 : a + strlen(a);
    memset(a, ' ', (size_t)(b - a));
    a = b;
  }
  /* the names in the rules point into the text: it is kept, behind the others */
  size_t n = strlen(t);
  char **link = (char **)(void *)xrealloc(NULL, sizeof(char *) + n + 1);
  *link = s->src;
  memcpy(link + 1, t, n + 1);
  s->src = (char *)link;
  free(t);
  css_parse(z, s, (char *)(link + 1), path, deep);
}
/* @font-face { ... }: which file is which family */
static void face_rule(Pack *z, const char *p, const char *e, const char *path) {
  char fam[160] = "", h[600] = "", full[1200];
  int b = 0, i = 0, best = 0;
  while (p < e) {
    const char *k = p, *v;
    while (k < e && (is_ws(*k) || *k == ';')) k++;
    for (p = k; p < e && *p != ';'; p++) if (*p == '(') while (p < e && *p != ')') p++;
    if (!(v = memchr(k, ':', (size_t)(p - k)))) continue;
    for (v++; v < p && is_ws(*v);) v++;
    if (!strncasecmp(k, "font-family", 11)) {
      size_t n = 0;
      for (; v < p && n < sizeof fam - 1; v++) if (*v != '"' && *v != '\'') fam[n++] = (char)(*v | (*v >= 'A' && *v <= 'Z' ? 32 : 0));
      while (n && is_ws(fam[n - 1])) n--;
      fam[n] = 0;
    }
    else if (!strncasecmp(k, "font-weight", 11)) b = !strncasecmp(v, "bold", 4) || atoi(v) >= 600;
    else if (!strncasecmp(k, "font-style", 10)) i = *v == 'i' || *v == 'o';
    else if (!strncasecmp(k, "src", 3)) for (; v < p; v++) if (!strncasecmp(v, "url(", 4)) {
          const char *a = v + 4, *q;
          char t[600];
          while (a < p && (is_ws(*a) || *a == '"' || *a == '\'')) a++;
          for (q = a; q < p && !strchr("\"')", *q);) q++;
          if (q - a >= (int)sizeof t) continue;
          snprintf(t, sizeof t, "%.*s", (int)(q - a), a);
          t[strcspn(t, "?#")] = 0;
          const char *x = strrchr(t, '.');                   /* WOFF 2 is not read, so another file is better */
          int good = x && !strcasecmp(x, ".woff2") ? 1 : 2;
          if (good > best && strncmp(t, "data:", 5)) best = good, strcpy(h, t);
          v = q;
        }
  }
  if (!*fam || !*h || z->nweb >= 500) return;
  href_path(full, sizeof full, path, h, NULL);
  for (int k = 0; k < z->nweb; k++) if (!strcmp(z->web[k].path, full) && !strcmp(z->web[k].fam, fam) && z->web[k].b == b && z->web[k].i == i) return;
  GROW(z->web, z->nweb, z->cweb);
  z->web[z->nweb++] = (Web) {
    dup_s(fam), dup_s(full), b, i, 0, NULL, NULL
  };
}
static void css_parse(Pack *z, Sheet *s, const char *p, const char *path, int deep) {
  s->z = z;
  while (*p) {
    const char *b, *e, *q;
    while (is_ws(*p) || *p == '}') p++;
    if (!*p || (*p == '<' && p[1] == '/')) break;            /* </style> */
    if (!strncmp(p, "/*", 2) || !strncmp(p, "<!", 2)) {      /* a comment in <style> */
      e = strstr(p, *p == '/' ? "*/" : "]]>");
      p = e && *p == '/' ? e + 2 : p + 4;
      continue;
    }
    if (*p == '@') {
      size_t n = strcspn(p, ";{");
      if (!strncmp(p, "@import", 7) && p[n] == ';' && deep < 4) {
        const char *a = p + 7 + strcspn(p + 7, "\"'("), *f;
        char h[600], full[800];
        while (*a && strchr("\"'( ", *a)) a++;
        for (f = a; *f && !strchr("\"')", *f);) f++;
        if (f < p + n && f - a < (int)sizeof h) {
          if (!strncmp(a, "kindle:flow:", 12)) snprintf(h, sizeof h, "flow%.4s.css", a + 12);   /* what converters leave behind */
          else snprintf(h, sizeof h, "%.*s", (int)(f - a), a);
          href_path(full, sizeof full, path, h, NULL);
          css_file(z, s, full, deep + 1);
        }
      }
      if (p[n] == '{') {
        int in = 0;
        if (!strncmp(p, "@font-face", 10)) face_rule(z, p + n + 1, p + n + strcspn(p + n, "}"), path);
        if (!strncmp(p, "@media", 6)) {
          const char *m = p + 6;
          while (is_ws(*m)) m++;
          size_t l = n - (size_t)(m - p);
          while (l && is_ws(m[l - 1])) l--;
          if ((l == 3 && !strncmp(m, "all", 3)) || (l == 6 && !strncmp(m, "screen", 6))) {
            p += n + 1;                                      /* the rules inside count as if they stood here */
            continue;
          }
        }
        for (p += n; *p; p++) {
          in += (*p == '{') - (*p == '}');
          if (!in) break;
        }
        if (*p) p++;
      } else p += n + (p[n] != 0);
      continue;
    }
    b = p + strcspn(p, "{");
    if (!*b) break;
    e = b + strcspn(b, "}");
    int d0 = s->nd;
    css_decls(s, b + 1, e);
    if (s->nd > d0) for (q = p; q < b; q++) {
        const char *c = q;
        Rule r;
        while (q < b && *q != ',') q++;
        if (!css_sel(&r, c, q)) continue;
        const Comp *l = &r.c[r.nc - 1];
        r.d0 = d0;
        r.d1 = s->nd;
        const char *k = l->ncls[0] ? l->cls[0] : l->nid ? l->id : l->tag;
        int kn = l->ncls[0] ? l->ncls[0] : l->nid ? l->nid : l->ntag, *at = k ? &s->tab[hash(k, kn) & 127] : &s->any;
        r.next = *at;
        GROW(s->r, s->n, s->cap);
        s->r[s->n++] = r;
        *at = s->n;
      }
    p = *e ? e + 1 : e;
  }
}
static void sheet_free(Sheet *s) {
  while (s->src) {
    char *n = *(char **)(void *)s->src;
    free(s->src);
    s->src = n;
  }
  free(s->path);
  free(s->r);
  free(s->d);
}
static int sheet_get(Pack *z, const char *path) {            /* read once for the whole book */
  for (int i = 0; i < z->nsheet; i++) if (!strcmp(z->sheet[i].path, path)) return i;
  GROW(z->sheet, z->nsheet, z->csheet);
  Sheet *s = &z->sheet[z->nsheet];
  memset(s, 0, sizeof *s);
  s->path = dup_s(path);
  css_file(z, s, path, 0);
  return z->nsheet++;
}

/* ════════════════════ the text of a part ════════════════════ */
#define C_IMG 0xFFFC                                         /* stands for a picture; its ruby is the number of it */
typedef struct {
  uint32_t cp;
  uint16_t st, ruby;                                         /* ruby: 1 based */
} Ch;
typedef struct {
  float fs;
  int link;                                                  /* 1 based */
  uint16_t font;                                             /* 1 based, of the families */
  uint8_t b, i, tcy, emph, line;
  int8_t va;
} Look;
typedef struct {
  int a, b;                                                  /* its characters */
  float indent, before, start, end, w, h;                    /* in em of the book; w, h: the size of a picture, 0 = its own */
  uint8_t align, head, brk, rule, blank;
  int cell;                                                  /* 1 based, in a table */
} Para;
typedef struct {
  int tab, row, col, cs, rs;
} Cell_;
typedef struct {
  int rows, cols, lines;                                     /* lines: it has borders */
  float start;
} Table;
typedef struct {                                             /* a part of a formula, in em; size 0: a line of w and h */
  float x, y, w, h, size;
  uint32_t cp;
  int it;
} Mark1;
typedef struct {
  int t, n;                                                  /* in rb[] */
} Ruby;
typedef struct {
  char *path;
  float w, h;                                                /* size in the style sheet, in em; 0 = none */
  int pw, ph, block, sw, sh;                                 /* block: on its own; sw, sh: the size of px */
  uint8_t *px;
  int math, a, n;                                            /* a formula: its marks */
  float mw, up, down;                                        /* its size in em, from its base line */
  char *alt;
} Img;
enum { G_UP, G_TURN, G_FLAT, G_IMG, G_RULE, G_LINE };        /* upright in a vertical line, turned, in a horizontal line; a picture, a rule, a line beside letters */
typedef struct {
  float x, y, size, w, h;                                    /* where it begins on its line, the letter; G_IMG and lines: a box */
  uint32_t cp;
  int ch;
  uint8_t kind, bold, link;
} Glyph;
typedef struct {
  int g, ch, whole;                                          /* the first glyph and character; whole: a picture that fills the page, 1 based */
} Page;
typedef struct {
  char *id;
  int ch;
} Anchor;
typedef struct Text {
  Ch *c;
  Look *look;
  Para *p;
  Ruby *r;
  uint32_t *rb;
  Img *im;
  Anchor *an;
  char **link;
  Glyph *g;
  Page *pg;
  Cell_ *cell;
  Table *tab;
  Mark1 *mg;
  Pack *z;
  int ncell, ccell, ntab, ctab, nmg, cmg;
  int nc, cc, nlook, clook, np, cp, nr, cr, nrb, crb, nim, cim, nan, can, nlink, clink, ng, cg, npg, cpg;
  int wm;                                                    /* what the style sheet says, or 0 */
  View v;                                                    /* what it was set for; w 0 = not yet */
} Text;

typedef struct {                                             /* the style of an element */
  float fs, indent, start, end, w, h, m[4], pad[4];          /* m, pad: top right bottom left */
  int link;
  uint16_t font;
  uint8_t border;
  uint8_t b, i, align, tcy, emph, line, pre, list, none, bb, ba, wm;
  int8_t va;
} Css;
typedef struct {
  char tag[24];
  const char *cls, *clse, *id, *ide;
  Css c;
  uint8_t block, skip;
  int count, cell;                                           /* cell: a cell of a table that is set as one */
} El;
typedef struct {
  Book *b;
  Text *t;
  El *el;
  int n, cap;
  int sheet[24], ns;
  Sheet own;                                                 /* <style> and style="" */
  int from, brk, ruby, rubyc, li;                            /* the paragraph being read: its first character, ... */
  float gap;
  uint32_t mark[8];                                          /* what stands before the text of a list item */
  int nmark;
  int cell, deep, row, col, busy[64];                        /* tables: the cell being read; how deep; rows that a cell above still takes */
  int nl;                                                    /* the space before had the end of a line in it */
} Rd;
static int comp_fits(const Comp *c, const El *e) {
  if (c->tag && (strlen(e->tag) != c->ntag || strncasecmp(e->tag, c->tag, c->ntag))) return 0;
  if (c->id && (e->ide - e->id != c->nid || memcmp(e->id, c->id, c->nid))) return 0;
  for (int i = 0; i < 4 && c->cls[i]; i++) {
    const char *p = e->cls;
    int ok = 0;
    while (p < e->clse && !ok) {
      const char *s;
      while (p < e->clse && is_ws(*p)) p++;
      for (s = p; p < e->clse && !is_ws(*p);) p++;
      ok = p - s == c->ncls[i] && !memcmp(s, c->cls[i], c->ncls[i]);
    }
    if (!ok) return 0;
  }
  return 1;
}
static int rule_fits(const Rule *r, const El *el, int n) {
  int k = r->nc - 1, i = n;
  if (!comp_fits(&r->c[k], &el[i])) return 0;
  while (k > 0) {
    int child = r->c[k--].child;
    for (i--; i >= 0 && !comp_fits(&r->c[k], &el[i]); i--) if (child) return 0;
    if (i < 0) return 0;
  }
  return 1;
}
static float css_em(const Decl *d, float fs, float whole) {  /* in em of the book */
  return d->unit == 2 ? d->v / 100 * whole : d->unit == 1 ? d->v : d->v * fs;
}
static void css_apply(Css *c, const Css *up, const Decl *d, int n, int sizes) {
  for (int i = 0; i < n; i++, d++) {
    if (sizes != (d->prop == P_FS || d->prop == P_WM)) continue;   /* em are of the final size of the letters */
    switch (d->prop) {
    case P_WM: c->wm = (uint8_t)d->v; break;
    case P_FS: c->fs = CLAMP(d->unit ? d->v : up->fs * d->v, .5f, 4); break;
    case P_BOLD: c->b = d->v > 0; break;
    case P_FONT: c->font = (uint16_t)d->v; break;
    case P_BORDER: c->border = d->v > 0; break;
    case P_ITALIC: c->i = d->v > 0; break;
    case P_ALIGN: c->align = (uint8_t)d->v; break;
    case P_INDENT: c->indent = CLAMP(css_em(d, c->fs, 30), -20, 20); break;
    case P_TCY: c->tcy = d->v > 0; break;
    case P_EMPH: c->emph = (uint8_t)d->v; break;
    case P_VA: c->va = (int8_t)d->v; break;
    case P_NONE: c->none = d->v > 0; break;
    case P_BB: c->bb = d->v > 0; break;
    case P_BA: c->ba = d->v > 0; break;
    case P_LINE: c->line = (uint8_t)d->v; break;
    case P_LIST: c->list = d->v > 0; break;
    case P_PRE: c->pre = d->v > 0; break;
    case P_W: c->w = d->unit == 2 ? 0 : css_em(d, c->fs, 0); break;
    case P_H: c->h = d->unit == 2 ? 0 : css_em(d, c->fs, 0); break;
    default:
      if (d->prop >= P_MT && d->prop <= P_ML) c->m[d->prop - P_MT] = CLAMP(css_em(d, c->fs, 25), -10, 25);
      if (d->prop >= P_PT && d->prop <= P_PL) c->pad[d->prop - P_PT] = CLAMP(css_em(d, c->fs, 25), 0, 25);
    }
  }
}
typedef struct {
  const Sheet *s;
  const Rule *r;
  int order;
} Hit;
static int hit_cmp(const void *a, const void *b) {
  const Hit *x = a, *y = b;
  return x->r->spec != y->r->spec ? (x->r->spec > y->r->spec) - (x->r->spec < y->r->spec) : x->order - y->order;
}
static void el_style(Rd *r, const Xml *x) {
  El *e = &r->el[r->n];
  Css *c = &e->c;
  const Css *up = r->n ? &r->el[r->n - 1].c : NULL;
  static const Css first = { .fs = 1, .align = AL_JUST, .list = 1 };
  Hit h[64];
  int nh = 0, k, i, own0 = r->own.nd;
  const char *a, *b, *t = e->tag;
  if (!up) up = &first;
  *c = *up;
  memset(c->m, 0, sizeof c->m);
  memset(c->pad, 0, sizeof c->pad);
  c->w = c->h = 0;
  c->none = c->bb = c->ba = c->border = 0;
#define IS(n) (!strcmp(t, n))
  if (t[0] == 'h' && t[1] >= '1' && t[1] <= '6' && !t[2]) {
    static const float sz[] = { 1.6f, 1.4f, 1.2f, 1.1f, 1, 1 };
    c->fs = up->fs * sz[t[1] - '1'];
    c->b = 1;
    c->indent = 0;
    c->align = AL_START;
    if (!r->b->ja) c->m[0] = c->m[2] = 1;
    else c->m[1] = c->m[3] = c->m[0] = c->m[2] = 0;
  }
  else if (IS("b") || IS("strong") || IS("th")) {
    c->b = 1;
    if (*t == 't') c->align = AL_CENTER;
  }
  else if (IS("i") || IS("em") || IS("cite") || IS("dfn")) c->i = 1;
  else if (IS("sup")) c->va = 1, c->fs = up->fs * .7f;
  else if (IS("sub")) c->va = -1, c->fs = up->fs * .7f;
  else if (IS("small")) c->fs = up->fs * .85f;
  else if (IS("big")) c->fs = up->fs * 1.2f;
  else if (IS("u") || IS("ins")) c->line = 1;
  else if (IS("s") || IS("del") || IS("strike")) c->line = 2;
  else if (IS("pre")) c->pre = 1, c->align = AL_START;
  else if (IS("center")) c->align = AL_CENTER;
  else if (IS("nav")) c->list = 0;
  else if (IS("p") && !r->b->ja) c->m[0] = c->m[2] = .7f;    /* novels in Japanese have none, and tell them apart by an indent */
#undef IS
  for (k = 0; k < r->ns; k++) {
    const Sheet *s = r->sheet[k] < 0 ? &r->own : &r->b->pack->sheet[r->sheet[k]];
    int list[24], nl = 0;
    list[nl++] = s->any;
    list[nl++] = s->tab[hash(t, (int)strlen(t)) & 127];
    if (e->ide > e->id) list[nl++] = s->tab[hash(e->id, (int)(e->ide - e->id)) & 127];
    for (a = e->cls; a < e->clse && nl < 24;) {
      while (a < e->clse && is_ws(*a)) a++;
      for (b = a; a < e->clse && !is_ws(*a);) a++;
      if (a > b) list[nl++] = s->tab[hash(b, (int)(a - b)) & 127];
    }
    for (i = 0; i < nl; i++) {
      int dup = 0;
      for (int j = 0; j < i; j++) dup |= list[j] == list[i];
      for (int q = dup ? 0 : list[i]; q && nh < 64; q = s->r[q - 1].next) if (rule_fits(&s->r[q - 1], r->el, r->n)) h[nh++] = (Hit) {
          s, &s->r[q - 1], k << 20 | q
        };
    }
  }
  if (nh > 1) qsort(h, (size_t)nh, sizeof *h, hit_cmp);
  if (attr_at(x, "style", &a, &b)) css_decls(&r->own, a, b);
  for (k = 1; k >= 0; k--) {
    for (i = 0; i < nh; i++) css_apply(c, up, h[i].s->d + h[i].r->d0, h[i].r->d1 - h[i].r->d0, k);
    css_apply(c, up, r->own.d + own0, r->own.nd - own0, k);
  }
  r->own.nd = own0;
}
static int look_id(Text *t, const Css *c) {
  Look l;
  memset(&l, 0, sizeof l);
  l.fs = c->fs > .2f ? MIN(c->fs, 8) : .2f;
  l.link = c->link;
  l.font = c->font;
  l.b = c->b;
  l.i = c->i;
  l.tcy = c->tcy;
  l.emph = c->emph;
  l.line = c->line;
  l.va = c->va;
  for (int i = t->nlook - 1; i >= 0 && i > t->nlook - 40; i--) if (!memcmp(&t->look[i], &l, sizeof l)) return i;
  if (t->nlook == 65535) return 0;
  GROW(t->look, t->nlook, t->clook);
  t->look[t->nlook] = l;
  return t->nlook++;
}
static void put(Text *t, uint32_t cp, int st, int ruby) {
  GROW(t->c, t->nc, t->cc);
  t->c[t->nc++] = (Ch) {
    cp, (uint16_t)st, (uint16_t)ruby
  };
}
/* The sides of the page that count as before, after, start and end of a paragraph depend on the direction. */
static int vertical(const Rd *r, const View *v) {
  if (v->wm) return v->wm == WM_VERTICAL;
  return r->t->wm ? r->t->wm == WM_VERTICAL : r->b->rtl && r->b->ja;
}
static void para_end(Rd *r, const Css *c, const char *tag, int rule) {
  Text *t = r->t;
  int a = r->from, b = t->nc, blank = 0, k;
  while (b > a && t->c[b - 1].cp == ' ') b--;
  if (b - a == 1 && t->c[a].cp == '\n') blank = 1;
  else if (b > a && t->c[b - 1].cp == '\n') b--;             /* a break at the end begins no line */
  if (b == a && !rule) {
    t->nc = MAX(b, a);
    return;
  }
  if (b > a + 1 || blank) {                                  /* pictures without text around them stand alone */
    for (k = a; k < b && (t->c[k].cp == C_IMG || is_ws((int)t->c[k].cp)); k++) {}
  } else k = b > a && t->c[a].cp == C_IMG ? b : a;
  if (k == b && b > a && !blank) for (k = a; k < b; k++) if (t->c[k].cp == C_IMG) t->im[t->c[k].ruby].block = 1;
  t->nc = b;
  GROW(t->p, t->np, t->cp);
  Para *p = &t->p[t->np++];
  memset(p, 0, sizeof *p);
  p->a = a;
  p->b = b;
  p->indent = c->indent;
  p->start = c->start;
  p->end = c->end;
  p->align = c->align;
  p->before = r->gap;
  p->brk = (uint8_t)r->brk;
  p->rule = (uint8_t)rule;
  p->blank = (uint8_t)blank;
  p->cell = r->cell;
  p->head = tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6' && !tag[2];
  r->gap = 0;
  r->brk = 0;
  r->from = t->nc;
}
static const char *const blocks = " html body p div section article header footer main aside nav figure figcaption h1 h2 h3 h4 h5 h6 hgroup ul ol li dl dt dd blockquote pre table caption thead tbody tfoot tr hr center form fieldset address details summary ";
static int is_block(const char *t) {
  char k[28];
  snprintf(k, sizeof k, " %s ", t);
  return strstr(blocks, k) != NULL;
}
static void read_text(Rd *r, const char *p, const char *e, int raw) {
  Text *t = r->t;
  const Css *c = &r->el[r->n - 1].c;
  int st = look_id(t, c);
  while (p < e) {
    uint32_t u = text_next(&p, e, raw);
    uint32_t last = t->nc > r->from ? t->c[t->nc - 1].cp : 0;
    if (r->ruby) {                                           /* the reading, which is not a part of the text */
      if (is_ws((int)u)) continue;
      GROW(t->rb, t->nrb, t->crb);
      t->rb[t->nrb++] = u;
      t->r[t->nr - 1].n++;
      continue;
    }
    if (u == 0xAD || u == 0x200B || u == 0xFEFF || u == 0x200D || u == 0x200C || (u >= 0xFE00 && u <= 0xFE0F) || (u >= 0xE0100 && u <= 0xE01EF)) continue;
    if (is_ws((int)u)) {
      if (c->pre && u != '\r') u = u == '\n' ? '\n' : ' ';
      else {
        if (last != ' ') r->nl = 0;
        r->nl |= u == '\n';
        if (last && last != ' ' && last != '\n') put(t, ' ', st, 0);
        continue;
      }
    }
    else if (last == ' ' && r->nl && t->nc > r->from + 1 && !c->pre && is_cjk(u) && is_cjk(t->c[t->nc - 2].cp)) {
      if (t->c[t->nc - 2].cp != C_IMG) t->nc--;              /* a line of the file ends within Japanese: no space */
    }
    if (r->nmark && t->nc == r->from) {
      for (int i = 0; i < r->nmark; i++) put(t, r->mark[i], st, 0);
      r->nmark = 0;
    }
    put(t, u, st, 0);
  }
}
static NSVGimage *svg_read(unsigned char *d, size_t n) {     /* takes d */
  char *t = utf8_of(d, n);
  const char *p = strstr(t, "<svg");
  int deep = 0, bad = !p;
  for (; p && *p && !bad; p++) if (*p == '<') {              /* nanosvg keeps its groups in a stack of 128 */
      deep += p[1] == '/' ? -1 : p[1] != '!' && p[1] != '?';
      const char *e = strchr(p, '>');
      if (e && e > p && e[-1] == '/' && p[1] != '/') deep--;
      bad = deep > 100;
    }
  NSVGimage *m = bad ? NULL : nsvgParse(t, "px", 96);
  free(t);
  if (m && !(m->width >= 1 && m->height >= 1 && m->width <= 16384 && m->height <= 16384)) {
    nsvgDelete(m);
    m = NULL;
  }
  return m;
}
static int is_svg(const char *path) {
  const char *e = strrchr(path, '.');
  return e && !strcasecmp(e, ".svg");
}
static void read_image(Rd *r, const Xml *x) {
  Text *t = r->t;
  char h[900], p[1200];
  const Css *c = &r->el[r->n].c;
  if (!attr(x, "src", h, sizeof h) && !attr(x, "href", h, sizeof h) && !attr(x, "data", h, sizeof h)) return;
  if (!strncmp(h, "data:", 5) || t->nim >= 65535) return;
  href_path(p, sizeof p, r->b->part[r->b->pack->kept[0]->part].path, h, NULL);
  Img im = {0};
  size_t n;
  unsigned char *d = zip_read(r->b->pack, p, &n);
  int ok = 0;
  if (d && is_svg(p)) {
    NSVGimage *g = svg_read(d, n);
    if (g) {
      im.pw = (int)g->width;
      im.ph = (int)g->height;
      ok = 1;
      nsvgDelete(g);
    }
  } else {
    ok = d && picture_size(d, n, &im.pw, &im.ph);
    free(d);
  }
  if (!ok) {                                                 /* its text instead */
    const char *a, *e;
    if (attr_at(x, "alt", &a, &e)) read_text(r, a, e, 0);
    return;
  }
  im.path = dup_s(p);
  im.w = c->w;
  im.h = c->h;
  GROW(t->im, t->nim, t->cim);
  t->im[t->nim] = im;
  put(t, C_IMG, look_id(t, c), t->nim++);
}
/* ════════════════════ formulas ════════════════════ */
/* MathML as nested boxes: each function lays its parts out from (0, 0) of its base line, and they are moved after that. */
typedef struct {
  char tag[16], *text;
  int kid, next, fence;                                      /* indexes, 0 = none */
} MNode;
typedef struct {
  float w, up, down;
} MBox;
typedef struct {
  Text *t;
  MNode *n;
  int nn, cn;
} Math;
static int math_node(Math *m, Xml *x, int deep) {            /* reads the element x is at; its index */
  int me = m->nn, last = 0, ev;
  GROW(m->n, m->nn, m->cn);
  memset(&m->n[me], 0, sizeof *m->n);
  snprintf(m->n[me].tag, sizeof m->n[me].tag, "%.15s", x->tag);
  m->nn++;
  if (x->self) return me;
  while ((ev = xml_next(x))) {
    if (ev == X_CLOSE) break;
    if (ev == X_TEXT) {
      Buf o = {0};
      const char *p = x->a;
      char u[4];
      if (m->n[me].text) buf_str(&o, m->n[me].text);
      while (p < x->ae) {
        uint32_t c = text_next(&p, x->ae, x->raw);
        if (!is_ws((int)c) && !(c >= 0x2061 && c <= 0x2064)) buf_add(&o, u, (size_t)u8_put(u, c));
      }
      if (o.n) free(m->n[me].text), m->n[me].text = o.p;
      else free(o.p);
      continue;
    }
    if (deep > 60 || m->nn > 4000) {                         /* its text would be of no use without the rest */
      continue;
    }
    int k = math_node(m, x, deep + 1);
    if (last) m->n[last].next = k;
    else m->n[me].kid = k;
    last = k;
  }
  return me;
}
static void math_move(Text *t, int a, float dx, float dy) {
  for (; a < t->nmg; a++) t->mg[a].x += dx, t->mg[a].y += dy;
}
static void math_line(Text *t, float x, float y, float w, float h) {
  GROW(t->mg, t->nmg, t->cmg);
  t->mg[t->nmg++] = (Mark1) {
    x, y, w, h, 0, 0, 0
  };
}
static MBox math_text(Text *t, const char *s, float size, int it) {
  MBox b = { 0, size * .75f, size * .2f };
  int u, tall = 0;
  while (s && (u = u8_get(&s)) && t->nmg < 200000) {
    GROW(t->mg, t->nmg, t->cmg);
    t->mg[t->nmg++] = (Mark1) {
      b.w, 0, 0, 0, size, (uint32_t)u, it
    };
    b.w += glyph_of(FONT_MINCHO, 0, it, (uint32_t)u).adv * size;
    tall |= (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u < 128 && strchr("bdfhklt()[]{}|/", u)) || u > 0x2000;
  }
  if (!tall) b.up = size * .5f;
  return b;
}
static int math_op(const char *s) {                          /* 1 stands between two things, 2 a bracket, 3 a large one with limits, 4 a comma */
  int u = s ? u8_get(&s) : 0;
  if (!u) return 0;
  if (u < 128) return strchr("+-=<>*:", u) ? 1 : strchr("()[]{}|", u) ? 2 : strchr(",;", u) ? 4 : 0;
  if (u == 0x2211 || u == 0x220F || u == 0x2210 || (u >= 0x22C0 && u <= 0x22C3)) return 3;
  if (u == 0x222B || u == 0x222C || u == 0x222E) return 5;   /* an integral is as large, but its limits stand beside it */
  if (u == 0x2016 || (u >= 0x2308 && u <= 0x230B) || u == 0x27E8 || u == 0x27E9) return 2;
  return u == 0xB1 || u == 0xD7 || u == 0xF7 || u == 0xB7 || (u >= 0x2190 && u <= 0x21FF) || (u >= 0x2208 && u <= 0x220B) || u == 0x2212 || (u >= 0x2213 && u <= 0x22FF && u != 0x221A && u != 0x221E && u != 0x2220 && u != 0x2225);
}
static MBox math_box(Math *m, int n, float size);
static MBox math_row(Math *m, int kid, float size) {
  Text *t = m->t;
  MBox b = {0};
  struct {
    int a, n;
    MBox b;
    int op, i;
  } *k = NULL;
  int nk = 0, ck = 0;
  for (int i = kid; i; i = m->n[i].next) {
    GROW(k, nk, ck);
    int op = strcmp(m->n[i].tag, "mo") ? 0 : math_op(m->n[i].text);
    k[nk].a = t->nmg;
    k[nk].op = op;
    k[nk].i = i;
    k[nk].b = (MBox) {
      0
    };
    if (op != 2) {
      k[nk].b = math_box(m, i, size);
      b.up = MAX(b.up, k[nk].b.up);
      b.down = MAX(b.down, k[nk].b.down);
    }
    k[nk].n = t->nmg - k[nk].a;
    nk++;
  }
  for (int i = 0; i < nk; i++) if (k[i].op == 2) {           /* brackets are as high as what they enclose */
      static const char *const pair[] = { "()", "[]", "{}", "\xE2\x8C\x88\xE2\x8C\x89", "\xE2\x8C\x8A\xE2\x8C\x8B", "\xE2\x9F\xA8\xE2\x9F\xA9" };
      const char *me = m->n[k[i].i].text;
      int lo = 0, hi = nk;                                   /* the things between it and its partner */
      for (int j = 0; me && j < COUNT(pair); j++) {
        size_t l = strlen(pair[j]) / 2;
        int way = !strncmp(me, pair[j], l) && !me[l] ? 1 : !strcmp(me, pair[j] + l) ? -1 : 0, deep = 1, q;
        if (!way) continue;
        for (q = i + way; q >= 0 && q < nk; q += way) {
          const char *o = k[q].op == 2 ? m->n[k[q].i].text : "";
          deep += !strcmp(o, me) ? 1 : strlen(o) == l && !strncmp(o, pair[j] + (way > 0 ? l : 0), l) ? -1 : 0;
          if (!deep) break;
        }
        if (way > 0) lo = i, hi = MIN(q, nk);
        else lo = MAX(q, 0), hi = i;
      }
      MBox in = {0};
      for (int q = lo; q < hi; q++) if (k[q].op != 2) in.up = MAX(in.up, k[q].b.up), in.down = MAX(in.down, k[q].b.down);
      float h = MAX(in.up + in.down, size * .9f), z = h > size * 1.15f ? MIN(h * 1.08f, size * 6) : size;
      k[i].a = t->nmg;
      k[i].b = math_text(t, m->n[k[i].i].text, z, 0);
      if (z > size) math_move(t, k[i].a, 0, (in.down - in.up) / 2 + z * .28f);
      k[i].n = t->nmg - k[i].a;
    }
  if (!b.up) b.up = size * .75f, b.down = size * .2f;
  for (int i = 0; i < nk; i++) {
    float sp = k[i].op == 1 && i && k[i - 1].op != 1 && k[i - 1].op != 2 && size > .6f ? size * .24f : 0, end = sp > 0 ? sp : k[i].op == 4 ? size * .2f : 0;
    for (int j = k[i].a; j < k[i].a + k[i].n; j++) t->mg[j].x += b.w + sp;
    b.w += sp + k[i].b.w + end;
  }
  free(k);
  return b;
}
static MBox math_box(Math *m, int n, float size) {
  Text *t = m->t;
  const MNode *e = &m->n[n];
  int c[3] = { e->kid, 0, 0 }, a = t->nmg, p;
  MBox b = {0}, q, r;
  if (c[0]) c[1] = m->n[c[0]].next;
  if (c[1]) c[2] = m->n[c[1]].next;
#define IS(x) (!strcmp(e->tag, x))
  if (IS("annotation") || IS("annotation-xml") || IS("none") || IS("mprescripts")) return b;
  if (IS("semantics")) return c[0] ? math_box(m, c[0], size) : b;
  if (IS("mspace")) {
    b.w = size * .3f;
    return b;
  }
  if (!c[0]) {
    int op = IS("mo") ? math_op(e->text) : 0;
    const char *s = e->text ? e->text : "";
    size_t l = 0;
    for (const char *u = s; *u; u++) l += (*u & 0xC0) != 0x80;
    if (op == 3 || op == 5) {                                /* sums and integrals stand out */
      b = math_text(t, s, size * 1.5f, 0);
      math_move(t, a, 0, size * .2f);
      b.up = size * 1.1f;
      b.down = size * .45f;
      return b;
    }
    if (!strcmp(s, "-")) s = "\xE2\x88\x92";
    return math_text(t, s, size, IS("mi") && l == 1 && !(*s & 0x80));
  }
  if (IS("mfrac") && c[1]) {
    q = math_box(m, c[0], size * .85f);
    p = t->nmg;
    r = math_box(m, c[1], size * .85f);
    float ax = size * .28f, gap = size * .14f;               /* ax: how high the bar is */
    b.w = MAX(q.w, r.w) + size * .3f;
    for (int i = a; i < p; i++) t->mg[i].x += (b.w - q.w) / 2, t->mg[i].y -= ax + gap + q.down;
    math_move(t, p, (b.w - r.w) / 2, r.up + gap - ax);
    math_line(t, size * .06f, -ax - size * .025f, b.w - size * .12f, size * .05f);
    b.up = ax + gap + q.down + q.up;
    b.down = r.up + gap - ax + r.down;
    return b;
  }
  int under = IS("munder"), over = IS("mover"), both = IS("munderover"), op = m->n[c[0]].kid ? 0 : math_op(m->n[c[0]].text);
  if ((under || over || both) && c[1] && op != 5) {
    int lo = under || both ? c[1] : 0, hi = over ? c[1] : both ? c[2] : 0;
    q = math_box(m, c[0], size);
    b = q;
    float mid = q.w;
    p = t->nmg;
    if (hi) {
      r = math_box(m, hi, size * .65f);
      mid = MAX(mid, r.w);
      math_move(t, p, (q.w - r.w) / 2, -(q.up + size * .06f + r.down));
      b.up += r.up + r.down + size * .06f;
    }
    p = t->nmg;
    if (lo) {
      r = math_box(m, lo, size * .65f);
      mid = MAX(mid, r.w);
      math_move(t, p, (q.w - r.w) / 2, q.down + size * .06f + r.up);
      b.down += r.up + r.down + size * .06f;
    }
    math_move(t, a, (mid - q.w) / 2, 0);
    b.w = mid;
    return b;
  }
  int sub = IS("msub") || under, sup = IS("msup") || over, ss = IS("msubsup") || both;
  if ((sub || sup || ss) && c[1]) {
    b = q = math_box(m, c[0], size);
    int lo = sup ? 0 : c[1], hi = sup ? c[1] : ss ? c[2] : 0;
    float w = 0;
    if (lo) {
      p = t->nmg;
      r = math_box(m, lo, size * .7f);
      float y = MAX(q.down, size * .2f);
      math_move(t, p, q.w, y);
      w = r.w;
      b.down = MAX(b.down, y + r.down);
    }
    if (hi) {
      p = t->nmg;
      r = math_box(m, hi, size * .7f);
      float y = MAX(q.up - size * .3f, size * .38f);
      math_move(t, p, q.w + size * .04f, -y);
      w = MAX(w, r.w + size * .04f);
      b.up = MAX(b.up, y + r.up);
    }
    b.w += w + size * .05f;
    return b;
  }
  if (IS("msqrt") || IS("mroot")) {
    float s, w0 = 0;
    if (IS("mroot") && c[1]) {
      r = math_box(m, c[1], size * .55f);
      w0 = MAX(0, r.w - size * .25f);
      p = t->nmg;
      q = math_box(m, c[0], size);
      math_move(t, a, 0, 0);
      for (int i = a; i < p; i++) t->mg[i].y -= size * .45f;
      b.up = size * .45f + r.up;
    } else p = a, q = math_row(m, c[0], size);
    s = MAX(q.up + q.down + size * .12f, size * .9f);
    /* the sign is drawn with lines, so it fits any height */
    float x = w0 + size * .5f, top = -(q.up + size * .14f), th = size * .05f;
    math_move(t, p, x + size * .08f, 0);
    for (int i = 0; i < 24; i++) {                           /* the long stroke, then the short one */
      float f = (float)i / 24;
      math_line(t, w0 + size * (.24f + .26f * f), q.down - s * f - s / 24, size * .06f, s / 24 + th);
      if (i < 8) math_line(t, w0 + size * (.08f + .16f * f * 3), q.down - s * (.45f - .45f * f * 3), size * .09f, s * .06f + th);
    }
    math_line(t, x, top, q.w + size * .16f, th);
    b.w = x + q.w + size * .22f;
    b.up = MAX(b.up, q.up + size * .2f);
    b.down = q.down + size * .03f;
    return b;
  }
  if (IS("mtable")) {
    float cw[32] = {0}, *rh, y = 0;
    MBox *cell;
    int *at, nr = 0, nc = 0, i, k, ir, ic;
    for (i = c[0]; i; i = m->n[i].next) {
      for (k = m->n[i].kid, ic = 0; k; k = m->n[k].next) ic++;
      nc = MAX(nc, MIN(ic, 32));
      nr++;
    }
    cell = xalloc(sizeof *cell * (size_t)(nr * nc + 1));
    at = xalloc(sizeof *at * (size_t)(nr * nc + 2));
    rh = xalloc(sizeof *rh * (size_t)(nr * 2 + 2));
    for (i = c[0], ir = 0; i; i = m->n[i].next, ir++) for (k = m->n[i].kid, ic = 0; ic < nc; ic++, k = k ? m->n[k].next : 0) {
        MBox *z = &cell[ir * nc + ic];
        at[ir * nc + ic] = t->nmg;
        if (k) *z = math_box(m, k, size);
        cw[ic] = MAX(cw[ic], z->w);
        rh[ir * 2] = MAX(rh[ir * 2], z->up);
        rh[ir * 2 + 1] = MAX(rh[ir * 2 + 1], z->down);
      }
    at[nr * nc] = t->nmg;
    for (ir = 0; ir < nr; ir++) {
      float x = 0;
      y += rh[ir * 2] + (ir ? size * .3f : 0);
      for (ic = 0; ic < nc; ic++) {
        int g = ir * nc + ic;
        for (i = at[g]; i < at[g + 1]; i++) t->mg[i].x += x + (cw[ic] - cell[g].w) / 2, t->mg[i].y += y;
        x += cw[ic] + size * .7f;
      }
      b.w = MAX(b.w, x - size * .7f);
      y += rh[ir * 2 + 1];
    }
    b.up = y / 2 + size * .28f;
    b.down = y / 2 - size * .28f;
    math_move(t, a, 0, -b.up);
    free(cell), free(at), free(rh);
    return b;
  }
  if (IS("mfenced")) {
    q = math_row(m, c[0], size);
    float z = MAX(q.up + q.down, size * .9f) > size * 1.15f ? MIN((q.up + q.down) * 1.08f, size * 6) : size, dy = z > size ? (q.down - q.up) / 2 + z * .28f : 0;
    p = t->nmg;
    r = math_text(t, "(", z, 0);
    math_move(t, p, -r.w, dy);
    p = t->nmg;
    math_text(t, ")", z, 0);
    math_move(t, p, q.w, dy);
    math_move(t, a, r.w, 0);
    q.w += r.w * 2;
    return q;
  }
#undef IS
  return math_row(m, c[0], size);                            /* mrow, mstyle, mpadded, mphantom, menclose, mtd ... */
}
static void read_math(Rd *r, Xml *x) {
  Text *t = r->t;
  Math m = { .t = t };
  Img im = { .math = 1, .pw = 1, .ph = 1 };
  char alt[600];
  Buf o = {0};
  int has = attr(x, "alttext", alt, sizeof alt) && *alt;
  GROW(m.n, m.nn, m.cn);
  memset(m.n, 0, sizeof *m.n);                               /* 0 means none */
  m.nn = 1;
  int top = math_node(&m, x, 0);
  im.a = t->nmg;
  MBox b = math_box(&m, top, 1);
  im.n = t->nmg - im.a;
  buf_str(&o, has ? alt : "");
  for (int i = 0; i < m.nn; i++) {
    if (!has && m.n[i].text && strncmp(m.n[i].tag, "annotation", 10)) buf_str(&o, m.n[i].text);
    free(m.n[i].text);
  }
  free(m.n);
  if (!im.n || !(b.w > 0 && b.w < 1e5f && b.up + b.down < 1e5f) || t->nim >= 65535) {
    free(o.p);
    return;
  }
  im.mw = b.w;
  im.up = b.up;
  im.down = MAX(b.down, 0);
  im.alt = o.p;
  GROW(t->im, t->nim, t->cim);
  t->im[t->nim] = im;
  put(t, C_IMG, look_id(t, &r->el[r->n].c), t->nim++);
}
/* A sound or a film of the book: a line to press; its address begins with "media:". */
static void read_media(Rd *r, const Xml *x, const char *path) {
  Text *t = r->t;
  char h[900], p[1200], u[1300];
  int ok = attr(x, "src", h, sizeof h), ev, film = *x->tag == 'v';
  Xml y = *x;
  while (!ok && !x->self && (ev = xml_next(&y))) {
    if (ev == X_CLOSE && !strcmp(y.tag, x->tag)) break;
    ok = ev == X_OPEN && !strcmp(y.tag, "source") && attr(&y, "src", h, sizeof h);
  }
  if (!ok) return;
  href_path(p, sizeof p, path, h, NULL);
  if (map_get(&r->b->pack->names, p, (int)strlen(p)) < 0) return;   /* on the net: not opened by a book */
  snprintf(u, sizeof u, "media:%s", p);
  GROW(t->link, t->nlink, t->clink);
  t->link[t->nlink++] = dup_s(u);
  Css c = r->el[r->n].c;
  c.link = t->nlink;
  const char *s = film ? _("Play the film") : _("Play the sound");
  int st = look_id(t, &c), k;
  put(t, 0x25B6, st, 0);
  put(t, ' ', st, 0);
  while ((k = u8_get(&s))) put(t, (uint32_t)k, st, 0);
}
/* ════════════════════ a part ════════════════════ */
/* What a new block adds: its margins, by the direction of the page. */
static void block_in(Rd *r, El *e, const View *v) {
  Css *c = &e->c;
  int vert = vertical(r, v), s = vert ? 0 : 3, f = vert ? 2 : 1, a = vert ? 1 : 0;
  float in = c->m[s] + c->pad[s];
  if (!strcmp(e->tag, "blockquote") || !strcmp(e->tag, "dd")) in = in > 0 ? in : 2;
  if ((!strcmp(e->tag, "ul") || !strcmp(e->tag, "ol")) && c->list) in = in > 0 ? in : 1;
  c->start = CLAMP(c->start + in, 0, 30);
  c->end = CLAMP(c->end + c->m[f] + c->pad[f], 0, 30);
  if (strcmp(e->tag, "body") && strcmp(e->tag, "html")) r->gap = MAX(r->gap, c->m[a]) + c->pad[a];
  if (c->bb) r->brk = 1;
}
static void block_out(Rd *r, El *e, const View *v) {
  const Css *c = &e->c;
  int z = vertical(r, v) ? 3 : 2;
  if (strcmp(e->tag, "body") && strcmp(e->tag, "html")) r->gap = MAX(r->gap, c->m[z]) + c->pad[z];
  if (c->ba) r->brk = 1;
}
/* The style sheets that the head names, before anything is styled: they reach <html> itself, too. */
static void sheets_read(Rd *r, const char *src, const char *path) {
  Xml x = {0};
  char h[900], full[1200];
  int ev;
  x.p = src;
  while ((ev = xml_next(&x)) && strcmp(x.tag, "body")) {
    const char *a, *e;
    if (ev != X_OPEN || (x.self && *x.tag == 's') || r->ns == 24) continue;
    if (!strcmp(x.tag, "link") && attr_at(&x, "rel", &a, &e) && word_in(a, e, "stylesheet") && !word_in(a, e, "alternate") && attr(&x, "href", h, sizeof h)) {
      href_path(full, sizeof full, path, h, NULL);
      r->sheet[r->ns++] = sheet_get(r->b->pack, full);
    }
    if (!strcmp(x.tag, "style")) {
      css_parse(r->b->pack, &r->own, x.p, path, 4);
      if (!r->ns || r->sheet[r->ns - 1] >= 0) r->sheet[r->ns++] = -1;
      if ((a = strstr(x.p, "</style"))) x.p = a;
    }
  }
}
static void part_read(Book *b, Chap *ch, const View *v) {
  Text *t = ch->t;
  Rd r = { .b = b, .t = t };
  const char *path = b->part[ch->part].path;
  char *src, h[900];
  int ev, dead = 0;                                          /* dead: the depth of an element that is not shown */
  Xml x = {0};
  t->wm = 0;
  r.own.z = b->pack;
  if (b->part[ch->part].image) {
    snprintf(h, sizeof h, "<img src=\"/%.800s\"/>", path);
    src = dup_s(h);
  } else if (!(src = zip_text(b->pack, path))) src = dup_s("");
  sheets_read(&r, src, path);
  x.p = src;
  while ((ev = xml_next(&x))) {
    if (ev == X_TEXT) {
      if (!dead && r.n) read_text(&r, x.a, x.ae, x.raw);
      continue;
    }
    if (ev == X_CLOSE) {
      int i = r.n - 1;
      while (i >= 0 && strcmp(r.el[i].tag, x.tag)) i--;
      if (i < 0) continue;
      while (r.n > i) {
        El *e = &r.el[r.n - 1];
        if (dead > r.n) dead = 0;
        if (!dead && e->block) {
          para_end(&r, &e->c, e->tag, 0);
          block_out(&r, e, v);
        }
        if (dead == r.n) dead = 0;
        if (e->cell) r.cell = 0;
        if (!strcmp(e->tag, "table") && r.deep) r.deep--;
        if (!strcmp(e->tag, "rt") && r.ruby) {
          r.ruby = 0;
          for (int k = r.rubyc; k < t->nc; k++) if (t->c[k].cp != C_IMG && t->r[t->nr - 1].n && t->nr < 65535) t->c[k].ruby = (uint16_t)t->nr;
          r.rubyc = t->nc;
        }
        r.n--;
      }
      continue;
    }
    if (!strcmp(x.tag, "script") || !strcmp(x.tag, "style")) {
      if (x.self) continue;
      const char *q = strstr(x.p, x.tag[1] == 't' ? "</style" : "</script");
      x.p = q ? q : x.p + strlen(x.p);
      continue;
    }
    if (r.n >= 250) continue;
    GROW(r.el, r.n, r.cap);
    El *e = &r.el[r.n];
    memset(e, 0, sizeof *e);
    strcpy(e->tag, x.tag);
    e->cls = e->clse = e->id = e->ide = "";
    attr_at(&x, "class", &e->cls, &e->clse);
    attr_at(&x, "id", &e->id, &e->ide);
    if (dead) {
      if (!x.self) r.n++;
      continue;
    }
    el_style(&r, &x);
    e->block = (uint8_t)is_block(e->tag);
#define IS(n) (!strcmp(e->tag, n))
    if (e->c.none || IS("head") || IS("title") || IS("rp") || IS("template") || IS("noscript") || IS("audio") || IS("video")) {
      if (!e->c.none && (IS("audio") || IS("video"))) read_media(&r, &x, path);
      if (!x.self) dead = ++r.n;
      continue;
    }
    if (IS("meta") || IS("link") || IS("wbr")) continue;
    if (IS("math")) {
      read_math(&r, &x);
      continue;
    }
    if (IS("table")) {
      if (++r.deep == 1) {
        GROW(t->tab, t->ntab, t->ctab);
        t->tab[t->ntab++] = (Table) {
          0, 0, 0, 0
        };
        memset(r.busy, 0, sizeof r.busy);
        r.row = -1;
      }
      if (r.deep == 1 && e->c.border) t->tab[t->ntab - 1].lines = 1;
    }
    if (r.deep == 1 && IS("tr")) {
      if (r.row >= 0) for (int k = 0; k < 64; k++) r.busy[k] -= r.busy[k] > 0;
      r.row++;
      r.col = 0;
      t->tab[t->ntab - 1].rows = r.row + 1;
    }
    if (r.deep == 1 && r.row >= 0 && !r.cell && (IS("td") || IS("th"))) {   /* tables in tables are set as lines of text */
      Table *w = &t->tab[t->ntab - 1];
      Cell_ q = { t->ntab, r.row, 0, 1, 1 };
      if (attr(&x, "colspan", h, sizeof h)) q.cs = CLAMP(atoi(h), 1, 64);
      if (attr(&x, "rowspan", h, sizeof h)) q.rs = CLAMP(atoi(h), 1, 1000);
      while (r.col < 63 && r.busy[r.col]) r.col++;
      q.col = r.col;
      q.cs = MIN(q.cs, 64 - q.col);
      for (int k = 0; k < q.cs; k++) r.busy[q.col + k] = q.rs;
      r.col = MIN(r.col + q.cs, 63);
      w->cols = MAX(w->cols, q.col + q.cs);
      if (e->c.border || IS("th")) w->lines = 1;
      if (r.n) para_end(&r, &r.el[r.n - 1].c, r.el[r.n - 1].tag, 0);
      GROW(t->cell, t->ncell, t->ccell);
      t->cell[t->ncell++] = q;
      r.gap = 0;
      r.cell = t->ncell;
      e->cell = 1;
      e->block = 1;
      e->c.start = e->c.end = e->c.indent = 0;
      memset(e->c.m, 0, sizeof e->c.m);                      /* the room in a cell is the reader's */
      memset(e->c.pad, 0, sizeof e->c.pad);
    }
    if (IS("html") || IS("body")) {
      if (e->c.wm) t->wm = e->c.wm;
      memset(e->c.pad, 0, sizeof e->c.pad);                  /* the margins of the page are the reader's */
      memset(e->c.m, 0, sizeof e->c.m);
    }
    if (e->block) {
      if (r.n) para_end(&r, &r.el[r.n - 1].c, r.el[r.n - 1].tag, 0);
      block_in(&r, e, v);
      if (r.deep == 1 && IS("table")) t->tab[t->ntab - 1].start = e->c.start;
    }
    if (e->ide > e->id || (IS("a") && attr_at(&x, "name", &e->id, &e->ide))) {
      GROW(t->an, t->nan, t->can);
      t->an[t->nan++] = (Anchor) {
        dup_n(e->id, (size_t)(e->ide - e->id)), t->nc
      };
    }
    if (IS("br")) {
      put(t, '\n', look_id(t, &e->c), 0);
      continue;
    }
    if (IS("hr")) {
      para_end(&r, &e->c, "", 1);
      block_out(&r, e, v);
      continue;
    }
    if (IS("img") || IS("image") || (IS("object") && !x.self)) read_image(&r, &x);
    if (IS("a") && attr(&x, "href", h, sizeof h) && *h) {
      GROW(t->link, t->nlink, t->clink);
      t->link[t->nlink++] = dup_s(h);
      e->c.link = t->nlink;
    }
    if (IS("ruby") || IS("rb")) r.rubyc = IS("ruby") ? t->nc : r.rubyc;
    if (IS("rt") && !x.self) {
      GROW(t->r, t->nr, t->cr);
      t->r[t->nr++] = (Ruby) {
        t->nrb, 0
      };
      r.ruby = 1;
    }
    if (IS("li") && e->c.list && r.n) {
      El *l = &r.el[r.n - 1];
      r.nmark = 0;
      if (!strcmp(l->tag, "ol")) {
        char k[8];
        snprintf(k, sizeof k, "%d. ", ++l->count % 1000);
        for (const char *q = k; *q; q++) r.mark[r.nmark++] = (uint32_t) * q;
      } else {
        r.mark[r.nmark++] = 0x30FB;
        if (!b->ja) r.mark[0] = 0x2022, r.mark[r.nmark++] = ' ';
      }
    }
    if ((IS("td") || IS("th")) && !e->cell && t->nc > r.from) put(t, 0x3000, look_id(t, &e->c), 0);   /* a row of a table within a table */
    if (!x.self) r.n++;
    else {
      if (e->block) block_out(&r, e, v);
      if (e->cell) r.cell = 0;
      if (IS("table") && r.deep) r.deep--;
    }
#undef IS
  }
  if (r.n) para_end(&r, &r.el[r.n - 1].c, "", 0);
  free(r.el);
  sheet_free(&r.own);
  free(src);
}

/* ════════════════════ fonts ════════════════════ */
struct Face {
  char *key;
  int id, idx, ok;
  float em, asc, height;
  stbtt_fontinfo f;
  uint16_t (*vert)[2];                                       /* glyph -> its form in vertical text, sorted */
  int nvert;
  int web, glyphs;                                           /* a font of the book, which is not trusted */
  uint32_t glyf;                                             /* the length of this table */
};
unsigned char *(*font_resource)(const char *, size_t *);
unsigned char *(*font_role)(int, size_t *);
static const char *str_get(int id) {
  return id == FONT_GOTHIC ? "sans-serif" : "serif";
}
#include "../common/fonts.h"

/* A face for reading.  Where none of the usual Mincho fonts is there, or it is cut down to a few letters, another one
 * that has all of Japanese comes before the Gothic. */
static GRef glyph_of(int font, int b, int i, uint32_t cp) {
  static uint8_t done[2][2][2];
  static const char *const more[] = { "BIZUDMincho-Regular.ttf", "BIZUDPMincho-Regular.ttf", "ShipporiMincho-Regular.ttf", "ZenOldMincho-Regular.ttf", "ZenAntique-Regular.ttf", "SawarabiMincho-Regular.ttf", "ipaexm.ttf", "ipam.ttf", "TakaoMincho.ttf", "HanaMinA.ttf", "UtsukushiFONT.otf" };
  if (!done[font][b][i]) {
    done[font][b][i] = 1;
    Fam *m = family(font, b, i);
#define FULL(x) (stbtt_FindGlyphIndex(&(x)->f, 0x3042) && stbtt_FindGlyphIndex(&(x)->f, 0x9A0E) && stbtt_FindGlyphIndex(&(x)->f, 0x300C))
    if (font == FONT_MINCHO && m->n && (!FULL(m->s[0].f) || m->s[0].f == face_first(b ? GOTHIC_B "|" GOTHIC_R : GOTHIC_R) || m->s[0].f == face_first(GOTHIC_R))) for (int k = 0; k < COUNT(more); k++) {
        Face *f = face_named(more[k]);
        if (!f->ok || !FULL(f)) continue;
        memmove(m->s + 1, m->s, sizeof *m->s * (size_t)MIN(m->n, 7));
        m->s[0] = (Slot) {
          f, (uint8_t)b, (uint8_t)i
        };
        m->n = MIN(m->n + 1, 8);
        break;
      }
#undef FULL
  }
  GRef g = font_glyph(font, b, i, cp);
  if (g.face && g.glyph && cp > 0x2010 && cp != 0x3000 && !(cp >= 0x2028 && cp <= 0x202F) && cp < 0x10000) {    /* some fonts have an empty glyph for a letter they lack */
    static uint8_t *seen;                                    /* 1 fine, else the slot of the family + 2 */
    if (!seen) seen = xalloc(8 << 16);
    uint8_t *k = &seen[(uint32_t)(font * 4 + b * 2 + i) << 16 | cp];
    const Fam *m = family(font, b, i);
    if (!*k) {
      *k = 1;
      if (stbtt_IsGlyphEmpty(&g.face->f, g.glyph)) for (int n = 0; n < m->n; n++) {
          int o = stbtt_FindGlyphIndex(&m->s[n].f->f, (int)cp);
          if (!o || stbtt_IsGlyphEmpty(&m->s[n].f->f, o)) continue;
          *k = (uint8_t)(n + 2);
          break;
        }
    }
    if (*k > 1) {
      int adv, lsb;
      g.face = m->s[*k - 2].f;
      g.glyph = stbtt_FindGlyphIndex(&g.face->f, (int)cp);
      g.sb = m->s[*k - 2].sb;
      stbtt_GetGlyphHMetrics(&g.face->f, g.glyph, &adv, &lsb);
      g.adv = (float)adv * g.face->em;
    }
  }
  return g;
}

static unsigned be(const unsigned char *p) {
  return (unsigned)p[0] << 8 | p[1];
}
static int pair_cmp(const void *a, const void *b) {
  return (int)*(const uint16_t *)a - (int)*(const uint16_t *)b;
}
static void vert_add(Face *f, int *cap, unsigned from, unsigned to) {
  GROW(f->vert, f->nvert, *cap);
  f->vert[f->nvert][0] = (uint16_t)from;
  f->vert[f->nvert++][1] = (uint16_t)to;
}
/* The single substitutions of the features "vert" and "vrt2" in the GSUB table. */
static void vert_load(Face *f) {
  const unsigned char *d = f->f.data, *g = NULL, *fl, *ll;
  unsigned i, k, n = be(d + f->f.fontstart + 4), len = 0;
  int cap = 0;
  f->nvert = 0;
  for (i = 0; i < n; i++) {
    const unsigned char *t = d + f->f.fontstart + 12 + 16 * i;
    if (!memcmp(t, "GSUB", 4)) g = d + (be(t + 8) << 16 | be(t + 10)), len = be(t + 12) << 16 | be(t + 14);
  }
  if (!g || len < 10) return;
#define ROOM(p, n) ((size_t)((p) - g) + (size_t)(n) <= len)
  fl = g + be(g + 6);
  ll = g + be(g + 8);
  if (!ROOM(fl, 2) || !ROOM(ll, 2)) return;
  uint32_t seen = 0;
  for (i = 0, n = be(fl); i < n && ROOM(fl, 8 + 6 * i); i++) {
    const unsigned char *r = fl + 2 + 6 * i, *ft = fl + be(r + 4);
    if ((memcmp(r, "vert", 4) && memcmp(r, "vrt2", 4)) || !ROOM(ft, 4)) continue;
    for (k = 0; k < be(ft + 2) && ROOM(ft, 6 + 2 * k); k++) {
      unsigned li = be(ft + 4 + 2 * k), s;
      if (li >= be(ll) || !ROOM(ll, 4 + 2 * li) || (li < 32 && seen >> li & 1)) continue;
      if (li < 32) seen |= 1u << li;
      const unsigned char *l = ll + be(ll + 2 + 2 * li);
      if (!ROOM(l, 6)) continue;
      for (s = 0; s < be(l + 4) && ROOM(l, 8 + 2 * s); s++) {
        const unsigned char *t = l + be(l + 6 + 2 * s), *c;
        unsigned type = be(l), j, m, at = 0;
        if (!ROOM(t, 8)) continue;
        if (type == 7) {
          type = be(t + 2);
          t += be(t + 4) << 16 | be(t + 6);
          if (!ROOM(t, 6)) continue;
        }
        if (type != 1) continue;
        c = t + be(t + 2);
        if (!ROOM(c, 4)) continue;
        for (j = 0, m = be(c + 2); j < m; j++) {
          unsigned a, z;
          if (be(c) == 1) {
            if (!ROOM(c, 6 + 2 * j)) break;
            a = z = be(c + 4 + 2 * j);
          } else {
            if (!ROOM(c, 10 + 6 * j)) break;
            a = be(c + 4 + 6 * j);
            z = be(c + 6 + 6 * j);
          }
          for (; a <= z; a++, at++) {
            if (be(t) == 1) vert_add(f, &cap, a, (a + be(t + 4)) & 0xFFFF);
            else if (at < be(t + 4) && ROOM(t, 8 + 2 * at)) vert_add(f, &cap, a, be(t + 6 + 2 * at));
          }
        }
      }
    }
  }
#undef ROOM
  if (f->nvert) qsort(f->vert, (size_t)f->nvert, sizeof *f->vert, pair_cmp);
}
static int vert_glyph(Face *f, int g) {                      /* 0: the font has no other form */
  int a = 0, b;
  if (!f->vert && !f->nvert) {
    vert_load(f);
    if (!f->nvert) f->nvert = -1;
  }
  for (b = f->nvert - 1; a <= b;) {
    int m = (a + b) / 2;
    if (f->vert[m][0] == g) return f->vert[m][1];
    if (f->vert[m][0] < g) a = m + 1;
    else b = m - 1;
  }
  return 0;
}

/* ════════════════════ the fonts of a book ════════════════════ */
static void sha1(const unsigned char *d, size_t n, unsigned char out[20]) {
  uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 }, w[80];
  size_t all = (n + 8) / 64 * 64 + 64;
  for (size_t at = 0; at < all; at += 64) {
    for (int i = 0; i < 64; i++) {
      size_t k = at + (size_t)i;
      uint32_t c = k < n ? d[k] : k == n ? 0x80 : k >= all - 8 ? (uint32_t)((uint64_t)n * 8 >> (8 * (all - 1 - k)) & 255) : 0;
      w[i / 4] = w[i / 4] << 8 | c;
    }
    uint32_t a = h[0], b = h[1], c = h[2], e = h[3], g = h[4];
    for (int i = 0; i < 80; i++) {
      if (i >= 16) w[i] = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], w[i] = w[i] << 1 | w[i] >> 31;
      uint32_t f = i < 20 ? (b & c) | (~b & e) : i < 40 || i >= 60 ? b ^ c ^ e : (b & c) | (b & e) | (c & e);
      uint32_t t = (a << 5 | a >> 27) + f + g + w[i] + (i < 20 ? 0x5A827999 : i < 40 ? 0x6ED9EBA1 : i < 60 ? 0x8F1BBCDC : 0xCA62C1D6);
      g = e, e = c, c = b << 30 | b >> 2, b = a, a = t;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += e, h[4] += g;
  }
  for (int i = 0; i < 20; i++) out[i] = (unsigned char)(h[i / 4] >> (24 - i % 4 * 8));
}
/* The standard has readers undo this: the first bytes of a font are mixed with the identifier of its book. */
static void unscramble(const Pack *z, const char *path, unsigned char *d, size_t n) {
  for (int i = 0; i < z->nobf; i++) {
    unsigned char key[20];
    size_t kn = 0, len = 1040;
    if (strcmp(z->obf[i].path, path)) continue;
    if (z->obf[i].adobe) {
      const char *u = z->uuid ? z->uuid : "";
      unsigned v;
      len = 1024;
      while (*u && kn < 16) {
        if (*u == '-') u++;
        else if (sscanf(u, "%2x", &v) == 1 && u[1]) key[kn++] = (unsigned char)v, u += 2;
        else break;
      }
      if (kn < 16) return;
    } else {
      Buf o = {0};
      buf_str(&o, "");
      for (const char *u = z->uid ? z->uid : ""; *u; u++) if (!is_ws(*u)) buf_add(&o, u, 1);
      sha1((unsigned char *)o.p, o.n, key);
      free(o.p);
      kn = 20;
    }
    for (size_t k = 0; k < len && k < n; k++) d[k] ^= key[k % kn];
    return;
  }
}
static uint32_t be32(const unsigned char *p) {
  return (uint32_t)be(p) << 16 | be(p + 2);
}
static void wr32(unsigned char *p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = (unsigned char)(v >> (24 - 8 * i));
}
#define FONT_MAX (80u << 20)
#define FONT_PAD (1u << 20)                                  /* offsets of 16 bits that lead out of a table end up here */
static unsigned char *unwoff(const unsigned char *d, size_t *n) {   /* WOFF 1: the tables are packed one by one */
  unsigned k, nt = be(d + 12);
  size_t at = 12 + 16 * (size_t)nt, sum = at;
  if (*n < 44 + 20 * (size_t)nt || !nt || nt > 200) return NULL;
  for (k = 0; k < nt; k++) {
    uint32_t l = be32(d + 44 + 20 * k + 12);
    if (l > FONT_MAX) return NULL;
    sum += (l + 3) & ~(size_t)3;
  }
  if (sum > FONT_MAX) return NULL;
  unsigned char *o = calloc(sum + FONT_PAD, 1);
  if (!o) return NULL;
  memcpy(o, d + 4, 4);
  o[4] = (unsigned char)(nt >> 8);
  o[5] = (unsigned char)nt;
  for (k = 0; k < nt; k++) {
    const unsigned char *e = d + 44 + 20 * k;
    uint32_t off = be32(e + 4), pk = be32(e + 8), l = be32(e + 12);
    if (off > *n || pk > *n - off || pk > l || (pk < l && stbi_zlib_decode_buffer((char *)o + at, (int)l, (const char *)d + off, (int)pk) != (int)l)) {
      free(o);
      return NULL;
    }
    if (pk == l) memcpy(o + at, d + off, l);
    memcpy(o + 12 + 16 * k, e, 4);
    wr32(o + 12 + 16 * k + 8, (uint32_t)at);
    wr32(o + 12 + 16 * k + 12, l);
    at += (l + 3) & ~(size_t)3;
  }
  *n = sum;
  return o;
}
/* The tables lie inside the file, and those that are read with offsets of 32 bits are as long as they have to be. */
static int font_sound(const unsigned char *d, size_t n, Face *f) {
  unsigned i, k, nt;
  const unsigned char *t[8] = {0};
  uint32_t len[8] = {0};
  static const char *const want[8] = { "head", "hhea", "hmtx", "maxp", "cmap", "loca", "glyf", "CFF " };
  if (n < 12 || (be32(d) != 0x10000 && memcmp(d, "OTTO", 4) && memcmp(d, "true", 4))) return 0;
  nt = be(d + 4);
  if (12 + 16 * (size_t)nt > n) return 0;
  for (i = 0; i < nt; i++) {
    const unsigned char *e = d + 12 + 16 * i;
    uint32_t off = be32(e + 8), l = be32(e + 12);
    if (off > n || l > n - off) return 0;
    for (k = 0; k < 8; k++) if (!memcmp(e, want[k], 4) && !t[k]) t[k] = d + off, len[k] = l;
  }
  if (!t[0] || len[0] < 54 || !t[1] || len[1] < 36 || !t[2] || !t[3] || len[3] < 6 || !t[4] || len[4] < 4) return 0;
  unsigned em = be(t[0] + 18), ng = be(t[3] + 4);
  if (em < 64 || em > 16384 || !ng) return 0;
  f->glyphs = (int)ng;
  if (t[7]) f->glyf = 0;
  else {
    if (!t[5] || !t[6] || len[5] < (ng + 1) * (be(t[0] + 50) ? 4u : 2u)) return 0;
    f->glyf = len[6];
  }
  for (i = 0, k = be(t[4] + 2); i < k; i++) {                /* the encodings */
    if (4 + 8 * (i + 1) > len[4]) return 0;
    uint32_t off = be32(t[4] + 4 + 8 * i + 4);
    if (off > len[4] || len[4] - off < 16) return 0;
    const unsigned char *c = t[4] + off;
    if ((be(c) == 12 || be(c) == 13) && be32(c + 12) > (len[4] - off - 16) / 12) return 0;
    if (be(c) == 4 && (be(c + 6) < 2 || be(c + 6) & 1)) return 0;
  }
  return 1;
}
/* Whether the outline of a glyph can be read; stb_truetype believes its numbers. cost: glyphs that are still allowed */
static int glyph_sound(const Face *f, unsigned g, int deep, int *cost) {
  const stbtt_fontinfo *t = &f->f;
  uint32_t a, z;
  if (g >= (unsigned)f->glyphs || deep > 6 || --*cost < 0) return 0;
  if (t->indexToLocFormat) a = be32(t->data + t->loca + g * 4), z = be32(t->data + t->loca + g * 4 + 4);
  else a = be(t->data + t->loca + g * 2) * 2, z = be(t->data + t->loca + g * 2 + 2) * 2;
  if (a == z) return 1;
  if (a > z || z > f->glyf || z - a < 10) return 0;
  const unsigned char *p = t->data + t->glyf + a, *e = t->data + t->glyf + z;
  int nc = (int16_t)be(p), last = -1;
  p += 10;
  if (nc >= 0) {
    if (e - p < nc * 2 + 2) return !nc;
    for (int i = 0; i < nc; i++, p += 2) {
      if ((int)be(p) <= last) return 0;
      last = (int)be(p);
    }
    return 1;                                                /* the rest is less than FONT_PAD, wherever it leads */
  }
  for (unsigned flag = 0x20; flag & 0x20;) {
    if (e - p < 6) return 0;
    flag = be(p);
    if (!glyph_sound(f, be(p + 2), deep + 1, cost)) return 0;
    p += 4 + (flag & 1 ? 4 : 2) + (flag & 8 ? 2 : flag & 0x40 ? 4 : flag & 0x80 ? 8 : 0);
    if (p > e) return 0;
  }
  return 1;
}
/* A glyph of a font of the book, or NULL. */
static uint8_t *web_bitmap(const Face *f, float scale, float dx, int glyph, float size, int *w, int *h, int *x, int *y) {
  uint8_t *o = NULL;
  int cost = 200, x0, y0, x1, y1;
  if (glyph < 0 || glyph >= f->glyphs || (f->glyf && !glyph_sound(f, (unsigned)glyph, 0, &cost))) return NULL;
  if (setjmp(g_jump)) return NULL;
  g_armed = 1;
  if (stbtt_GetGlyphBox(&f->f, glyph, &x0, &y0, &x1, &y1) && x1 > x0 && y1 > y0 && (float)(x1 - x0) * scale < size * 8 && (float)(y1 - y0) * scale < size * 8) {
    stbtt_vertex *v = NULL;
    int n = stbtt_GetGlyphShape(&f->f, glyph, &v), in = n > 0 && n < 60000;
    for (int i = 0; i < n && in && f->glyf; i++) in = v[i].x >= x0 - 1 && v[i].x <= x1 + 1 && v[i].y >= y0 - 1 && v[i].y <= y1 + 1;
    stbtt_FreeShape(&f->f, v);
    if (in) o = stbtt_GetGlyphBitmapSubpixel(&f->f, scale, scale, dx, 0, glyph, w, h, x, y);
  }
  g_armed = 0;
  return o;
}
static void web_init(Face *f, unsigned char *d) {
  if (setjmp(g_jump)) return;
  g_armed = 1;
  f->ok = stbtt_InitFont(&f->f, d, 0);
  g_armed = 0;
}
static void web_load(const Pack *z, Web *w) {
  static int serial = 100000;
  size_t n;
  w->tried = 1;
  unsigned char *d = zip_read(z, w->path, &n), *o;
  if (!d) return;
  unscramble(z, w->path, d, n);
  Face *f = xalloc(sizeof *f);
  if (n > 44 && !memcmp(d, "wOFF", 4)) o = unwoff(d, &n);
  else if (n > FONT_MAX) o = NULL;
  else if ((o = calloc(n + FONT_PAD, 1))) memcpy(o, d, n);
  free(d);
  f->id = serial++;
  f->web = 1;
  if (o && font_sound(o, n, f)) web_init(f, o);
  if (f->ok) f->em = stbtt_ScaleForMappingEmToPixels(&f->f, 1);
  if (!f->ok) {
    free(o);
    free(f);
    return;
  }
  w->data = o;
  w->f = f;
}
static int web_glyph(const Face *f, uint32_t cp) {
  if (setjmp(g_jump)) return 0;
  g_armed = 1;
  int g = stbtt_FindGlyphIndex(&f->f, (int)cp);
  g_armed = 0;
  return g > 0 && g < f->glyphs ? g : 0;
}
static void fams_look(Pack *z, Fams *f) {                    /* which fonts a list of names stands for */
  f->seen = z->nweb + 1;
  f->n = 0;
  f->base = FONT_MINCHO;
  int set = 0;
  for (const char *p = f->s; *p; p += *p == ',') {
    char t[170];
    size_t n = 0;
    for (; *p && *p != ','; p++) if (*p != '"' && *p != '\'' && (n || !is_ws(*p)) && n < sizeof t - 1) t[n++] = *p;
    while (n && is_ws(t[n - 1])) n--;
    t[n] = 0;
    for (int i = 0; i < z->nweb && f->n < COUNT(f->web); i++) if (!strcmp(z->web[i].fam, t)) f->web[f->n++] = i;
    if (!set && (strstr(t, "sans") || strstr(t, "gothic") || strstr(t, "ゴシック") || strstr(t, "ゴ ") || !strcmp(t, "arial") || !strcmp(t, "helvetica"))) set = 1, f->base = FONT_GOTHIC;
    if (!set && (strstr(t, "serif") || strstr(t, "mincho") || strstr(t, "明朝") || strstr(t, "times"))) set = 1;
  }
}
/* The glyph of a letter in the typeface that was chosen; with FONT_BOOK that is what the style sheet names.  Letters
 * that only a font of the book has, such as rare characters, come from there in any case. */
static GRef glyph_at(const Text *t, const Look *l, int b, int i, uint32_t cp) {
  int book = t->v.font == FONT_BOOK, base = t->v.font == FONT_GOTHIC ? FONT_GOTHIC : FONT_MINCHO;
  Fams *f = l->font && t->z ? &t->z->fams[l->font - 1] : NULL;
  GRef g = {0};
  if (f) {
    if (f->seen != t->z->nweb + 1) fams_look(t->z, f);
    if (book) base = f->base;
  }
  int own = (cp >= 0xE000 && cp < 0xF900) || cp >= 0xF0000;
  if (!book && !own) {
    g = glyph_of(base, b, i, cp);
    if (g.glyph || !f || !f->n) return g;
  }
  if (f) for (int k = 3; k >= 0; k--) for (int j = 0; j < f->n; j++) {   /* the right weight and slant first */
        Web *w = &t->z->web[f->web[j]];
        if (((w->b == b) * 2 + (w->i == i)) != k) continue;
        if (!w->tried) web_load(t->z, w);
        int id = w->f ? web_glyph(w->f, cp) : 0, adv, lsb;
        if (!id) continue;
        stbtt_GetGlyphHMetrics(&w->f->f, id, &adv, &lsb);
        return (GRef) {
          w->f, id, CLAMP((float)adv * w->f->em, 0, 4), (uint8_t)(b && !w->b), (uint8_t)(i && !w->i)
        };
      }
  return g.face ? g : glyph_of(base, b, i, cp);
}

/* ════════════════════ setting ════════════════════ */
static int in_set(uint32_t c, const uint16_t *t, int n) {
  while (n--) if (t[n] == c) return 1;
  return 0;
}
static int opens(uint32_t c) {
  static const uint16_t t[] = { 0x300C, 0x300E, 0xFF08, 0x3010, 0x3014, 0x3008, 0x300A, 0xFF3B, 0xFF5B, 0x3016, 0x3018, 0x301D, 0xFF5F };
  return in_set(c, t, COUNT(t));
}
static int closes(uint32_t c) {
  static const uint16_t t[] = { 0x300D, 0x300F, 0xFF09, 0x3011, 0x3015, 0x3009, 0x300B, 0xFF3D, 0xFF5D, 0x3017, 0x3019, 0x301F, 0xFF60, 0x3001, 0x3002, 0xFF0C, 0xFF0E };
  return in_set(c, t, COUNT(t));
}
static int no_start(uint32_t c) {                            /* may not begin a line */
  static const uint16_t t[] = { 0xFF01, 0xFF1F, 0x30FB, 0xFF1A, 0xFF1B, 0x30FC, 0x3005, 0x303B, 0x309D, 0x309E, 0x30FD, 0x30FE, 0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087, 0x308E, 0x3095, 0x3096,
                                0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7, 0x30EE, 0x30F5, 0x30F6, 0x203C, 0x2047, 0x2048, 0x2049, 0x2019, 0x201D, 0x2026, 0x2025, 0x301C, 0xFF5E
                              };
  return closes(c) || in_set(c, t, COUNT(t)) || (c < 128 && c && strchr(",.!?:;)]}%", (int)c));
}
static int no_end(uint32_t c) {
  return opens(c) || c == 0x2018 || c == 0x201C || c == '(' || c == '[' || c == '{';
}
static int is_bar(uint32_t c) {                              /* these are drawn along the line */
  return c == 0x2014 || c == 0x2015 || c == 0x2500 || c == 0x2026 || c == 0x2025 || c == 0x2013;
}
static int stands(uint32_t c) {                              /* upright in a vertical line */
  return is_cjk(c) || is_bar(c) || c == C_IMG || (c >= 0x2030 && c <= 0x206F) || (c >= 0x20A0 && c <= 0x218F) || (c >= 0x2190 && c <= 0x2BFF) || c == 0xA7 || c == 0xA9 || c == 0xAE || c == 0xB1 || c == 0xD7 || c == 0xF7 || c >= 0x1F000;
}
static int digit(uint32_t c) {
  return c >= '0' && c <= '9';
}
static int letter(uint32_t c) {
  return (c > ' ' && !is_cjk(c) && !stands(c)) || c == 0xA0;
}
enum { K_UP, K_LAT, K_TCY, K_IMG, K_SPACE, K_BREAK };
typedef struct {
  int ch;
  uint16_t n;                                                /* characters in it */
  uint8_t kind, trim;                                        /* trim: the empty half before a bracket is left out */
  float w, pre, sz;                                          /* w with pre; pre: room before it */
} Cell;
typedef struct {
  Text *t;
  View v;
  int vert;
  float L, B, at;                                            /* a line, the page across the lines, how much of it is used */
  float x0, y0;
  Cell *c;
  int n, cap;
  int fresh;                                                 /* nothing on the page yet */
} Set;
static void new_page(Set *s, int ch) {
  Text *t = s->t;
  if (t->npg && s->fresh) {
    t->pg[t->npg - 1].ch = ch;
    return;
  }
  GROW(t->pg, t->npg, t->cpg);
  t->pg[t->npg++] = (Page) {
    t->ng, ch, 0
  };
  s->at = 0;
  s->fresh = 1;
}
static Glyph *glyph_put(Text *t, int kind, float x, float y, float size, uint32_t cp, int ch) {
  GROW(t->g, t->ng, t->cg);
  Glyph *g = &t->g[t->ng++];
  memset(g, 0, sizeof *g);
  g->kind = (uint8_t)kind;
  g->x = x;
  g->y = y;
  g->size = size;
  g->cp = cp;
  g->ch = ch;
  return g;
}
/* Puts a letter whose advance begins at u along the line; mid: the middle of the line across it. */
static Glyph *letter_put(Set *s, float u, float mid, float size, uint32_t cp, int ch, int turned) {
  float up = size * .38f;                                    /* from the base line to the middle of the em box */
  if (!s->vert) return glyph_put(s->t, G_FLAT, s->x0 + u, s->y0 + mid + up, size, cp, ch);
  float x = s->x0 + s->B - mid;
  if (turned) return glyph_put(s->t, G_TURN, x - up, s->y0 + u, size, cp, ch);
  return glyph_put(s->t, G_UP, x, s->y0 + u + size * .5f + up, size, cp, ch);
}
static void cells(Set *s, const Para *p) {
  Text *t = s->t;
  int i, k;
  s->n = 0;
  for (i = p->a; i < p->b;) {
    const Ch *c = &t->c[i];
    const Look *l = &t->look[c->st];
    float sz = s->v.size * l->fs;
    Cell q = { .ch = i, .n = 1, .kind = K_UP, .w = sz, .sz = sz };
    if (c->cp == '\n') q.kind = K_BREAK, q.w = 0;
    else if (c->cp == C_IMG) {
      const Img *m = &t->im[c->ruby];
      if (m->math) {
        float mw = m->mw * sz, mh = (m->up + m->down) * sz, k = MIN(1, s->vert ? MIN(s->B * .9f / mw, s->L / mh) : s->L / mw);
        q.kind = K_IMG;
        q.w = (s->vert ? mh : mw) * k;
        q.sz = s->vert ? mw * k : 2 * MAX(m->up - .38f, m->down + .38f) * sz * k;
        GROW(s->c, s->n, s->cap);
        s->c[s->n++] = q;
        i++;
        continue;
      }
      float w = m->w > 0 ? m->w * s->v.size : m->h > 0 ? m->h * s->v.size * (float)m->pw / (float)m->ph : (float)m->pw * s->v.dot, h = w * (float)m->ph / (float)m->pw;
      float fit = MIN(MIN(sz * 1.2f / h, s->vert ? sz * 1.2f / w : s->L / w), 1);   /* in a line, no higher than the letters */
      if (m->w > 0 || m->h > 0) fit = MIN(1, MIN(sz * 3 / h, sz * 3 / w));
      q.kind = K_IMG;
      q.w = (s->vert ? h : w) * fit;
      q.sz = (s->vert ? w : h) * fit;
    }
    else if (c->cp == ' ' || c->cp == 0xA0 || (c->cp >= 0x2000 && c->cp <= 0x200A)) {
      q.kind = c->cp == 0xA0 ? K_LAT : K_SPACE;
      q.w = sz * (c->cp == 0x2003 ? 1 : c->cp == 0x2002 ? .5f : .28f);
    }
    else if (s->vert && !stands(c->cp)) {
      for (k = i; k < p->b && t->c[k].st == c->st && t->c[k].cp > ' ' && !stands(t->c[k].cp) && t->c[k].cp < 0x3000; k++) {}
      int n = k - i, all = 1, mark = 1;
      for (int j = i; j < k; j++) all &= digit(t->c[j].cp), mark &= t->c[j].cp == '!' || t->c[j].cp == '?';
      int alone = i == p->a || !letter(t->c[i - 1].cp);
      if (alone && n && n <= 4 && (l->tcy || (n <= 2 && all) || (n == 2 && mark) || (n == 1 && c->cp < 0x300 && css_name((int)c->cp & 127)))) {
        q.kind = K_TCY;                                      /* short numbers and single letters stand upright */
        q.n = (uint16_t)n;
      } else {
        q.kind = K_LAT;
        q.w = glyph_at(t, l, l->b, 0, c->cp).adv * sz;
      }
    }
    else if (!is_cjk(c->cp) && !(s->vert && stands(c->cp))) {
      q.kind = is_bar(c->cp) ? K_UP : K_LAT;
      q.w = glyph_at(t, l, l->b, l->i, c->cp).adv * sz;
    }
    else if (c->cp >= 0xFF61 && c->cp <= 0xFFDC && !s->vert) q.w = glyph_at(t, l, l->b, 0, c->cp).adv * sz;
    GROW(s->c, s->n, s->cap);
    s->c[s->n++] = q;
    i += q.n;
  }
  /* two brackets or a comma and a bracket share the empty half between them */
  for (i = 0; i + 1 < s->n; i++) {
    uint32_t a = t->c[s->c[i].ch].cp, b = t->c[s->c[i + 1].ch].cp;
    if (closes(a) && (closes(b) || opens(b) || b == 0x30FB)) s->c[i].w = s->c[i].sz / 2;
    else if (opens(a) && opens(b)) s->c[i + 1].trim = 1, s->c[i + 1].w = s->c[i + 1].sz / 2;
  }
  /* a reading that is longer than what it stands at makes room for itself */
  if (s->v.ruby) for (i = 0; i < s->n; i = k) {
      int r = s->c[i].kind == K_IMG ? 0 : t->c[s->c[i].ch].ruby;
      float w = 0;
      for (k = i; k < s->n && s->c[k].kind != K_IMG && t->c[s->c[k].ch].ruby == r; k++) w += s->c[k].w;
      if (k == i) k++;
      if (!r) continue;
      float more = (float)t->r[r - 1].n * s->c[i].sz * .5f - w - s->c[i].sz * .5f;
      if (more > 0) for (int j = i; j < k; j++) s->c[j].pre = more / (float)(k - i), s->c[j].w += s->c[j].pre;
    }
}
static int may_break(const Set *s, int i) {                  /* before cell i > 0 */
  const Ch *c = s->t->c;
  const Cell *a = &s->c[i - 1], *b = &s->c[i];
  uint32_t x = c[a->ch + a->n - 1].cp, y = c[b->ch].cp;
  if (b->kind == K_SPACE) return 0;                          /* it stays at the end of the line */
  if (a->kind == K_SPACE || a->kind == K_BREAK) return 1;
  if (no_start(y) || no_end(x) || (is_bar(x) && x == y)) return 0;
  if (a->kind == K_LAT && b->kind == K_LAT) return x == '-' || x == '/' || x == 0x2014;
  if (a->kind != K_IMG && b->kind != K_IMG && c[a->ch].ruby && c[a->ch].ruby == c[b->ch].ruby) return 0;
  return 1;
}
static void line_put(Set *s, const Para *p, int a, int b, float u, float room, float mid, int last) {
  Text *t = s->t;
  float w = 0, add = 0, x;
  int i, k, gaps = 0;
  while (b > a && (s->c[b - 1].kind == K_SPACE || s->c[b - 1].kind == K_BREAK)) b--;
  for (i = a; i < b; i++) w += s->c[i].w;
  if (b > a && closes(t->c[s->c[b - 1].ch].cp) && w > room) w -= s->c[b - 1].w - MIN(s->c[b - 1].w, MAX(0, room - w + s->c[b - 1].w));
#define GAP(i) (s->c[i].kind == K_SPACE || s->c[(i) - 1].kind == K_SPACE || s->c[i].kind != K_LAT || s->c[(i) - 1].kind != K_LAT)
#define TIED(i) (is_bar(t->c[s->c[i].ch].cp) && t->c[s->c[i].ch].cp == t->c[s->c[(i) - 1].ch].cp)
  if (p->align == AL_JUST && !last) {
    for (i = a + 1; i < b; i++) gaps += GAP(i) && !TIED(i);
    if (gaps && room > w) add = (room - w) / (float)gaps;
    if (add > s->v.size * .5f) add = 0;                      /* before something wide: not torn apart */
  }
  else if (p->align == AL_CENTER) u += MAX(0, (room - w) / 2);
  else if (p->align == AL_END) u += MAX(0, room - w);
  for (i = a, x = u; i < b; i++) {
    Cell *c = &s->c[i];
    const Ch *h = &t->c[c->ch];
    const Look *l = &t->look[h->st];
    float sz = c->sz, at, m = mid;
    if (i > a && GAP(i) && !TIED(i)) x += add;
    at = x + c->pre / 2;
    if (l->va) m -= (float)l->va * s->v.size * .3f;
    if (c->kind == K_IMG) {
      const Img *im = &t->im[h->ruby];
      float w1 = c->w;
      if (im->math && !s->vert) {                            /* on the base line of the letters */
        float mk = w1 / im->mw;
        Glyph *g = glyph_put(t, G_IMG, s->x0 + at, s->y0 + m + (.38f - im->up) * mk, 0, C_IMG, c->ch);
        g->w = w1;
        g->h = (im->up + im->down) * mk;
        g->cp = h->ruby;
        x += c->w;
        continue;
      }
      Glyph *g = s->vert ? glyph_put(t, G_IMG, s->x0 + s->B - m - sz / 2, s->y0 + at, 0, C_IMG, c->ch) : glyph_put(t, G_IMG, s->x0 + at, s->y0 + m - sz / 2, 0, C_IMG, c->ch);
      g->w = s->vert ? sz : w1;
      g->h = s->vert ? w1 : sz;
      g->cp = h->ruby;
    }
    else if (c->kind == K_TCY) {
      float tw = 0, f;
      for (k = 0; k < c->n; k++) tw += glyph_at(t, l, l->b, 0, h[k].cp).adv * sz;
      f = tw > sz ? sz / tw : 1;
      float gx = s->x0 + s->B - m - tw * f / 2;
      for (k = 0; k < c->n; k++) {
        Glyph *g = glyph_put(t, G_FLAT, gx, s->y0 + at + sz * .5f + sz * .36f * (f + 1) / 2, sz * f, h[k].cp, c->ch + k);
        g->bold = l->b;
        g->link = l->link > 0;
        gx += glyph_at(t, l, l->b, 0, h[k].cp).adv * sz * f;
      }
    }
    else if (c->kind != K_SPACE && c->kind != K_BREAK && h->cp != 0x3000) {
      Glyph *g = letter_put(s, at - (c->trim ? sz / 2 : 0), m, sz, h->cp, c->ch, c->kind == K_LAT);
      g->bold = (uint8_t)(l->b | (l->i && c->kind == K_LAT ? 2 : 0));
      g->link = l->link > 0;
      if (l->emph && h->cp > 0x3002 && !h->ruby && !closes(h->cp) && !opens(h->cp)) {
        float e = s->v.size * .5f;
        letter_put(s, at + (c->w - c->pre - e) / 2, m - s->v.size * .72f, e, l->emph == 1 ? 0xFE45 : l->emph == 3 ? 0x25CF : 0x30FB, c->ch, 0);
      }
    }
    if (l->line || l->link) {                                /* on the right of a vertical line, under a horizontal one */
      float o = l->line == 2 ? 0 : s->vert ? -sz * .6f : sz * .6f, th = MAX(1, sz * .045f), x2 = c->w + (i + 1 < b ? add : 0);
      Glyph *g = s->vert ? glyph_put(t, G_LINE, s->x0 + s->B - m - o - th / 2, s->y0 + x, 0, 0, c->ch) : glyph_put(t, G_LINE, s->x0 + x, s->y0 + m + o - th / 2, 0, 0, c->ch);
      g->w = s->vert ? th : x2;
      g->h = s->vert ? x2 : th;
      g->link = l->link > 0;
    }
    if (s->v.ruby && c->kind != K_IMG && h->ruby && (i == a || s->c[i - 1].kind == K_IMG || t->c[s->c[i - 1].ch].ruby != h->ruby)) {
      const Ruby *r = &t->r[h->ruby - 1];
      float bw = 0, rs = sz * .5f, gap, z;
      for (k = i; k < b && s->c[k].kind != K_IMG && t->c[s->c[k].ch].ruby == h->ruby; k++) bw += s->c[k].w + (k > i ? add : 0);
      gap = (bw - rs * (float)r->n) / (float)r->n;
      z = gap > 0 ? x + gap / 2 : x + (bw - rs * (float)r->n) / 2;
      if (z < 0) z = 0;
      for (k = 0; k < r->n; k++, z += rs + MAX(gap, 0)) {
        uint32_t cp = t->rb[r->t + k];
        float rw = is_cjk(cp) ? rs : glyph_at(t, l, 0, 0, cp).adv * rs;
        letter_put(s, z + (rs - rw) / 2, m - sz * .5f - rs * .52f, rs, cp, c->ch, !stands(cp))->link = l->link > 0;
      }
    }
    x += c->w;
  }
#undef GAP
#undef TIED
}
/* The size of a picture that stands alone, no larger than W x H. */
static int image_size(const Set *s, int ch, float W, float H, float *pw, float *ph) {
  const Text *t = s->t;
  const Img *m = &t->im[t->c[ch].ruby];
  float sz = s->v.size * t->look[t->c[ch].st].fs, w = m->math ? m->mw * sz : (float)m->pw * s->v.dot, h = m->math ? (m->up + m->down) * sz : (float)m->ph * s->v.dot, f = MIN(1, MIN(W / w, H / h));
  if (m->w > 0) f = MIN(f, m->w * s->v.size / w);
  if (m->h > 0) f = MIN(f, m->h * s->v.size / h);
  *pw = w * f;
  *ph = h * f;
  return *pw >= 1 && *ph >= 1;
}
static void set_image(Set *s, int ch) {
  Text *t = s->t;
  float w, h, need;
  if (!image_size(s, ch, s->vert ? s->B : s->L, s->vert ? s->L : s->B, &w, &h)) return;
  need = s->vert ? w : h;
  if (!s->fresh && s->at + need > s->B) new_page(s, ch);
  float u = MAX(0, (s->L - (s->vert ? h : w)) / 2);
  Glyph *g = s->vert ? glyph_put(t, G_IMG, s->x0 + s->B - s->at - w, s->y0 + u, 0, C_IMG, ch) : glyph_put(t, G_IMG, s->x0 + u, s->y0 + s->at, 0, C_IMG, ch);
  g->w = w;
  g->h = h;
  g->cp = t->c[ch].ruby;
  s->at += need + s->v.size * .5f;
  s->fresh = 0;
}
/* Where the line that begins with cell a ends. */
static int line_end(Set *s, int a, float room) {
  const Ch *t = s->t->c;
  int best = 0, e;
  float w = 0;
  if (a && opens(t[s->c[a].ch].cp) && !s->c[a].trim) s->c[a].trim = 1, s->c[a].w -= s->c[a].sz / 2;   /* a bracket begins a line at its very start */
  for (e = a; e < s->n; e++) {
    if (e > a && may_break(s, e)) best = e;
    if (s->c[e].kind == K_BREAK) return e + 1;
    w += s->c[e].w;
    if (w > room + .01f && e > a && s->c[e].kind != K_SPACE) {
      uint32_t c = t[s->c[e].ch].cp;
      if (closes(c) && w - s->c[e].w / 2 <= room + .01f) continue;          /* its empty half may stand outside */
      if ((c == 0x3001 || c == 0x3002) && w - s->c[e].w <= room + .01f) continue;   /* and a full stop as a whole */
      if (best <= a) best = e;
      break;
    }
  }
  return best > a && e < s->n ? best : e;
}
static float line_pitch(const Set *s, float *big) {          /* of the paragraph whose cells are there */
  float size = s->v.size;
  *big = 1;
  for (int k = 0; k < s->n; k++) *big = MAX(*big, s->c[k].sz / size * (s->c[k].kind == K_IMG ? .8f : 1));
  return *big * size * (*big > 1.15f ? MIN(s->v.pitch, 1.6f) : s->v.pitch);
}
/* A line without letters: from u along a line, at across the lines. */
static void rule_put(Set *s, float u, float at, float du, float dat, int ch) {
  Glyph *g = s->vert ? glyph_put(s->t, G_RULE, s->x0 + s->B - at - dat, s->y0 + u, 0, 0, ch) : glyph_put(s->t, G_RULE, s->x0 + u, s->y0 + at, 0, 0, ch);
  g->w = s->vert ? dat : du;
  g->h = s->vert ? du : dat;
}
static void para_flow(Set *s, int i) {
  Text *t = s->t;
  const View *v = &s->v;
  const Para *p = &t->p[i];
  float in = p->start * v->size, out = p->end * v->size, ind = p->indent * v->size, pitch, big;
  int a, e, k;
  if (s->L - in - out < 8 * v->size) in = out = 0;
  if (p->brk) new_page(s, p->a);
  if (!s->fresh) s->at += p->before * v->size;
  if (p->rule) {
    if (s->at + v->size * 2 > s->B) new_page(s, p->a);
    rule_put(s, s->L * .3f, s->at + v->size, s->L * .4f, MAX(1, v->dot), p->a);
    s->at += v->size * 2;
    s->fresh = 0;
    return;
  }
  if (p->blank) {
    if (!s->fresh || !i) s->at += v->size * v->pitch;
    if (s->at > s->B && i + 1 < t->np) new_page(s, p->a);
    return;
  }
  if (t->c[p->a].cp == C_IMG && t->im[t->c[p->a].ruby].block) {
    for (k = p->a; k < p->b; k++) if (t->c[k].cp == C_IMG) set_image(s, k);
    return;
  }
  cells(s, p);
  pitch = line_pitch(s, &big);
  if (p->head && !s->fresh && s->at + pitch + 2 * v->size * v->pitch > s->B) new_page(s, p->a);   /* no heading at the end of a page */
  for (a = 0; a < s->n; a = e) {
    float room = s->L - in - out - (a ? 0 : ind);
    e = line_end(s, a, room);
    if (!s->fresh && s->at + pitch - (pitch - big * v->size) / 2 > s->B + .5f) new_page(s, s->c[a].ch);
    line_put(s, p, a, e, in + (a ? 0 : ind), room, s->at + pitch / 2, e >= s->n || s->c[e - 1].kind == K_BREAK);
    s->at += pitch;
    s->fresh = 0;
  }
}
/* A paragraph of a cell in a column of the width L; returns its height. put = 0: it is only measured */
static float para_cell(Set *s, const Para *p, float u, float L, float at, int put) {
  Text *t = s->t;
  const View *v = &s->v;
  float h = 0, in = MIN(p->start * v->size, L / 3), big;
  int a, e;
  if (p->rule || p->blank) return v->size * v->pitch;
  if (t->c[p->a].cp == C_IMG && t->im[t->c[p->a].ruby].block) {
    for (a = p->a; a < p->b; a++) if (t->c[a].cp == C_IMG) {
        float w1, h1;
        if (!image_size(s, a, s->vert ? s->B * .6f : L, s->vert ? L : s->B * .6f, &w1, &h1)) continue;
        float along = s->vert ? h1 : w1, need = s->vert ? w1 : h1;
        if (put) {
          Glyph *g = s->vert ? glyph_put(t, G_IMG, s->x0 + s->B - at - h - need, s->y0 + u + (L - along) / 2, 0, C_IMG, a) : glyph_put(t, G_IMG, s->x0 + u + (L - along) / 2, s->y0 + at + h, 0, C_IMG, a);
          g->w = w1;
          g->h = h1;
          g->cp = t->c[a].ruby;
        }
        h += need;
      }
    return h;
  }
  cells(s, p);
  float pitch = line_pitch(s, &big) * .88f;                  /* tables are set closer */
  for (a = 0; a < s->n; a = e) {
    e = line_end(s, a, L - in);
    if (put) line_put(s, p, a, e, u + in, L - in, at + h + pitch / 2, 1);
    h += pitch;
  }
  return h;
}
/* The table that paragraph i belongs to; returns the paragraph behind it. */
static int table_flow(Set *s, int i) {
  Text *t = s->t;
  const float size = s->v.size, pad = size * .4f, line = MAX(1, s->v.dot);
  const int tab = t->cell[t->p[i].cell - 1].tab;
  const Table *w = &t->tab[tab - 1];
  int end = i, nc = MAX(w->cols, 1), nr = MAX(w->rows, 1), c0 = 0, c1, k, c, r;
  float most[64] = {0}, least[64] = {0}, x[65] = {0}, in = MIN(w->start * size, s->L / 4), room = s->L - in, sum = 0, low = 0;
  while (end < t->np && t->p[end].cell && t->cell[t->p[end].cell - 1].tab == tab) end++;
  while (c0 < t->ncell && t->cell[c0].tab != tab) c0++;
  for (c1 = c0; c1 < t->ncell && t->cell[c1].tab == tab; c1++) {}
  /* how wide the columns want to be, and have to be */
  for (int wide = 0; wide < 2; wide++) for (k = i; k < end; k++) {
      const Para *p = &t->p[k];
      const Cell_ *q = &t->cell[p->cell - 1];
      if ((q->cs > 1) != wide || p->rule || p->blank) continue;
      float all = 0, one = 0, a = 0, b = 0;
      if (t->c[p->a].cp == C_IMG && t->im[t->c[p->a].ruby].block) {
        float w1, h1;
        if (image_size(s, p->a, s->B, s->L, &w1, &h1)) all = s->vert ? h1 : w1;
        one = MIN(all, size * 5);
      } else {
        cells(s, p);
        for (int j = 0; j < s->n; j++) {
          if (j && may_break(s, j)) one = MAX(one, b), b = 0;
          if (s->c[j].kind == K_BREAK) all = MAX(all, a), a = 0;
          a += s->c[j].w;
          if (s->c[j].kind != K_SPACE) b += s->c[j].w;
        }
        all = MAX(all, a) + p->start * size + 1;
        one = MIN(MAX(MAX(one, b) + 1, MIN(all, size * 6)), size * 12);   /* short words stay on one line */
      }
      all += pad * 2;
      one += pad * 2;
      if (!wide) most[q->col] = MAX(most[q->col], all), least[q->col] = MAX(least[q->col], one);
      else {
        float m = 0, l = 0;
        for (c = q->col; c < q->col + q->cs; c++) m += most[c], l += least[c];
        for (c = q->col; c < q->col + q->cs; c++) most[c] += MAX(0, all - m) / (float)q->cs, least[c] += MAX(0, one - l) / (float)q->cs;
      }
    }
  for (c = 0; c < nc; c++) most[c] = MAX(most[c], least[c]), sum += most[c], low += least[c];
  for (c = 0; c < nc; c++) x[c + 1] = x[c] + (sum <= room ? most[c] : low >= room ? least[c] * room / low : least[c] + (room - low) * (most[c] - least[c]) / MAX(sum - low, .01f));
  /* the height of the rows */
  float *tall = xalloc(sizeof *tall * (size_t)(t->ncell - c0 + 1)), *y = xalloc(sizeof *y * (size_t)(nr + 1));
  int *join = xalloc(sizeof *join * (size_t)(nr + 1));       /* the row may not be parted from the one before */
#define CELL_L(q) MAX(x[(q)->col + (q)->cs] - x[(q)->col] - pad * 2, size)
  for (k = i; k < end; k++) {
    const Cell_ *q = &t->cell[t->p[k].cell - 1];
    float *h = &tall[t->p[k].cell - 1 - c0];
    if (*h > 0) *h += t->p[k].before * size * .5f;
    *h += para_cell(s, &t->p[k], 0, CELL_L(q), 0, 0);
  }
  for (k = c0; k < c1; k++) {
    const Cell_ *q = &t->cell[k];
    if (q->rs == 1) y[q->row] = MAX(y[q->row], tall[k - c0] + pad);
    else for (r = q->row + 1; r < q->row + q->rs && r < nr; r++) join[r] = 1;
  }
  for (k = c0; k < c1; k++) {
    const Cell_ *q = &t->cell[k];
    int z = MIN(q->row + q->rs, nr);
    float h = 0;
    if (q->rs == 1) continue;
    for (r = q->row; r < z; r++) h += y[r];
    if (tall[k - c0] + pad > h) y[z - 1] += tall[k - c0] + pad - h;
  }
  if (!s->fresh) s->at += size * .6f;
  int at = i;
  for (r = 0; r < nr;) {
    int z = r + 1, p1;
    float h = y[r], yy;
    while (z < nr && join[z]) h += y[z++];
    for (p1 = at; p1 < end && t->cell[t->p[p1].cell - 1].row < z; p1++) {}
    if (h + line > s->B) {                                   /* longer than a page: as text */
      for (; at < p1; at++) para_flow(s, at);
      r = z;
      continue;
    }
    int ch = at < p1 ? t->p[at].a : at < end ? t->p[at].a : t->p[end - 1].b;
    if (!s->fresh && s->at + h + line > s->B) new_page(s, ch);
    for (k = c0; k < c1; k++) {                              /* the cells, with their lines */
      const Cell_ *q = &t->cell[k];
      if (q->row < r || q->row >= z) continue;
      float ty = s->at, th = 0, used = 0;
      for (int j = r; j < q->row; j++) ty += y[j];
      for (int j = q->row; j < MIN(q->row + q->rs, nr); j++) th += y[j];
      if (w->lines) {
        float u = in + x[q->col], du = x[q->col + q->cs] - x[q->col];
        rule_put(s, u, ty, du, line, ch);
        rule_put(s, u, ty + th, du, line, ch);
        rule_put(s, u, ty, line, th, ch);
        rule_put(s, MIN(u + du, s->L - line), ty, line, th + line, ch);
      }
      yy = ty + MAX(pad / 2, (th - tall[k - c0]) / 2);
      for (int j = at; j < p1; j++) if (t->p[j].cell - 1 == k) {
          if (used > 0) used += t->p[j].before * size * .5f;
          used += para_cell(s, &t->p[j], in + x[q->col] + pad, CELL_L(q), yy + used, 1);
        }
    }
    s->at += h;
    s->fresh = 0;
    at = p1;
    r = z;
  }
#undef CELL_L
  s->at += line + size * .6f;
  free(tall), free(y), free(join);
  return end;
}
static void part_set(Chap *ch, const View *v) {
  Text *t = ch->t;
  Set s = { .t = t, .v = *v, .vert = ch->vert };
  s.x0 = (float)v->mx;
  s.y0 = (float)v->my;
  s.L = (float)(s.vert ? v->h - 2 * v->my : v->w - 2 * v->mx);
  s.B = (float)(s.vert ? v->w - 2 * v->mx : v->h - 2 * v->my);
  s.L = MAX(s.L, v->size * 4);
  s.B = MAX(s.B, v->size * 2);
  t->v = *v;
  t->ng = t->npg = 0;
  new_page(&s, 0);
  /* a part with nothing but a picture: a cover, a plate or a page of a comic fills the page */
  if (t->nim == 1 && t->nc == 1 && !t->im[0].math && (t->im[0].pw > 200 || t->im[0].ph > 200)) t->pg[0].whole = 1;
  else for (int i = 0; i < t->np;) {
      if (t->p[i].cell) i = table_flow(&s, i);
      else para_flow(&s, i++);
    }
  if (t->npg > 1 && s.fresh) t->npg--;
  free(s.c);
  ch->npages = t->npg;
}

/* ════════════════════ parts in memory ════════════════════ */
static void text_free(Text *t) {
  int i;
  for (i = 0; i < t->nim; i++) free(t->im[i].path), free(t->im[i].px), free(t->im[i].alt);
  for (i = 0; i < t->nan; i++) free(t->an[i].id);
  for (i = 0; i < t->nlink; i++) free(t->link[i]);
  free(t->c), free(t->look), free(t->p), free(t->r), free(t->rb), free(t->im), free(t->an), free(t->link), free(t->g), free(t->pg), free(t->cell), free(t->tab), free(t->mg);
  free(t);
}
static void chap_free(Chap *c) {
  if (c) text_free(c->t);
  free(c);
}
Chap *book_part(Book *b, int part, const View *v) {
  Pack *z = b->pack;
  int i, n = COUNT(z->kept);
  if (part < 0 || part >= b->nparts) return NULL;
  for (i = 0; i < n && z->kept[i] && z->kept[i]->part != part; i++) {}
  Chap *c = i < n ? z->kept[i] : NULL;
  if (c && c->t->v.w && c->t->v.wm != v->wm) {               /* the margins of its paragraphs depend on the direction */
    text_free(c->t);
    c->t = xalloc(sizeof(Text));
    c->t->z = z;
    c->nchars = -1;
  }
  if (!c) {
    if (i == n) chap_free(z->kept[--i]);
    c = xalloc(sizeof *c);
    c->part = part;
    c->t = xalloc(sizeof(Text));
    c->t->z = z;
    c->nchars = -1;
  }
  memmove(z->kept + 1, z->kept, sizeof *z->kept * (size_t)i);
  z->kept[0] = c;
  if (c->nchars < 0) {
    part_read(b, c, v);
    c->nchars = c->t->nc;
    Rd r = { .b = b, .t = c->t };
    c->vert = vertical(&r, v);
  }
  if (v->w && memcmp(&c->t->v, v, sizeof *v)) part_set(c, v);
  return c;
}
int part_page(const Chap *c, int ch) {
  int p = 0;
  while (p + 1 < c->t->npg && c->t->pg[p + 1].ch <= ch) p++;
  return p;
}
int page_start(const Chap *c, int page) {
  return c->t->npg ? c->t->pg[CLAMP(page, 0, c->t->npg - 1)].ch : 0;
}
int part_anchor(const Chap *c, const char *id) {
  for (int i = 0; i < c->t->nan; i++) if (!strcmp(c->t->an[i].id, id)) return c->t->an[i].ch;
  return -1;
}
int part_text(const Chap *c, int from, int n, char *o, size_t cap) {
  size_t l = 0;
  int i;
  for (i = MAX(from, 0); i < from + n && i < c->t->nc && l + 5 < cap; i++) {
    uint32_t u = c->t->c[i].cp;
    if (u == '\n' || u == C_IMG || (u == 0x3000 && !l)) continue;
    l += (size_t)u8_put(o + l, u);
  }
  if (cap) o[l] = 0;
  return i - from;
}
void part_copy(const Chap *c, int from, int to, Buf *o) {
  const Text *t = c->t;
  int was = 0;
  char u[4];
  buf_str(o, "");
  for (int i = 0; i < t->np; i++) {
    const Para *p = &t->p[i];
    if (p->b <= from && !(p->a == p->b && p->a >= from)) continue;
    if (p->a >= to) break;
    if (o->n) {                                              /* the cells of a row on one line, as spreadsheets take them */
      const Cell_ *x = was ? &t->cell[was - 1] : NULL, *y = p->cell ? &t->cell[p->cell - 1] : NULL;
      buf_str(o, x && y && x->tab == y->tab && x->row == y->row ? (was == p->cell ? " " : "\t") : "\n");
    }
    was = p->cell;
    for (int k = MAX(p->a, from); k < MIN(p->b, to); k++) {
      const Ch *h = &t->c[k];
      if (h->cp != C_IMG) buf_add(o, u, (size_t)u8_put(u, h->cp));
      else if (t->im[h->ruby].alt) buf_str(o, t->im[h->ruby].alt);
    }
  }
}
void book_text(Book *b, int part, Buf *o) {
  View v = {0};
  const Chap *c = book_part(b, part, &v);
  Buf t = {0};
  if (!c) return;
  part_copy(c, 0, c->nchars, &t);
  if (t.n) buf_add(o, t.p, t.n), buf_str(o, "\n");
  free(t.p);
}
static int word_kind(uint32_t c) {
  return c == '\'' || c == 0x2019 || (c < 0x2000 && letter(c)) ? 1 : c == 0x30FC || (c >= 0x30A1 && c <= 0x30FA) ? 3 : c >= 0x3041 && c <= 0x3096 ? 2 : c == 0x3005 || (c >= 0x3400 && c < 0xA000) || (c >= 0xF900 && c < 0xFB00) || c >= 0x20000 ? 4 : 0;
}
void part_word(const Chap *c, int at, int *a, int *b) {
  const Text *t = c->t;
  if (at >= t->nc) at = t->nc - 1;
  if (at < 0) {
    *a = *b = 0;
    return;
  }
  int k = word_kind(t->c[at].cp);
  *a = at;
  *b = at + 1;
  if (k) {
    while (*a > 0 && word_kind(t->c[*a - 1].cp) == k) --*a;
    while (*b < t->nc && word_kind(t->c[*b].cp) == k) ++*b;
  }
  for (int i = 0; i < t->np; i++) if (t->p[i].a <= at && at < t->p[i].b) *a = MAX(*a, t->p[i].a), *b = MIN(*b, t->p[i].b);
}
int part_at(const Chap *c, int page, float x, float y, float *off) {
  const Text *t = c->t;
  int best = -1;
  float least = 1e30f;
  if (page < 0 || page >= t->npg || t->pg[page].whole) return -1;
  int g1 = page + 1 < t->npg ? t->pg[page + 1].g : t->ng;
  for (int i = t->pg[page].g; i < g1; i++) {
    const Glyph *g = &t->g[i];
    if (g->kind > G_IMG || (g->kind != G_IMG && (g->cp != t->c[g->ch].cp || g->size < t->v.size * .55f))) continue;
    float s = g->size, w, h, gx = g->x, gy = g->y;           /* the box of the letter */
    if (g->kind == G_IMG) w = g->w, h = g->h;
    else {
      float adv = is_cjk(g->cp) ? s : glyph_at(t, &t->look[t->c[g->ch].st], 0, 0, g->cp).adv * s;
      if (g->kind == G_UP) gx -= s * .5f, gy -= s * .88f, w = h = s;
      else if (g->kind == G_TURN) gx += s * .38f - s * .5f, w = s, h = adv;
      else gy -= s * .88f, w = adv, h = s;
    }
    float along = c->vert ? y - gy - h / 2 : x - gx - w / 2, half = (c->vert ? h : w) / 2, cross = fabsf(c->vert ? x - gx - w / 2 : y - gy - h / 2), room = (c->vert ? w : h) * .5f + t->v.size * .4f;
    float d = MAX(0, cross - room) * 8 + MAX(0, fabsf(along) - half);
    if (d < least) least = d, best = g->ch + (along > 0);
  }
  *off = least;
  return best;
}
/* So that a search finds more than the exact letters. */
static uint32_t fold(uint32_t c) {
  if (c >= 0xFF01 && c <= 0xFF5E) c -= 0xFEE0;
  if (c >= 'A' && c <= 'Z') return c + 32;
  if (c >= 0x30A1 && c <= 0x30F6) return c - 0x60;
  return c;
}
int part_find(Book *b, int part, const char *what, int from, int *n, char *around, size_t cap) {
  View v = {0};
  uint32_t q[128];
  int nq = 0, i, j, k, u;
  const Chap *c;
  while ((u = u8_get(&what)) && nq < 128) if (!is_ws(u) && u != 0x3000) q[nq++] = fold((uint32_t)u);
  if (!nq || !(c = book_part(b, part, &v))) return -1;
  const Ch *t = c->t->c;
  for (i = MAX(from, 0); i < c->t->nc; i++) {
    if (fold(t[i].cp) != q[0]) continue;
    for (j = i, k = 0; j < c->t->nc && k < nq; j++) {
      if (is_ws((int)t[j].cp) || t[j].cp == 0x3000) continue;
      if (fold(t[j].cp) != q[k]) break;
      k++;
    }
    if (k < nq) continue;
    *n = j - i;
    if (around) part_text(c, MAX(0, i - 12), 60, around, cap);
    return i;
  }
  return -1;
}

/* ════════════════════ the package ════════════════════ */
static int drm(Pack *z) {                                    /* the scrambling of fonts is no obstacle */
  char *t = zip_text(z, "META-INF/encryption.xml"), a[1000], p[1200];
  Xml x = {0};
  int ev, r = 0, kind = 0;
  x.p = t ? t : "";
  while (!r && (ev = xml_next(&x))) {
    if (ev != X_OPEN) continue;
    if (!strcmp(x.tag, "encryptionmethod") && attr(&x, "Algorithm", a, sizeof a)) {
      kind = !strcmp(a, "http://www.idpf.org/2008/embedding") ? 1 : !strcmp(a, "http://ns.adobe.com/pdf/enc#RC") ? 2 : 0;
      r = !kind;
    }
    else if (kind && !strcmp(x.tag, "cipherreference") && attr(&x, "URI", a, sizeof a) && z->nobf < 1000) {
      href_path(p, sizeof p, "", a, NULL);
      GROW(z->obf, z->nobf, z->cobf);
      z->obf[z->nobf++] = (Obf) {
        dup_s(p), kind == 2
      };
      kind = 0;
    }
  }
  free(t);
  return r;
}
static void toc_add(Book *b, int *cap, int level, char *title, const char *base, const char *href) {
  char p[1200];
  const char *f = NULL;
  Toc t = { CLAMP(level, 0, 8), -1, title, NULL };
  if (href && *href) {
    href_path(p, sizeof p, base, href, &f);
    t.part = map_get(&b->pack->parts, p, (int)strlen(p));
    if (f && t.part >= 0) t.frag = dup_s(f);
  }
  if (!*title || b->ntoc >= 50000) {
    free(title);
    free(t.frag);
    return;
  }
  GROW(b->toc, b->ntoc, *cap);
  b->toc[b->ntoc++] = t;
}
static void toc_clear(Book *b) {
  for (int i = 0; i < b->ntoc; i++) free(b->toc[i].title), free(b->toc[i].frag);
  b->ntoc = 0;
}
static void toc_read(Book *b, const char *path, int ncx) {
  char *src = zip_text(b->pack, path), h[900], *label = NULL;
  Xml x = {0};
  int ev, depth = 0, in = 0, cap = 0, sure = 0;
  x.p = src ? src : "";
  while ((ev = xml_next(&x))) {
    if (ev == X_TEXT) continue;
    int open = ev == X_OPEN;
#define IS(n) (!strcmp(x.tag, n))
    if (ncx) {
      if (IS("navmap")) in = open;
      else if (in && IS("navpoint") && !x.self) depth += open ? 1 : -1;
      else if (in && IS("text") && open && !x.self) {
        free(label);
        label = text_in(&x);
      }
      else if (in && IS("content") && open && label) {
        attr(&x, "src", h, sizeof h);
        toc_add(b, &cap, depth - 1, label, path, h);
        label = NULL;
      }
      continue;
    }
    if (IS("nav")) {
      const char *a, *e;
      if (!open) {
        if (in && sure) break;
        in = 0;
        continue;
      }
      if (attr_at(&x, "type", &a, &e) || attr_at(&x, "role", &a, &e)) {   /* landmarks and lists of pages are no contents */
        in = sure = word_in(a, e, "toc") || word_in(a, e, "doc-toc");
        if (in) toc_clear(b);
      } else in = !b->ntoc;
      depth = 0;
    }
    else if (!in) continue;
    else if (IS("ol") || IS("ul")) depth += x.self ? 0 : open ? 1 : -1;
    else if (open && !x.self && (IS("a") || IS("span"))) {
      int a = IS("a");
      *h = 0;
      if (a) attr(&x, "href", h, sizeof h);
      toc_add(b, &cap, depth - 1, text_in(&x), path, h);
    }
#undef IS
  }
  free(label);
  free(src);
  for (int i = b->ntoc - 2; i >= 0; i--) if (b->toc[i].part < 0 && b->toc[i + 1].level > b->toc[i].level) b->toc[i].part = b->toc[i + 1].part;   /* a group without a link */
}
typedef struct {
  char *id, *path, type;                                     /* type: x XHTML, i picture, n NCX, 0 other */
} Item;
Book *book_open(const unsigned char *data, size_t n, char *err, size_t cap) {
  Book *b = xalloc(sizeof *b);
  Pack *z = b->pack = xalloc(sizeof *z);
  char h[900], p[1200], opf[1200] = "", *src = NULL, *nav = NULL, *ncx = NULL, ncx_id[300] = "", uid[300] = "", **want;
  Item *it = NULL;
  Map ids = {0};
  int nit = 0, cit = 0, cp = 0, ev, i, spine = 0;
  const char *a, *e;
  double sum = 0;
  Xml x = {0};
  z->d = data;
  z->n = n;
  if (zip_index(z) && (src = zip_text(z, "META-INF/container.xml"))) {
    x.p = src;
    while (!*opf && (ev = xml_next(&x))) if (ev == X_OPEN && !strcmp(x.tag, "rootfile") && attr(&x, "full-path", h, sizeof h)) href_path(opf, sizeof opf, "", h, NULL);
    free(src);
    src = NULL;
  }
  if (*opf) src = zip_text(z, opf);
  if (!src) {
    snprintf(err, cap, "%s", _("This file could not be read as an EPUB"));
    book_free(b);
    return NULL;
  }
  if (drm(z)) {
    snprintf(err, cap, "%s", _("This book is protected by DRM and cannot be opened"));
    free(src);
    book_free(b);
    return NULL;
  }
  x.p = src;
  while ((ev = xml_next(&x))) {
    if (ev != X_OPEN) continue;
#define IS(n) (!strcmp(x.tag, n))
    if (IS("package")) attr(&x, "unique-identifier", uid, sizeof uid);
    if (IS("identifier") && !x.self) {
      int mine = attr(&x, "id", h, sizeof h) && *uid && !strcmp(h, uid);
      Xml y = x;
      char *s = text_in(&y), *u = strstr(s, "uuid:");
      if (mine && !z->uid) z->uid = dup_s(s);
      if (!z->uuid && (u || mine)) z->uuid = dup_s(u ? u + 5 : s);
      free(s);
    }
    want = IS("title") ? &b->title : IS("creator") ? &b->author : IS("language") ? &b->lang : IS("identifier") ? &b->id : NULL;
    if (want && !x.self) {
      char *s = text_in(&x);
      if (*want || !*s) free(s);
      else *want = s;
    }
    else if (IS("meta") && !x.self && attr(&x, "property", h, sizeof h) && !strcmp(h, "rendition:layout")) {
      char *s = text_in(&x);
      b->fixed = !strcmp(s, "pre-paginated");
      free(s);
    }
    else if (IS("item") && attr(&x, "id", h, sizeof h)) {
      Item t = { dup_s(h), NULL, 0 };
      attr(&x, "href", h, sizeof h);
      href_path(p, sizeof p, opf, h, NULL);
      t.path = dup_s(p);
      attr(&x, "media-type", h, sizeof h);
      t.type = !strncmp(h, "image/", 6) ? 'i' : strstr(h, "html") ? 'x' : strstr(h, "ncx") ? 'n' : 0;
      if (attr_at(&x, "properties", &a, &e) && word_in(a, e, "nav") && !nav) nav = t.path;
      GROW(it, nit, cit);
      it[nit++] = t;
      map_put(&ids, t.id, (int)strlen(t.id), nit - 1);
    }
    else if (IS("spine")) {
      spine = 1;
      attr(&x, "toc", ncx_id, sizeof ncx_id);
      b->rtl = attr(&x, "page-progression-direction", h, sizeof h) && !strcmp(h, "rtl");
    }
    else if (IS("itemref") && attr(&x, "idref", h, sizeof h) && (i = map_get(&ids, h, (int)strlen(h))) >= 0) {
      if (map_get(&z->names, it[i].path, (int)strlen(it[i].path)) < 0) continue;
      GROW(b->part, b->nparts, cp);
      b->part[b->nparts++] = (Part) {
        dup_s(it[i].path), 0, it[i].type == 'i'
      };
    }
#undef IS
  }
  free(src);
  for (i = 0; i < b->nparts; i++) {
    const Part *t = &b->part[i];
    map_put(&z->parts, t->path, (int)strlen(t->path), i);
    sum += z->e[map_get(&z->names, t->path, (int)strlen(t->path))].size + 200.;
  }
  double at = 0;
  for (i = 0; i < b->nparts; i++) {
    b->part[i].at = at / sum;
    at += z->e[map_get(&z->names, b->part[i].path, (int)strlen(b->part[i].path))].size + 200.;
  }
  b->ja = b->lang && (!strncmp(b->lang, "ja", 2) || !strncmp(b->lang, "zh", 2) || !strncmp(b->lang, "ko", 2));
  if (*ncx_id && (i = map_get(&ids, ncx_id, (int)strlen(ncx_id))) >= 0) ncx = it[i].path;
  for (i = 0; i < nit && !ncx; i++) if (it[i].type == 'n') ncx = it[i].path;
  if (nav) toc_read(b, nav, 0);
  if (!b->ntoc && ncx) toc_read(b, ncx, 1);
  for (i = 0; i < nit; i++) free(it[i].id), free(it[i].path);
  free(it);
  free(ids.e);
  if (!b->nparts) {
    snprintf(err, cap, "%s", spine ? _("This book has no pages") : _("This file could not be read as an EPUB"));
    book_free(b);
    return NULL;
  }
  if (!b->title) b->title = dup_s("");
  if (!b->author) b->author = dup_s("");
  if (!b->id) b->id = dup_s("");
  return b;
}
static void bits_clear(void);
unsigned char *book_file(const Book *b, const char *path, size_t *n) {
  return zip_read(b->pack, path, n);
}
void book_free(Book *b) {
  int i;
  if (!b) return;
  Pack *z = b->pack;
  if (z->nweb) bits_clear();                                 /* glyphs of fonts that are going */
  for (i = 0; i < z->nweb; i++) {
    Web *w = &z->web[i];
    if (w->f) free(w->f->vert), free(w->f);
    free(w->data), free(w->fam), free(w->path);
  }
  for (i = 0; i < z->nfams; i++) free(z->fams[i].s);
  for (i = 0; i < z->nobf; i++) free(z->obf[i].path);
  free(z->web), free(z->fams), free(z->obf), free(z->uid), free(z->uuid);
  for (i = 0; i < COUNT(z->kept); i++) chap_free(z->kept[i]);
  for (i = 0; i < z->nsheet; i++) sheet_free(&z->sheet[i]);
  for (i = 0; i < b->nparts; i++) free(b->part[i].path);
  toc_clear(b);
  free(z->sheet), free(z->e), free(z->names.e), free(z->parts.e), free(z);
  free(b->part), free(b->toc), free(b->title), free(b->author), free(b->lang), free(b->id);
  free(b);
}
int book_link(Book *b, int part, const char *href, char *frag, size_t cap) {
  char p[1200];
  const char *f, *c = strchr(href, ':');
  *frag = 0;
  if (c && c < href + strcspn(href, "/#?")) return -1;       /* http: and the like */
  href_path(p, sizeof p, b->part[part].path, href, &f);
  if (f) snprintf(frag, cap, "%s", f);
  return map_get(&b->pack->parts, p, (int)strlen(p));
}

/* ════════════════════ drawing ════════════════════ */
typedef struct {
  const Face *f;
  int glyph;
  uint16_t size;                                             /* 1/8 pixel */
  uint8_t sub, how;                                          /* sub: quarters of a pixel; how: 1 turned, 2 bold, 4 slanted */
  int16_t x, y, w, h;
  uint8_t *a;
} Bit;
static Bit *g_bit;                                           /* a table, emptied when it holds too much */
static int g_nbit;
static size_t g_bits;
#define BITS 8192
static void bits_clear(void) {
  for (int i = 0; g_bit && i < BITS; i++) free(g_bit[i].a);
  if (g_bit) memset(g_bit, 0, sizeof *g_bit * BITS);
  g_nbit = 0;
  g_bits = 0;
}
static uint8_t *turned(uint8_t *a, int w, int h) {           /* clockwise: h wide, w high */
  uint8_t *o = malloc((size_t)w * (size_t)h + 1);
  for (int y = 0; o && y < h; y++) for (int x = 0; x < w; x++) o[(size_t)x * (size_t)h + (size_t)(h - 1 - y)] = a[(size_t)y * (size_t)w + (size_t)x];
  free(a);
  return o;
}
static uint8_t *bolder(uint8_t *a, int *w, int h, float by) {
  int m = (int)ceilf(by), n = *w + m;
  float part = by - (float)(m - 1);
  uint8_t *o = calloc((size_t)n * (size_t)h + 1, 1);
  for (int y = 0; o && y < h; y++) for (int x = 0; x < n; x++) {
      int v = 0;
      for (int k = 0; k <= m; k++) if (x - k >= 0 && x - k < *w) {
          int c = a[(size_t)y * (size_t) * w + (size_t)(x - k)];
          if (k == m) c = (int)((float)c * part);
          v = MAX(v, c);
        }
      o[(size_t)y * (size_t)n + (size_t)x] = (uint8_t)v;
    }
  free(a);
  *w = n;
  return o;
}
static uint8_t *slanted(uint8_t *a, int *w, int h, int *x, int y) {   /* y: its top, from the base line */
  float lean = .2f;
  int left = (int)floorf(-(float)MAX(y + h, 0) * lean), right = (int)ceilf((float)MAX(-y, 0) * lean) + 1, n = *w + right - left;
  uint8_t *o = calloc((size_t)n * (size_t)h + 1, 1);
  for (int j = 0; o && j < h; j++) {
    float d = -((float)(y + j) + .5f) * lean - (float)left;
    int k = (int)floorf(d);
    float part = d - (float)k;
    for (int i = 0; i <= *w && i + k < n; i++) {
      int p = i < *w ? a[(size_t)j * (size_t) * w + (size_t)i] : 0, q = i ? a[(size_t)j * (size_t) * w + (size_t)i - 1] : 0;
      if (i + k >= 0) o[(size_t)j * (size_t)n + (size_t)(i + k)] = (uint8_t)((float)p * (1 - part) + (float)q * part);
    }
  }
  free(a);
  *w = n;
  *x += left;
  return o;
}
static const Bit *bit_get(const Face *f, int glyph, float size, int sub, int how) {
  Bit k = { f, glyph, (uint16_t)(MIN(size, 4000) * 8), (uint8_t)sub, (uint8_t)how, 0, 0, 0, 0, NULL };
  uint32_t i = ((uint32_t)glyph * 2654435761u ^ (uint32_t)k.size * 40503u ^ (uint32_t)(f->id * 977 + sub * 31 + how * 7)) >> 7 & (BITS - 1);
  if (!g_bit) g_bit = xalloc(sizeof *g_bit * BITS);
  for (; g_bit[i].f; i = (i + 1) & (BITS - 1)) if (g_bit[i].glyph == glyph && g_bit[i].f == f && g_bit[i].size == k.size && g_bit[i].sub == sub && g_bit[i].how == how) return &g_bit[i];
  if (g_nbit > BITS * 3 / 4 || g_bits > 24u << 20) {
    bits_clear();
    return bit_get(f, glyph, size, sub, how);
  }
  float s = f->em * (float)k.size / 8;
  int w = 0, h = 0, x = 0, y = 0;
  uint8_t *a = f->web ? web_bitmap(f, s, (float)sub / 4, glyph, (float)k.size / 8, &w, &h, &x, &y) : stbtt_GetGlyphBitmapSubpixel(&f->f, s, s, (float)sub / 4, 0, glyph, &w, &h, &x, &y);
  if (a && w > 0 && h > 0) {
    if (how & 2) a = bolder(a, &w, h, MAX(.6f, size / 28));
    if (a && how & 4) a = slanted(a, &w, h, &x, y);
    if (a && how & 1) {
      a = turned(a, w, h);
      int t = w;
      w = h;
      h = t;
      t = x;
      x = -(y + w);
      y = t;
    }
  }
  k.a = a;
  k.x = (int16_t)x;
  k.y = (int16_t)y;
  k.w = (int16_t)(a ? w : 0);
  k.h = (int16_t)(a ? h : 0);
  g_bits += (size_t)w * (size_t)h;
  g_nbit++;
  g_bit[i] = k;
  return &g_bit[i];
}
typedef struct {
  uint8_t *px;
  int w, h;
} Pic;
static void fill(const Pic *o, float x, float y, float w, float h, uint32_t c, int a) {
  int x0 = CLAMP((int)lroundf(x), 0, o->w), y0 = CLAMP((int)lroundf(y), 0, o->h), x1 = CLAMP(MAX((int)lroundf(x + w), x0 + 1), 0, o->w), y1 = CLAMP(MAX((int)lroundf(y + h), y0 + 1), 0, o->h);
  for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++) {
      uint8_t *p = o->px + ((size_t)j * (size_t)o->w + (size_t)i) * 4;
      for (int k = 0; k < 3; k++) p[k] = (uint8_t)(p[k] + ((int)(c >> (16 - 8 * k) & 255) - p[k]) * a / 255);
    }
}
static void stamp(const Pic *o, const Bit *b, int x, int y, uint32_t c) {
  int cr = (int)(c >> 16), cg = (int)(c >> 8 & 255), cb = (int)(c & 255);
  x += b->x;
  y += b->y;
  for (int j = MAX(0, -y); j < b->h && y + j < o->h; j++) {
    const uint8_t *a = b->a + (size_t)j * (size_t)b->w;
    uint8_t *p = o->px + (((size_t)(y + j) * (size_t)o->w) + (size_t)MAX(0, x)) * 4;
    for (int i = MAX(0, -x); i < b->w && x + i < o->w; i++, p += 4) {
      int v = a[i];
      if (!v) continue;
      v += v >> 7;
      p[0] = (uint8_t)(p[0] + ((cr - p[0]) * v >> 8));
      p[1] = (uint8_t)(p[1] + ((cg - p[1]) * v >> 8));
      p[2] = (uint8_t)(p[2] + ((cb - p[2]) * v >> 8));
    }
  }
}
/* Without a vertical form in the font, brackets and bars are turned and commas move to the upper right. */
static int turns(uint32_t c) {
  static const uint16_t t[] = { 0x30FC, 0x301C, 0xFF5E, 0xFF1A, 0xFF1B, 0xFF1D, 0xFF0D, 0xFF5C, 0x3030, 0xFFE3, 0xFF3F };
  return is_bar(c) || opens(c) || (closes(c) && c != 0x3001 && c != 0x3002 && c != 0xFF0C && c != 0xFF0E) || in_set(c, t, COUNT(t));
}
static int small_kana(uint32_t c) {
  static const uint16_t t[] = { 0x41, 0x43, 0x45, 0x47, 0x49, 0x63, 0x83, 0x85, 0x87, 0x8E, 0xA1, 0xA3, 0xA5, 0xA7, 0xA9, 0xC3, 0xE3, 0xE5, 0xE7, 0xEE, 0xF5, 0xF6 };
  return c >= 0x3000 && c < 0x3100 && in_set(c & 255, t, COUNT(t));
}
static void image_put(Book *b, Img *m, const Pic *o, float fx, float fy, float fw, float fh, float dim) {
  int x = (int)lroundf(fx), y = (int)lroundf(fy), w = MAX(1, (int)lroundf(fw)), h = MAX(1, (int)lroundf(fh)), sw, sh, n;
  if (w > 16384 || h > 16384) return;
  if (!m->px || m->sw != w || m->sh != h) {                  /* kept in the size that is shown */
    size_t len;
    unsigned char *d = zip_read(b->pack, m->path, &len), *s = NULL;
    if (d && is_svg(m->path)) {                              /* drawn in the size that is shown */
      NSVGimage *g = svg_read(d, len);
      NSVGrasterizer *z = g ? nsvgCreateRasterizer() : NULL;
      sw = w;
      sh = h;
      if (z && (s = malloc((size_t)w * (size_t)h * 4))) nsvgRasterize(z, g, 0, 0, MIN((float)w / g->width, (float)h / g->height), s, w, h, w * 4);
      if (z) nsvgDeleteRasterizer(z);
      if (g) nsvgDelete(g);
    } else {
      s = d ? stbi_load_from_memory(d, (int)len, &sw, &sh, &n, 4) : NULL;
      free(d);
    }
    free(m->px);
    m->px = NULL;
    if (!s) return;
    m->px = xrealloc(NULL, (size_t)w * (size_t)h * 4);
    m->sw = w;
    m->sh = h;
    for (int j = 0; j < h; j++) {
      float v0 = (float)j * (float)sh / (float)h, v1 = (float)(j + 1) * (float)sh / (float)h;
      int a0 = (int)v0, a1 = CLAMP((int)ceilf(v1), a0 + 1, sh);
      for (int i = 0; i < w; i++) {
        float u0 = (float)i * (float)sw / (float)w, u1 = (float)(i + 1) * (float)sw / (float)w, sum[4] = {0}, all = 0;
        int b0 = (int)u0, b1 = CLAMP((int)ceilf(u1), b0 + 1, sw);
        if (sw < w) {                                        /* larger than it is: between the pixels */
          float cx = CLAMP((u0 + u1) / 2 - .5f, 0, (float)(sw - 1)), cy = CLAMP((v0 + v1) / 2 - .5f, 0, (float)(sh - 1));
          int ix = MIN((int)cx, MAX(sw - 2, 0)), iy = MIN((int)cy, MAX(sh - 2, 0));
          float tx = cx - (float)ix, ty = cy - (float)iy;
          for (int q = 0; q < 4; q++) {
            int px = MIN(ix + (q & 1), sw - 1), py = MIN(iy + (q >> 1), sh - 1);
            float f = (q & 1 ? tx : 1 - tx) * (q >> 1 ? ty : 1 - ty);
            const uint8_t *p = s + ((size_t)py * (size_t)sw + (size_t)px) * 4;
            for (int k = 0; k < 3; k++) sum[k] += (float)p[k] * p[3] * f;
            sum[3] += p[3] * f;
          }
          all = 1;
        } else for (int q = a0; q < a1; q++) for (int r = b0; r < b1; r++) {
              float f = (MIN(v1, (float)(q + 1)) - MAX(v0, (float)q)) * (MIN(u1, (float)(r + 1)) - MAX(u0, (float)r));
              const uint8_t *p = s + ((size_t)q * (size_t)sw + (size_t)r) * 4;
              for (int k = 0; k < 3; k++) sum[k] += (float)p[k] * p[3] * f;
              sum[3] += p[3] * f;
              all += f;
            }
        uint8_t *t = m->px + ((size_t)j * (size_t)w + (size_t)i) * 4;
        for (int k = 0; k < 3; k++) t[k] = (uint8_t)(sum[3] > 0 ? MIN(sum[k] / sum[3] + .5f, 255) : 0);
        t[3] = (uint8_t)(all > 0 ? MIN(sum[3] / all + .5f, 255) : 0);
      }
    }
    stbi_image_free(s);
  }
  int d = (int)(dim * 256);
  for (int j = MAX(0, -y); j < h && y + j < o->h; j++) for (int i = MAX(0, -x); i < w && x + i < o->w; i++) {
      const uint8_t *s = m->px + ((size_t)j * (size_t)w + (size_t)i) * 4;
      uint8_t *p = o->px + ((size_t)(y + j) * (size_t)o->w + (size_t)(x + i)) * 4;
      for (int k = 0; k < 3; k++) p[k] = (uint8_t)(p[k] + ((s[k] * d >> 8) - p[k]) * s[3] / 255);
    }
}
static void math_draw(const Text *t, const Img *m, const Pic *o, float x, float y, float w, uint32_t col) {
  float k = w / m->mw;
  y += m->up * k;
  for (int i = m->a; i < m->a + m->n; i++) {
    const Mark1 *q = &t->mg[i];
    float gx = x + q->x * k, gy = y + q->y * k;
    if (q->size <= 0) {
      fill(o, gx, gy, q->w * k, q->h * k, col, 230);
      continue;
    }
    GRef r = glyph_of(FONT_MINCHO, 0, q->it, q->cp);
    if (r.face && r.face->ok) stamp(o, bit_get(r.face, r.glyph, q->size * k, (int)((gx - floorf(gx)) * 4), r.si ? 4 : 0), (int)floorf(gx), (int)lroundf(gy), col);
  }
}
void page_draw(Book *bk, const Chap *c, int page, const Ink *k, uint8_t *px, int pw, int ph, int x0, const Mark *mark, int nmark) {
  Text *t = c->t;
  Pic o = { px, pw, ph };
  if (page < 0 || page >= t->npg) return;
  int g1 = page + 1 < t->npg ? t->pg[page + 1].g : t->ng;
  if (t->pg[page].whole) {
    Img *m = &t->im[t->pg[page].whole - 1];
    float f = MIN((float)t->v.w / (float)m->pw, (float)t->v.h / (float)m->ph), w = (float)m->pw * f, h = (float)m->ph * f;
    /* two pages of a comic meet in the middle */
    float x = bk->fixed && pw > t->v.w ? (x0 ? 0 : (float)t->v.w - w) : ((float)t->v.w - w) / 2;
    image_put(bk, m, &o, (float)x0 + x, ((float)t->v.h - h) / 2, w, h, k->dim);
    return;
  }
  for (int q = 0; q < nmark; q++) for (int i = t->pg[page].g; i < g1; i++) {   /* behind the letters */
      const Glyph *g = &t->g[i];
      const uint32_t mc = mark[q].colour;
      if (g->ch < mark[q].a || g->ch >= mark[q].b) continue;
      if (g->kind == G_IMG) fill(&o, (float)x0 + g->x, g->y, g->w, g->h, mc, 255);
      if (g->kind > G_FLAT || g->cp != t->c[g->ch].cp || g->size < t->v.size * .55f) continue;
      float s = g->size, x = (float)x0 + g->x, u = s * .38f;
      if (g->kind == G_UP) fill(&o, x - s * .6f, g->y - u - s * .5f, s * 1.2f, s * 1.02f, mc, 255);
      else if (g->kind == G_TURN) fill(&o, x + u - s * .6f, g->y, s * 1.2f, s * .6f, mc, 255);
      else fill(&o, x, g->y - u - s * .6f, MAX(glyph_at(t, &t->look[t->c[g->ch].st], 0, 0, g->cp).adv, .2f) * s, s * 1.2f, mc, 255);
    }
  for (int i = t->pg[page].g; i < g1; i++) {
    const Glyph *g = &t->g[i];
    uint32_t col = g->link ? k->link : k->ink;
    float x = (float)x0 + g->x, y = g->y;
    if (g->kind == G_IMG && t->im[g->cp].math) {
      math_draw(t, &t->im[g->cp], &o, x, y, g->w, k->ink);
      continue;
    }
    if (g->kind == G_IMG) {
      image_put(bk, &t->im[g->cp], &o, x, y, g->w, g->h, k->dim);
      continue;
    }
    if (g->kind >= G_RULE) {
      fill(&o, x, y, g->w, g->h, col, g->link ? 80 : 170);
      continue;
    }
    GRef r = glyph_at(t, &t->look[t->c[g->ch].st], g->bold & 1, g->bold >> 1, g->cp);
    if (!r.face || !r.face->ok) continue;
    if (g->cp == 0x2014 || g->cp == 0x2015 || g->cp == 0x2500) {   /* a dash is a line without gaps to the next one */
      float th = MAX(1, g->size * .055f), mid = g->size * .38f;
      if (g->kind == G_UP) fill(&o, x - th / 2, y - mid - g->size / 2, th, g->size, col, 255);
      else fill(&o, x, y - mid - th / 2, r.adv * g->size, th, col, 255);
      continue;
    }
    int how = (r.sb ? 2 : 0) | (r.si ? 4 : 0), id = r.glyph, sub = 0;
    if (g->kind == G_UP) {
      int v = vert_glyph(r.face, id);
      if (v) id = v;
      if (!v && turns(g->cp)) {
        /* it is as long as an em box on its line, and stands in the middle of it */
        float top = y - g->size * .88f, wide = r.adv * g->size;
        const Bit *z = bit_get(r.face, id, g->size, 0, how | 1);
        stamp(&o, z, (int)lroundf(x - g->size * .38f), (int)lroundf(top + (g->size - wide) / 2), col);
        continue;
      }
      int adv, lsb;
      stbtt_GetGlyphHMetrics(&r.face->f, id, &adv, &lsb);
      x -= (float)adv * r.face->em * g->size / 2;
      if (!v && (g->cp == 0x3001 || g->cp == 0x3002 || g->cp == 0xFF0C || g->cp == 0xFF0E)) x += g->size * .6f, y -= g->size * .6f;
      else if (!v && small_kana(g->cp)) x += g->size * .1f, y -= g->size * .1f;
    }
    if (g->kind == G_TURN) {
      stamp(&o, bit_get(r.face, id, g->size, 0, how | 1), (int)lroundf(x), (int)lroundf(y), col);
      continue;
    }
    if (g->kind == G_FLAT && !is_cjk(g->cp)) {
      sub = (int)floorf((x - floorf(x)) * 4);
      x = floorf(x);
    }
    stamp(&o, bit_get(r.face, id, g->size, sub, how), (int)lroundf(x), (int)lroundf(y), col);
  }
}
const char *part_link(const Chap *c, int page, float x, float y) {
  const Text *t = c->t;
  if (page < 0 || page >= t->npg) return NULL;
  int g1 = page + 1 < t->npg ? t->pg[page + 1].g : t->ng;
  for (int i = t->pg[page].g; i < g1; i++) {
    const Glyph *g = &t->g[i];
    float r = MAX(t->v.size * .4f, 4);
    if (g->kind != G_LINE && g->kind != G_IMG) continue;     /* every letter of a link has its line */
    int l = t->look[t->c[g->ch].st].link;
    if (!l) continue;
    float x1 = g->x, y1 = g->y, x2 = g->x + g->w, y2 = g->y + g->h;
    if (g->kind == G_LINE) {
      if (c->vert) x1 -= t->v.size * 1.3f, x2 += r;
      else y1 -= t->v.size * 1.3f, y2 += r;
    }
    if (x >= x1 && x <= x2 && y >= y1 && y <= y2) return t->link[l - 1];
  }
  return NULL;
}
