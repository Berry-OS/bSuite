/*
 * bSuite
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * fonts.h - finds the fonts of the system for bIllust, bPre and bWord.  Included once per app, after stb_truetype.h
 * and the header with Face, GRef, font_resource and font_role.
 */
#ifndef _WIN32
#include <dirent.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* Candidates by file name, best first; "name#n" picks a face of a collection. */
#define SANS_R "Arial.ttf|LiberationSans-Regular.ttf|Arimo-Regular.ttf|DejaVuSans.ttf|NotoSans-Regular.ttf|Roboto-Regular.ttf|Inter-Regular.ttf"
#define SANS_B "Arial Bold.ttf|arialbd.ttf|LiberationSans-Bold.ttf|Arimo-Bold.ttf"
#define SANS_I "Arial Italic.ttf|ariali.ttf|LiberationSans-Italic.ttf"
#define SANS_BI "Arial Bold Italic.ttf|arialbi.ttf|LiberationSans-BoldItalic.ttf"
#define SERIF_R "Times New Roman.ttf|times.ttf|LiberationSerif-Regular.ttf|Tinos-Regular.ttf|DejaVuSans.ttf|DejaVuSerif.ttf|NotoSerif-Regular.ttf|BIZUDPMincho-Regular.ttf"
#define SERIF_B "Times New Roman Bold.ttf|timesbd.ttf|LiberationSerif-Bold.ttf"
#define SERIF_I "Times New Roman Italic.ttf|timesi.ttf|LiberationSerif-Italic.ttf"
#define SERIF_BI "Times New Roman Bold Italic.ttf|timesbi.ttf|LiberationSerif-BoldItalic.ttf"
#define MONO_R "Courier New.ttf|cour.ttf|LiberationMono-Regular.ttf|DejaVuSansMono.ttf|DroidSansMono.ttf|FiraCode-Regular.ttf|CJK-Regular.ttf"
#define MONO_B "Courier New Bold.ttf|courbd.ttf|LiberationMono-Bold.ttf|DejaVuSansMono-Bold.ttf|FiraCode-Bold.ttf"
#define MONO_I "Courier New Italic.ttf|couri.ttf|LiberationMono-Italic.ttf|DejaVuSansMono-Oblique.ttf"
#define MONO_BI "Courier New Bold Italic.ttf|courbi.ttf|LiberationMono-BoldItalic.ttf|DejaVuSansMono-BoldOblique.ttf"
#define GOTHIC_R "ヒラギノ角ゴシック W3.ttc|YuGothM.ttc|YuGothR.ttc|meiryo.ttc|msgothic.ttc|NotoSansCJK-Regular.ttc|NotoSansCJKjp-Regular.otf|NotoSansJP-Regular.ttf|NotoSansJP-Regular.otf|ipaexg.ttf|ipagp.ttf|TakaoPGothic.ttf|VL-PGothic-Regular.ttf|DroidSansFallbackFull.ttf|DroidSansFallback.ttf|CJK-Regular.ttf"
#define GOTHIC_B "ヒラギノ角ゴシック W6.ttc|YuGothB.ttc|meiryob.ttc|NotoSansCJK-Bold.ttc|NotoSansCJKjp-Bold.otf|NotoSansJP-Bold.ttf"
#define MINCHO_R "ヒラギノ明朝 ProN.ttc|yumin.ttf|msmincho.ttc|NotoSerifCJK-Regular.ttc|NotoSerifCJKjp-Regular.otf|NotoSerifJP-Regular.ttf|NotoSerifJP-Regular.otf|NotoSerifCJKjp-VF.otf|NotoSerifCJKjp-VF.min.ttf|ipaexm.ttf|ipamp.ttf|TakaoPMincho.ttf|BIZUDPMincho-Regular.ttf"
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

#ifdef FONT_ADVANCES
#include "fontwidths.h"
#endif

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
/* Mapped where that is possible: of the many megabytes of a font only the pages with the glyphs in use are read. */
static unsigned char *font_file(const char *path, size_t *n) {
#if defined(_WIN32) || defined(__EMSCRIPTEN__)
  return file_read(path, n);
#else
  struct stat st;
  void *p = MAP_FAILED;
  int h = open(path, O_RDONLY);
  *n = 0;
  if (h < 0) return NULL;
  if (!fstat(h, &st) && S_ISREG(st.st_mode) && st.st_size > 0) p = mmap(NULL, *n = (size_t)st.st_size, PROT_READ, MAP_PRIVATE, h, 0);
  close(h);
  return p == MAP_FAILED ? NULL : p;
#endif
}
static unsigned char *load_named(const char *name, size_t *n) {
  char p[1024];
  unsigned char *d;
#ifdef _WIN32
  const char *w = getenv("WINDIR"), *l = getenv("LOCALAPPDATA");
  snprintf(p, sizeof p, "%s\\Fonts\\%s", w ? w : "C:\\Windows", name);
  if ((d = font_file(p, n))) return d;
  if (l) {
    snprintf(p, sizeof p, "%s\\Microsoft\\Windows\\Fonts\\%s", l, name);
    if ((d = font_file(p, n))) return d;
  }
#else
  static const char *const dirs[] = { "/System/Library/Fonts", "/System/Library/Fonts/Supplemental", "/Library/Fonts", "/system/fonts", NULL };
  int i;
  for (i = 0; dirs[i]; i++) {
    snprintf(p, sizeof p, "%s/%s", dirs[i], name);
    if ((d = font_file(p, n))) return d;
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
    if (same_name(b + 1, name) && (d = font_file(g_ff[i], n))) return d;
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
    } else f->f.data = data;                                 /* stays, but is not used */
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
  int font, b, i, n, own;            /* own: the first slot is the font that was asked for */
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
  static const char *const serif[] = { "明朝", "Mincho", "Serif", "Times", "Georgia", "Cambria", "Century", "Garamond", "Roman", "Palatino", "Book", NULL };
  static const char *const mono[] = { "Courier", "Consol", "Mono", "Menlo", "Code", "Monaco", NULL };
  static const char *const jp[] = { "ゴシック", "Gothic", "メイリオ", "Meiryo", "角ゴ", "Sans CJK", "Sans JP", "BIZ", NULL };
  int i, g = G_SANS;
  for (i = 0; jp[i]; i++) if (strstr(s, jp[i])) g = G_GOTHIC;
  for (i = 0; mono[i]; i++) if (strstr(s, mono[i])) g = G_MONO;
  const char *u = s;
  while (*u && (unsigned char)*u < 0x80) u++;
  if (*u) return strncmp(s, "HG", 2) && strstr(s, "明朝") && !strstr(s, "Ｐ明朝E") ? G_MINCHO : G_GOTHIC;      /* a Japanese name */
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
/* What a file names as the stand-in for a font; cjk: the font is made for Japanese and the like. */
static struct {
  int font, alt, cjk;
} *g_alt;
static int g_nalt;
static int font_alt(int font) {
  int k;
  for (k = 0; k < g_nalt; k++) if (g_alt[k].font == font) return k + 1;
  return 0;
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
    char f[4][400], bare[64];
    const char *q[4], *c;
    static const char *const suf[4] = { "", " Bold", " Italic", " Bold Italic" }, *const tail[4] = { "-Regular", "-Bold", "-Italic", "-BoldItalic" };
    int n = 0;
    for (c = name; *c && n < 60; c++) if (*c != ' ') bare[n++] = *c;
    bare[n] = 0;
    g = guess(name);
    for (k = 0; k < 4; k++) {
      snprintf(f[k], sizeof f[k], "%.60s%s.ttf|%.60s%s.otf|%.60s%s.ttc|%s%s.ttf|%s%s.otf|%s%s", name, suf[k], name, suf[k], name, suf[k], bare, tail[k], bare, tail[k], bare, k ? "" : ".ttf");
      q[k] = f[k];
    }
    if (*name && !strpbrk(name, "/\\|#")) slot_styles(m, q, b, i);
    m->own = m->n > 0;
    if (!m->own && (k = font_alt(font))) g = guess(str_get(g_alt[k - 1].alt));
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
GRef font_glyph(int font, int b, int i, uint32_t cp) {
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
#ifdef FONT_ADVANCES                                      /* the letters keep the widths of the font that is missing */
  r.sx = 1;
  for (h = 0; h < sizeof FONT_WIDTHS / sizeof *FONT_WIDTHS; h++) if ((!FONT_WIDTHS[h].look || (FONT_WIDTHS[h].look == 1 ? b : i && !b)) && in_list(FONT_WIDTHS[h].name, strncmp(str_get(font), "HGP", 3) ? str_get(font) : "HGP*")) {
      const short *w = FONT_WIDTHS[h].w;
      int a = 0, e = 0;
      while (w[e * 3 + 1]) e++;
      while (a < e) {
        int c = (a + e) / 2;
        if ((uint16_t)w[c * 3] < cp) a = c + 1;
        else e = c;
      }
      if (cp && (uint16_t)w[a * 3] == cp && w[a * 3 + 1]) {
        float v = (float)w[a * 3 + 1] / 2048, was = r.adv;
        if (fabsf(v - was) > .001f || w[a * 3 + 2]) {
          r.dx = (float)w[a * 3 + 2] / 2048;
          if (FONT_WIDTHS[h].fit && was > v && !w[a * 3 + 2]) r.sx = v / was;
          else if (FONT_WIDTHS[h].fit == 1) r.dx = (v - was) / 2;
          r.adv = v;
        }
      }
    }
#endif
  if (cp) {
    for (h = cp * 2654435761u & (uint32_t)(m->hc - 1); m->h[h].cp; h = (h + 1) & (uint32_t)(m->hc - 1)) {} m->h[h].cp = cp;
    m->h[h].g = r;
    m->hn++;
  }
  return r;
}
/* The pair adjustment of two letters of the same font, in em. */
float font_kern(const GRef *a, const GRef *b) {
  static struct {
    const void *face;
    int a, b;
    float v;
  } seen[4096];                                      /* the tables are searched for each pair; text has few pairs */
  uint32_t h;
  if (!a->face || a->face != b->face) return 0;
  h = ((uint32_t)a->glyph * 2654435761u ^ (uint32_t)b->glyph * 40503u ^ (uint32_t)((uintptr_t)a->face >> 4)) & 4095;
  if (seen[h].face != a->face || seen[h].a != a->glyph || seen[h].b != b->glyph) {
    seen[h].face = a->face;
    seen[h].a = a->glyph;
    seen[h].b = b->glyph;
    seen[h].v = (float)stbtt_GetGlyphKernAdvance(&a->face->f, a->glyph, b->glyph) * a->face->em;
  }
  return seen[h].v;
}
#ifdef WORD_METRICS
/* The space between a letter of the font and a Japanese one after it, in em. */
static float font_gap(int font) {
  const char *name = str_get(font);
  int g = guess(name);
  if (!strcmp(name, "Century")) return .2325f;
  if (!strcmp(name, "Aptos")) return .28f;
  if (in_list("Calibri|Calibri Light", name)) return .26f;
  return g == G_GOTHIC || g == G_MINCHO || family(font, 0, 0)->own ? .25f : .201f;
}
#endif
void font_metrics(int font, int b, int i, float *asc, float *height) {
  Fam *m = family(font, b, i);
  if (m->n) {
    *asc = m->s[0].f->asc;
    *height = m->s[0].f->height;
  }
  else {
    *asc = .95f;
    *height = 1.25f;
  }
}

#ifdef WORD_METRICS
static int be16(const unsigned char *p) {
  return p[0] << 8 | p[1];
}
static const unsigned char *face_os2(const stbtt_fontinfo *f) {             /* the OS/2 table, or NULL */
  const unsigned char *d = f->data + f->fontstart, *t = d + 12;
  for (int i = be16(d + 4); i--; t += 16) if (!memcmp(t, "OS/2", 4)) return f->data + ((size_t)be16(t + 8) << 16 | (size_t)be16(t + 10));
  return NULL;
}
/* What Word makes of a font: the ascent and the pitch of a line, in em. Documents keep their line breaks and pages
 * when the font itself is missing, so the common ones are listed. Returns 1 for a CJK font. */
static int word_metrics(int font, int b, int i, float *asc, float *pitch) {
  static const struct {
    const char *name;
    float asc, pitch;
  } M[] = {
    {"游明朝|Yu Mincho|YuMincho|游明朝 Light|游明朝 Demibold", 1.1867f, 1.6728f},
    {"游ゴシック|Yu Gothic|YuGothic|游ゴシック Light|游ゴシック Medium|Yu Gothic Light|ヒラギノ角ゴ ProN W3|ヒラギノ角ゴシック|ヒラギノ明朝 ProN W3|ヒラギノ明朝 ProN|UD デジタル 教科書体 NP-R", 1.1772f, 1.6728f},
    {"ＭＳ 明朝|MS Mincho|ＭＳ Ｐ明朝|MS PMincho|ＭＳ ゴシック|MS Gothic|ＭＳ Ｐゴシック|MS PGothic|MS UI Gothic", 1.0078f, 1.2969f},
    {"メイリオ|Meiryo", 1.2852f, 1.9506f}, {"BIZ UDPゴシック|BIZ UDゴシック|BIZ UDP明朝 Medium|BIZ UD明朝 Medium", 1.0296f, 1.3003f}, {"Meiryo UI", 1.2504f, 1.6512f}, {"Yu Gothic UI", 1.2290f, 1.7300f}, {"HG*|HGMaruGothicMPRO|SimSun|宋体", 1.1604f, 1.4478f},
    {"Arial", .9380f, 1.1499f}, {"Times New Roman", .9336f, 1.1499f}, {"Georgia", .9168f, 1.1362f}, {"Courier New", .8328f, 1.1328f}, {"Courier", .9270f, 1.1640f}, {"Century Gothic", 1.0070f, 1.2240f}, {"Candara|Constantia|Corbel", .9517f, 1.2207f}, {"Cambria Math", .9920f, 1.2010f}, {"Wingdings", .8990f, 1.1100f}, {"Arial Unicode MS", 1.0690f, 1.3070f}, {"Franklin Gothic Medium|Copperplate Gothic Light|Kochi Mincho", .9502f, 1.1724f},
    {"Verdana", 1.0054f, 1.2154f}, {"Calibri|Calibri Light", .9517f, 1.2207f}, {"Cambria", .9502f, 1.1724f}, {"Century", .9864f, 1.2024f},
    {"Tahoma", 1.0005f, 1.2070f}, {"Segoe UI", 1.0791f, 1.3301f}, {"Trebuchet MS", .9390f, 1.1611f}, {"Consolas", .9204f, 1.1712f},
    {"Palatino Linotype", 1.0498f, 1.3491f}, {"Book Antiqua", .9612f, 1.2426f}, {"Aptos", .9384f, 1.2210f}, {"Symbol", 1.005f, 1.225f}
  };
  static int last = -1, lb, li, le;
  static float la, lp;
  const char *name = str_get(font);
  size_t k;
  if (font != last || b != lb || i != li) {
    const Fam *m = family(font, b, i);
    int g = guess(name);
    const Face *f = m->own ? m->s[0].f : NULL;
    int known = 0;
    last = font;
    lb = b;
    li = i;
    le = g >= G_GOTHIC;
    la = le ? 1.1772f : .9502f;                      /* a Japanese font nobody knows is taken for Yu Gothic */
    lp = le ? 1.6728f : 1.1724f;
    for (k = 0; k < sizeof M / sizeof *M; k++) if (in_list(M[k].name, strncmp(name, "HG", 2) || (unsigned char)name[2] == 0 ? name : "HG*")) {
        la = M[k].asc;
        lp = M[k].pitch;
        le = k < 8;                                  /* the Japanese and Chinese ones come first */
        f = NULL;
        known = 1;
      }
    if (!known && !f && (k = (size_t)font_alt(font))) {        /* a line has the height of an ordinary font then, whatever the other name is */
      le = g_alt[k - 1].cjk;
      la = le ? 1.1604f : .9384f;
      lp = le ? 1.4478f : 1.2210f;
    }
    if (f) {
      int a, d, gap;
      float s = f->em;
      const unsigned char *o = face_os2(&f->f);
      stbtt_GetFontVMetrics(&f->f, &a, &d, &gap);
      int h = a - d, east = 0;
      if (o) {
        int wa = be16(o + 74), wd = be16(o + 76);
        east = be16(o) > 0 && (be16(o + 78) & 0x3E);     /* made for a CJK code page */
        if (be16(o + 62) & 128) stbtt_GetFontVMetricsOS2(&f->f, &a, &d, &gap);
        else if (wa + wd > 0) {
          gap -= wa + wd - h;
          a = wa;
          d = -wd;
        }
        h = a - d;
      }
      if (gap < 0) gap = 0;
      la = east ? ((float)a + .15f * (float)h) * s : (float)(a + gap) * s;
      le = east;
      lp = east ? 1.3f * (float)h * s : (float)(h + gap) * s;
    }
  }
  *asc = la;
  *pitch = lp;
  return le;
}
#endif
