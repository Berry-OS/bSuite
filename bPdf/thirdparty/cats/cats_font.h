/*
 * cats_font.h - font outlines for cats_cairo.h / cats_pdf.h without FreeType.
 *
 * Reads TrueType / OpenType (glyf and CFF, through the bundled stb_truetype.h), bare CFF
 * (PDF FontFile3 Type1C / CIDFontType0C) and Type 1 (PFA / PFB, PDF FontFile), with character
 * maps (formats 0, 4, 6, 12), glyph names (post, CFF charset, Type 1) and built-in encodings.
 * It also finds system fonts by family name for the text a document does not embed.
 *
 * Needs <math.h>, cats_glib.h; define nothing, it is a single static header.
 */
#ifndef CATS_FONT_H
#define CATS_FONT_H

#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include "cats_glib.h"

#define CATSSTBTT_STATIC
#define CATS_STBTT_IMPLEMENTATION
#include "cats_stbtt.h"
#include "cats_font_tables.h"

typedef void (*CatsFontPathFn)(void *ud, int op, const double *v); /* op 0 move, 1 line, 2 cubic, 3 close; v = x y x y x y, y up, 1 em = 1 */

typedef struct { int plat, enc; gsize off; int fmt; } CatsCmap;

typedef struct CatsFont {
  int ref;
  int kind;                 /* 0 sfnt through stb, 1 Type 1 */
  guint8 *data; gsize len;  /* the font program (possibly rebuilt) */
  int mem;                  /* 0 borrowed, 1 g_free, 2 munmap */
  guint8 *orig; gsize origlen; /* buffer released by unref according to mem */
  guint8 *prev; gsize prevlen; int prevmem; gboolean prev_owned; /* the caller's buffer once a rebuilt copy replaces it */
  catsstbtt_fontinfo info;
  double upem;
  int nglyphs;
  CatsCmap cmaps[16]; int ncmaps; int cm_uni;
  gsize cmap_base;
  /* names */
  gboolean names_tried; char **names; GHashTable *by_name;
  /* CFF */
  gsize cff_off, cff_len;
  guint16 *cff_sid;         /* per glyph: SID (or CID) */
  gboolean cff_cid, cid_via_charset;
  guint16 *cid2gid; int ncid;
  /* built-in encoding */
  gboolean enc_tried; guint16 builtin[256];
  /* Type 1 */
  guint8 **cs; int *cslen; int ncs; char **csname;
  guint8 **subr; int *subrlen; int nsubr;
  GHashTable *t1_by_name;
  int lenIV;
  guint16 t1_enc[256]; char *t1_encname[256]; gboolean t1_std_enc;
  double adv_cache_scale;
} CatsFont;

static inline guint cats_font__u16(const guint8 *d, gsize len, gsize off) { return off + 2 <= len ? (guint)d[off] << 8 | d[off + 1] : 0; }
static inline guint32 cats_font__u32(const guint8 *d, gsize len, gsize off) { return off + 4 <= len ? (guint32)d[off] << 24 | (guint32)d[off + 1] << 16 | (guint32)d[off + 2] << 8 | d[off + 3] : 0; }

/* ------------------------------------------------------------------ sfnt tables */

static inline gboolean cats_font__table(const guint8 *d, gsize len, gsize base, const char *tag, gsize *off, gsize *tl)
{
  guint n = cats_font__u16(d, len, base + 4);
  for (guint i = 0; i < n; i++) {
    gsize e = base + 12 + (gsize)i * 16;
    if (e + 16 > len) break;
    if (!memcmp(d + e, tag, 4)) {
      gsize o = cats_font__u32(d, len, e + 8), l = cats_font__u32(d, len, e + 12);
      if (o > len) return FALSE;
      if (o + l > len) l = len - o;
      *off = o; *tl = l;
      return TRUE;
    }
  }
  return FALSE;
}

typedef struct { char tag[4]; const guint8 *p; gsize len; } CatsTab;

/* Builds an sfnt holding the given tables plus harmless stand-ins for the ones stb_truetype insists on. */
static inline guint8 *cats_font__build_sfnt(CatsTab *t, int n, gboolean cff, double upem, int numglyphs, gsize *outlen)
{
  static const guint8 zero[64] = {0};
  guint8 head[54] = {0}, hhea[36] = {0}, hmtx[4] = {0}, maxp[6] = {0, 1, 0, 0, 0, 0};
  /* stb_truetype wants a Unicode map: a (3,1) format 4 table with no mapping but the final segment */
  guint8 cmap[36] = {0, 0, 0, 1, 0, 3, 0, 1, 0, 0, 0, 12, 0, 4, 0, 24, 0, 0, 0, 2, 0, 2, 0, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0, 1, 0, 0};
  const char *need[5] = {"head", "hhea", "hmtx", "cmap", "maxp"};
  CatsTab add[5];
  int na = 0;
  head[18] = (guint8)((int)upem >> 8); head[19] = (guint8)(int)upem;
  hhea[34] = 0; hhea[35] = 1;
  maxp[4] = (guint8)(numglyphs >> 8); maxp[5] = (guint8)numglyphs;
  const guint8 *dummy[5] = {head, hhea, hmtx, cmap, maxp};
  gsize dl[5] = {sizeof head, sizeof hhea, sizeof hmtx, sizeof cmap, sizeof maxp};
  (void)zero;
  for (int k = 0; k < 5; k++) {
    gboolean have = FALSE;
    for (int i = 0; i < n; i++) if (!memcmp(t[i].tag, need[k], 4)) have = TRUE;
    if (!have) { memcpy(add[na].tag, need[k], 4); add[na].p = dummy[k]; add[na].len = dl[k]; na++; }
  }
  int total = n + na;
  gsize size = 12 + (gsize)total * 16;
  for (int i = 0; i < n; i++) size += (t[i].len + 3) & ~(gsize)3;
  for (int i = 0; i < na; i++) size += (add[i].len + 3) & ~(gsize)3;
  guint8 *o = (guint8 *)g_malloc0(size);
  if (cff) memcpy(o, "OTTO", 4); else { o[1] = 1; }
  o[4] = (guint8)(total >> 8); o[5] = (guint8)total;
  gsize pos = 12 + (gsize)total * 16;
  for (int i = 0; i < total; i++) {
    const CatsTab *c = i < n ? &t[i] : &add[i - n];
    guint8 *e = o + 12 + (gsize)i * 16;
    memcpy(e, c->tag, 4);
    e[8] = (guint8)(pos >> 24); e[9] = (guint8)(pos >> 16); e[10] = (guint8)(pos >> 8); e[11] = (guint8)pos;
    e[12] = (guint8)(c->len >> 24); e[13] = (guint8)(c->len >> 16); e[14] = (guint8)(c->len >> 8); e[15] = (guint8)c->len;
    memcpy(o + pos, c->p, c->len);
    pos += (c->len + 3) & ~(gsize)3;
  }
  *outlen = size;
  return o;
}

/* ------------------------------------------------------------------ CFF */

typedef struct { const guint8 *d; gsize len; } CatsBuf;

/* INDEX at off: returns the offset just past it; element i spans [*start+o[i], *start+o[i+1]) */
static inline gsize cats_font__index(const guint8 *d, gsize len, gsize off, guint *count, gsize *offs, int *osz, gsize *dstart)
{
  guint n = cats_font__u16(d, len, off);
  if (count) *count = n;
  if (!n) { if (dstart) *dstart = off + 2; return off + 2; }
  int os = off + 2 < len ? d[off + 2] : 1;
  if (os < 1 || os > 4) os = 1;
  gsize arr = off + 3, ds = arr + (gsize)(n + 1) * (gsize)os - 1;
  if (offs) *offs = arr;
  if (osz) *osz = os;
  if (dstart) *dstart = ds;
  gsize last = 0;
  if (arr + (gsize)(n + 1) * (gsize)os > len) return len;
  for (int k = 0; k < os; k++) last = last << 8 | d[arr + (gsize)n * (gsize)os + (gsize)k];
  return ds + last;
}
static inline gboolean cats_font__index_get(const guint8 *d, gsize len, gsize off, guint i, gsize *eo, gsize *el)
{
  guint n; gsize arr, ds; int os;
  cats_font__index(d, len, off, &n, &arr, &os, &ds);
  if (i >= n) return FALSE;
  gsize a = 0, b = 0;
  for (int k = 0; k < os; k++) { a = a << 8 | d[arr + (gsize)i * (gsize)os + (gsize)k]; b = b << 8 | d[arr + (gsize)(i + 1) * (gsize)os + (gsize)k]; }
  if (b < a || ds + b > len) return FALSE;
  *eo = ds + a; *el = b - a;
  return TRUE;
}
/* reads one DICT operand; returns bytes used, 0 at an operator */
static inline int cats_font__dict_num(const guint8 *p, gsize n, double *v)
{
  if (!n) return 0;
  int b0 = p[0];
  if (b0 >= 32 && b0 <= 246) { *v = b0 - 139; return 1; }
  if (b0 >= 247 && b0 <= 250 && n > 1) { *v = (b0 - 247) * 256 + p[1] + 108; return 2; }
  if (b0 >= 251 && b0 <= 254 && n > 1) { *v = -(b0 - 251) * 256 - p[1] - 108; return 2; }
  if (b0 == 28 && n > 2) { *v = (gint16)(p[1] << 8 | p[2]); return 3; }
  if (b0 == 29 && n > 4) { *v = (gint32)((guint32)p[1] << 24 | (guint32)p[2] << 16 | (guint32)p[3] << 8 | p[4]); return 5; }
  if (b0 == 30) {
    char buf[64];
    int bl = 0;
    gsize i = 1;
    for (; i < n && bl < 56; i++) {
      for (int h = 0; h < 2; h++) {
        int nb = h ? (p[i] & 15) : (p[i] >> 4);
        if (nb < 10) buf[bl++] = (char)('0' + nb);
        else if (nb == 10) buf[bl++] = '.';
        else if (nb == 11) buf[bl++] = 'E';
        else if (nb == 12) { buf[bl++] = 'E'; buf[bl++] = '-'; }
        else if (nb == 14) buf[bl++] = '-';
        else if (nb == 15) { buf[bl] = 0; *v = g_ascii_strtod(buf, NULL); return (int)i + 1; }
      }
    }
    buf[bl] = 0; *v = g_ascii_strtod(buf, NULL);
    return (int)i;
  }
  return 0;
}
/* looks up an operator (12 x = 0x0c00|x) in a DICT; returns number of operands stored in v (max 8) */
static inline int cats_font__dict_get(const guint8 *d, gsize n, int op, double *v)
{
  double st[48];
  int ns = 0;
  gsize i = 0;
  while (i < n) {
    double x;
    int u = cats_font__dict_num(d + i, n - i, &x);
    if (u) { if (ns < 48) st[ns++] = x; i += (gsize)u; continue; }
    int o = d[i++];
    if (o == 12 && i < n) o = 0x0c00 | d[i++];
    if (o == op) { int k = ns < 8 ? ns : 8; for (int j = 0; j < k; j++) v[j] = st[ns - k + j]; return k; }
    ns = 0;
  }
  return 0;
}
static inline const char *cats_font__cff_str(const CatsFont *f, guint sid, char *tmp, gsize tmpn)
{
  if (sid < 391) return cats_font__cff_std[sid];
  guint n; gsize eo, el;
  const guint8 *d = f->data + f->cff_off;
  gsize len = f->cff_len;
  gsize off, tl;
  (void)off; (void)tl;
  /* string INDEX: after header, name INDEX, top DICT INDEX */
  gsize p = d[2];
  p = cats_font__index(d, len, p, NULL, NULL, NULL, NULL);
  p = cats_font__index(d, len, p, NULL, NULL, NULL, NULL);
  cats_font__index(d, len, p, &n, NULL, NULL, NULL);
  if (sid - 391 >= n || !cats_font__index_get(d, len, p, sid - 391, &eo, &el)) return NULL;
  if (el >= tmpn) el = tmpn - 1;
  memcpy(tmp, d + eo, el);
  tmp[el] = 0;
  return tmp;
}
static inline gboolean cats_font__cff_parse(CatsFont *f)
{
  const guint8 *d = f->data + f->cff_off;
  gsize len = f->cff_len;
  if (len < 4) return FALSE;
  gsize p = d[2];
  p = cats_font__index(d, len, p, NULL, NULL, NULL, NULL);
  gsize te, tl;
  if (!cats_font__index_get(d, len, p, 0, &te, &tl)) return FALSE;
  double v[8];
  gsize csoff = 0, charset = 0;
  if (cats_font__dict_get(d + te, tl, 17, v)) csoff = (gsize)v[0];
  if (cats_font__dict_get(d + te, tl, 15, v)) charset = (gsize)v[0];
  f->cff_cid = cats_font__dict_get(d + te, tl, 0x0c1e, v) != 0;
  if (cats_font__dict_get(d + te, tl, 0x0c07, v) >= 4 && fabs(v[0]) > 1e-9) f->upem = 1.0 / fabs(v[0]);
  guint ng = 0;
  if (csoff) cats_font__index(d, len, csoff, &ng, NULL, NULL, NULL);
  f->nglyphs = (int)ng;
  if (!ng) return FALSE;
  f->cff_sid = g_new0(guint16, ng);
  if (charset <= 2) { for (guint g = 0; g < ng; g++) f->cff_sid[g] = (guint16)g; }
  else {
    int fmt = charset < len ? d[charset] : 0;
    gsize q = charset + 1;
    guint g = 1;
    if (fmt == 0) { for (; g < ng && q + 2 <= len; g++, q += 2) f->cff_sid[g] = (guint16)cats_font__u16(d, len, q); }
    else {
      while (g < ng && q + 3 <= len) {
        guint first = cats_font__u16(d, len, q), left = fmt == 1 ? (q + 3 <= len ? d[q + 2] : 0) : cats_font__u16(d, len, q + 2);
        q += fmt == 1 ? 3 : 4;
        for (guint k = 0; k <= left && g < ng; k++, g++) f->cff_sid[g] = (guint16)(first + k);
      }
    }
  }
  /* built-in encoding */
  gsize encoff = 0;
  if (cats_font__dict_get(d + te, tl, 16, v)) encoff = (gsize)v[0];
  (void)encoff;
  return TRUE;
}
static inline void cats_font__cff_encoding(CatsFont *f, GHashTable *by_name)
{
  const guint8 *d = f->data + f->cff_off;
  gsize len = f->cff_len;
  gsize p = d[2];
  p = cats_font__index(d, len, p, NULL, NULL, NULL, NULL);
  gsize te, tl;
  if (!cats_font__index_get(d, len, p, 0, &te, &tl)) return;
  double v[8];
  gsize encoff = 0;
  if (cats_font__dict_get(d + te, tl, 16, v)) encoff = (gsize)v[0];
  if (encoff <= 1) {
    if (encoff == 0 && !f->cff_cid && by_name) {
      for (int c = 0; c < 256; c++) {
        if (!cats_font__std_enc[c][0]) continue;
        gpointer g = g_hash_table_lookup(by_name, cats_font__std_enc[c]);
        if (g) f->builtin[c] = (guint16)(GPOINTER_TO_UINT(g) - 1);
      }
    }
    return;
  }
  int fmt = encoff < len ? d[encoff] : 0;
  gsize q = encoff + 1;
  if ((fmt & 0x7f) == 0) {
    int nc = q < len ? d[q] : 0;
    q++;
    for (int i = 0; i < nc && q < len; i++, q++) f->builtin[d[q]] = (guint16)(i + 1);
  } else {
    int nr = q < len ? d[q] : 0;
    q++;
    int g = 1;
    for (int i = 0; i < nr && q + 2 <= len; i++, q += 2) {
      int first = d[q], left = d[q + 1];
      for (int k = 0; k <= left; k++, g++) if (first + k < 256) f->builtin[first + k] = (guint16)g;
    }
  }
  if (fmt & 0x80) {
    int ns = q < len ? d[q] : 0;
    q++;
    for (int i = 0; i < ns && q + 3 <= len; i++, q += 3) {
      int code = d[q];
      guint sid = cats_font__u16(d, len, q + 1);
      for (guint g = 0; g < (guint)f->nglyphs; g++) if (f->cff_sid[g] == sid) { f->builtin[code] = (guint16)g; break; }
    }
  }
}

/* ------------------------------------------------------------------ Type 1 */

static inline void cats_font__t1_decrypt(guint8 *p, gsize n, guint16 r, gsize skip, guint8 *out)
{
  const guint16 c1 = 52845, c2 = 22719;
  for (gsize i = 0; i < n; i++) {
    guint8 c = p[i];
    guint8 pl = (guint8)(c ^ (r >> 8));
    r = (guint16)((c + r) * c1 + c2);
    if (i >= skip) out[i - skip] = pl;
  }
}
static inline gboolean cats_font__is_ws(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == 0; }

static inline void cats_font__t1_add_cs(CatsFont *f, const char *name, const guint8 *b, int n)
{
  f->csname = (char **)g_realloc(f->csname, sizeof(char *) * (gsize)(f->ncs + 1));
  f->cs = (guint8 **)g_realloc(f->cs, sizeof(guint8 *) * (gsize)(f->ncs + 1));
  f->cslen = (int *)g_realloc(f->cslen, sizeof(int) * (gsize)(f->ncs + 1));
  f->csname[f->ncs] = g_strdup(name);
  f->cs[f->ncs] = (guint8 *)g_memdup2(b, (gsize)n);
  f->cslen[f->ncs] = n;
  f->ncs++;
}
static inline gboolean cats_font__t1_parse(CatsFont *f, const guint8 *src, gsize sn)
{
  /* PFB segments */
  guint8 *buf = (guint8 *)g_malloc(sn + 1);
  gsize n = 0;
  if (sn > 6 && src[0] == 0x80) {
    gsize p = 0;
    while (p + 6 <= sn && src[p] == 0x80 && src[p + 1] != 3) {
      gsize l = src[p + 2] | (gsize)src[p + 3] << 8 | (gsize)src[p + 4] << 16 | (gsize)src[p + 5] << 24;
      p += 6;
      if (p + l > sn) l = sn - p;
      memcpy(buf + n, src + p, l);
      n += l; p += l;
    }
  } else { memcpy(buf, src, sn); n = sn; }
  buf[n] = 0;
  char *ee = NULL;
  for (gsize i = 0; i + 5 < n; i++) if (!memcmp(buf + i, "eexec", 5)) { ee = (char *)buf + i; break; }
  if (!ee) { g_free(buf); return FALSE; }
  gsize clear_len = (gsize)((guint8 *)ee - buf);
  gsize p = clear_len + 5;
  while (p < n && (buf[p] == ' ' || buf[p] == '\r' || buf[p] == '\n' || buf[p] == '\t')) p++;
  /* ASCII hex or binary */
  gboolean hex = TRUE;
  for (int i = 0; i < 4 && p + (gsize)i < n; i++) if (!g_ascii_isxdigit(buf[p + (gsize)i])) hex = FALSE;
  guint8 *enc = (guint8 *)g_malloc(n - p + 1);
  gsize en = 0;
  if (hex) {
    int hi = -1;
    for (gsize i = p; i < n; i++) {
      int c = buf[i], v;
      if (c >= '0' && c <= '9') v = c - '0'; else if (c >= 'a' && c <= 'f') v = c - 'a' + 10; else if (c >= 'A' && c <= 'F') v = c - 'A' + 10; else continue;
      if (hi < 0) hi = v; else { enc[en++] = (guint8)(hi << 4 | v); hi = -1; }
    }
  } else { memcpy(enc, buf + p, n - p); en = n - p; }
  if (en < 8) { g_free(buf); g_free(enc); return FALSE; }
  guint8 *priv = (guint8 *)g_malloc(en + 1);
  cats_font__t1_decrypt(enc, en, 55665, 4, priv);
  gsize pn = en - 4;
  priv[pn] = 0;
  g_free(enc);
  /* cleartext: FontMatrix, Encoding */
  char *clear = (char *)g_malloc(clear_len + 1);
  memcpy(clear, buf, clear_len);
  clear[clear_len] = 0;
  char *fm = strstr(clear, "/FontMatrix");
  f->upem = 1000;
  if (fm) { char *b = strchr(fm, '['); if (b) { double m = g_ascii_strtod(b + 1, NULL); if (fabs(m) > 1e-9) f->upem = 1.0 / fabs(m); } }
  char *en_p = strstr(clear, "/Encoding");
  if (en_p) {
    char *e = en_p + 9;
    while (*e == ' ') e++;
    if (!strncmp(e, "StandardEncoding", 16)) f->t1_std_enc = TRUE;
    else {
      char *end = strstr(e, "readonly def");
      char *end2 = strstr(e, "\ndef");
      if (!end || (end2 && end2 < end)) end = end2;
      for (char *q = e; q && *q && (!end || q < end);) {
        char *d = strstr(q, "dup ");
        if (!d || (end && d > end)) break;
        char *x;
        long code = strtol(d + 4, &x, 10);
        while (*x == ' ') x++;
        if (*x == '/') {
          char *s = x + 1, *t = s;
          while (*t && !cats_font__is_ws(*t)) t++;
          if (code >= 0 && code < 256) { g_free(f->t1_encname[code]); f->t1_encname[code] = g_strndup(s, (gsize)(t - s)); }
          q = t;
        } else q = d + 4;
      }
    }
  }
  g_free(clear);
  g_free(buf);
  f->lenIV = 4;
  char *lv = strstr((char *)priv, "/lenIV");
  if (lv) f->lenIV = atoi(lv + 6);
  /* Subrs */
  char *sub = strstr((char *)priv, "/Subrs");
  char *csp = strstr((char *)priv, "/CharStrings");
  if (sub && (!csp || sub < csp)) {
    int cnt = atoi(sub + 6);
    if (cnt > 0 && cnt < 100000) {
      f->subr = g_new0(guint8 *, cnt); f->subrlen = g_new0(int, cnt); f->nsubr = cnt;
      char *q = sub + 6;
      char *stop = csp ? csp : (char *)priv + pn;
      for (;;) {
        char *d = strstr(q, "dup ");
        if (!d || d >= stop) break;
        char *x;
        long idx = strtol(d + 4, &x, 10), l = strtol(x, &x, 10);
        while (*x == ' ') x++;
        while (*x && !cats_font__is_ws(*x)) x++; /* RD or -| */
        x++;
        if (idx < 0 || idx >= cnt || l < 0 || (guint8 *)x + l > priv + pn) { q = d + 4; continue; }
        if (!f->subr[idx]) { f->subr[idx] = (guint8 *)g_malloc((gsize)l + 1); cats_font__t1_decrypt((guint8 *)x, (gsize)l, 4330, (gsize)(f->lenIV > 0 ? f->lenIV : 0), f->subr[idx]); f->subrlen[idx] = (int)l - (f->lenIV > 0 ? f->lenIV : 0); if (f->subrlen[idx] < 0) f->subrlen[idx] = 0; }
        q = x + l;
      }
    }
  }
  if (!csp) { g_free(priv); return FALSE; }
  {
    char *q = csp + 12;
    char *begin = strstr(q, "begin");
    if (begin) q = begin + 5;
    char *endp = (char *)priv + pn;
    while (q < endp) {
      while (q < endp && *q != '/' && strncmp(q, "end", 3)) q++;
      if (q >= endp || *q != '/') break;
      char *s = q + 1, *t = s;
      while (t < endp && !cats_font__is_ws(*t)) t++;
      char name[128];
      gsize nl = (gsize)(t - s) < 127 ? (gsize)(t - s) : 127;
      memcpy(name, s, nl);
      name[nl] = 0;
      char *x;
      long l = strtol(t, &x, 10);
      if (x == t || l < 0) { q = t; continue; }
      while (*x == ' ') x++;
      while (x < endp && !cats_font__is_ws(*x)) x++;
      x++;
      if ((guint8 *)x + l > (guint8 *)endp) break;
      int skip = f->lenIV > 0 ? f->lenIV : 0;
      guint8 *tmp = (guint8 *)g_malloc((gsize)l + 1);
      cats_font__t1_decrypt((guint8 *)x, (gsize)l, 4330, (gsize)skip, tmp);
      cats_font__t1_add_cs(f, name, tmp, (int)l - skip < 0 ? 0 : (int)l - skip);
      g_free(tmp);
      q = x + l;
    }
  }
  g_free(priv);
  if (!f->ncs) return FALSE;
  for (int i = 1; i < f->ncs; i++) if (!strcmp(f->csname[i], ".notdef")) {
    char *tn = f->csname[0]; f->csname[0] = f->csname[i]; f->csname[i] = tn;
    guint8 *tc = f->cs[0]; f->cs[0] = f->cs[i]; f->cs[i] = tc;
    int tl = f->cslen[0]; f->cslen[0] = f->cslen[i]; f->cslen[i] = tl;
    break;
  }
  f->nglyphs = f->ncs;
  f->t1_by_name = g_hash_table_new(g_str_hash, g_str_equal);
  for (int i = 0; i < f->ncs; i++) g_hash_table_insert(f->t1_by_name, f->csname[i], GUINT_TO_POINTER((guint)i + 1));
  return TRUE;
}

typedef struct {
  CatsFont *f;
  CatsFontPathFn fn; void *ud;
  double sc;
  double st[32]; int ns;
  double ps[16]; int nps;
  double x, y, wx, sbx, sby;
  gboolean open, flex; double fp[14]; int nfp;
  int depth;
  gboolean seac_done;
} CatsT1;

static inline void cats_t1__emit(CatsT1 *c, int op, double a, double b, double c1, double d, double e, double f)
{
  double v[6] = {a * c->sc, b * c->sc, c1 * c->sc, d * c->sc, e * c->sc, f * c->sc};
  c->fn(c->ud, op, v);
}
static inline void cats_t1__move(CatsT1 *c, double dx, double dy)
{
  c->x += dx; c->y += dy;
  if (c->flex) return;
  if (c->open) cats_t1__emit(c, 3, 0, 0, 0, 0, 0, 0);
  cats_t1__emit(c, 0, c->x, c->y, 0, 0, 0, 0);
  c->open = TRUE;
}
static inline void cats_t1__line(CatsT1 *c, double dx, double dy)
{
  if (!c->open) { cats_t1__emit(c, 0, c->x, c->y, 0, 0, 0, 0); c->open = TRUE; }
  c->x += dx; c->y += dy;
  cats_t1__emit(c, 1, c->x, c->y, 0, 0, 0, 0);
}
static inline void cats_t1__curve(CatsT1 *c, double d1x, double d1y, double d2x, double d2y, double d3x, double d3y)
{
  if (!c->open) { cats_t1__emit(c, 0, c->x, c->y, 0, 0, 0, 0); c->open = TRUE; }
  double x1 = c->x + d1x, y1 = c->y + d1y, x2 = x1 + d2x, y2 = y1 + d2y, x3 = x2 + d3x, y3 = y2 + d3y;
  cats_t1__emit(c, 2, x1, y1, x2, y2, x3, y3);
  c->x = x3; c->y = y3;
}
static inline int cats_font__t1_gid_by_name(CatsFont *f, const char *n)
{
  gpointer g = f->t1_by_name ? g_hash_table_lookup(f->t1_by_name, n) : NULL;
  return g ? (int)GPOINTER_TO_UINT(g) - 1 : -1;
}
static inline gboolean cats_t1__run(CatsT1 *c, const guint8 *p, int n, double ox, double oy);
static inline void cats_t1__glyph_at(CatsT1 *c, int gid, double ox, double oy)
{
  if (gid < 0 || gid >= c->f->ncs || c->depth > 4) return;
  double sx = c->x, sy = c->y;
  int ns = c->ns;
  (void)sx; (void)sy; (void)ns;
  c->depth++;
  c->ns = 0;
  cats_t1__run(c, c->f->cs[gid], c->f->cslen[gid], ox, oy);
  c->depth--;
}
static inline gboolean cats_t1__run(CatsT1 *c, const guint8 *p, int n, double ox, double oy)
{
  int i = 0;
  while (i < n) {
    int b = p[i++];
    if (b >= 32) {
      double v;
      if (b <= 246) v = b - 139;
      else if (b <= 250) { if (i >= n) return TRUE; v = (b - 247) * 256 + p[i++] + 108; }
      else if (b <= 254) { if (i >= n) return TRUE; v = -(b - 251) * 256 - p[i++] - 108; }
      else { if (i + 4 > n) return TRUE; v = (gint32)((guint32)p[i] << 24 | (guint32)p[i + 1] << 16 | (guint32)p[i + 2] << 8 | p[i + 3]); i += 4; }
      if (c->ns < 32) c->st[c->ns++] = v;
      continue;
    }
    double *s = c->st;
    int k = c->ns;
    switch (b) {
      case 1: case 3: c->ns = 0; break;
      case 4: if (k >= 1) cats_t1__move(c, 0, s[k - 1]); c->ns = 0; break;
      case 5: if (k >= 2) cats_t1__line(c, s[k - 2], s[k - 1]); c->ns = 0; break;
      case 6: if (k >= 1) cats_t1__line(c, s[k - 1], 0); c->ns = 0; break;
      case 7: if (k >= 1) cats_t1__line(c, 0, s[k - 1]); c->ns = 0; break;
      case 8: if (k >= 6) cats_t1__curve(c, s[k - 6], s[k - 5], s[k - 4], s[k - 3], s[k - 2], s[k - 1]); c->ns = 0; break;
      case 9: if (c->open) { cats_t1__emit(c, 3, 0, 0, 0, 0, 0, 0); c->open = FALSE; } c->ns = 0; break;
      case 10: {
        if (k < 1) break;
        int idx = (int)s[--c->ns];
        if (idx >= 0 && idx < c->f->nsubr && c->f->subr[idx] && c->depth < 12) { c->depth++; gboolean e = cats_t1__run(c, c->f->subr[idx], c->f->subrlen[idx], ox, oy); c->depth--; if (e) return TRUE; }
        break;
      }
      case 11: return FALSE;
      case 13: if (k >= 2) { c->sbx = s[k - 2]; c->wx = s[k - 1]; c->x = c->sbx + ox; c->y = oy; } c->ns = 0; break;
      case 14: if (c->open) { cats_t1__emit(c, 3, 0, 0, 0, 0, 0, 0); c->open = FALSE; } return TRUE;
      case 21: if (k >= 2) cats_t1__move(c, s[k - 2], s[k - 1]); c->ns = 0; break;
      case 22: if (k >= 1) cats_t1__move(c, s[k - 1], 0); c->ns = 0; break;
      case 30: if (k >= 4) cats_t1__curve(c, 0, s[k - 4], s[k - 3], s[k - 2], s[k - 1], 0); c->ns = 0; break;
      case 31: if (k >= 4) cats_t1__curve(c, s[k - 4], 0, s[k - 3], s[k - 2], 0, s[k - 1]); c->ns = 0; break;
      case 12: {
        if (i >= n) return TRUE;
        int b2 = p[i++];
        switch (b2) {
          case 0: case 1: case 2: c->ns = 0; break;
          case 6: { /* seac: asb adx ady bchar achar */
            if (k >= 5 && !c->seac_done) {
              double asb = s[k - 5], adx = s[k - 4], ady = s[k - 3];
              int bch = (int)s[k - 2], ach = (int)s[k - 1];
              double sbx = c->sbx;
              if (c->open) { cats_t1__emit(c, 3, 0, 0, 0, 0, 0, 0); c->open = FALSE; }
              c->seac_done = TRUE;
              if (bch >= 0 && bch < 256 && ach >= 0 && ach < 256) {
                int bg = cats_font__t1_gid_by_name(c->f, cats_font__std_enc[bch]), ag = cats_font__t1_gid_by_name(c->f, cats_font__std_enc[ach]);
                double wx = c->wx;
                cats_t1__glyph_at(c, bg, ox, oy);
                c->wx = wx;
                cats_t1__glyph_at(c, ag, ox + sbx - asb + adx, oy + ady);
                c->wx = wx;
              }
              c->seac_done = FALSE;
            }
            c->ns = 0;
            return TRUE;
          }
          case 7: if (k >= 4) { c->sbx = s[k - 4]; c->sby = s[k - 3]; c->wx = s[k - 2]; c->x = c->sbx + ox; c->y = c->sby + oy; } c->ns = 0; break;
          case 12: if (k >= 2) { s[k - 2] = fabs(s[k - 1]) > 1e-12 ? s[k - 2] / s[k - 1] : 0; c->ns--; } break;
          case 16: { /* callothersubr: arg1 .. argn n othersubr# */
            if (k < 2) { c->ns = 0; break; }
            int os = (int)s[k - 1], na = (int)s[k - 2];
            k -= 2;
            if (na < 0 || na > k) na = k < 0 ? 0 : k;
            double *a = &s[k - na];
            if (os == 1) { c->flex = TRUE; c->nfp = 0; }
            else if (os == 2) { if (c->nfp < 7) { c->fp[c->nfp * 2] = c->x; c->fp[c->nfp * 2 + 1] = c->y; c->nfp++; } }
            else if (os == 0) {
              if (c->flex && c->nfp >= 7) {
                if (!c->open) { cats_t1__emit(c, 0, c->fp[0], c->fp[1], 0, 0, 0, 0); c->open = TRUE; }
                cats_t1__emit(c, 2, c->fp[2], c->fp[3], c->fp[4], c->fp[5], c->fp[6], c->fp[7]);
                cats_t1__emit(c, 2, c->fp[8], c->fp[9], c->fp[10], c->fp[11], c->fp[12], c->fp[13]);
              }
              c->flex = FALSE;
              c->nps = 0;
              if (na >= 3) { c->ps[c->nps++] = a[2]; c->ps[c->nps++] = a[1]; }
              else { c->ps[c->nps++] = c->y; c->ps[c->nps++] = c->x; }
            } else {
              c->nps = 0;
              for (int j = 0; j < na && c->nps < 16; j++) c->ps[c->nps++] = a[j];
            }
            c->ns = k - na;
            break;
          }
          case 17: if (c->ns < 32) c->st[c->ns++] = c->nps > 0 ? c->ps[--c->nps] : 0; break;
          case 33: if (k >= 2) { c->x = s[k - 2] + 0; c->y = s[k - 1] + 0; } c->ns = 0; break;
          default: c->ns = 0; break;
        }
        break;
      }
      default: c->ns = 0; break;
    }
  }
  return FALSE;
}

/* ------------------------------------------------------------------ open / free */

static inline void cats_font__cmaps(CatsFont *f, gsize cm_off, gsize cm_len)
{
  const guint8 *d = f->data;
  gsize len = f->len;
  (void)cm_len;
  f->cmap_base = cm_off;
  guint n = cats_font__u16(d, len, cm_off + 2);
  for (guint i = 0; i < n && f->ncmaps < 16; i++) {
    gsize e = cm_off + 4 + (gsize)i * 8;
    if (e + 8 > len) break;
    CatsCmap *c = &f->cmaps[f->ncmaps];
    c->plat = (int)cats_font__u16(d, len, e);
    c->enc = (int)cats_font__u16(d, len, e + 2);
    c->off = cm_off + cats_font__u32(d, len, e + 4);
    if (c->off + 4 > len) continue;
    c->fmt = (int)cats_font__u16(d, len, c->off);
    if (c->fmt != 0 && c->fmt != 4 && c->fmt != 6 && c->fmt != 12 && c->fmt != 13) continue;
    f->ncmaps++;
  }
  f->cm_uni = -1;
  for (int i = 0; i < f->ncmaps; i++) {
    const CatsCmap *c = &f->cmaps[i];
    if ((c->plat == 3 && c->enc == 10) || (c->plat == 0 && c->fmt == 12)) { f->cm_uni = i; break; }
  }
  if (f->cm_uni < 0) for (int i = 0; i < f->ncmaps; i++) { const CatsCmap *c = &f->cmaps[i]; if ((c->plat == 3 && c->enc == 1) || c->plat == 0) { f->cm_uni = i; break; } }
}

/* stb_truetype trusts the file: check what it reads without asking, as fonts come from untrusted documents */
static inline gboolean cats_font__sfnt_ok(const guint8 *d, gsize len, gsize base)
{
  static const struct { const char *t; gsize min; } need[] = {{"head", 54}, {"hhea", 36}, {"maxp", 6}, {"cmap", 4}};
  gsize off, tl;
  for (gsize i = 0; i < G_N_ELEMENTS(need); i++) if (cats_font__table(d, len, base, need[i].t, &off, &tl) && tl < need[i].min) return FALSE;
  if (cats_font__table(d, len, base, "cmap", &off, &tl) && tl < 4 + (gsize)cats_font__u16(d, len, off + 2) * 8) return FALSE;
  static const char *const in[] = {"head", "hhea", "maxp", "cmap", "hmtx", "loca", "glyf", "CFF ", "kern", "GPOS"};
  guint n = cats_font__u16(d, len, base + 4);
  for (guint i = 0; i < n; i++) { /* a table that starts behind the end */
    gsize e = base + 12 + (gsize)i * 16;
    if (e + 16 > len) return FALSE;
    for (gsize k = 0; k < G_N_ELEMENTS(in); k++) if (!memcmp(d + e, in[k], 4) && cats_font__u32(d, len, e + 8) + (gsize)4 > len) return FALSE;
  }
  return TRUE;
}
/* TRUE when all of a TrueType glyph lies inside the file; budget ends cyclic and exploding composites */
static inline gboolean cats_font__glyph_ok(const CatsFont *f, guint gid, int depth, int *budget)
{
  const guint8 *d = f->data;
  gsize len = f->len, loca = (gsize)f->info.loca, glyf = (gsize)f->info.glyf, a, b;
  if (depth > 6 || --*budget < 0) return FALSE;
  if ((int)gid >= f->info.numGlyphs) return TRUE; /* drawn as nothing */
  if (f->info.indexToLocFormat == 0) {
    if (loca + (gsize)gid * 2 + 4 > len) return FALSE;
    a = (gsize)cats_font__u16(d, len, loca + (gsize)gid * 2) * 2; b = (gsize)cats_font__u16(d, len, loca + (gsize)gid * 2 + 2) * 2;
  } else {
    if (loca + (gsize)gid * 4 + 8 > len) return FALSE;
    a = cats_font__u32(d, len, loca + (gsize)gid * 4); b = cats_font__u32(d, len, loca + (gsize)gid * 4 + 4);
  }
  if (a == b) return TRUE;
  gsize p = glyf + a;
  if (a > (gsize)0x7FFFFFFF - glyf || p + 12 > len) return FALSE;
  int nc = (gint16)cats_font__u16(d, len, p);
  p += 10;
  if (nc > 0) {
    if (p + (gsize)nc * 2 + 2 > len) return FALSE;
    int last = -1;
    for (int i = 0; i < nc; i++) { int e = (int)cats_font__u16(d, len, p + (gsize)i * 2); if (e < last) return FALSE; last = e; }
    p += (gsize)nc * 2;
    p += 2 + (gsize)cats_font__u16(d, len, p);
    gsize xy = 0;
    for (int i = 0; i <= last;) {
      if (p >= len) return FALSE;
      guint8 fl = d[p++];
      int rep = 1;
      if (fl & 8) { if (p >= len) return FALSE; rep += d[p++]; }
      xy += (gsize)rep * (gsize)((fl & 2 ? 1 : fl & 16 ? 0 : 2) + (fl & 4 ? 1 : fl & 32 ? 0 : 2));
      i += rep;
    }
    return p + xy <= len;
  }
  if (nc < 0) for (;;) {
    if (p + 4 > len) return FALSE;
    guint fl = cats_font__u16(d, len, p), g = cats_font__u16(d, len, p + 2);
    p += 4 + (fl & 1 ? 4 : 2) + (fl & 8 ? 2 : fl & 64 ? 4 : fl & 128 ? 8 : 0);
    if (p > len || !(fl & 2) || !cats_font__glyph_ok(f, g, depth + 1, budget)) return FALSE;
    if (!(fl & 32)) return TRUE;
  }
  return TRUE;
}
static inline CatsFont *cats_font__finish_sfnt(CatsFont *f, gsize base)
{
  const guint8 *d = f->data;
  gsize len = f->len, off, tl;
  CatsTab tabs[40];
  int nt = 0;
  guint n = cats_font__u16(d, len, base + 4);
  gboolean have_head = FALSE, have_cff = FALSE, have_glyf = FALSE, have_cmap = FALSE;
  for (guint i = 0; i < n && nt < 40; i++) {
    gsize e = base + 12 + (gsize)i * 16;
    if (e + 16 > len) break;
    gsize o = cats_font__u32(d, len, e + 8), l = cats_font__u32(d, len, e + 12);
    if (o > len) continue;
    if (o + l > len) l = len - o;
    memcpy(tabs[nt].tag, d + e, 4); tabs[nt].p = d + o; tabs[nt].len = l; nt++;
    if (!memcmp(d + e, "head", 4)) have_head = TRUE;
    if (!memcmp(d + e, "CFF ", 4)) have_cff = TRUE;
    if (!memcmp(d + e, "cmap", 4)) have_cmap = TRUE;
    if (!memcmp(d + e, "glyf", 4)) have_glyf = TRUE;
  }
  if (!have_glyf && !have_cff) return NULL;
  gboolean need = FALSE, hidden_cmap = FALSE;
  /* stb_truetype only starts with a Unicode map; keep a Mac / symbol one under a private tag, as ours */
  if (have_cmap && cats_font__table(d, len, base, "cmap", &off, &tl)) {
    gboolean uni = FALSE;
    guint nc = cats_font__u16(d, len, off + 2);
    for (guint i = 0; i < nc; i++) {
      guint plat = cats_font__u16(d, len, off + 4 + (gsize)i * 8), enc = cats_font__u16(d, len, off + 6 + (gsize)i * 8);
      if (plat == 0 || (plat == 3 && (enc == 1 || enc == 10))) uni = TRUE;
    }
    if (!uni) {
      for (int i = 0; i < nt; i++) if (!memcmp(tabs[i].tag, "cmap", 4)) memcpy(tabs[i].tag, "cmqp", 4);
      need = hidden_cmap = TRUE;
    }
  }
  const char *req[4] = {"head", "hhea", "hmtx", "cmap"};
  for (int k = 0; k < 4; k++) if (!cats_font__table(d, len, base, req[k], &off, &tl)) need = TRUE;
  (void)hidden_cmap;
  if (need || base) {
    if (!have_head && have_glyf) return NULL; /* loca format unknown */
    int ng = 0;
    if (cats_font__table(d, len, base, "maxp", &off, &tl)) ng = (int)cats_font__u16(d, len, off + 4);
    gsize ol;
    guint8 *nb = cats_font__build_sfnt(tabs, nt, have_cff, 1000, ng, &ol);
    f->prev = f->orig; f->prevlen = f->origlen; f->prevmem = f->mem;
    f->orig = nb; f->origlen = ol; f->mem = 1;
    f->data = nb; f->len = ol;
    d = nb; len = ol; base = 0;
  }
  if (!cats_font__sfnt_ok(f->data, f->len, 0)) return NULL;
  int fo = catsstbtt_GetFontOffsetForIndex(f->data, 0);
  catsstbtt__datalen = (int)MIN(f->len, (gsize)512 << 20);
  if (!catsstbtt_InitFont(&f->info, f->data, fo < 0 ? 0 : fo)) return NULL;
  f->nglyphs = f->info.numGlyphs;
  f->upem = 1000;
  if (cats_font__table(d, len, 0, "head", &off, &tl) && tl >= 20) { guint u = cats_font__u16(d, len, off + 18); if (u) f->upem = u; }
  if (have_cmap && (cats_font__table(d, len, 0, "cmqp", &off, &tl) || cats_font__table(d, len, 0, "cmap", &off, &tl))) cats_font__cmaps(f, off, tl);
  else f->cm_uni = -1;
  if (have_cff && cats_font__table(d, len, 0, "CFF ", &off, &tl)) {
    f->cff_off = off; f->cff_len = tl;
    double up = f->upem;
    cats_font__cff_parse(f);
    f->upem = up; /* head wins in OpenType */
  }
  return f;
}

static inline CatsFont *cats_font_ref(CatsFont *f) { if (f) f->ref++; return f; }
static inline void cats_font_unref(CatsFont *f)
{
  if (!f || --f->ref > 0) return;
  if (f->mem == 1) g_free(f->orig);
  else if (f->mem == 2 && f->orig) munmap(f->orig, f->origlen);
  if (f->prev_owned && f->prev) { if (f->prevmem == 1) g_free(f->prev); else if (f->prevmem == 2) munmap(f->prev, f->prevlen); }
  g_free(f->cff_sid); g_free(f->cid2gid);
  if (f->names) { for (int i = 0; i < f->nglyphs; i++) g_free(f->names[i]); g_free(f->names); }
  if (f->by_name) g_hash_table_destroy(f->by_name);
  for (int i = 0; i < f->ncs; i++) { g_free(f->cs[i]); g_free(f->csname[i]); }
  g_free(f->cs); g_free(f->cslen); g_free(f->csname);
  for (int i = 0; i < f->nsubr; i++) g_free(f->subr[i]);
  g_free(f->subr); g_free(f->subrlen);
  if (f->t1_by_name) g_hash_table_destroy(f->t1_by_name);
  for (int i = 0; i < 256; i++) g_free(f->t1_encname[i]);
  g_free(f);
}

/* data stays owned by the caller unless `mem` is 1 (g_free) or 2 (munmap with len) */
static inline CatsFont *cats_font_open(guint8 *data, gsize len, int mem)
{
  if (!data || len < 12) return NULL;
  CatsFont *f = g_new0(CatsFont, 1);
  f->ref = 1; f->data = data; f->len = len; f->mem = mem; f->orig = data; f->origlen = len;
  if (!mem) f->orig = NULL;
  guint32 tag = cats_font__u32(data, len, 0);
  gboolean ok = FALSE;
  if (tag == 0x00010000 || tag == 0x74727565 || tag == 0x4F54544F || tag == 0x74746366) {
    gsize base = 0;
    if (tag == 0x74746366) base = cats_font__u32(data, len, 12);
    ok = cats_font__finish_sfnt(f, base) != NULL;
  } else if (data[0] == 1 && data[1] == 0 && data[2] >= 4 && data[2] < 16) { /* bare CFF */
    f->cff_off = 0; f->cff_len = len;
    ok = cats_font__cff_parse(f);
    if (ok) {
      CatsTab t = {{'C', 'F', 'F', ' '}, data, len};
      gsize ol;
      guint8 *nb = cats_font__build_sfnt(&t, 1, TRUE, f->upem, f->nglyphs, &ol);
      gsize cff_upem_keep = (gsize)f->upem;
      (void)cff_upem_keep;
      /* the wrapper holds a copy of the CFF data */
      f->prev = data; f->prevlen = len; f->prevmem = mem;
      f->orig = nb; f->origlen = ol; f->mem = 1; f->data = nb; f->len = ol;
      f->cff_off = 12 + 16 * 6; /* tables are written in the order CFF, then the stand-ins; find it properly: */
      gsize off, tl;
      if (cats_font__table(nb, ol, 0, "CFF ", &off, &tl)) { f->cff_off = off; f->cff_len = tl; }
      int fo = catsstbtt_GetFontOffsetForIndex(nb, 0);
      catsstbtt__datalen = (int)MIN(ol, (gsize)512 << 20);
      ok = catsstbtt_InitFont(&f->info, nb, fo < 0 ? 0 : fo) != 0;
      f->nglyphs = f->nglyphs;
      f->cid_via_charset = f->cff_cid;
      f->cm_uni = -1;
    }
  } else if ((data[0] == '%' && data[1] == '!') || data[0] == 0x80) {
    f->kind = 1;
    ok = cats_font__t1_parse(f, data, len);
    f->prev = data; f->prevlen = len; f->prevmem = mem;
    f->orig = NULL; f->mem = 0; f->data = NULL; f->len = 0;
    f->cm_uni = -1;
  }
  if (!ok) {
    if (f->orig == data) f->mem = 0; /* still the caller's */
    f->prev_owned = FALSE;
    cats_font_unref(f);
    return NULL;
  }
  f->prev_owned = TRUE;
  return f;
}

/* ------------------------------------------------------------------ cmaps, names */

static inline guint cats_font__cmap_lookup(const CatsFont *f, const CatsCmap *c, guint32 code)
{
  const guint8 *d = f->data;
  gsize len = f->len, o = c->off;
  guint g = 0;
  switch (c->fmt) {
    case 0: if (code < 256 && o + 6 + code < len) g = d[o + 6 + code]; break;
    case 4: {
      if (code > 0xFFFF) break;
      guint segx2 = cats_font__u16(d, len, o + 6), seg = segx2 / 2;
      gsize endc = o + 14, startc = endc + segx2 + 2, delta = startc + segx2, range = delta + segx2;
      guint lo = 0, hi = seg;
      while (lo < hi) {
        guint mid = (lo + hi) / 2;
        if (cats_font__u16(d, len, endc + (gsize)mid * 2) < code) lo = mid + 1; else hi = mid;
      }
      if (lo >= seg) break;
      guint st = cats_font__u16(d, len, startc + (gsize)lo * 2);
      if (code < st) break;
      guint ro = cats_font__u16(d, len, range + (gsize)lo * 2), dl = cats_font__u16(d, len, delta + (gsize)lo * 2);
      if (!ro) g = (code + dl) & 0xFFFF;
      else {
        gsize a = range + (gsize)lo * 2 + ro + (gsize)(code - st) * 2;
        g = cats_font__u16(d, len, a);
        if (g) g = (g + dl) & 0xFFFF;
      }
      break;
    }
    case 6: {
      guint first = cats_font__u16(d, len, o + 6), cnt = cats_font__u16(d, len, o + 8);
      if (code >= first && code < first + cnt) g = cats_font__u16(d, len, o + 10 + (gsize)(code - first) * 2);
      break;
    }
    case 12: case 13: {
      guint32 ng = cats_font__u32(d, len, o + 12);
      guint32 lo = 0, hi = ng;
      while (lo < hi) {
        guint32 mid = (lo + hi) / 2;
        gsize e = o + 16 + (gsize)mid * 12;
        if (cats_font__u32(d, len, e + 4) < code) lo = mid + 1; else hi = mid;
      }
      if (lo >= ng) break;
      gsize e = o + 16 + (gsize)lo * 12;
      guint32 s = cats_font__u32(d, len, e), sg = cats_font__u32(d, len, e + 8);
      if (code >= s) g = c->fmt == 12 ? sg + (code - s) : sg;
      break;
    }
  }
  return (int)g < f->nglyphs ? g : 0;
}
static inline int cats_font_ncmaps(const CatsFont *f) { return f->ncmaps; }
static inline void cats_font_cmap_info(const CatsFont *f, int i, int *plat, int *enc, gboolean *unicode)
{
  *plat = f->cmaps[i].plat; *enc = f->cmaps[i].enc;
  *unicode = (f->cmaps[i].plat == 0) || (f->cmaps[i].plat == 3 && (f->cmaps[i].enc == 1 || f->cmaps[i].enc == 10));
}
static inline guint cats_font_cmap_gid(const CatsFont *f, int i, guint32 code) { return i >= 0 && i < f->ncmaps ? cats_font__cmap_lookup(f, &f->cmaps[i], code) : 0; }
static inline gboolean cats_font_has_unicode(const CatsFont *f) { return f->cm_uni >= 0; }
static inline guint cats_font_gid_unicode(const CatsFont *f, guint32 u) { return f->cm_uni >= 0 ? cats_font__cmap_lookup(f, &f->cmaps[f->cm_uni], u) : 0; }

static inline void cats_font__build_names(CatsFont *f)
{
  if (f->names_tried) return;
  f->names_tried = TRUE;
  if (f->kind == 1) return;
  const guint8 *d = f->data;
  gsize len = f->len;
  f->names = g_new0(char *, f->nglyphs + 1);
  gboolean any = FALSE;
  gsize off, tl;
  if (f->cff_sid) {
    if (!f->cff_cid) {
      char tmp[128];
      for (int g = 0; g < f->nglyphs; g++) { const char *s = cats_font__cff_str(f, f->cff_sid[g], tmp, sizeof tmp); if (s) { f->names[g] = g_strdup(s); any = TRUE; } }
    }
  } else if (cats_font__table(d, len, 0, "post", &off, &tl) && tl >= 32) {
    guint32 ver = cats_font__u32(d, len, off);
    if (ver == 0x00010000) { for (int g = 0; g < 258 && g < f->nglyphs; g++) f->names[g] = g_strdup(cats_font__mac_names[g]); any = TRUE; }
    else if (ver == 0x00020000) {
      guint ng = cats_font__u16(d, len, off + 32);
      gsize sp = off + 34 + (gsize)ng * 2, end = off + tl;
      /* pascal strings */
      GPtrArray *strs = g_ptr_array_new();
      while (sp < end) { int l = d[sp]; if (sp + 1 + (gsize)l > end) break; g_ptr_array_add(strs, g_strndup((const char *)d + sp + 1, (gsize)l)); sp += 1 + (gsize)l; }
      for (guint g = 0; g < ng && (int)g < f->nglyphs; g++) {
        guint ix = cats_font__u16(d, len, off + 34 + (gsize)g * 2);
        if (ix < 258) f->names[g] = g_strdup(cats_font__mac_names[ix]);
        else if (ix - 258 < strs->len) f->names[g] = g_strdup((const char *)g_ptr_array_index(strs, ix - 258));
        if (f->names[g]) any = TRUE;
      }
      for (guint i = 0; i < strs->len; i++) g_free(g_ptr_array_index(strs, i));
      g_ptr_array_free(strs, TRUE);
    }
  }
  if (!any) { g_free(f->names); f->names = NULL; return; }
  f->by_name = g_hash_table_new(g_str_hash, g_str_equal);
  for (int g = f->nglyphs - 1; g >= 0; g--) if (f->names[g]) g_hash_table_insert(f->by_name, f->names[g], GUINT_TO_POINTER((guint)g + 1));
}
static inline gboolean cats_font_has_names(CatsFont *f)
{
  if (f->kind == 1) return TRUE;
  cats_font__build_names(f);
  return f->by_name != NULL;
}
static inline guint cats_font_name_gid(CatsFont *f, const char *name)
{
  if (f->kind == 1) { int g = cats_font__t1_gid_by_name(f, name); return g < 0 ? 0 : (guint)g; }
  cats_font__build_names(f);
  if (!f->by_name) return 0;
  gpointer g = g_hash_table_lookup(f->by_name, name);
  return g ? GPOINTER_TO_UINT(g) - 1 : 0;
}
/* gid of the glyph the font's own encoding puts at code (Type 1 / CFF built-in encoding), 0 if none */
static inline guint cats_font_builtin_gid(CatsFont *f, guint code)
{
  if (code > 255) return 0;
  if (f->kind == 1) {
    if (f->t1_encname[code]) { int g = cats_font__t1_gid_by_name(f, f->t1_encname[code]); return g < 0 ? 0 : (guint)g; }
    if (f->t1_std_enc && cats_font__std_enc[code][0]) { int g = cats_font__t1_gid_by_name(f, cats_font__std_enc[code]); return g < 0 ? 0 : (guint)g; }
    return 0;
  }
  if (!f->cff_sid) return 0;
  if (!f->enc_tried) {
    f->enc_tried = TRUE;
    cats_font__build_names(f);
    cats_font__cff_encoding(f, f->by_name);
  }
  return f->builtin[code];
}
static inline gboolean cats_font_has_builtin(const CatsFont *f) { return f->kind == 1 || f->cff_sid != NULL; }

/* ------------------------------------------------------------------ metrics and outlines */

static inline guint cats_font__map_gid(CatsFont *f, guint gid)
{
  if (f->cid_via_charset && gid) {
    if (!f->cid2gid) {
      f->ncid = 65536;
      f->cid2gid = g_new0(guint16, 65536);
      for (int g = f->nglyphs - 1; g >= 1; g--) f->cid2gid[f->cff_sid[g]] = (guint16)g;
    }
    return gid < 65536 ? f->cid2gid[gid] : 0;
  }
  return gid;
}
static inline double cats_font_advance(CatsFont *f, guint gid)
{
  if (f->kind == 1 || !f->upem) return 0.5;
  int adv = 0, lsb = 0, g = (int)cats_font__map_gid(f, gid), nh = (int)cats_font__u16(f->data, f->len, (gsize)f->info.hhea + 34);
  if ((gsize)f->info.hmtx + (gsize)(g < nh ? g * 4 + 4 : nh * 4 + (g - nh) * 2 + 2) > f->len || (!nh && g >= nh)) return 0.5;
  catsstbtt_GetGlyphHMetrics(&f->info, g, &adv, &lsb);
  return adv / f->upem;
}

static inline void cats_font_outline(CatsFont *f, guint gid, CatsFontPathFn fn, void *ud)
{
  if (f->kind == 1) {
    CatsT1 c;
    memset(&c, 0, sizeof c);
    c.f = f; c.fn = fn; c.ud = ud; c.sc = f->upem > 0 ? 1.0 / f->upem : 0.001;
    if ((int)gid < f->ncs) cats_t1__run(&c, f->cs[gid], f->cslen[gid], 0, 0);
    if (c.open) cats_t1__emit(&c, 3, 0, 0, 0, 0, 0, 0);
    return;
  }
  gid = cats_font__map_gid(f, gid);
  if ((int)gid >= f->nglyphs) return;
  int budget = 200;
  if (!f->info.cff.size && !cats_font__glyph_ok(f, gid, 0, &budget)) return;
  catsstbtt_vertex *v;
  int n = catsstbtt_GetGlyphShape(&f->info, (int)gid, &v);
  if (!v) return;
  double sc = 1.0 / (f->upem ? f->upem : 1000);
  double cx = 0, cy = 0;
  gboolean open = FALSE;
  for (int i = 0; i < n; i++) {
    double a[6] = {0};
    switch (v[i].type) {
      case CATSSTBTT_vmove:
        if (open) fn(ud, 3, a);
        a[0] = v[i].x * sc; a[1] = v[i].y * sc;
        fn(ud, 0, a);
        open = TRUE; cx = v[i].x; cy = v[i].y;
        break;
      case CATSSTBTT_vline:
        a[0] = v[i].x * sc; a[1] = v[i].y * sc;
        fn(ud, 1, a);
        cx = v[i].x; cy = v[i].y;
        break;
      case CATSSTBTT_vcurve: {
        double qx = v[i].cx, qy = v[i].cy, ex = v[i].x, ey = v[i].y;
        a[0] = (cx + 2.0 / 3 * (qx - cx)) * sc; a[1] = (cy + 2.0 / 3 * (qy - cy)) * sc;
        a[2] = (ex + 2.0 / 3 * (qx - ex)) * sc; a[3] = (ey + 2.0 / 3 * (qy - ey)) * sc;
        a[4] = ex * sc; a[5] = ey * sc;
        fn(ud, 2, a);
        cx = ex; cy = ey;
        break;
      }
      case CATSSTBTT_vcubic:
        a[0] = v[i].cx * sc; a[1] = v[i].cy * sc; a[2] = v[i].cx1 * sc; a[3] = v[i].cy1 * sc; a[4] = v[i].x * sc; a[5] = v[i].y * sc;
        fn(ud, 2, a);
        cx = v[i].x; cy = v[i].y;
        break;
    }
  }
  if (open) { double a[6] = {0}; fn(ud, 3, a); }
  catsstbtt_FreeShape(&f->info, v);
}

/* ------------------------------------------------------------------ system fonts */

typedef struct { char *path; char *norm; } CatsFontFile;
static CatsFontFile *cats_font__files;
static int cats_font__nfiles;
static gboolean cats_font__scanned;

static inline char *cats_font__normalize(const char *s)
{
  char *r = (char *)g_malloc(strlen(s) + 1);
  int n = 0;
  for (; *s; s++) { int c = (unsigned char)*s; if (c >= 'A' && c <= 'Z') c += 32; if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) r[n++] = (char)c; }
  r[n] = 0;
  return r;
}
static inline void cats_font__scan_dir(const char *dir, int depth)
{
  DIR *d = opendir(dir);
  if (!d) return;
  struct dirent *e;
  while ((e = readdir(d))) {
    if (e->d_name[0] == '.') continue;
    char *p = g_strdup_printf("%s/%s", dir, e->d_name);
    struct stat st;
    if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) { if (depth < 5) cats_font__scan_dir(p, depth + 1); g_free(p); continue; }
    const char *x = strrchr(e->d_name, '.');
    if (x && (!strcasecmp(x, ".ttf") || !strcasecmp(x, ".otf") || !strcasecmp(x, ".ttc") || !strcasecmp(x, ".otc"))) {
      cats_font__files = (CatsFontFile *)g_realloc(cats_font__files, sizeof(CatsFontFile) * (gsize)(cats_font__nfiles + 1));
      char *base = g_strndup(e->d_name, (gsize)(x - e->d_name));
      cats_font__files[cats_font__nfiles].path = p;
      cats_font__files[cats_font__nfiles].norm = cats_font__normalize(base);
      g_free(base);
      cats_font__nfiles++;
    } else g_free(p);
  }
  closedir(d);
}
static inline void cats_font__scan(void)
{
  if (cats_font__scanned) return;
  cats_font__scanned = TRUE;
  const char *dirs[] = {"/usr/share/fonts", "/usr/local/share/fonts", "/usr/lib/fonts", "/usr/X11R6/lib/X11/fonts", "/system/fonts", "/Library/Fonts", "/System/Library/Fonts", "/opt/luna/share/fonts"};
  for (gsize i = 0; i < G_N_ELEMENTS(dirs); i++) cats_font__scan_dir(dirs[i], 0);
  const char *home = getenv("HOME");
  if (home) {
    char *a = g_strdup_printf("%s/.fonts", home), *b = g_strdup_printf("%s/.local/share/fonts", home);
    cats_font__scan_dir(a, 0); cats_font__scan_dir(b, 0);
    g_free(a); g_free(b);
  }
}
static inline CatsFont *cats_font__load_file(const char *path)
{
  int fd = open(path, O_RDONLY);
  if (fd < 0) return NULL;
  struct stat st;
  if (fstat(fd, &st) || st.st_size < 12) { close(fd); return NULL; }
  void *m = mmap(NULL, (gsize)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (m == MAP_FAILED) return NULL;
  CatsFont *f = cats_font_open((guint8 *)m, (gsize)st.st_size, 2);
  if (!f) munmap(m, (gsize)st.st_size);
  return f;
}
/* best file for a normalized family prefix and the wanted style, or -1 */
static inline int cats_font__best(const char *fam, gboolean bold, gboolean italic)
{
  int best = -1, bs = -1000;
  gsize fl = strlen(fam);
  for (int i = 0; i < cats_font__nfiles; i++) {
    const char *n = cats_font__files[i].norm;
    if (strncmp(n, fam, fl)) continue;
    const char *rest = n + fl;
    gboolean hb = strstr(rest, "bold") || strstr(rest, "black") || strstr(rest, "heavy") || strstr(rest, "demi");
    gboolean hi = strstr(rest, "italic") || strstr(rest, "oblique");
    gboolean odd = strstr(rest, "light") || strstr(rest, "thin") || strstr(rest, "condensed") || strstr(rest, "narrow") || strstr(rest, "extra") || strstr(rest, "semi") || strstr(rest, "display") || strstr(rest, "ui") || strstr(rest, "mono") || strstr(rest, "math") || strstr(rest, "symbols");
    int s = 1000 - (int)strlen(rest);
    if (hb == bold) s += 300; if (hi == italic) s += 300;
    if (odd && !(fl && strstr(fam, "mono"))) s -= 200;
    if (strstr(rest, "regular") || strstr(rest, "book")) s += 20;
    if (s > bs) { bs = s; best = i; }
  }
  return best;
}
typedef struct { char *key; CatsFont *f; } CatsFontCache;
static CatsFontCache *cats_font__cache;
static int cats_font__ncache;

static inline CatsFont *cats_font__cached_file(int idx)
{
  for (int i = 0; i < cats_font__ncache; i++) if (!strcmp(cats_font__cache[i].key, cats_font__files[idx].path)) return cats_font__cache[i].f;
  CatsFont *f = cats_font__load_file(cats_font__files[idx].path);
  cats_font__cache = (CatsFontCache *)g_realloc(cats_font__cache, sizeof(CatsFontCache) * (gsize)(cats_font__ncache + 1));
  cats_font__cache[cats_font__ncache].key = cats_font__files[idx].path;
  cats_font__cache[cats_font__ncache].f = f;
  cats_font__ncache++;
  return f;
}
/* returns a font owned by the cache (callers take their own reference) */
static inline CatsFont *cats_font_system(const char *family, gboolean bold, gboolean italic)
{
  cats_font__scan();
  if (!cats_font__nfiles) return NULL;
  char *fam = cats_font__normalize(family && *family ? family : "sansserif");
  static const char *sans[] = {"dejavusans", "notosans", "liberationsans", "arimo", "freesans", "ubuntu", "lato", "opensans", "roboto", "notosanscjk", "notosansjp", "ipagothic", "ipaexgothic", "takaogothic", "vlgothic", "wenquanyi", "droidsansfallback", NULL};
  static const char *serif[] = {"dejavuserif", "notoserif", "liberationserif", "tinos", "freeserif", "notoserifcjk", "ipamincho", "ipaexmincho", "takaomincho", NULL};
  static const char *mono[] = {"dejavusansmono", "liberationmono", "cousine", "notosansmono", "freemono", "ubuntumono", NULL};
  const char **list = sans;
  gboolean generic = TRUE;
  const char *want[2] = {fam, NULL};
  if (strstr(fam, "mono") || strstr(fam, "courier") || strstr(fam, "consolas") || strstr(fam, "typewriter")) list = mono;
  else if (strstr(fam, "serif") && !strstr(fam, "sansserif")) list = serif;
  else if (strstr(fam, "times") || strstr(fam, "georgia") || strstr(fam, "garamond") || strstr(fam, "mincho") || strstr(fam, "song") || strstr(fam, "palatino") || strstr(fam, "bookman") || strstr(fam, "century")) list = serif;
  int idx = -1;
  if (strcmp(fam, "sansserif") && strcmp(fam, "sans") && strcmp(fam, "serif") && strcmp(fam, "monospace")) { idx = cats_font__best(want[0], bold, italic); generic = FALSE; }
  (void)generic;
  for (int i = 0; idx < 0 && list[i]; i++) idx = cats_font__best(list[i], bold, italic);
  for (int i = 0; idx < 0 && sans[i]; i++) idx = cats_font__best(sans[i], bold, italic);
  g_free(fam);
  if (idx < 0) idx = 0;
  CatsFont *f = cats_font__cached_file(idx);
  /* a cached file that failed to open (corrupt or a collection we cannot read) */
  for (int k = 0; !f && k < cats_font__nfiles; k++) f = cats_font__cached_file(k);
  return f;
}
/* a font that has a glyph for u, for text the chosen font lacks (CJK and symbols) */
static inline CatsFont *cats_font_fallback(guint32 u)
{
  cats_font__scan();
  static const char *cjk[] = {"notosanscjkjp", "notosanscjk", "notosansjp", "notoserifcjk", "ipaexgothic", "ipagothic", "takaogothic", "vlgothic", "ipaexmincho", "ipamincho", "wenquanyi", "droidsansfallback", "unifont", NULL};
  static const char *gen[] = {"dejavusans", "notosans", "notosanssymbols", "freesans", "unifont", NULL};
  const char **list = u >= 0x2E80 ? cjk : gen;
  for (int pass = 0; pass < 2; pass++) {
    list = pass == 0 ? list : (list == cjk ? gen : cjk);
    for (int i = 0; list[i]; i++) {
      int idx = cats_font__best(list[i], FALSE, FALSE);
      if (idx < 0) continue;
      CatsFont *f = cats_font__cached_file(idx);
      if (f && cats_font_gid_unicode(f, u)) return f;
    }
  }
  return NULL;
}

#endif /* CATS_FONT_H */
