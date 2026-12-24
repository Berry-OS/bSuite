/*
 * bIllust
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * draw.c - text (font files, glyph outlines, layout) and painting (antialiasing, gradients, blending, effects).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "il.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <dirent.h>
#endif
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

typedef struct Face Face;
typedef struct {
  Face *face;
  int glyph;
  uint8_t sb, si;
  float adv;
} GRef;      /* sb, si: bold and italic have to be made up */
static int is_cjk(uint32_t c) {
  return (c >= 0x2E80 && c < 0xA4D0) || (c >= 0xAC00 && c < 0xD7B0) || (c >= 0xF900 && c < 0xFB00) || (c >= 0xFE30 && c < 0xFE50) || (c >= 0xFF00 && c < 0xFFF0) || (c >= 0x20000 && c < 0x32000);
}
static char **g_name;
static int g_nname;
static int str_id(const char *s) {
  int i;
  for (i = 0; i < g_nname; i++) if (!strcmp(g_name[i], s)) return i;
  g_name = xrealloc(g_name, sizeof *g_name * (size_t)(g_nname + 1));
  g_name[g_nname] = xstrdup(s);
  return g_nname++;
}
static const char *str_get(int i) {
  return g_name[i];
}

/* ── font files ────────────────────────────────────────────────────── */
struct Face {
  stbtt_fontinfo f;
  int id, ok, idx;
  float em, asc, height;
  char *key;
};
unsigned char *(*font_resource)(const char *, size_t *);
unsigned char *(*font_role)(int, size_t *);

/* Candidates by file name, best first; "name#n" picks a face of a collection. */
#define SANS_R "Arial.ttf|LiberationSans-Regular.ttf|Arimo-Regular.ttf|DejaVuSans.ttf|NotoSans-Regular.ttf|Roboto-Regular.ttf|Inter-Regular.ttf"
#define SANS_B "Arial Bold.ttf|arialbd.ttf|LiberationSans-Bold.ttf|Arimo-Bold.ttf|DejaVuSans-Bold.ttf|NotoSans-Bold.ttf|Roboto-Bold.ttf"
#define SANS_I "Arial Italic.ttf|ariali.ttf|LiberationSans-Italic.ttf|DejaVuSans-Oblique.ttf|Roboto-Italic.ttf"
#define SANS_BI "Arial Bold Italic.ttf|arialbi.ttf|LiberationSans-BoldItalic.ttf|DejaVuSans-BoldOblique.ttf|Roboto-BoldItalic.ttf"
#define SERIF_R "Times New Roman.ttf|times.ttf|LiberationSerif-Regular.ttf|Tinos-Regular.ttf|DejaVuSerif.ttf|NotoSerif-Regular.ttf|BIZUDPMincho-Regular.ttf"
#define SERIF_B "Times New Roman Bold.ttf|timesbd.ttf|LiberationSerif-Bold.ttf|DejaVuSerif-Bold.ttf|NotoSerif-Bold.ttf"
#define SERIF_I "Times New Roman Italic.ttf|timesi.ttf|LiberationSerif-Italic.ttf|DejaVuSerif-Italic.ttf|NotoSerif-Italic.ttf"
#define SERIF_BI "Times New Roman Bold Italic.ttf|timesbi.ttf|LiberationSerif-BoldItalic.ttf|DejaVuSerif-BoldItalic.ttf|NotoSerif-BoldItalic.ttf"
#define MONO_R "Courier New.ttf|cour.ttf|LiberationMono-Regular.ttf|DejaVuSansMono.ttf|DroidSansMono.ttf|FiraCode-Regular.ttf|CJK-Regular.ttf"
#define MONO_B "Courier New Bold.ttf|courbd.ttf|LiberationMono-Bold.ttf|DejaVuSansMono-Bold.ttf|FiraCode-Bold.ttf"
#define MONO_I "Courier New Italic.ttf|couri.ttf|LiberationMono-Italic.ttf|DejaVuSansMono-Oblique.ttf"
#define MONO_BI "Courier New Bold Italic.ttf|courbi.ttf|LiberationMono-BoldItalic.ttf|DejaVuSansMono-BoldOblique.ttf"
#define GOTHIC_R "ヒラギノ角ゴシック W3.ttc|YuGothM.ttc|YuGothR.ttc|meiryo.ttc|msgothic.ttc|NotoSansCJK-Regular.ttc|NotoSansCJKjp-Regular.otf|NotoSansJP-Regular.ttf|NotoSansJP-Regular.otf|ipaexg.ttf|ipagp.ttf|TakaoPGothic.ttf|VL-PGothic-Regular.ttf|DroidSansFallbackFull.ttf|DroidSansFallback.ttf|CJK-Regular.ttf"
#define GOTHIC_B "ヒラギノ角ゴシック W6.ttc|YuGothB.ttc|meiryob.ttc|NotoSansCJK-Bold.ttc|NotoSansCJKjp-Bold.otf|NotoSansJP-Bold.ttf"
#define MINCHO_R "ヒラギノ明朝 ProN.ttc|yumin.ttf|msmincho.ttc|NotoSerifCJK-Regular.ttc|NotoSerifCJKjp-Regular.otf|NotoSerifJP-Regular.ttf|NotoSerifJP-Regular.otf|ipaexm.ttf|ipamp.ttf|TakaoPMincho.ttf|BIZUDPMincho-Regular.ttf"
#define MINCHO_B "ヒラギノ明朝 ProN.ttc#2|yumindb.ttf|NotoSerifCJK-Bold.ttc|NotoSerifCJKjp-Bold.otf|NotoSerifJP-Bold.ttf"
enum { G_SANS, G_SERIF, G_MONO, G_GOTHIC, G_MINCHO, G_SYMBOL, G_COUNT };
static const char *const generic[G_COUNT][4] = { {SANS_R, SANS_B, SANS_I, SANS_BI}, {SERIF_R, SERIF_B, SERIF_I, SERIF_BI}, {MONO_R, MONO_B, MONO_I, MONO_BI},
  {GOTHIC_R, GOTHIC_B, "", ""}, {MINCHO_R, MINCHO_B, "", ""}, {"Arial Unicode.ttf|seguisym.ttf|Apple Symbols.ttf|DejaVuSans.ttf|NotoSansSymbols2-Regular.ttf|NotoSansSymbols-Regular-Subsetted.ttf", "", "", ""}
};
static const struct {
  const char *name;
  int g;
  const char *f[4];
} FONTS[] = {
  {"游明朝|Yu Mincho|YuMincho", G_MINCHO, {"yumin.ttf|YuMincho.ttc", "yumindb.ttf", "", ""}},
  {"游ゴシック|Yu Gothic|YuGothic|游ゴシック Light", G_GOTHIC, {"YuGothM.ttc|YuGothR.ttc|YuGothic-Medium.otf", "YuGothB.ttc|YuGothic-Bold.otf", "", ""}},
  {"ＭＳ 明朝|MS Mincho|ＭＳ Ｐ明朝|MS PMincho", G_MINCHO, {"msmincho.ttc", "", "", ""}},
  {"ＭＳ ゴシック|MS Gothic|ＭＳ Ｐゴシック|MS PGothic", G_GOTHIC, {"msgothic.ttc", "", "", ""}},
  {"メイリオ|Meiryo|Meiryo UI", G_GOTHIC, {"meiryo.ttc", "meiryob.ttc", "", ""}},
  {"Arial|Helvetica", G_SANS, {SANS_R, SANS_B, SANS_I, SANS_BI}},
  {"Calibri", G_SANS, {"calibri.ttf|Carlito-Regular.ttf", "calibrib.ttf|Carlito-Bold.ttf", "calibrii.ttf|Carlito-Italic.ttf", "calibriz.ttf|Carlito-BoldItalic.ttf"}},
  {"Verdana", G_SANS, {"Verdana.ttf", "Verdana Bold.ttf|verdanab.ttf", "Verdana Italic.ttf|verdanai.ttf", "Verdana Bold Italic.ttf|verdanaz.ttf"}},
  {"Times New Roman|Times", G_SERIF, {SERIF_R, SERIF_B, SERIF_I, SERIF_BI}},
  {"Georgia", G_SERIF, {"Georgia.ttf", "Georgia Bold.ttf|georgiab.ttf", "Georgia Italic.ttf|georgiai.ttf", "Georgia Bold Italic.ttf|georgiaz.ttf"}},
  {"Courier New|Courier", G_MONO, {MONO_R, MONO_B, MONO_I, MONO_BI}},
  {"ヒラギノ角ゴシック|Hiragino Sans|HiraginoSans-W3|Hiragino Kaku Gothic ProN|ヒラギノ角ゴ ProN|sans-serif|ゴシック体", G_GOTHIC, {GOTHIC_R, GOTHIC_B, "", ""}},
  {"ヒラギノ明朝|ヒラギノ明朝 ProN|Hiragino Mincho ProN|serif|明朝体", G_MINCHO, {MINCHO_R, MINCHO_B, "", ""}},
  {"ヒラギノ角ゴシック W9|HiraginoSans-W9", G_GOTHIC, {"ヒラギノ角ゴシック W9.ttc|ヒラギノ角ゴシック W8.ttc|" GOTHIC_B, "", "", ""}},
  {"ヒラギノ丸ゴ|Hiragino Maru Gothic ProN|丸ゴシック", G_GOTHIC, {"ヒラギノ丸ゴ ProN W4.ttc|HGRSMP.TTF|" GOTHIC_R, "", "", ""}},
  {"Impact", G_SANS, {"Impact.ttf|impact.ttf|Anton-Regular.ttf|" SANS_B, "", "", ""}},
  {"Helvetica Neue", G_SANS, {"HelveticaNeue.ttc|" SANS_R, "HelveticaNeue.ttc#1|" SANS_B, "HelveticaNeue.ttc#2|" SANS_I, "HelveticaNeue.ttc#3|" SANS_BI}},
};
const char *const font_list[] = { "ゴシック体", "明朝体", "丸ゴシック", "ヒラギノ角ゴシック W9", "游ゴシック", "游明朝", "メイリオ", "Arial", "Helvetica Neue", "Avenir Next", "Futura", "Verdana", "Impact", "Times New Roman", "Georgia", "Didot", "Baskerville", "Courier New", "Menlo", "Chalkduster", "Brush Script", NULL };

static char **g_ff;
static int g_nff = -1;            /* every font file found below the font directories */
#ifndef _WIN32
static void scan(const char *dir, int depth) {
  DIR *h = opendir(dir);
  struct dirent *e;
  char p[1024];
  if (!h) return;
  while ((e = readdir(h)) && g_nff < 20000) {
    const char *x = strrchr(e->d_name, '.');
    if (e->d_name[0] == '.') continue;
    if (snprintf(p, sizeof p, "%s/%s", dir, e->d_name) >= (int)sizeof p) continue;
    if (x && (!strcmp(x, ".ttf") || !strcmp(x, ".ttc") || !strcmp(x, ".otf") || !strcmp(x, ".TTF") || !strcmp(x, ".TTC"))) {
      if (g_nff % 256 == 0) g_ff = xrealloc(g_ff, sizeof *g_ff * (size_t)(g_nff + 256));
      g_ff[g_nff] = xrealloc(NULL, strlen(p) + 1);
      strcpy(g_ff[g_nff++], p);
    } else if (depth > 0) scan(p, depth - 1);
  }
  closedir(h);
}
#endif
static int same_name(const char *a, const char *b) {
  for (; *a && *b; a++, b++) {
    int x = *a | (*a >= 'A' && *a <= 'Z' ? 32 : 0), y = *b | (*b >= 'A' && *b <= 'Z' ? 32 : 0);
    if (x != y) return 0;
  }
  return *a == *b;
}
static unsigned char *load_named(const char *name, size_t *n) {
  char p[1024];
  unsigned char *d;
#ifdef _WIN32
  const char *w = getenv("WINDIR"), *l = getenv("LOCALAPPDATA");
  snprintf(p, sizeof p, "%s\\Fonts\\%s", w ? w : "C:\\Windows", name);
  if ((d = file_read(p, n))) return d;
  if (l) {
    snprintf(p, sizeof p, "%s\\Microsoft\\Windows\\Fonts\\%s", l, name);
    if ((d = file_read(p, n))) return d;
  }
#else
  static const char *const dirs[] = { "/System/Library/Fonts", "/System/Library/Fonts/Supplemental", "/Library/Fonts", "/system/fonts", NULL };
  int i;
  for (i = 0; dirs[i]; i++) {
    snprintf(p, sizeof p, "%s/%s", dirs[i], name);
    if ((d = file_read(p, n))) return d;
  }
  if (g_nff < 0) {
    const char *home = getenv("HOME");
    g_nff = 0;
    scan("/usr/share/fonts", 6);
    scan("/usr/local/share/fonts", 6);
    if (home) {
      snprintf(p, sizeof p, "%s/.local/share/fonts", home);
      scan(p, 4);
      snprintf(p, sizeof p, "%s/.fonts", home);
      scan(p, 4);
      snprintf(p, sizeof p, "%s/Library/Fonts", home);
      scan(p, 2);
    }
  }
  for (i = 0; i < g_nff; i++) {
    const char *b = strrchr(g_ff[i], '/');
    if (same_name(b + 1, name) && (d = file_read(g_ff[i], n))) return d;
  }
#endif
  if (font_resource) {
    snprintf(p, sizeof p, "fonts/%s", name);
    if ((d = font_resource(p, n))) return d;
  }
  return NULL;
}

static Face **g_face;
static int g_nface;
static Face *face_from(const char *key, unsigned char *data, int index) {
  Face *f = xalloc(sizeof *f);
  int a, d, g, off;
  f->key = xrealloc(NULL, strlen(key) + 1);
  strcpy(f->key, key);
  f->id = g_nface;
  f->idx = index;
  if (data) {
    off = stbtt_GetFontOffsetForIndex(data, index);
    if (off < 0) off = stbtt_GetFontOffsetForIndex(data, 0);
    if (off >= 0 && stbtt_InitFont(&f->f, data, off)) {
      f->ok = 1;
      f->em = stbtt_ScaleForMappingEmToPixels(&f->f, 1);
      stbtt_GetFontVMetrics(&f->f, &a, &d, &g);
      /* Fonts disagree wildly about line gaps; keep the pitch in the range printed text uses. */
      float h = (float)(a - d + g) * f->em, box = (float)(a - d) * f->em;
      h = h < 1.17f ? 1.17f : h > 1.42f ? 1.42f : h;
      f->height = h;
      f->asc = (float)a * f->em + (h - box) / 2;
    } else free(data);
  }
  g_face = xrealloc(g_face, sizeof *g_face * (size_t)(g_nface + 1));
  return g_face[g_nface++] = f;
}
static Face *face_named(const char *spec) {
  char key[256], *h;
  int i, idx = 0;
  size_t n;
  snprintf(key, sizeof key, "%s", spec);
  for (i = 0; i < g_nface; i++) if (!strcmp(g_face[i]->key, key)) return g_face[i];
  if ((h = strrchr(key, '#'))) {
    idx = atoi(h + 1);
    *h = 0;
  }
  unsigned char *d = load_named(key, &n);
  if (h) *h = '#';
  return face_from(key, d, idx);
}
static Face *face_first(const char *list) {
  char one[256];
  const char *e;
  for (; *list; list = *e ? e + 1 : e) {
    size_t n;
    if (!(e = strchr(list, '|'))) e = list + strlen(list);
    n = (size_t)(e - list);
    if (n >= sizeof one) continue;
    memcpy(one, list, n);
    one[n] = 0;
    Face *f = face_named(one);
    if (f->ok) return f;
  }
  return NULL;
}
static Face *face_role(int role) {
  char key[32];
  int i;
  size_t n = 0;
  snprintf(key, sizeof key, "role:%d", role);
  for (i = 0; i < g_nface; i++) if (!strcmp(g_face[i]->key, key)) return g_face[i]->ok ? g_face[i] : NULL;
  if (!font_role) return NULL;
  Face *f = face_from(key, font_role(role, &n), 0);
  return f->ok ? f : NULL;
}

/* ── font families ─────────────────────────────────────────────────── */
typedef struct {
  Face *f;
  uint8_t sb, si;
} Slot;
typedef struct {
  uint32_t cp;
  GRef g;
} GHash;
typedef struct {
  int font, b, i, n;
  Slot s[8];
  GHash *h;
  int hc, hn;
} Fam;
static Fam **g_fam;
static int g_nfam;

static int in_list(const char *list, const char *name) {
  size_t n = strlen(name), k;
  for (;; list += k + 1) {
    const char *e = strchr(list, '|');
    k = e ? (size_t)(e - list) : strlen(list);
    if (k == n && !strncmp(list, name, n)) return 1;
    if (!e) return 0;
  }
}
static int guess(const char *s) {
  static const char *const serif[] = { "明朝", "Mincho", "Serif", "Times", "Georgia", "Cambria", "Century", "Garamond", "Roman", "Palatino", "Book", "教科書", NULL };
  static const char *const mono[] = { "Courier", "Consol", "Mono", "Menlo", "Code", "Monaco", NULL };
  static const char *const jp[] = { "ゴシック", "Gothic", "メイリオ", "Meiryo", "角ゴ", "Sans CJK", "Sans JP", "BIZ", NULL };
  int i, g = G_SANS;
  for (i = 0; jp[i]; i++) if (strstr(s, jp[i])) g = G_GOTHIC;
  for (i = 0; mono[i]; i++) if (strstr(s, mono[i])) g = G_MONO;
  for (i = 0; serif[i]; i++) if (strstr(s, serif[i]) && !strstr(s, "Sans")) g = (unsigned char)s[0] >= 0x80 || strstr(s, "Mincho") ? G_MINCHO : G_SERIF;
  return g;
}

static void slot(Fam *m, Face *f, int b, int i) {
  int k;
  if (!f || m->n >= 8) return;
  for (k = 0; k < m->n; k++) if (m->s[k].f == f) return;
  m->s[m->n].f = f;
  m->s[m->n].sb = (uint8_t)b;
  m->s[m->n].si = (uint8_t)i;
  m->n++;
}
static void slot_styles(Fam *m, const char *const f[4], int b, int i) {
  Face *x;
  if (b && i && (x = face_first(f[3]))) {
    slot(m, x, 0, 0);
    return;
  }
  if (b && (x = face_first(f[1]))) {
    slot(m, x, 0, i);
    return;
  }
  if (i && (x = face_first(f[2]))) {
    slot(m, x, b, 0);
    return;
  }
  slot(m, face_first(f[0]), b, i);
}
static Fam *family(int font, int b, int i) {
  static Fam *last;
  int k, g = -1;
  const char *name = str_get(font);
  if (last && last->font == font && last->b == b && last->i == i) return last;
  for (k = 0; k < g_nfam; k++) if (g_fam[k]->font == font && g_fam[k]->b == b && g_fam[k]->i == i) return last = g_fam[k];
  Fam *m = xalloc(sizeof *m);
  m->font = font;
  m->b = b;
  m->i = i;
  g_fam = xrealloc(g_fam, sizeof *g_fam * (size_t)(g_nfam + 1));
  g_fam[g_nfam++] = m;
  for (k = 0; k < (int)(sizeof FONTS / sizeof *FONTS); k++) if (in_list(FONTS[k].name, name)) {
      g = FONTS[k].g;
      slot_styles(m, FONTS[k].f, b, i);
      break;
    }
  if (g < 0) {                                       /* some other installed font: try its name as the file name */
    char f[4][200];
    const char *q[4];
    static const char *const suf[4] = { "", " Bold", " Italic", " Bold Italic" };
    g = guess(name);
    for (k = 0; k < 4; k++) {
      snprintf(f[k], sizeof f[k], "%.60s%s.ttf|%.60s%s.otf|%.60s%s.ttc", name, suf[k], name, suf[k], name, suf[k]);
      q[k] = f[k];
    }
    if (*name && !strpbrk(name, "/\\|#")) slot_styles(m, q, b, i);
  }
  slot_styles(m, generic[g], b, i);
  if (g == G_SANS || g == G_MONO) slot_styles(m, generic[G_GOTHIC], b, i);
  if (g == G_SERIF) slot_styles(m, generic[G_MINCHO], b, i);
  if (g == G_MINCHO || g == G_SERIF) slot_styles(m, generic[G_GOTHIC], b, i);
  if (m->n < 2 || g >= G_GOTHIC) slot_styles(m, generic[G_SANS], b, i);
  slot(m, face_role(2), b, i);                       /* LUNA_FONT_CJK, then the regular UI face */
  slot(m, face_first(generic[G_SYMBOL][0]), 0, i);
  if (!m->n) slot(m, face_role(0), b, i);
  if (!m->n) slot(m, face_first("Inter-Regular.ttf|FiraCode-Regular.ttf"), b, i);
  return last = m;
}
static GRef font_glyph(int font, int b, int i, uint32_t cp) {
  Fam *m = family(font, b, i);
  uint32_t h;
  int k, g = 0, adv, lsb;
  GRef r;
  if (cp == 0xA0 || cp == 0x2007 || cp == 0x202F) cp = ' ';
  if (cp == 0x2011) cp = '-';
  if (m->hn * 2 >= m->hc) {
    GHash *o = m->h;
    int oc = m->hc;
    m->hc = oc ? oc * 2 : 512;
    m->h = xalloc(sizeof *m->h * (size_t)m->hc);
    for (k = 0; k < oc; k++) if (o[k].cp) {
        for (h = o[k].cp * 2654435761u & (uint32_t)(m->hc - 1); m->h[h].cp; h = (h + 1) & (uint32_t)(m->hc - 1)) {} m->h[h] = o[k];
      }
    free(o);
  }
  for (h = cp * 2654435761u & (uint32_t)(m->hc - 1); m->h[h].cp; h = (h + 1) & (uint32_t)(m->hc - 1)) if (m->h[h].cp == cp) return m->h[h].g;
  memset(&r, 0, sizeof r);
  for (k = 0; k < m->n; k++) if ((g = stbtt_FindGlyphIndex(&m->s[k].f->f, (int)cp))) break;
  if (k == m->n && (cp == 0x2610 || cp == 0x2611)) for (h = cp == 0x2610 ? 0x25A1 : 0x25A0, k = 0; k < m->n; k++) if ((g = stbtt_FindGlyphIndex(&m->s[k].f->f, (int)h))) break;   /* check boxes: an empty and a filled square */
  if (k == m->n) k = 0;
  if (m->n) {
    r.face = m->s[k].f;
    r.glyph = g;
    r.sb = m->s[k].sb;
    r.si = m->s[k].si;
    stbtt_GetGlyphHMetrics(&r.face->f, g, &adv, &lsb);
    r.adv = (float)adv * r.face->em;
  } else r.adv = is_cjk(cp) ? 1.f : .5f;
  if (cp) {
    for (h = cp * 2654435761u & (uint32_t)(m->hc - 1); m->h[h].cp; h = (h + 1) & (uint32_t)(m->hc - 1)) {} m->h[h].cp = cp;
    m->h[h].g = r;
    m->hn++;
  }
  return r;
}
/* ── breaking lines, with the Japanese rules ───────────────────────── */
static int in_set(uint32_t c, const uint16_t *s) {
  for (; *s; s++) if (*s == c) return 1;
  return 0;
}
static int no_start(uint32_t c) {                      /* gyoto kinsoku */
  static const uint16_t s[] = { 0x3001, 0x3002, 0xFF0C, 0xFF0E, 0x30FB, 0xFF1A, 0xFF1B, 0xFF1F, 0xFF01, 0x309B, 0x309C, 0x30FD, 0x30FE, 0x309D, 0x309E, 0x3005, 0x30FC, 0x2019, 0x201D,
                                0xFF09, 0x3015, 0xFF3D, 0xFF5D, 0x3009, 0x300B, 0x300D, 0x300F, 0x3011, 0x2026, 0x2025, 0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087, 0x308E,
                                0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7, 0x30EE, 0x30F5, 0x30F6, 0x301C, 0xFF5E, 0xFF05, ',', '.', ':', ';', '?', '!', ')', ']', '}', '%', 0
                              };
  return in_set(c, s);
}
static int no_end(uint32_t c) {                        /* gyomatsu kinsoku */
  static const uint16_t s[] = { 0x2018, 0x201C, 0xFF08, 0x3014, 0xFF3B, 0xFF5B, 0x3008, 0x300A, 0x300C, 0x300E, 0x3010, 0xFFE5, 0xFF04, '(', '[', '{', 0 };
  return in_set(c, s);
}
static int is_space(uint32_t c) {
  return c == ' ' || c == 0x3000;
}
static int can_break(uint32_t a, uint32_t b) {
  if (is_space(b)) return 0;
  if (is_space(a) || a == '\t') return 1;
  if (a == 0xA0 || b == 0xA0) return 0;
  if (no_start(b) || no_end(a)) return 0;
  if (is_cjk(a) || is_cjk(b)) return b != 0xFFFC;
  return a == '-' || a == 0x2014 || a == 0x2013 || a == '/';
}

/* ── layout ────────────────────────────────────────────────────────── */
static int g_ref(const Text *t, uint32_t cp, GRef *g) {
  *g = font_glyph(str_id(t->font), t->bold, t->italic, cp);
  return g->face != NULL;
}
int font_have(const char *name) {                       /* is there a file for it, or only a stand-in? */
  int k;
  char f[200];
  for (k = 0; k < COUNT(FONTS); k++) if (in_list(FONTS[k].name, name)) return FONTS[k].g >= G_GOTHIC || face_first(FONTS[k].f[0]) != NULL;
  snprintf(f, sizeof f, "%.60s.ttf|%.60s.ttc|%.60s.otf", name, name, name);
  return face_first(f) != NULL;
}
static double kern(const GRef *a, const GRef *b) {
  return a->face && a->face == b->face && a->face->ok ? stbtt_GetGlyphKernAdvance(&a->face->f, a->glyph, b->glyph) * a->face->em : 0;
}
double text_ascent(const Text *t) {
  return t->size * .88;
}
static double pitch(const Text *t) {
  return t->lead > 0 ? t->lead : t->size * (t->vert ? 1.6 : 1.3);
}
double text_run(const Text *t, const char *s) {
  GRef g, l;
  double w = 0;
  int c;
  memset(&l, 0, sizeof l);
  while ((c = u8_get(&s))) {
    g_ref(t, (uint32_t)c, &g);
    w += (g.adv + kern(&l, &g)) * t->size + t->track * t->size / 1000;
    l = g;
  }
  return w;
}
static int v_turn(uint32_t c) {                         /* lies on its side in vertical text */
  static const uint16_t s[] = { 0x30FC, 0x301C, 0xFF5E, 0x2026, 0x2025, 0x2014, 0x2015, 0xFF08, 0xFF09, 0x300C, 0x300D, 0x300E, 0x300F, 0x3010, 0x3011, 0x3008, 0x3009, 0x300A, 0x300B, 0x3014, 0x3015, 0xFF3B, 0xFF3D, 0xFF5B, 0xFF5D, 0xFF1D, 0xFF0D, 0xFF1A, 0xFF1B, 0 };
  return in_set(c, s) || !is_cjk(c);
}
static int v_shift(uint32_t c) {
  return c == 0x3001 || c == 0x3002 || c == 0xFF0C || c == 0xFF0E ? 2 : (c >= 0x3041 && c <= 0x30FF && in_set(c, (const uint16_t[]) {
    0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087, 0x308E, 0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7, 0x30EE, 0
  }));
}
TLay text_layout(const Text *t, const Path *on) {
  TLay o = {0};
  const char *s = t->s ? t->s : "";
  int n = 0, i, a, cap = (int)strlen(s) + 1, line = 0;
  double lim, along, tr = t->track * t->size / 1000;
  GRef g, l;
  o.g = xalloc(sizeof(TGlyph) * (size_t)cap);
  memset(&l, 0, sizeof l);
  for (;;) {
    const char *b = s;
    uint32_t c = (uint32_t)u8_get(&s);
    TGlyph *q = &o.g[n];
    q->at = (int)(b - (t->s ? t->s : b));
    q->cp = c;
    n++;
    if (!c) break;
    if (c == '\n') {
      memset(&l, 0, sizeof l);
      continue;
    }
    g_ref(t, c, &g);
    if (!t->vert && n > 1) o.g[n - 2].adv += kern(&l, &g) * t->size;
    q->adv = (t->vert && !v_turn(c) ? 1 : g.adv) * t->size + tr;
    l = g;
  }
  o.n = n;
  lim = t->mode == TX_AREA ? (t->vert ? t->h : t->w) : 1e30;
  if (t->mode == TX_PATH) {
    double len = path_length(on), x = 0, w = 0;
    for (i = 0; i < n; i++) w += o.g[i].adv;
    x = t->start * len;
    if (t->align == 1) x = t->start > 0 ? x - w / 2 : (len - w) / 2;
    else if (t->align == 2) x = len - w;
    if (on->n && on->s[0].closed && x < 0) x += len;
    for (i = 0; i < n; i++) {
      Pt p = {0, 0}, d = {1, 0};
      double m = x + o.g[i].adv / 2;
      if (on->n && on->s[0].closed && m > len) m -= len;
      if (!path_point(on, m, &p, &d)) {
        if (i < n - 1) o.over = 1;
        path_point(on, len * .999999, &p, &d);
        if (i < n - 1) o.g[i].cp = ' ';
      }
      p = sub(p, mul(d, o.g[i].adv / 2));
      o.g[i].x = p.x;
      o.g[i].y = p.y;
      o.g[i].ang = atan2(d.y, d.x);
      x += o.g[i].adv;
    }
    o.lines = 1;
    return o;
  }
  for (a = 0; a < n; line++) {                            /* a line at a time */
    double w = 0, x = 0, gap = 0, across;
    int e = a, brk = -1, vis, k, last;
    while (e < n && o.g[e].cp && o.g[e].cp != '\n') {
      if (w + o.g[e].adv - tr > lim + 1e-6 && e > a && !is_space(o.g[e].cp)) {
        if (brk > a) e = brk;
        break;
      }
      w += o.g[e].adv;
      e++;
      if (o.g[e].cp && can_break(o.g[e - 1].cp, o.g[e].cp)) brk = e;
    }
    last = o.g[e].cp == 0 || o.g[e].cp == '\n';
    if (last) e++;
    for (vis = MIN(e, n) - (last ? 1 : 0); vis > a && is_space(o.g[vis - 1].cp) && !last; vis--) {}
    for (w = 0, k = a; k < vis; k++) w += o.g[k].adv;
    if (vis > a) w -= tr;
    along = t->mode == TX_AREA ? lim : 0;
    if (t->align == 1) x = (along - w) / 2;
    else if (t->align == 2) x = along - w;
    else if (t->align == 3 && !last && vis - a > 1) gap = (lim - w) / (vis - a - 1);
    across = line * pitch(t);
    if (t->mode == TX_AREA && across + t->size > (t->vert ? t->w : t->h) + 1e-6 && vis > a) o.over = 1;
    for (k = a; k < e && k < n; k++) {
      TGlyph *q = &o.g[k];
      q->line = line;
      if (t->mode == TX_AREA && across + t->size > (t->vert ? t->w : t->h) + 1e-6) q->cp = q->cp ? ' ' : 0;
      if (t->vert) {
        double cx = t->mode == TX_AREA ? t->w - t->size / 2 - across : -across;
        q->y = x;
        q->x = cx;
        q->ang = 0;
      } else {
        q->x = x;
        q->y = t->mode == TX_AREA ? text_ascent(t) + across : across;
      }
      x += q->adv + (k < vis ? gap : 0);
    }
    if (e >= n) {
      line++;
      break;
    }
    a = e;
  }
  o.lines = line;
  return o;
}
static void glyph_path(Path *p, const GRef *g, Mat m) {
  stbtt_vertex *v = NULL;
  int n, i;
  double s;
  Sub *q = NULL;
  Pt at = {0, 0};
  if (!g->face || !g->face->ok) return;
  n = stbtt_GetGlyphShape(&g->face->f, g->glyph, &v);
  s = g->face->em;
  m = mat_mul(m, (Mat) {
    s, 0, g->si ? .21 * s : 0, -s, 0, 0
  });
  for (i = 0; i < n; i++) {
    Pt e = mat_pt(m, pt(v[i].x, v[i].y)), c = mat_pt(m, pt(v[i].cx, v[i].cy)), d = mat_pt(m, pt(v[i].cx1, v[i].cy1));
    if (v[i].type == STBTT_vmove) {
      q = path_sub(p, 1);
      sub_add(q, e, e, e, 0);
    }
    else if (q) {
      Pt h1 = at, h2 = e;
      if (v[i].type == STBTT_vcurve) {
        h1 = lerp(at, c, 2. / 3);
        h2 = lerp(e, c, 2. / 3);
      }
      else if (v[i].type == STBTT_vcubic) {
        h1 = c;
        h2 = d;
      }
      q->a[q->n - 1].o = h1;
      if (dist(e, q->a[0].p) < 1e-9 * (1 + fabs(e.x) + fabs(e.y)) && q->n > 1) q->a[0].i = h2;
      else sub_add(q, e, h2, e, 0);
    }
    at = e;
  }
  stbtt_FreeShape(&g->face->f, v);
}
Path text_outline(const Text *t, const Path *on) {
  Path o = {0};
  TLay l = text_layout(t, on);
  int i, j, first;
  for (i = 0; i < l.n; i++) {
    const TGlyph *q = &l.g[i];
    GRef g;
    Mat m;
    if (q->cp <= 32 || q->cp == 0x3000 || !g_ref(t, q->cp, &g)) continue;
    if (t->vert && t->mode != TX_PATH) {
      if (v_turn(q->cp)) m = mat_mul(mat_move(q->x - t->size * .36, q->y), mat_rot(90, pt(0, 0)));
      else {
        double k = v_shift(q->cp);
        m = mat_move(q->x - t->size / 2 + (k == 2 ? .6 : k == 1 ? .1 : 0) * t->size, q->y + text_ascent(t) - (k == 2 ? .6 : k == 1 ? .1 : 0) * t->size);
      }
    } else m = mat_mul(mat_move(q->x, q->y), mat_rot(q->ang * 180 / PI, pt(0, 0)));
    m = mat_mul(m, mat_scale(t->size, t->size, pt(0, 0)));
    first = o.n;
    glyph_path(&o, &g, m);
    if (g.sb && o.n > first) {                          /* made-up bold: grow the outline */
      Path one = { o.s + first, o.n - first }, grown, st;
      Poly f = {0}, r = {0};
      Pen pen = { t->size * .035, 4, {0}, 0, CAP_BUTT, JOIN_MITER, 0, 0 };
      path_flatten(&one, MAT_ID, t->size * .002, &f);
      stroke_poly(&f, &pen, t->size * .01, &r);
      st = poly_path(&r);
      grown = path_dup(&one);
      for (j = first; j < o.n; j++) free(o.s[j].a);
      o.n = first;
      path_join(&o, &grown);
      if (path_area(&grown) < 0) for (j = 0; j < st.n; j++) sub_reverse(&st.s[j]);
      path_join(&o, &st);
      path_free(&grown);
      path_free(&st);
      poly_free(&f);
      poly_free(&r);
    }
  }
  free(l.g);
  if (t->mode != TX_PATH) path_xform(&o, t->m);
  return o;
}
int text_caret(const Text *t, const Path *on, int at, Pt *top, Pt *bot) {
  TLay l = text_layout(t, on);
  int i, ln;
  const TGlyph *q;
  Pt a, b;
  for (i = 0; i < l.n - 1 && l.g[i].at < at; i++) {}
  q = &l.g[i];
  ln = q->line;
  if (t->mode == TX_PATH) {
    Pt u = pt(sin(q->ang), -cos(q->ang));
    if (i && i == l.n - 1) {
      const TGlyph *e = &l.g[i - 1];
      q = e;
      a = add(pt(e->x, e->y), mul(pt(cos(e->ang), sin(e->ang)), e->adv));
      u = pt(sin(e->ang), -cos(e->ang));
    }
    else a = pt(q->x, q->y);
    *top = add(a, mul(u, t->size * .88));
    *bot = sub(a, mul(u, t->size * .15));
    free(l.g);
    return ln;
  }
  if (t->vert) {
    a = pt(q->x + t->size / 2, q->y);
    b = pt(q->x - t->size / 2, q->y);
  }
  else {
    a = pt(q->x, q->y - t->size * .88);
    b = pt(q->x, q->y + t->size * .16);
  }
  *top = mat_pt(t->m, a);
  *bot = mat_pt(t->m, b);
  free(l.g);
  return ln;
}
int text_hit(const Text *t, const Path *on, Pt p) {
  TLay l = text_layout(t, on);
  int i, best = 0;
  double bd = 1e300;
  if (t->mode != TX_PATH) p = mat_pt(mat_inv(t->m), p);
  for (i = 0; i < l.n; i++) {
    const TGlyph *q = &l.g[i];
    double u, v, d;
    if (t->mode == TX_PATH) d = dist(p, pt(q->x, q->y));
    else {
      u = t->vert ? p.y - q->y : p.x - q->x;
      v = t->vert ? fabs(p.x - q->x) : fabs(p.y - (q->y - t->size * .36));
      d = v * 1000 + fabs(u);
    }
    if (d < bd) {
      bd = d;
      best = q->at;
    }
  }
  free(l.g);
  return best;
}

Surf surf_new(int x, int y, int w, int h) {
  Surf s = { x, y, MAX(w, 0), MAX(h, 0), NULL };
  s.px = xalloc((size_t)s.w * (size_t)s.h * 4);
  return s;
}
void surf_free(Surf *s) {
  free(s->px);
  s->px = NULL;
}

/* ── coverage ──────────────────────────────────────────────────────────
 * Sixteen lines per pixel, each with exact ends: spans add their share to cov, and full pixels
 * between the ends go through a difference array, so long spans cost nothing. */
typedef struct {
  double x, dx;
  int s0, s1, dir;
} Edge;
typedef void (*RowFn)(void *ud, int y, int x0, int x1, const float *cov);
static int edge_cmp(const void *a, const void *b) {
  const Edge *x = a, *y = b;
  return x->s0 - y->s0;
}
static void fill_rows(const Poly *f, int eo, int X, int Y, int W, int H, RowFn row, void *ud) {
  Edge *e, **act;
  int n = 0, i, a = 0, k, na = 0, next = 0, y, N = f->n < 6000 ? 16 : 8, lo, hi;
  float *cov, *dif;
  double wt = 1. / N;
  float *c;
  if (W <= 0 || H <= 0 || !f->n) return;
  e = xalloc(sizeof(Edge) * (size_t)f->n);
  for (i = 0; i < f->ns; a = f->end[i++]) {
    Rc in = RC_NONE;
    for (k = a; k < f->end[i]; k++) rc_pt(&in, f->p[k]);
    if (in.x1 < X || in.x0 > X + W || in.y1 < Y || in.y0 > Y + H) continue;     /* closed and beside the view: winds round nothing in it */
    for (k = a; k < f->end[i]; k++) {
      Pt p = f->p[k], q = f->p[k + 1 < f->end[i] ? k + 1 : a];
      int dir = 1;
      Edge *g;
      double s0, s1;
      if (p.y > q.y) {
        Pt t = p;
        p = q;
        q = t;
        dir = -1;
      }
      s0 = ceil((p.y - Y) * N - .5);
      s1 = ceil((q.y - Y) * N - .5);
      s0 = MAX(s0, 0);
      s1 = MIN(s1, (double)H * N);
      if (!(s0 < s1)) continue;
      g = &e[n++];
      g->s0 = (int)s0;
      g->s1 = (int)s1;
      g->dir = dir;
      g->dx = (q.x - p.x) / (q.y - p.y);
      g->x = p.x - X + ((g->s0 + .5) / N + Y - p.y) * g->dx;
      g->dx /= N;
    }
  }
  qsort(e, (size_t)n, sizeof *e, edge_cmp);
  act = xalloc(sizeof *act * (size_t)(n + 1));
  cov = xalloc(sizeof(float) * (size_t)(W + 2));
  dif = xalloc(sizeof(float) * (size_t)(W + 2));
  c = xalloc(sizeof(float) * (size_t)(W + 2));
  for (y = n ? e[0].s0 / N : H; y < H; y++) {
    lo = W;
    hi = 0;
    if (!na) {
      if (next >= n) break;
      if (e[next].s0 / N > y) {
        y = e[next].s0 / N - 1;
        continue;
      }
    }
    for (k = y * N; k < (y + 1) * N; k++) {
      int w = 0;
      double from = 0;
      for (i = 0, a = 0; i < na; i++) if (act[i]->s1 > k) act[a++] = act[i];
      na = a;
      while (next < n && e[next].s0 <= k) act[na++] = &e[next++];
      for (i = 1; i < na; i++) {
        Edge *t = act[i];
        for (a = i; a > 0 && act[a - 1]->x > t->x; a--) act[a] = act[a - 1];
        act[a] = t;
      }
      for (i = 0; i < na; i++) {
        int was = eo ? w & 1 : w != 0, now;
        w += act[i]->dir;
        now = eo ? w & 1 : w != 0;
        if (!was && now) from = act[i]->x;
        else if (was && !now) {
          double x0 = CLAMP(from, 0, W), x1 = CLAMP(act[i]->x, 0, W);
          int i0 = (int)x0, i1 = (int)x1;
          if (x1 > x0) {
            if (i0 == i1) cov[i0] += (float)((x1 - x0) * wt);
            else {
              cov[i0] += (float)((i0 + 1 - x0) * wt);
              cov[i1] += (float)((x1 - i1) * wt);
              dif[i0 + 1] += (float)wt;
              dif[i1] -= (float)wt;
            }
            lo = MIN(lo, i0);
            hi = MAX(hi, i1 + 1);
          }
        }
        act[i]->x += act[i]->dx;
      }
    }
    hi = MIN(hi, W);
    if (lo < hi) {
      float run = 0;
      for (i = lo; i < hi; i++) {
        run += dif[i];
        c[i] = MIN(run + cov[i], 1.f);
      }
      row(ud, Y + y, X + lo, X + hi, c + lo);
    }
    if (lo < W) {
      memset(cov + lo, 0, sizeof(float) * (size_t)(W + 2 - lo));
      memset(dif + lo, 0, sizeof(float) * (size_t)(W + 2 - lo));
    }
  }
  free(e);
  free(act);
  free(cov);
  free(dif);
  free(c);
}

/* ── what to put into the covered pixels ───────────────────────────── */
typedef struct {
  Surf *s;
  int kind;
  uint8_t c[4];
  uint8_t (*lut)[4];
  Mat inv;
  const uint8_t *img;
  int iw, ih;
  double a;
  const uint8_t *mask;
} Shade;      /* mask: as large as s */
static void put(uint8_t *d, const uint8_t *c, unsigned a) {  /* c premultiplied, a 0..255 */
  unsigned k;
  int i;
  if (!a) return;
  if (a == 255 && c[3] == 255) {
    memcpy(d, c, 4);
    return;
  }
  k = 255 * 255 - c[3] * a;
  for (i = 0; i < 4; i++) d[i] = (uint8_t)((c[i] * a * 255 + d[i] * k + 32512) / 65025);
}
static void shade_row(void *ud, int y, int x0, int x1, const float *cov) {
  const Shade *h = ud;
  Surf *s = h->s;
  uint8_t *d = s->px + ((size_t)(y - s->y) * (size_t)s->w + (size_t)(x0 - s->x)) * 4;
  const uint8_t *m = h->mask ? h->mask + (size_t)(y - s->y) * (size_t)s->w - s->x : NULL;
  int x;
  Pt p = mat_pt(h->inv, pt(x0 + .5, y + .5));
  for (x = x0; x < x1; x++, d += 4, p.x += h->inv.a, p.y += h->inv.b) {
    unsigned a = (unsigned)(cov[x - x0] * h->a * 255 + .5);
    if (m) a = (a * m[x] + 127) / 255;
    if (!a) continue;
    if (h->kind == PT_SOLID) put(d, h->c, a);
    else if (h->kind < 9) {
      double t = h->kind == PT_LINEAR ? p.x : sqrt(p.x * p.x + p.y * p.y);
      put(d, h->lut[(int)(CLAMP(t, 0, 1) * 1023 + .5)], a);
    }
    else {
      double u = CLAMP(p.x - .5, 0, h->iw - 1), v = CLAMP(p.y - .5, 0, h->ih - 1);
      int i = (int)u, j = (int)v, i2 = MIN(i + 1, h->iw - 1), j2 = MIN(j + 1, h->ih - 1), k;
      double fu = u - i, fv = v - j;
      uint8_t c[4];
      const uint8_t *q = h->img;
      size_t w = (size_t)h->iw;
      for (k = 0; k < 4; k++) c[k] = (uint8_t)((q[((size_t)j * w + (size_t)i) * 4 + (size_t)k] * (1 - fu) + q[((size_t)j * w + (size_t)i2) * 4 + (size_t)k] * fu) * (1 - fv) + (q[((size_t)j2 * w + (size_t)i) * 4 + (size_t)k] * (1 - fu) + q[((size_t)j2 * w + (size_t)i2) * 4 + (size_t)k] * fu) * fv + .5);
      put(d, c, a);
    }
  }
}
static void fill_poly(Surf *s, const Poly *f, int eo, const Paint *p, Mat view, double a, const uint8_t *mask) {
  Shade h;
  int i, k, x0, y0, x1, y1;
  Rc r = RC_NONE;
  if (p->kind == PT_NONE || a <= 0) return;
  memset(&h, 0, sizeof h);
  h.s = s;
  h.kind = p->kind;
  h.a = MIN(a, 1);
  h.inv = MAT_ID;
  h.mask = mask;
  if (p->kind == PT_SOLID) {
    h.c[0] = (uint8_t)(p->c >> 16);
    h.c[1] = (uint8_t)(p->c >> 8);
    h.c[2] = (uint8_t)p->c;
    h.c[3] = 255;
  }
  else {
    h.inv = mat_inv(mat_mul(view, p->m));
    h.lut = xalloc(1024 * 4);
    for (i = 0; i < 1024; i++) {
      double t = i / 1023., c[4];
      const Stop *q = p->s, *z = p->s;
      double u;
      for (k = 0; k < p->n; k++) {
        if (p->s[k].t <= t) q = &p->s[k];
      }
      z = q;
      if (p->n && t < p->s[0].t) q = z = p->s;
      else if (q + 1 < p->s + p->n) z = q + 1;
      u = z->t > q->t ? CLAMP((t - q->t) / (z->t - q->t), 0, 1) : 0;
      c[3] = q->a + (z->a - q->a) * u;
      for (k = 0; k < 3; k++) {
        double m = q->c >> (16 - k * 8) & 255, n = z->c >> (16 - k * 8) & 255;
        c[k] = m + (n - m) * u;
        h.lut[i][k] = (uint8_t)(c[k] * c[3] + .5);
      }
      h.lut[i][3] = (uint8_t)(c[3] * 255 + .5);
    }
  }
  for (i = 0; i < f->n; i++) rc_pt(&r, f->p[i]);
  x0 = (int)CLAMP(floor(r.x0), s->x, s->x + s->w);
  x1 = (int)CLAMP(ceil(r.x1), s->x, s->x + s->w);
  y0 = (int)CLAMP(floor(r.y0), s->y, s->y + s->h);
  y1 = (int)CLAMP(ceil(r.y1), s->y, s->y + s->h);
  fill_rows(f, eo, x0, y0, x1 - x0, y1 - y0, shade_row, &h);
  free(h.lut);
}
typedef struct {
  uint8_t *m;
  const Surf *s;
} MaskTo;
static void mask_row(void *ud, int y, int x0, int x1, const float *cov) {
  MaskTo *t = ud;
  uint8_t *m = t->m + (size_t)(y - t->s->y) * (size_t)t->s->w - t->s->x;
  int x;
  for (x = x0; x < x1; x++) m[x] = (uint8_t)(cov[x - x0] * 255 + .5f);
}
static uint8_t *mask_of(const Surf *s, const Path *p, int eo, Mat view) {
  MaskTo t = { xalloc((size_t)s->w * (size_t)s->h), s };
  Poly f = {0};
  path_flatten(p, view, .1, &f);
  fill_rows(&f, eo, s->x, s->y, s->w, s->h, mask_row, &t);
  poly_free(&f);
  return t.m;
}
void render_path(Surf *s, const Path *p, Mat view, uint32_t c, double a, int eo) {
  Poly f = {0};
  Paint q;
  paint_solid(&q, c);
  path_flatten(p, view, .1, &f);
  fill_poly(s, &f, eo, &q, view, a, NULL);
  poly_free(&f);
}

/* ── blending ──────────────────────────────────────────────────────── */
static float lum(const float *c) {
  return .3f * c[0] + .59f * c[1] + .11f * c[2];
}
static float sat(const float *c) {
  return fmaxf(c[0], fmaxf(c[1], c[2])) - fminf(c[0], fminf(c[1], c[2]));
}
static void set_lum(const float *c, float l, float *o) {
  float d = l - lum(c), n, x;
  int i;
  for (i = 0; i < 3; i++) o[i] = c[i] + d;
  n = fminf(o[0], fminf(o[1], o[2]));
  x = fmaxf(o[0], fmaxf(o[1], o[2]));
  if (n < 0) for (i = 0; i < 3; i++) o[i] = l + (o[i] - l) * l / (l - n);
  if (x > 1) for (i = 0; i < 3; i++) o[i] = l + (o[i] - l) * (1 - l) / (x - l);
}
static void set_sat(const float *c, float s, float *o) {
  float n = fminf(c[0], fminf(c[1], c[2])), x = fmaxf(c[0], fmaxf(c[1], c[2]));
  int i;
  for (i = 0; i < 3; i++) o[i] = x > n ? (c[i] - n) * s / (x - n) : 0;
}
static float blend1(int m, float b, float s) {
  switch (m) {
  case BM_MULTIPLY:
    return b * s;
  case BM_SCREEN:
    return b + s - b * s;
  case BM_OVERLAY:
    return b <= .5f ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
  case BM_DARKEN:
    return fminf(b, s);
  case BM_LIGHTEN:
    return fmaxf(b, s);
  case BM_DODGE:
    return b <= 0 ? 0 : s >= 1 ? 1 : fminf(1, b / (1 - s));
  case BM_BURN:
    return b >= 1 ? 1 : s <= 0 ? 0 : 1 - fminf(1, (1 - b) / s);
  case BM_HARD:
    return s <= .5f ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
  case BM_SOFT: {
    float d = b <= .25f ? ((16 * b - 12) * b + 4) * b : sqrtf(b);
    return s <= .5f ? b - (1 - 2 * s) * b * (1 - b) : b + (2 * s - 1) * (d - b);
  }
  case BM_DIFF:
    return fabsf(b - s);
  case BM_EXCL:
    return b + s - 2 * b * s;
  }
  return s;
}
static void blend_px(uint8_t *d, const uint8_t *s, int mode, float op) {
  float as = s[3] / 255.f * op, ab = d[3] / 255.f, cs[3], cb[3], o[3], t[3], a;
  int i;
  if (as <= 0) return;
  for (i = 0; i < 3; i++) {
    cs[i] = s[i] / (float)s[3];
    cb[i] = d[3] ? fminf(d[i] / (float)d[3], 1) : 0;
  }
  if (mode == BM_HUE) {
    set_sat(cs, sat(cb), t);
    set_lum(t, lum(cb), o);
  }
  else if (mode == BM_SAT) {
    set_sat(cb, sat(cs), t);
    set_lum(t, lum(cb), o);
  }
  else if (mode == BM_COLOR) set_lum(cs, lum(cb), o);
  else if (mode == BM_LUM) set_lum(cb, lum(cs), o);
  else for (i = 0; i < 3; i++) o[i] = blend1(mode, cb[i], cs[i]);
  a = as + ab - as * ab;
  for (i = 0; i < 3; i++) d[i] = (uint8_t)(CLAMP((1 - as) * ab * cb[i] + as * ((1 - ab) * cs[i] + ab * o[i]), 0, 1) * 255 + .5f);
  d[3] = (uint8_t)(a * 255 + .5f);
}
static void merge(Surf *d, const Surf *s, int mode, double op, int dx, int dy) {
  int x0 = MAX(d->x, s->x + dx), x1 = MIN(d->x + d->w, s->x + dx + s->w), y0 = MAX(d->y, s->y + dy), y1 = MIN(d->y + d->h, s->y + dy + s->h), x, y;
  unsigned a = (unsigned)(op * 255 + .5);
  for (y = y0; y < y1; y++) {
    uint8_t *p = d->px + ((size_t)(y - d->y) * (size_t)d->w + (size_t)(x0 - d->x)) * 4;
    const uint8_t *q = s->px + ((size_t)(y - dy - s->y) * (size_t)s->w + (size_t)(x0 - dx - s->x)) * 4;
    for (x = x0; x < x1; x++, p += 4, q += 4) if (q[3]) {
        if (mode) blend_px(p, q, mode, (float)op);
        else put(p, q, a);
      }
  }
}

/* ── blur: three boxes come close to a Gaussian ────────────────────── */
static void box(const uint8_t *s, uint8_t *d, int n, int step, int r) {
  int c, i;
  unsigned w = (unsigned)(2 * r + 1);
  for (c = 0; c < 4; c++) {
    unsigned sum = 0;
    for (i = 0; i <= r && i < n; i++) sum += s[i * step + c];
    for (i = 0; i < n; i++) {
      d[i * step + c] = (uint8_t)((sum + w / 2) / w);
      if (i + r + 1 < n) sum += s[(i + r + 1) * step + c];
      if (i - r >= 0) sum -= s[(i - r) * step + c];
    }
  }
}
static void blur_px(Surf *s, double sigma) {
  uint8_t *t;
  int pass, i, r, lo = ((int)sqrt(4 * sigma * sigma + 1) - 1) / 2, few = (int)floor((12 * sigma * sigma - 3. * (2 * lo + 1) * (2 * lo + 1) - 12. * (2 * lo + 1) - 9) / (-4. * (2 * lo + 1) - 4) + .5);     /* so many of the lower radius give the width asked for */
  if (sigma < .3 || !s->w || !s->h) return;
  t = xalloc((size_t)s->w * (size_t)s->h * 4);
  for (pass = 0; pass < 3; pass++) {
    r = pass < few ? lo : lo + 1;
    for (i = 0; i < s->h; i++) box(s->px + (size_t)i * (size_t)s->w * 4, t + (size_t)i * (size_t)s->w * 4, s->w, 4, r);
    for (i = 0; i < s->w; i++) box(t + i * 4, s->px + i * 4, s->h, s->w * 4, r);
  }
  free(t);
}
static Surf enlarged(const Surf *s, int k, int x0, int y0, int w, int h) {   /* s is a k times smaller picture of the plane */
  Surf o = surf_new(x0, y0, w, h);
  int x, y, c, *at = xalloc(sizeof(int) * (size_t)w), *fr = xalloc(sizeof(int) * (size_t)w);
  for (x = 0; x < w; x++) {
    double u = (x0 + x + .5) / k - s->x - .5, f = floor(u);
    at[x] = (int)f;
    fr[x] = (int)((u - f) * 256);
  }
  for (y = 0; y < h; y++) {
    double v = (y0 + y + .5) / k - s->y - .5, f = floor(v);
    int j = (int)f, b = (int)((v - f) * 256);
    const uint8_t *p = j >= 0 && j < s->h ? s->px + (size_t)j * (size_t)s->w * 4 : NULL, *q = j + 1 >= 0 && j + 1 < s->h ? s->px + (size_t)(j + 1) * (size_t)s->w * 4 : NULL;
    uint8_t *d = o.px + (size_t)y * (size_t)w * 4;
    if (!p && !q) continue;
    for (x = 0; x < w; x++, d += 4) {
      int i = at[x], a = fr[x], l = i >= 0 && i < s->w, r = i + 1 >= 0 && i + 1 < s->w;
      if (l || r) for (c = 0; c < 4; c++) {
          int t = (l && p ? p[i * 4 + c] : 0) * (256 - a) + (r && p ? p[i * 4 + 4 + c] : 0) * a, u = (l && q ? q[i * 4 + c] : 0) * (256 - a) + (r && q ? q[i * 4 + 4 + c] : 0) * a;
          d[c] = (uint8_t)((t * (256 - b) + u * b + 32768) >> 16);
        }
    }
  }
  free(at);
  free(fr);
  return o;
}
static void blur(Surf *s, double sigma) {                     /* a wide one is done on a smaller picture: nobody sees the difference */
  int k = 1, x, y, c, i, j, x0, y0;
  Surf t, u;
  while (sigma / k >= 8) k *= 2;
  if (k == 1 || !s->w || !s->h) {
    blur_px(s, sigma);
    return;
  }
  x0 = (int)floor((double)s->x / k);
  y0 = (int)floor((double)s->y / k);
  t = surf_new(x0, y0, (int)ceil((double)(s->x + s->w) / k) - x0, (int)ceil((double)(s->y + s->h) / k) - y0);
  for (y = 0; y < t.h; y++) for (x = 0; x < t.w; x++) {
      unsigned sum[4] = { 0 };
      int ax = (x0 + x) * k - s->x, ay = (y0 + y) * k - s->y;
      for (j = MAX(ay, 0); j < MIN(ay + k, s->h); j++) {
        const uint8_t *p = s->px + ((size_t)j * (size_t)s->w + (size_t)MAX(ax, 0)) * 4;
        for (i = MAX(ax, 0); i < MIN(ax + k, s->w); i++, p += 4) for (c = 0; c < 4; c++) sum[c] += p[c];
      }
      for (c = 0; c < 4; c++) t.px[((size_t)y * (size_t)t.w + (size_t)x) * 4 + (size_t)c] = (uint8_t)((sum[c] + (unsigned)(k * k) / 2) / (unsigned)(k * k));
    }
  blur_px(&t, sigma / k);
  u = enlarged(&t, k, s->x, s->y, s->w, s->h);
  surf_free(&t);
  free(s->px);
  s->px = u.px;
}
static Surf tinted(const Surf *s, uint32_t c) {
  Surf o = surf_new(s->x, s->y, s->w, s->h);
  size_t i, n = (size_t)s->w * (size_t)s->h;
  unsigned r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
  for (i = 0; i < n; i++) {
    unsigned a = s->px[i * 4 + 3];
    o.px[i * 4] = (uint8_t)(r * a / 255);
    o.px[i * 4 + 1] = (uint8_t)(g * a / 255);
    o.px[i * 4 + 2] = (uint8_t)(b * a / 255);
    o.px[i * 4 + 3] = (uint8_t)a;
  }
  return o;
}

/* ── objects ───────────────────────────────────────────────────────── */
static const uint8_t *mip(Image *im, int l, int *w, int *h) {              /* premultiplied, halved l times */
  int k, x, y, c;
  for (k = 0; k <= l; k++) {
    int W = MAX(im->w >> k, 1), H = MAX(im->h >> k, 1);
    *w = W;
    *h = H;
    if (im->mip[k]) continue;
    im->mip[k] = xalloc((size_t)W * (size_t)H * 4);
    if (!k) {
      size_t i, n = (size_t)W * (size_t)H;
      for (i = 0; i < n; i++) {
        unsigned a = im->px[i * 4 + 3];
        for (c = 0; c < 3; c++) im->mip[0][i * 4 + (size_t)c] = (uint8_t)((im->px[i * 4 + (size_t)c] * a + 127) / 255);
        im->mip[0][i * 4 + 3] = (uint8_t)a;
      }
    }
    else {
      const uint8_t *s = im->mip[k - 1];
      int sw = MAX(im->w >> (k - 1), 1), sh = MAX(im->h >> (k - 1), 1);
      for (y = 0; y < H; y++) for (x = 0; x < W; x++) for (c = 0; c < 4; c++) {
            int x2 = MIN(2 * x + 1, sw - 1), y2 = MIN(2 * y + 1, sh - 1), x1 = MIN(2 * x, sw - 1), y1 = MIN(2 * y, sh - 1);
            im->mip[k][(y * W + x) * 4 + c] = (uint8_t)((s[(y1 * sw + x1) * 4 + c] + s[(y1 * sw + x2) * 4 + c] + s[(y2 * sw + x1) * 4 + c] + s[(y2 * sw + x2) * 4 + c] + 2) / 4);
          }
    }
  }
  return im->mip[l];
}
static void draw_image(Surf *s, Image *im, Mat m, double a) {
  Shade h;
  Poly f = {0};
  double z = mat_size(m);
  int l = 0;
  if (!im || !im->px || z <= 0) return;
  while (l < 11 && z < .6 && MIN(im->w, im->h) >> (l + 1) > 0) {
    z *= 2;
    l++;
  }
  memset(&h, 0, sizeof h);
  h.s = s;
  h.kind = 9;
  h.a = a;
  h.img = mip(im, l, &h.iw, &h.ih);
  h.inv = mat_inv(mat_mul(m, mat_scale((double)im->w / h.iw, (double)im->h / h.ih, pt(0, 0))));
  poly_pt(&f, mat_pt(m, pt(0, 0)));
  poly_pt(&f, mat_pt(m, pt(im->w, 0)));
  poly_pt(&f, mat_pt(m, pt(im->w, im->h)));
  poly_pt(&f, mat_pt(m, pt(0, im->h)));
  poly_end(&f, 1);
  fill_rows(&f, 0, s->x, s->y, s->w, s->h, shade_row, &h);
  poly_free(&f);
}
static void draw_shape(Surf *s, Obj *o, Mat view, double a) {
  const Path *p = obj_outline(o);
  double z = MAX(mat_size(view), 1e-9);
  if (o->fill.kind) {
    Poly f = {0};
    path_flatten(p, view, .1, &f);
    fill_poly(s, &f, o->evenodd, &o->fill, view, a, NULL);
    poly_free(&f);
  }
  if (o->st.p.kind && o->st.w > 0) {
    Poly f = {0}, q = {0};
    int i;
    Pen pen = { o->st.w * (o->st.align ? 2 : 1), o->st.miter, {0}, o->st.ndash, o->st.cap, o->st.join, o->st.a0, o->st.a1 };
    uint8_t *m = NULL;
    memcpy(pen.dash, o->st.dash, sizeof pen.dash);
    path_flatten(p, MAT_ID, .1 / z, &f);
    stroke_poly(&f, &pen, .1 / z, &q);
    for (i = 0; i < q.n; i++) q.p[i] = mat_pt(view, q.p[i]);
    if (o->st.align) {
      size_t n = (size_t)s->w * (size_t)s->h, k;
      m = mask_of(s, p, o->evenodd, view);
      if (o->st.align == AL_OUTSIDE) for (k = 0; k < n; k++) m[k] = (uint8_t)(255 - m[k]);
    }
    fill_poly(s, &q, 0, &o->st.p, view, a, m);
    free(m);
    poly_free(&f);
    poly_free(&q);
  }
}
static void draw_node(Doc *d, int i, Surf *s, Mat view, int outline, int top);
static Surf content(Doc *d, int i, int c, int x0, int y0, int w, int h, Mat view) {     /* an object without its effects, c: its clip */
  Obj *o = d->s.v[i].o;
  Surf l = surf_new(x0, y0, w, h);
  int j, e;
  if (o->kind <= O_GROUP) {
    for (e = node_end(d, i), j = i + 1; j < e; j = node_end(d, j)) if (j != c) draw_node(d, j, &l, view, 0, 0);
  }
  else if (o->kind == O_IMAGE) draw_image(&l, o->im, mat_mul(view, o->m), 1);
  else draw_shape(&l, o, view, 1);
  if (c >= 0) {
    Obj *k = d->s.v[c].o;
    uint8_t *m = mask_of(&l, obj_outline(k), k->evenodd, view);
    size_t n = (size_t)l.w * (size_t)l.h, q;
    int t;
    for (q = 0; q < n; q++) if (m[q] < 255) for (t = 0; t < 4; t++) l.px[q * 4 + (size_t)t] = (uint8_t)((l.px[q * 4 + (size_t)t] * m[q] + 127) / 255);
    free(m);
  }
  return l;
}
static Surf far_blur(Doc *d, int i, int c, const Surf *s, Mat view, Rc b, double sigma, int dx, int dy) {     /* the blurred object where s, moved back by dx, dy, shows it */
  double g = sigma * 3 + 2, x0 = MAX(b.x0 - 1, s->x - dx - g), y0 = MAX(b.y0 - 1, s->y - dy - g), x1 = MIN(b.x1 + 1, s->x - dx + s->w + g), y1 = MIN(b.y1 + 1, s->y - dy + s->h + g), room = 3. * (s->w + 64) * (s->h + 64);
  int k = 1, X, Y;
  Surf t, o;
  if (x1 <= x0 || y1 <= y0) return surf_new(s->x - dx, s->y - dy, 1, 1);
  while (sigma / k >= 8 || ((x1 - x0) / k * ((y1 - y0) / k) > room && k < 1 << 28)) k *= 2;
  X = (int)floor(x0 / k);
  Y = (int)floor(y0 / k);
  t = content(d, i, c, X, Y, (int)ceil(x1 / k) - X, (int)ceil(y1 / k) - Y, mat_mul(mat_scale(1. / k, 1. / k, pt(0, 0)), view));
  blur_px(&t, sigma / k);
  o = enlarged(&t, k, s->x - dx, s->y - dy, s->w, s->h);
  surf_free(&t);
  return o;
}
static void draw_node(Doc *d, int i, Surf *s, Mat view, int outline, int top) {
  Obj *o = d->s.v[i].o;
  int j, e, fx = 0, layer, c;
  Rc b;
  double z = mat_size(view), grow = 0;
  const Fx *f = o->fx;
  if (d->s.v[i].hide && !top) return;
  b = rc_xform(view, node_bounds(d, i, 1));
  if (!rc_ok(b) || !rc_hit(rc_grow(b, 1), (Rc) {
  s->x, s->y, s->x + s->w, s->y + s->h
})) return;
  if (outline) {
    if (o->kind <= O_GROUP) {
      for (e = node_end(d, i), j = i + 1; j < e; j = node_end(d, j)) draw_node(d, j, s, view, 1, 0);
      return;
    }
    { Path q = {0};
      Poly a = {0}, l = {0};
      Pen pen = { 1, 4, {0}, 0, CAP_BUTT, JOIN_BEVEL, 0, 0 };
      Paint ink;
      paint_solid(&ink, 0x202020);
      if (o->kind == O_IMAGE) {
        path_rect(&q, 0, 0, o->im->w, o->im->h, 0);
        path_xform(&q, o->m);
      }
      else q = path_dup(obj_outline(o));
      path_flatten(&q, view, .1, &a);
      stroke_poly(&a, &pen, .1, &l);
      fill_poly(s, &l, 0, &ink, view, 1, NULL);
      path_free(&q);
      poly_free(&a);
      poly_free(&l);
    }
    return;
  }
  for (j = 0; j < FX_COUNT; j++) if (f[j].on) {
      fx = 1;
      grow = MAX(grow, f[j].r * 3 + MAX(fabsf(f[j].dx), fabsf(f[j].dy)));
    }
  c = o->kind <= O_GROUP ? node_clip(d, i) : -1;
  layer = fx || o->mode || c >= 0 || (o->op < 1 && (o->kind <= O_GROUP || (o->fill.kind && o->st.p.kind)));
  if (!layer) {
    if (o->kind <= O_GROUP) {
      for (e = node_end(d, i), j = i + 1; j < e; j = node_end(d, j)) draw_node(d, j, s, view, 0, 0);
    }
    else if (o->kind == O_IMAGE) draw_image(s, o->im, mat_mul(view, o->m), o->op);
    else draw_shape(s, o, view, o->op);
    return;
  }
  {
    double g = grow * z + 2, room = 3. * (s->w + 64) * (s->h + 64);
    int x0 = (int)floor(MAX(b.x0 - 1, s->x - g)), y0 = (int)floor(MAX(b.y0 - 1, s->y - g)), x1 = (int)ceil(MIN(b.x1 + 1, s->x + s->w + g)), y1 = (int)ceil(MIN(b.y1 + 1, s->y + s->h + g)), own;
    Surf l = {0};
    if (x1 <= x0 || y1 <= y0) return;
    own = (double)(x1 - x0) * (y1 - y0) <= room;          /* else, zoomed in far, what lies around the view is drawn coarsely, for each effect */
    if (!own) {
      x0 = MAX(x0, s->x);
      y0 = MAX(y0, s->y);
      x1 = MIN(x1, s->x + s->w);
      y1 = MIN(y1, s->y + s->h);
    }
    if (own || !f[FX_BLUR].on) {
      if (x1 > x0 && y1 > y0) l = content(d, i, c, x0, y0, x1 - x0, y1 - y0, view);
    }
    else l = far_blur(d, i, c, s, view, b, f[FX_BLUR].r * z / 2, 0, 0);
    if (own && f[FX_BLUR].on) blur(&l, f[FX_BLUR].r * z / 2);
    for (j = FX_SHADOW; j <= FX_GLOW; j++) if (f[j].on) {
        double sg = f[j].r * z / 2;
        int dx = j == FX_SHADOW ? (int)lround(CLAMP(f[j].dx * z, -1e8, 1e8)) : 0, dy = j == FX_SHADOW ? (int)lround(CLAMP(f[j].dy * z, -1e8, 1e8)) : 0;
        Surf t, u;
        if (own) {
          t = tinted(&l, f[j].c);
          blur(&t, sg);
        }
        else {
          u = far_blur(d, i, c, s, view, b, f[FX_BLUR].on ? hypot(sg, f[FX_BLUR].r * z / 2) : sg, dx, dy);
          t = tinted(&u, f[j].c);
          surf_free(&u);
        }
        if (j == FX_GLOW) {
          size_t q, n = (size_t)t.w * (size_t)t.h * 4;
          for (q = 0; q < n; q += 4) {
            unsigned a = t.px[q + 3], w = MIN(a * 2, 255u), k;
            if (a) for (k = 0; k < 4; k++) t.px[q + k] = (uint8_t)(t.px[q + k] * w / a > 255 ? 255 : t.px[q + k] * w / a);
          }
        }
        merge(s, &t, BM_NORMAL, f[j].op * o->op, dx, dy);
        surf_free(&t);
      }
    if (l.px) merge(s, &l, o->mode, o->op, 0, 0);
    surf_free(&l);
  }
}
void render(Doc *d, Surf *s, Mat view, int outline) {
  int i;
  for (i = 0; i < d->s.n; i = node_end(d, i)) draw_node(d, i, s, view, outline, 0);
}
void render_node(Doc *d, int i, Surf *s, Mat view) {
  draw_node(d, i, s, view, 0, 1);
}
uint8_t *render_board(Doc *d, Rc r, double scale, int transparent, int *w, int *h) {
  int W = (int)CLAMP(ceil((r.x1 - r.x0) * scale - 1e-6), 1, 30000), H = (int)CLAMP(ceil((r.y1 - r.y0) * scale - 1e-6), 1, 30000);
  Surf s = surf_new(0, 0, W, H);
  size_t i, n = (size_t)W * (size_t)H;
  int k;
  if (!transparent) memset(s.px, 255, n * 4);
  render(d, &s, (Mat) {
    scale, 0, 0, scale, -r.x0 * scale, -r.y0 * scale
  }, 0);
  if (transparent) for (i = 0; i < n; i++) {
      unsigned a = s.px[i * 4 + 3];
      if (a && a < 255) for (k = 0; k < 3; k++) {
          unsigned v = (s.px[i * 4 + (size_t)k] * 255u + a / 2) / a;
          s.px[i * 4 + (size_t)k] = (uint8_t)MIN(v, 255u);
        }
    }
  *w = W;
  *h = H;
  return s.px;
}
