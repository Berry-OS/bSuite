/*
 * bEpub
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * main.c - bEpub: the reader.  Bars, the side panel and the settings are luna-ui HTML/CSS; the pages are drawn by
 * book.c into one picture behind them.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef LUNA_UI_SHARED_CLIENT
#define LUNA_UI_IMPLEMENTATION
#endif
#include "luna-ui.h"
#include "../common/lang.h"
#define _(s) lang_tr(s)
extern const char *(*text_tr)(const char *);           /* the texts of the engine, ../common/tr.h */
#include "book.h"
#include <math.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <direct.h>
#include <errno.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#endif
#include <dirent.h>
#ifdef __APPLE__
#include <TargetConditionals.h>
#endif
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#if defined(__ANDROID__) || (defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
#define MOBILE 1
#else
#define MOBILE 0
#endif
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__) && !(defined(__APPLE__) && !MOBILE)
#define OWN_FILES 1
#endif
#define COUNT(a) ((int)(sizeof(a) / sizeof *(a)))
#define EP_MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(v, a, b) ((v) < (a) ? (a) : (v) > (b) ? (b) : (v))

/* ── state ─────────────────────────────────────────────────────────── */
typedef struct {
  float x, y, w, h;
} Box;
enum { E_APP, E_STAGE, E_PAGE, E_SIDE, E_LIST, E_TITLE, E_BAR, E_FILL, E_INFO, E_LEFT, E_SET, E_HOME, E_TOAST, E_TABS, E_FBOX, E_BACK, E_POP, E_COUNT };
static const char *const el_id[E_COUNT] = { "app", "stage", "page", "side", "list", "title", "bar", "fill", "info", "left", "set", "home", "toast", "tabs", "fbox", "c-back", "pop" };
static int g_el[E_COUNT];
enum { S_NONE, S_TOC, S_FIND, S_MARKS };               /* the side panel */
typedef struct {
  int part, ch;
} Pos;
typedef struct {
  Pos at;
  int end, colour;                                     /* colour: 0 a bookmark, or a marked passage [at.ch, end) in colour 1 to 4 */
  char text[120], *note;
} Mk;
typedef struct {
  uint64_t key;
  Pos at;
  int pct, nmark;
  Mk *mark;                                            /* in the order of the book */
  long long when;
  char path[1024], title[300];
} Known;                                               /* what is remembered of a book */
static struct {
  int size, pitch, margin, font, wm, theme, two, ruby; /* pitch: percent; two: 0 as it fits, 1, 2 pages */
} O = { 21, 175, 1, FONT_BOOK, WM_BOOK, 0, 0, 1 };
static const struct {
  const char *name, *cls;
  Ink ink;
} themes[] = {
  {"White", "", {0xFFFFFF, 0x1A1A1A, 0x1F5FBF, 0xFFE27A, 1}},
  {"Sepia", "sepia", {0xF6EFDF, 0x3A2E20, 0x8A4B14, 0xF0CF7C, .97f}},
  {"Gray", "dark", {0x2A2C30, 0xD2D2CE, 0x8DB6F0, 0x6B5A1E, .85f}},
  {"Black", "dark black", {0x000000, 0xBDBDB8, 0x7FA9E6, 0x5C4C14, .75f}}
};
static const uint32_t pens[2][5] = { {0xB9D3F7, 0xFFE27A, 0xB8E6B0, 0xB5D6F8, 0xF8C1D3}, {0x34588A, 0x6B5A1E, 0x2E5A34, 0x264C74, 0x6E3048} };   /* light, dark; the first is the selection */
static Book *B;
static unsigned char *g_data;
static size_t g_size;
static Known *K;
static Known *g_known;
static int g_nknown;
static Pos g_at, g_trail[32];                          /* the first character on the page; where links were followed */
static int g_ntrail;
static View V;
static int g_two, g_dirty = 1, g_side, g_drawn_side = -1, g_set_on, g_drag, g_first = -1, g_save;
static double g_now, g_toast_end, g_saved, g_wheel_at;
static float g_px = 1, g_wheel;
static int g_rl, g_shown, g_scroll_in;                       /* frames until the list may be scrolled: it needs its layout */
static struct {
  int part, ch, n;
  char text[200];
} *g_hit;
static int g_nhit, g_chit, g_hit_at = -1, g_find_part = -1;
static struct {
  int part, a, b, from, mark;                          /* the characters [a, b), if a < b; from: where the pointer went down; mark: the passage it is, or -1 */
} g_sel = { .mark = -1 };
static int g_pop;                                      /* what is offered for the selection: 1 the buttons, 2 the note is being written */
static double g_px0, g_py0, g_popx, g_popy;            /* where the pointer went down; where to show it */
static char g_find[256], g_arg[1024], g_shot[1024], g_script[2048], g_cmds[16][1100];
static int g_ncmd, g_frames, g_script_end, g_files_on;
#ifdef OWN_FILES                                       /* there is no dialog of the system: the window lists the files */
static char g_dir[1024], (*g_file)[256];
static int g_nfile;
#endif

#include "../common/app.h"
static void html(int e, const char *s) {
  luna_dom_set_inner_html(g_el[e], s ? s : "");
  luna_wire_onclick_handlers();
}
static void post(const char *c) {
  if (g_ncmd < COUNT(g_cmds)) snprintf(g_cmds[g_ncmd++], sizeof g_cmds[0], "%s", c);
  redraw();
}
static void on_cmd(LunaElement *e) {
  if (e && e->id[0]) post(e->id);
}
static void toast(const char *s) {
  Buf o = {0};
  buf_str(&o, "<div class=\"tt\">");
  hesc(&o, s);
  buf_str(&o, "</div>");
  html(E_TOAST, o.p);
  free(o.p);
  show(E_TOAST, 1);
  g_toast_end = luna_platform_time() + 2.6;
  redraw();
}

/* ── what is remembered: settings, places, bookmarks ───────────────── */
#ifdef __EMSCRIPTEN__
EM_JS(char *, local_get, (void), { let s = null; try { s = localStorage.getItem('bepub'); } catch (e) {} if (!s) return 0; const n = lengthBytesUTF8(s) + 1, p = _malloc(n); stringToUTF8(s, p, n); return p; });
EM_JS(void, local_put, (const char *p), { try { localStorage.setItem('bepub', UTF8ToString(p)); } catch (e) {} });
#else
static int state_file(char *o, size_t cap, int mk) {
  char d[1000] = "";
  const char *h = getenv("HOME"), *t = getenv("EP_HOME");     /* EP_HOME: for tests */
#ifdef _WIN32
  const wchar_t *w = _wgetenv(L"APPDATA");
  char u[900];
  if (w && WideCharToMultiByte(CP_UTF8, 0, w, -1, u, sizeof u, NULL, NULL)) snprintf(d, sizeof d, "%s/" EP_NAME, u);
  (void)h;
#elif defined(__ANDROID__)
  if (luna_android_activity()) snprintf(d, sizeof d, "%s", luna_android_activity()->internalDataPath);
  (void)h;
#elif defined(__APPLE__)
  if (h && *h) snprintf(d, sizeof d, "%.900s/Library/Application Support/" EP_NAME, h);
#else
  const char *x = getenv("XDG_CONFIG_HOME");
  if (x && *x == '/') snprintf(d, sizeof d, "%.900s/bepub", x);
  else if (h && *h) snprintf(d, sizeof d, "%.900s/.config/bepub", h);
#endif
  if (t && *t) snprintf(d, sizeof d, "%.900s", t);
  if (!*d) return 0;
#ifdef _WIN32
  if (mk) {
    wchar_t wd[1000];
    MultiByteToWideChar(CP_UTF8, 0, d, -1, wd, 1000);
    _wmkdir(wd);
  }
#else
  if (mk) {
    for (char *s = d + 1; (s = strchr(s, '/')); s++) {
      *s = 0;
      mkdir(d, 0700);
      *s = '/';
    }
    mkdir(d, 0700);
  }
#endif
  return snprintf(o, cap, "%s/state", d) < (int)cap;
}
#endif
static void known_free(Known *k) {
  for (int i = 0; i < k->nmark; i++) free(k->mark[i].note);
  free(k->mark);
  k->mark = NULL;
  k->nmark = 0;
}
static Mk *mark_add(Known *k, Pos at) {                /* its place is behind those that begin there or before */
  int i = k->nmark;
  k->mark = xrealloc(k->mark, sizeof *k->mark * (size_t)++k->nmark);
  for (; i > 0 && (k->mark[i - 1].at.part > at.part || (k->mark[i - 1].at.part == at.part && k->mark[i - 1].at.ch > at.ch)); i--) k->mark[i] = k->mark[i - 1];
  k->mark[i] = (Mk) {
    .at = at
  };
  return &k->mark[i];
}
static void state_load(void) {
  int skip = 0;                                        /* the lines of a book that is left out */
  char *t = NULL, *l, *e;
#ifdef __EMSCRIPTEN__
  t = local_get();
#else
  char p[1100];
  if (state_file(p, sizeof p, 0)) t = (char *)file_read(p, NULL);
#endif
  for (l = t; l && *l; l = e) {
    Known *k = g_nknown && !skip ? &g_known[g_nknown - 1] : NULL;
    int n = 0;
    e = l + strcspn(l, "\n");
    if (*e) *e++ = 0;
    if (!strncmp(l, "set ", 4)) {
      int ver = 0;
      sscanf(l + 4, "%d %d %d %d %d %d %d %d %d", &O.size, &O.pitch, &O.margin, &O.font, &O.wm, &O.theme, &O.two, &O.ruby, &ver);
      if (!ver && O.font == FONT_MINCHO) O.font = FONT_BOOK;   /* it was the default when there were two */
      O.size = CLAMP(O.size, 10, 60);
      O.pitch = CLAMP(O.pitch, 140, 260);
      O.margin = CLAMP(O.margin, 0, 2);
      O.font = CLAMP(O.font, 0, 2);
      O.wm = CLAMP(O.wm, 0, 2);
      O.theme = CLAMP(O.theme, 0, COUNT(themes) - 1);
      O.two = CLAMP(O.two, 0, 2);
      O.ruby = O.ruby != 0;
    } else if (!strncmp(l, "book ", 5)) {
      Known q = {0};
      unsigned long long key;
      skip = 1;
      if (sscanf(l + 5, "%llx %d %d %d %lld %n", &key, &q.at.part, &q.at.ch, &q.pct, &q.when, &n) < 5 || !n || g_nknown >= 100000) continue;
      char *a = l + 5 + n, *b = strchr(a, '\t');
      if (!b) continue;
      *b++ = 0;
      skip = 0;
      q.key = key;
      snprintf(q.path, sizeof q.path, "%s", a);
      snprintf(q.title, sizeof q.title, "%s", b);
      g_known = xrealloc(g_known, sizeof *g_known * (size_t)(g_nknown + 1));
      g_known[g_nknown++] = q;
    } else if (k && (!strncmp(l, "mark ", 5) || !strncmp(l, "note ", 5))) {   /* mark PART CHAR text | note PART FROM TO COLOUR text<tab>note */
      Pos at;
      int end = 0, col = 0;
      if (*l == 'm' ? sscanf(l + 5, "%d %d %n", &at.part, &at.ch, &n) < 2 || !n : sscanf(l + 5, "%d %d %d %d %n", &at.part, &at.ch, &end, &col, &n) < 4 || !n || end <= at.ch) continue;
      Mk *m = mark_add(k, at);
      char *a = l + 5 + n, *b = *l == 'n' ? strchr(a, '\t') : NULL;
      if (b) *b++ = 0;
      if (b && *b) m->note = strdup(b);
      m->end = end;
      m->colour = *l == 'n' ? CLAMP(col, 1, 4) : 0;
      snprintf(m->text, sizeof m->text, "%s", a);
    }
  }
  free(t);
}
static Known *known_add(uint64_t key) {                /* the entry of a book, a new one if needed */
  int i;
  for (i = 0; i < g_nknown && g_known[i].key != key; i++) {}
  if (i == g_nknown) {
    int old = -1;                                      /* the one read longest ago makes room, but nothing that somebody marked is lost */
    for (int k = 0; g_nknown >= 200 && k < g_nknown; k++) if (!g_known[k].nmark && (old < 0 || g_known[k].when < g_known[old].when)) old = k;
    if (old >= 0) i = old;
    else g_known = xrealloc(g_known, sizeof *g_known * (size_t)++g_nknown);
    memset(&g_known[i], 0, sizeof *g_known);
  }
  return &g_known[i];
}
static void state_save(void) {
  Buf o = {0};
  g_save = 0;
  g_saved = g_now;
  if (*g_shot && !getenv("EP_HOME")) return;           /* pictures for the manual leave no trace */
  if (K) {                                             /* another window may have saved its book meanwhile */
    static Known mine;
    mine = *K;
    int keep[8];
    memcpy(keep, &O, sizeof keep);
    for (int i = 0; i < g_nknown; i++) if (&g_known[i] != K) known_free(&g_known[i]);
    g_nknown = 0;
    state_load();
    memcpy(&O, keep, sizeof keep);
    K = known_add(mine.key);
    known_free(K);
    *K = mine;
  }
  buf_fmt(&o, "set %d %d %d %d %d %d %d %d 2\n", O.size, O.pitch, O.margin, O.font, O.wm, O.theme, O.two, O.ruby);
  for (int i = 0; i < g_nknown; i++) {
    const Known *k = &g_known[i];
    char h[600];
    snprintf(h, sizeof h, "book %llx %d %d %d %lld ", (unsigned long long)k->key, k->at.part, k->at.ch, k->pct, k->when);
    buf_str(&o, h);
    buf_str(&o, k->path);
    buf_str(&o, "\t");
    buf_str(&o, k->title);
    buf_str(&o, "\n");
    for (int j = 0; j < k->nmark; j++) {
      const Mk *m = &k->mark[j];
      if (m->colour) snprintf(h, sizeof h, "note %d %d %d %d %s\t", m->at.part, m->at.ch, m->end, m->colour, m->text);
      else snprintf(h, sizeof h, "mark %d %d %s", m->at.part, m->at.ch, m->text);
      buf_str(&o, h);
      if (m->colour && m->note) buf_str(&o, m->note);
      buf_str(&o, "\n");
    }
  }
#ifdef __EMSCRIPTEN__
  local_put(o.p);
#else
  char p[1100];
  if (state_file(p, sizeof p, 1)) file_write(p, o.p, o.n);
#endif
  free(o.p);
}
static uint64_t book_key(const Book *b) {              /* the same book in another folder is the same */
  uint64_t h = 14695981039346656037u;
  char t[40];
  const char *q[3] = { b->id, b->title, t };
  snprintf(t, sizeof t, "%d", b->nparts);
  for (int i = 0; i < 3; i++) for (const char *s = q[i]; *s; s++) h = (h ^ (unsigned char) * s) * 1099511628211u;
  return h;
}
static void one_line(char *s) {
  for (; *s; s++) if (*s == '\n' || *s == '\t' || *s == '\r') *s = ' ';
}

/* ── pages ─────────────────────────────────────────────────────────── */
static Chap *cur(void) {
  return B ? book_part(B, g_at.part, &V) : NULL;
}
static int alone(const Chap *c) {                      /* a cover or a plate: a picture and nothing else */
  return c->npages == 1 && c->nchars <= 1;
}
static int right_left(void) {                          /* the next page is on the left */
  Chap *c = cur();
  if (c && !B->fixed && !alone(c)) g_rl = c->vert;     /* a picture goes with the text around it */
  return g_rl;
}
static int cur_page(void) {
  Chap *c = cur();
  int p = c ? part_page(c, g_at.ch) : 0;
  return g_two && !B->fixed ? p & ~1 : p;
}
static double progress(void) {
  Chap *c = cur();
  if (!c) return 0;
  double a = B->part[g_at.part].at, z = g_at.part + 1 < B->nparts ? B->part[g_at.part + 1].at : 1;
  int last = g_at.part == B->nparts - 1 && cur_page() + (g_two ? 2 : 1) >= c->npages;
  return last ? 1 : a + (z - a) * (c->nchars ? (double)g_at.ch / c->nchars : 0);
}
static int toc_now(void) {                             /* the entry of the contents we are in, or -1 */
  int r = -1;
  Chap *c = cur();
  int end = c ? page_start(c, cur_page() + (g_two ? 2 : 1)) : 0;
  if (c && cur_page() + (g_two ? 2 : 1) >= c->npages) end = c->nchars + 1;
  for (int i = 0; B && i < B->ntoc; i++) {
    const Toc *t = &B->toc[i];
    if (t->part < 0 || t->part > g_at.part) continue;
    if (t->part == g_at.part && t->frag && c) {
      int a = part_anchor(c, t->frag);
      if (a >= end && a > g_at.ch) continue;
    }
    if (r < 0 || t->part >= B->toc[r].part) r = i;
  }
  return r;
}
static void moved(void) {
  g_dirty = 1;
  if (K) {
    K->at = g_at;
    K->pct = (int)(progress() * 100 + .5);
    K->when = (long long)time(NULL);
  }
  g_save = 1;
  redraw();
}
static void sel_clear(void) {
  if (g_sel.a < g_sel.b) g_dirty = 1;
  g_sel.a = g_sel.b = 0;
  g_sel.mark = -1;
  if (g_pop) show(E_POP, 0), luna_focus_element(-1);
  g_pop = 0;
  redraw();
}
static void go(int part, int ch) {
  if (!B) return;
  sel_clear();
  g_at.part = CLAMP(part, 0, B->nparts - 1);
  g_at.ch = 0;
  Chap *c = cur();
  g_at.ch = CLAMP(ch, 0, c->nchars);
  moved();
}
static void leave(void) {                              /* so that "back" returns here */
  if (g_ntrail && !memcmp(&g_trail[g_ntrail - 1], &g_at, sizeof g_at)) return;
  if (g_ntrail == COUNT(g_trail)) memmove(g_trail, g_trail + 1, sizeof g_trail[0] * (size_t)--g_ntrail);
  g_trail[g_ntrail++] = g_at;
}
static void turn(int by) {
  Chap *c = cur();
  if (!c) return;
  if (B->fixed) {                                      /* a comic: the cover alone, then pairs */
    int p = g_at.part, step = g_two && !(by > 0 && p == 0) && !(by < 0 && p <= 1) ? 2 : 1;
    if (g_two && p && !(p & 1)) p--;
    if (by > 0 && p + step >= B->nparts) return;
    go(p + by * step, 0);
    return;
  }
  int p = cur_page() + by * (g_two ? 2 : 1);
  if (p >= c->npages) {
    if (g_at.part + 1 < B->nparts) go(g_at.part + 1, 0);
    else toast(_("This is the end of the book"));
  } else if (p < 0) {
    if (!g_at.part) return;
    g_at.part--;
    c = cur();
    p = c->npages - 1;
    if (g_two) p &= ~1;
    go(g_at.part, page_start(c, p));
  } else go(g_at.part, page_start(c, p));
}
static void media_play(const char *path);
static void go_link(const char *href) {
  if (!strncmp(href, "media:", 6)) {
    media_play(href + 6);
    return;
  }
  char f[300];
  int p = book_link(B, g_at.part, href, f, sizeof f);
  if (p < 0) {
    toast(_("This link leads out of the book"));
    return;
  }
  leave();
  g_at.part = p;
  g_at.ch = 0;
  Chap *c = cur();
  int a = *f ? part_anchor(c, f) : 0;
  go(p, a > 0 ? a : 0);
}
static void layout(void) {                             /* the size of a page from the window and the settings */
  Box s = el_box(g_el[E_STAGE]);
  View v = {0};
  int W = (int)(s.w * g_px), H = (int)(s.h * g_px), em = (int)((float)O.size * g_px);
  static const float mar[] = { .6f, 1, 1.7f };
  if (W < 40 || H < 40) return;
  int two = O.two ? O.two == 2 : s.w > s.h * 1.15f && s.w > 760;
  v.w = two ? W / 2 : W;
  v.h = H;
  v.size = (float)O.size * g_px;
  v.pitch = (float)O.pitch / 100;
  v.dot = g_px;
  v.wm = O.wm;
  v.font = O.font;
  v.ruby = O.ruby;
  v.mx = (int)(CLAMP((float)v.w * .075f, 14 * g_px, 80 * g_px) * mar[O.margin]);
  v.my = (int)(CLAMP((float)H * .06f, 14 * g_px, 60 * g_px) * mar[O.margin]);
  if (B) {                                             /* lines longer than 46 letters are hard to follow */
    Chap *c = book_part(B, g_at.part, &(View) {
      .wm = O.wm
    });
    int most = em * 46;
    if (!c->vert && v.w - 2 * v.mx > most) v.mx = (v.w - most) / 2;
    if (c->vert && v.h - 2 * v.my > most) v.my = (v.h - most) / 2;
  }
  if (memcmp(&v, &V, sizeof v) || two != g_two) {
    V = v;
    g_two = two;
    g_dirty = 1;
  }
}
static void draw_pages(void) {
  static uint8_t *px;
  static size_t cap;
  Chap *c = cur();
  const Ink *k = &themes[O.theme].ink;
  if (!c || !V.w) return;
  int w = g_two ? V.w * 2 : V.w, h = V.h, p = cur_page(), rl = right_left(), nm = 0;
  Mark *m = xrealloc(NULL, sizeof *m * (size_t)(K->nmark + 2));
  size_t n = (size_t)w * (size_t)h * 4, row = (size_t)w * 4;
  if (n > cap) px = xrealloc(px, cap = n);
  uint8_t *line = xrealloc(NULL, row);
  for (int i = 0; i < w; i++) line[i * 4] = (uint8_t)(k->paper >> 16), line[i * 4 + 1] = (uint8_t)(k->paper >> 8), line[i * 4 + 2] = (uint8_t)k->paper, line[i * 4 + 3] = 255;
  for (int y = 0; y < h; y++) memcpy(px + row * (size_t)y, line, row);
  if (g_hit_at >= 0 && g_hit_at < g_nhit && g_hit[g_hit_at].part == g_at.part) m[nm++] = (Mark) {
    g_hit[g_hit_at].ch, g_hit[g_hit_at].ch + g_hit[g_hit_at].n, k->mark
  };
  for (int i = 0; i < K->nmark; i++) if (K->mark[i].colour && K->mark[i].at.part == g_at.part) m[nm++] = (Mark) {
      K->mark[i].at.ch, K->mark[i].end, pens[O.theme > 1][K->mark[i].colour]
    };
  if (g_sel.a < g_sel.b && g_sel.part == g_at.part) m[nm++] = (Mark) {
    g_sel.a, g_sel.b, pens[O.theme > 1][0]
  };
  if (B->fixed) {
    int q = g_at.part;
    if (g_two && q && !(q & 1)) q--;
    c = book_part(B, q, &V);
    if (!g_two || (!q && B->nparts > 1)) {             /* one page, in the middle */
      View one = V;
      one.w = w;
      page_draw(B, book_part(B, q, &one), 0, k, px, w, h, 0, NULL, 0);
      book_part(B, q, &V);
    } else {
      page_draw(B, c, 0, k, px, w, h, rl ? V.w : 0, NULL, 0);
      if (q + 1 < B->nparts) page_draw(B, book_part(B, q + 1, &V), 0, k, px, w, h, rl ? 0 : V.w, NULL, 0);
    }
  } else if (g_two && alone(c)) {
    View one = V;
    one.w = w;
    page_draw(B, book_part(B, g_at.part, &one), 0, k, px, w, h, 0, NULL, 0);
    book_part(B, g_at.part, &V);
  } else if (g_two) {
    page_draw(B, c, p, k, px, w, h, rl ? V.w : 0, m, nm);
    page_draw(B, c, p + 1, k, px, w, h, rl ? 0 : V.w, m, nm);
  } else page_draw(B, c, p, k, px, w, h, 0, m, nm);
  free(m);
  for (int y = 0; y < h / 2; y++) {                    /* luna-ui wants the bottom row first */
    uint8_t *s = px + row * (size_t)y, *t = px + row * (size_t)(h - 1 - y);
    memcpy(line, s, row);
    memcpy(s, t, row);
    memcpy(t, line, row);
  }
  free(line);
  luna_update_texture_rgba("bepub-page", w, h, px);
  if (!g_shown) luna_set_background_image(g_el[E_PAGE], "bepub-page");
  g_shown = 1;
  luna_mark_visual_dirty(g_el[E_PAGE]);
}
/* the point of the window as a point of a page; its number, or -1 */
static int page_at(double x, double y, float *px, float *py) {
  Box s = el_box(g_el[E_STAGE]);
  int right;
  if (!B || !inside(s, x, y)) return -1;
  *px = (float)(x - s.x) * g_px;
  *py = (float)(y - s.y) * g_px;
  right = g_two && *px >= (float)V.w;
  if (right) *px -= (float)V.w;
  return cur_page() + (g_two ? right != right_left() : 0);
}

/* ── the bars and the side panel ───────────────────────────────────── */
#define ROW 40
static int list_count(void) {
  return !B ? 0 : g_side == S_TOC ? B->ntoc : g_side == S_FIND ? g_nhit : g_side == S_MARKS ? K->nmark : 0;
}
/* Only the rows that can be seen are elements: contents with thousands of entries scroll like short ones. */
static void list_draw(int force) {
  static int was_first, was_n = -1, was_now = -2;
  int e = g_el[E_LIST], n = list_count(), now = g_side == S_TOC ? toc_now() : g_side == S_FIND ? g_hit_at : -1;
  Box b = el_box(e);
  if (!g_side || !B || e < 0) return;
  int top = (int)elements[e].scroll_top / ROW - 12, rows = (int)(b.h > 10 ? b.h : 900) / ROW + 26;
  top = CLAMP(top - top % 8, 0, n > rows ? n - rows : 0);
  if (!force && top == was_first && n == was_n && now == was_now) return;
  was_first = top;
  was_n = n;
  was_now = now;
  Buf o = {0};
  int end = top + rows < n ? top + rows : n;
  buf_fmt(&o, "<div style=\"height:%dpx;flex-shrink:0\"></div>", top * ROW);
  for (int i = top; i < end; i++) {
    if (g_side == S_TOC) {
      const Toc *t = &B->toc[i];
      buf_fmt(&o, "<div class=\"row%s%s\" id=\"t-%d\" style=\"padding-left:%dpx\" onclick=\"cmd\"><span class=\"nm\">", i == now ? " on" : "", t->part < 0 ? " dim" : "", i, 14 + t->level * 16);
      hesc(&o, t->title);
      buf_fmt(&o, "</span><span class=\"pc\">%d%%</span></div>", t->part < 0 ? 0 : (int)(B->part[t->part].at * 100));
    } else if (g_side == S_FIND) {
      buf_fmt(&o, "<div class=\"row%s\" id=\"r-%d\" onclick=\"cmd\"><span class=\"nm\">", i == now ? " on" : "", i);
      hesc(&o, g_hit[i].text);
      buf_fmt(&o, "</span><span class=\"pc\">%d%%</span></div>", (int)(B->part[g_hit[i].part].at * 100));
    } else {
      buf_str(&o, "<div class=\"row\">");
      if (K->mark[i].colour) buf_fmt(&o, "<div class=\"pen\" style=\"background:#%06x\"></div>", pens[O.theme > 1][K->mark[i].colour]);
      buf_fmt(&o, "<span class=\"nm\" id=\"m-%d\" onclick=\"cmd\">", i);
      if (K->mark[i].note) {
        hesc(&o, K->mark[i].note);
        buf_str(&o, " — ");
      }
      hesc(&o, K->mark[i].text);
      buf_fmt(&o, "</span><span class=\"pc\">%d%%</span><div class=\"tb\" id=\"x-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span></div></div>", (int)(B->part[CLAMP(K->mark[i].at.part, 0, B->nparts - 1)].at * 100), i, ic(0xf00d));
    }
  }
  buf_fmt(&o, "<div style=\"height:%dpx;flex-shrink:0\"></div>", (n - end) * ROW);
  if (!n) buf_fmt(&o, "<div class=\"none\">%s</div>", g_side == S_TOC ? _("This book has no contents") : g_side == S_MARKS ? _("Nothing here yet. B adds a bookmark; drag over the text to mark it or to write a note") : !*g_find ? _("Type a word and press Enter") : g_find_part >= 0 ? _("Searching…") : _("Not found"));
  float keep = elements[e].scroll_top;
  html(E_LIST, o.p);
  set_scroll_top(e, keep, 1);
  free(o.p);
}
static void list_show_now(void) {                      /* scrolls to where we are */
  int now = g_side == S_TOC ? toc_now() : -1, e = g_el[E_LIST];
  if (now < 0) return;
  Box b = el_box(e);
  float y = (float)now * ROW - (b.h > 10 ? b.h : 600) * .4f;
  set_scroll_top(e, y < 0 ? 0 : y, 1);
  list_draw(1);
}
static void side_set(int s) {
  g_side = s;
  show(E_SIDE, s != 0);
  show(E_FBOX, s == S_FIND);
  set_cls("p-toc", s == S_TOC);
  set_cls("p-find", s == S_FIND);
  set_cls("p-marks", s == S_MARKS);
  g_drawn_side = -1;
  if (s == S_FIND) luna_focus_element(by_id("q"));
  else luna_focus_element(-1);
  luna_mark_layout_dirty();
  redraw();
}
static int marked(void) {                              /* the bookmark on the pages that show, or -1 */
  Chap *c = cur();
  int p = cur_page(), a, z;
  if (!c) return -1;
  a = page_start(c, p);
  z = p + (g_two ? 2 : 1) < c->npages ? page_start(c, p + (g_two ? 2 : 1)) : c->nchars + 1;
  for (int i = 0; i < K->nmark; i++) if (!K->mark[i].colour && K->mark[i].at.part == g_at.part && K->mark[i].at.ch >= a && K->mark[i].at.ch < z) return i;
  return -1;
}
static void mark_del(int i) {
  sel_clear();
  free(K->mark[i].note);
  memmove(&K->mark[i], &K->mark[i + 1], sizeof K->mark[0] * (size_t)(--K->nmark - i));
  g_save = g_dirty = 1;
  g_drawn_side = -1;
}
static void bars(void) {
  char t[400], u[32];
  if (!B) return;
  double f = progress();
  Chap *c = cur();
  int i = toc_now(), rl = right_left(), left = c->npages - cur_page() - (g_two ? 2 : 1);
  luna_set_text(g_el[E_TITLE], i >= 0 ? B->toc[i].title : B->title);
  if (g_drag) f = CLAMP(f, 0, 1);
  snprintf(t, sizeof t, "left:%.2f%%;width:%.2f%%", rl ? 100 - f * 100 : 0, f * 100);
  luna_dom_set_attr(g_el[E_FILL], "style", t);
  snprintf(u, sizeof u, "%.1f%%", f * 100);
  luna_set_text(g_el[E_INFO], u);
  if (B->fixed) snprintf(t, sizeof t, "%d / %d", g_at.part + 1, B->nparts);
  else if (left > 0) snprintf(t, sizeof t, _("%d pages left in this chapter"), left);
  else snprintf(t, sizeof t, "%s", _("End of the chapter"));
  luna_set_text(g_el[E_LEFT], t);
  set_cls("c-mark", marked() >= 0);
  show(E_BACK, g_ntrail > 0);
}
static void seg_row(Buf *o, const char *label, const char *id, int on, const char *const *l, int n) {
  buf_fmt(o, "<div class=\"sr\"><div class=\"sl\">%s</div><div class=\"segs\">", label);
  for (int i = 0; i < n; i++) buf_fmt(o, "<div class=\"seg%s\" id=\"%s-%d\" onclick=\"cmd\">%s</div>", i == on ? " on" : "", id, i, _(l[i]));
  buf_str(o, "</div></div>");
}
static void settings(void) {
  static const char *const fonts[] = { "Mincho", "Gothic", "The book's own" }, *const wm[] = { "As the book says", "Top to bottom", "Left to right" }, *const mar[] = { "Narrow", "Normal", "Wide" }, *const pages[] = { "Automatic", "1 page", "2 pages" }, *const ruby[] = { "Hide", "Show" };
  Buf o = {0};
  show(E_SET, g_set_on);
  if (!g_set_on) return;
  buf_fmt(&o, "<div class=\"sr\"><div class=\"sl\">%s</div><div class=\"segs\"><div class=\"seg\" id=\"c-smaller\" onclick=\"cmd\" style=\"font-size:12px\">A</div><div class=\"num\">%d</div><div class=\"seg\" id=\"c-larger\" onclick=\"cmd\" style=\"font-size:18px\">A</div></div></div>", _("Letters"), O.size);
  buf_fmt(&o, "<div class=\"sr\"><div class=\"sl\">%s</div><div class=\"segs\"><div class=\"seg\" id=\"c-tighter\" onclick=\"cmd\">−</div><div class=\"num\">%.2f</div><div class=\"seg\" id=\"c-looser\" onclick=\"cmd\">+</div></div></div>", _("Line spacing"), (double)O.pitch / 100);
  seg_row(&o, _("Typeface"), "s-font", O.font, fonts, 3);
  seg_row(&o, _("Text direction"), "s-wm", O.wm, wm, 3);
  seg_row(&o, _("Pages"), "s-two", O.two, pages, 3);
  seg_row(&o, _("Margins"), "s-margin", O.margin, mar, 3);
  seg_row(&o, _("Readings"), "s-ruby", O.ruby, ruby, 2);
  buf_fmt(&o, "<div class=\"sr\"><div class=\"sl\">%s</div><div class=\"segs\">", _("Colours"));
  for (int i = 0; i < COUNT(themes); i++) buf_fmt(&o, "<div class=\"sw%s\" id=\"s-theme-%d\" title=\"%s\" style=\"background:#%06x;color:#%06x\" onclick=\"cmd\">%s</div>", i == O.theme ? " on" : "", i, _(themes[i].name), themes[i].ink.paper, themes[i].ink.ink, lang_is_ja() ? "文" : "A");
  buf_str(&o, "</div></div>");
  html(E_SET, o.p);
  free(o.p);
}
static void theme_set(void) {
  int e = g_el[E_APP];
  luna_update_classes(e, "sepia dark black", themes[O.theme].cls);
}
static int known_cmp(const void *a, const void *b) {
  const Known *x = &g_known[*(const int *)a], *y = &g_known[*(const int *)b];
  return (x->when < y->when) - (x->when > y->when);
}
static int file_there(const char *p) {
#ifdef _WIN32
  wchar_t w[1100];
  return MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 1100) && GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
#else
  struct stat st;
  return !stat(p, &st) && S_ISREG(st.st_mode);
#endif
}
static void home(void) {                               /* what shows while no book is open, or the files */
  Buf o = {0};
  show(E_HOME, !B || g_files_on);
  if (B && !g_files_on) return;
  buf_str(&o, "<div class=\"hw\">");
#ifdef OWN_FILES
  if (g_files_on) {
    DIR *d = opendir(g_dir);
    struct dirent *e;
    struct stat st;
    char p[1400];
    g_nfile = 0;
    if (!g_file) g_file = xalloc(1000 * sizeof *g_file);
    while (d && (e = readdir(d)) && g_nfile < 1000) {
      if (e->d_name[0] == '.' || strlen(e->d_name) > 253) continue;
      snprintf(p, sizeof p, "%s/%s", g_dir, e->d_name);
      int dir = !stat(p, &st) && S_ISDIR(st.st_mode);
      if (dir || same_ext(p, "epub")) snprintf(g_file[g_nfile++], sizeof *g_file, "%.253s%s", e->d_name, dir ? "/" : "");
    }
    if (d) closedir(d);
    qsort(g_file, (size_t)g_nfile, sizeof *g_file, file_cmp);
    buf_fmt(&o, "<div class=\"ht\"><span class=\"h2\">%s</span><div class=\"btn\" id=\"c-files-off\" onclick=\"cmd\">%s</div></div><div class=\"path\" translate=\"no\">", _("Open a book"), _("Cancel"));
    hesc(&o, g_dir);
    buf_fmt(&o, "</div><div class=\"card\" id=\"f-up\" onclick=\"cmd\"><span class=\"ic ci\">%s</span><span class=\"cn\">%s</span></div>", ic(0xf062), _("Up one folder"));
    for (int i = 0; i < g_nfile; i++) {
      buf_fmt(&o, "<div class=\"card\" id=\"f-%d\" onclick=\"cmd\"><span class=\"ic ci\">%s</span><span class=\"cn\" translate=\"no\">", i, ic(g_file[i][strlen(g_file[i]) - 1] == '/' ? 0xf07b : 0xf02d));
      hesc(&o, g_file[i]);
      buf_str(&o, "</span></div>");
    }
    buf_str(&o, "</div>");
    html(E_HOME, o.p);
    free(o.p);
    return;
  }
#endif
  buf_fmt(&o, "<div class=\"big\"><span class=\"ic\">%s</span></div><div class=\"h1\">" EP_NAME "</div><div class=\"sub\">%s</div><div class=\"btn go\" id=\"c-open\" onclick=\"cmd\"><span class=\"ic\">%s</span>&nbsp; %s</div>", ic(0xf518), _("Open an EPUB, or drop one on the window"), ic(0xf07c), _("Open a book"));
  int *ix = xalloc(sizeof(int) * (size_t)(g_nknown + 1)), n = 0;
  for (int i = 0; i < g_nknown; i++) if (*g_known[i].path && file_there(g_known[i].path)) ix[n++] = i;
  qsort(ix, (size_t)n, sizeof *ix, known_cmp);
  if (n) buf_fmt(&o, "<div class=\"h2\" style=\"margin:26px 0 8px 0;align-self:flex-start\">%s</div>", _("Continue reading"));
  for (int i = 0; i < n && i < 12; i++) {
    const Known *k = &g_known[ix[i]];
    buf_fmt(&o, "<div class=\"card\" id=\"k-%d\" onclick=\"cmd\"><span class=\"ic ci\">%s</span><span class=\"cn\" translate=\"no\">", ix[i], ic(0xf02d));
    hesc(&o, *k->title ? k->title : base_name(k->path));
    buf_fmt(&o, "</span><span class=\"pc\">%d%%</span></div>", k->pct);
  }
  free(ix);
  buf_str(&o, "</div>");
  html(E_HOME, o.p);
  free(o.p);
}

/* ── opening ───────────────────────────────────────────────────────── */
static void book_show(const char *path) {
  char err[300], full[1024];
  size_t n;
  full_path(path, full, sizeof full);
  unsigned char *d = file_map(full, &n);
  Book *b = d ? book_open(d, n, err, sizeof err) : NULL;
  if (!b) {
    if (d) file_unmap(d, n);
    toast(d ? err : _("The file could not be read"));
    return;
  }
  if (g_save) state_save();
  sel_clear();
  if (B) {
    book_free(B);
    file_unmap(g_data, g_size);
  }
  B = b;
  g_data = d;
  g_size = n;
  uint64_t key = book_key(b);
  int i;
  K = known_add(key);
  K->key = key;
  snprintf(K->path, sizeof K->path, "%s", full);
  snprintf(K->title, sizeof K->title, "%s", *b->title ? b->title : base_name(full));
  one_line(K->path);
  one_line(K->title);
  g_nhit = g_ntrail = g_files_on = 0;
  g_hit_at = g_find_part = -1;
  *g_find = 0;
  g_at.part = CLAMP(K->at.part, 0, b->nparts - 1);
  g_at.ch = K->at.ch < 0 ? 0 : K->at.ch;
  g_drawn_side = -1;
  g_rl = b->rtl;
  for (i = 0; !b->rtl && !b->fixed && i < 12 && i < b->nparts; i++) {   /* many vertical books do not say so */
    const Chap *c = book_part(b, i, &(View) {
      .wm = O.wm
    });
    if (c->nchars < 60) continue;
    g_rl = c->vert;
    break;
  }
  home();
  layout();
  moved();
}
#ifdef __EMSCRIPTEN__
EM_JS(void, web_open, (void), {
  const i = document.createElement('input'); i.type = 'file'; i.accept = '.epub,application/epub+zip';
  i.onchange = () => { if (i.files[0]) Module.bepub(i.files[0]); }; i.click();
});
EM_JS(void, web_setup, (void), {
  Module.bepub = async f => { FS.writeFile('/book.epub', new Uint8Array(await f.arrayBuffer())); _web_opened(); };
  addEventListener('dragover', e => e.preventDefault()); addEventListener('drop', e => { e.preventDefault(); if (e.dataTransfer.files[0]) Module.bepub(e.dataTransfer.files[0]); });
  addEventListener('pagehide', () => _web_leave());
});
EMSCRIPTEN_KEEPALIVE void web_opened(void) {
  post("open:/book.epub");
}
EMSCRIPTEN_KEEPALIVE void web_leave(void) {
  if (g_save) state_save();
}
#endif
static void ask_open(void) {
#if defined(__APPLE__) && !MOBILE
  NSOpenPanel *p = [NSOpenPanel openPanel];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  p.allowedFileTypes = @[ @"epub" ];
#pragma clang diagnostic pop
  if ([p runModal] == NSModalResponseOK && p.URL) book_show(p.URL.fileSystemRepresentation);
#elif defined(_WIN32)
  wchar_t f[1024];
  char u[3100];
  OPENFILENAMEW o;
  memset(&o, 0, sizeof o);
  f[0] = 0;
  o.lStructSize = sizeof o;
  o.lpstrFile = f;
  o.nMaxFile = 1024;
  o.Flags = OFN_NOCHANGEDIR | OFN_FILEMUSTEXIST;
  o.lpstrFilter = L"EPUB\0*.epub\0All files\0*.*\0";
  if (GetOpenFileNameW(&o) && WideCharToMultiByte(CP_UTF8, 0, f, -1, u, sizeof u, NULL, NULL)) book_show(u);
#elif defined(__EMSCRIPTEN__)
  web_open();
#else
  if (!*g_dir) {
    const char *h = getenv("HOME");
#ifdef __ANDROID__
    h = luna_android_activity() ? luna_android_activity()->externalDataPath : NULL;
#endif
    char *s;
    if (K && *K->path) {
      snprintf(g_dir, sizeof g_dir, "%s", K->path);
      if ((s = strrchr(g_dir, '/')) && s != g_dir) *s = 0;
    } else snprintf(g_dir, sizeof g_dir, MOBILE && !getenv("ANDROID_ROOT") ? "%s/Documents" : "%s", h && *h ? h : "/");
  }
  g_files_on = 1;
  home();
#endif
}

/* ── searching the whole book, a few parts in every frame ──────────── */
static void find_start(void) {
  snprintf(g_find, sizeof g_find, "%s", val("q"));
  g_nhit = 0;
  g_hit_at = -1;
  g_find_part = B && *g_find ? 0 : -1;
  g_dirty = 1;
  g_drawn_side = -1;
  redraw();
}
static void find_go(int i) {
  if (i < 0 || i >= g_nhit) return;
  if (g_hit_at < 0) leave();
  g_hit_at = i;
  go(g_hit[i].part, g_hit[i].ch);
  if (g_side == S_FIND) {                              /* its line stays in sight */
    int e = g_el[E_LIST];
    float y = (float)i * ROW, h = el_box(e).h, t = elements[e].scroll_top;
    if (y < t || y + ROW > t + h) set_scroll_top(e, y < h * .4f ? 0 : y - h * .4f, 1);
  }
}
static void find_step(void) {
  double end = luna_platform_time() + .012;
  if (g_find_part < 0) return;
  while (g_find_part < B->nparts && luna_platform_time() < end && g_nhit < 2000) {
    int a = 0, n;
    char t[200];
    while (g_nhit < 2000 && (a = part_find(B, g_find_part, g_find, a, &n, t, sizeof t)) >= 0) {
      if (g_nhit == g_chit) g_hit = xrealloc(g_hit, sizeof *g_hit * (size_t)(g_chit = g_chit ? g_chit * 2 : 64));
      g_hit[g_nhit].part = g_find_part;
      g_hit[g_nhit].ch = a;
      g_hit[g_nhit].n = n;
      memcpy(g_hit[g_nhit++].text, t, sizeof t);
      a += n;
    }
    g_find_part++;
  }
  if (g_find_part >= B->nparts || g_nhit >= 2000) {
    char t[80];
    g_find_part = -1;
    if (g_nhit) {
      snprintf(t, sizeof t, _("%d places"), g_nhit);
      toast(t);
    }
  }
  g_drawn_side = -1;
  redraw();
}

/* ── sound and film: played by the program of the system ────────────── */
static int is_media(const char *path, const unsigned char *d, size_t n) {   /* a book must not open anything else */
  static const char *const ext[] = { "mp3", "m4a", "m4b", "aac", "ogg", "oga", "opus", "wav", "flac", "mp4", "m4v", "webm", "ogv", "mov" };
  int i = 0;
  while (i < COUNT(ext) && !same_ext(path, ext[i])) i++;
  return i < COUNT(ext) && n > 12 && (!memcmp(d, "ID3", 3) || (d[0] == 0xFF && d[1] >= 0xE0) || !memcmp(d + 4, "ftyp", 4) || !memcmp(d + 4, "moov", 4) || !memcmp(d + 4, "mdat", 4) || !memcmp(d + 4, "wide", 4) || !memcmp(d, "OggS", 4) || !memcmp(d, "RIFF", 4) || !memcmp(d, "fLaC", 4) || !memcmp(d, "\x1A\x45\xDF\xA3", 4));
}
#ifdef __EMSCRIPTEN__
EM_JS(void, web_play, (const unsigned char *d, int n, int film), {
  const url = URL.createObjectURL(new Blob([HEAPU8.slice(d, d + n)])), o = document.createElement('div'), v = document.createElement(film ? 'video' : 'audio');
  o.style.cssText = 'position:fixed;inset:0;z-index:99;background:rgba(0,0,0,.7);display:flex;align-items:center;justify-content:center';
  v.style.cssText = 'max-width:94%;max-height:90%'; v.controls = true; v.src = url;
  const shut = () => { v.pause(); o.remove(); URL.revokeObjectURL(url); };
  o.onclick = e => { if (e.target === o) shut(); }; o.append(v); document.body.append(o); v.play().catch(() => {});
});
#elif !MOBILE
static char g_mdir[1100], (*g_mfile)[1200];            /* our own folder and the files in it */
static int g_nmfile;
static int media_file(char *o, size_t cap, const char *path, const unsigned char *d, size_t n) {
  unsigned h = 2166136261u;
  for (const char *s = path; *s; s++) h = (h ^ (unsigned char) * s) * 16777619u;
  if (!*g_mdir) {
#ifdef _WIN32
    wchar_t w[600];
    char u[1000];
    if (!GetTempPathW(600, w) || !WideCharToMultiByte(CP_UTF8, 0, w, -1, u, sizeof u, NULL, NULL)) return 0;
    snprintf(g_mdir, sizeof g_mdir, "%sbepub-%lu", u, (unsigned long)GetCurrentProcessId());
    if (!MultiByteToWideChar(CP_UTF8, 0, g_mdir, -1, w, 600) || (_wmkdir(w) && errno != EEXIST)) return *g_mdir = 0;
#else
    const char *t = getenv("TMPDIR");
    snprintf(g_mdir, sizeof g_mdir, "%.1000s/bepub-XXXXXX", t && *t == '/' ? t : "/tmp");
    if (!mkdtemp(g_mdir)) return *g_mdir = 0;
#endif
  }
  snprintf(o, cap, "%s/%08x%s", g_mdir, h, strrchr(path, '.'));
  for (int i = 0; i < g_nmfile; i++) if (!strcmp(g_mfile[i], o)) return 1;
  if (!file_write(o, d, n)) return 0;
  g_mfile = xrealloc(g_mfile, sizeof *g_mfile * (size_t)(g_nmfile + 1));
  snprintf(g_mfile[g_nmfile++], sizeof *g_mfile, "%s", o);
  return 1;
}
static void media_clean(void) {
  for (int i = 0; i < g_nmfile; i++) remove(g_mfile[i]);
  if (*g_mdir) rmdir(g_mdir);
  g_nmfile = 0;
  *g_mdir = 0;
}
static int media_open(const char *p) {
#ifdef _WIN32
  wchar_t w[1300];
  return MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 1300) && (INT_PTR)ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL) > 32;
#else
  pid_t k = fork();
  if (!k) {                                            /* a grandchild, so nobody has to wait for it */
    if (!fork()) {
      setsid();
#ifdef __APPLE__
      execlp("open", "open", p, (char *)NULL);
#else
      execlp("xdg-open", "xdg-open", p, (char *)NULL);
#endif
      _exit(127);
    }
    _exit(0);
  }
  if (k > 0) waitpid(k, NULL, 0);
  return k > 0;
#endif
}
#endif
static void media_play(const char *path) {
  size_t n = 0;
  unsigned char *d = book_file(B, path, &n);
  if (!d || !is_media(path, d, n)) toast(_("This kind of sound or film cannot be played"));
  else {
#ifdef __EMSCRIPTEN__
    web_play(d, (int)n, same_ext(path, "mp4") || same_ext(path, "m4v") || same_ext(path, "webm") || same_ext(path, "ogv") || same_ext(path, "mov"));
#elif MOBILE
    toast(_("This kind of sound or film cannot be played"));
#else
    char p[1200];
    toast(media_file(p, sizeof p, path, d, n) && media_open(p) ? _("Opened in the player of the system") : _("This kind of sound or film cannot be played"));
#endif
  }
  free(d);
}

/* ── selected text, marked passages and notes ──────────────────────── */
static void pop_show(int how) {                        /* what can be done with the selection, next to it */
  Buf o = {0};
  const Mk *m = g_sel.mark >= 0 ? &K->mark[g_sel.mark] : NULL;
  Box s = el_box(g_el[E_STAGE]), mid = el_box(by_id("mid"));
  char t[100];
  float w = s.w < 372 ? s.w - 12 : 360, h = how == 2 ? 58 : m && m->note ? 100 : 54, x, y;
  g_pop = how;
  if (how == 2) {
    buf_fmt(&o, "<div class=\"pr\"><input id=\"note\" type=\"text\" placeholder=\"%s\"><div class=\"seg on\" id=\"c-noteok\" onclick=\"cmd\">%s</div></div>", _("Write a note"), _("Save"));
  } else {
    if (m && m->note) {
      buf_str(&o, "<div class=\"nt\">");
      hesc(&o, m->note);
      buf_str(&o, "</div>");
    }
    buf_str(&o, "<div class=\"pr\">");
    for (int i = 1; i < 5; i++) buf_fmt(&o, "<div class=\"dot%s\" id=\"h-%d\" title=\"%s\" style=\"background:#%06x\" onclick=\"cmd\"></div>", m && m->colour == i ? " on" : "", i, _("Mark"), pens[O.theme > 1][i]);
#define PB(id, title, icon) buf_fmt(&o, "<div class=\"tb\" id=\"%s\" title=\"%s\" onclick=\"cmd\"><span class=\"ic\">%s</span></div>", id, _(title), ic(icon))
    buf_str(&o, "<div style=\"flex:1\"></div>");
    PB("c-copy", "Copy", 0xf0c5);
    PB("c-note", "Note", 0xf304);
    PB("c-lookup", "Search the whole book", 0xf002);
    if (m) PB("c-unmark", "Delete", 0xf2ed);
#undef PB
    buf_str(&o, "</div>");
  }
  html(E_POP, o.p);
  free(o.p);
  x = CLAMP((float)g_popx - w / 2, s.x + 6, s.x + EP_MAX(s.w - w - 6, 6));
  y = (float)g_popy + 18 + h > s.y + s.h ? (float)g_popy - 18 - h : (float)g_popy + 18;
  snprintf(t, sizeof t, "left:%.0fpx;top:%.0fpx;width:%.0fpx", x - mid.x, EP_MAX(y, s.y + 6) - mid.y, w);
  luna_dom_set_attr(g_el[E_POP], "style", t);
  show(E_POP, 1);
  if (how == 2) {
    int e = by_id("note");
    luna_set_value(e, m && m->note ? m->note : "");
    luna_focus_element(e);
  }
  luna_mark_layout_dirty();
  redraw();
}
static int sel_there(void) {
  return B && g_sel.a < g_sel.b && g_sel.part == g_at.part;
}
/* The character next to a point of the window, which may lie outside of the page; -1: there is no text */
static int char_at(double x, double y, float *off) {
  Box s = el_box(g_el[E_STAGE]);
  float px, py;
  Chap *c = cur();
  if (!c || B->fixed || alone(c)) return -1;
  int p = page_at(CLAMP(x, s.x + 1, s.x + s.w - 2), CLAMP(y, s.y + 1, s.y + s.h - 2), &px, &py);
  return p < 0 ? -1 : part_at(c, p, px, py, off);
}
static void sel_begin(double x, double y) {
  float off;
  g_px0 = x;
  g_py0 = y;
  g_sel.from = char_at(x, y, &off);
}
static void sel_to(double x, double y) {
  float off;
  int k = g_sel.from < 0 ? -1 : char_at(x, y, &off);
  if (k < 0) return;
  int a = k < g_sel.from ? k : g_sel.from, b = k < g_sel.from ? g_sel.from : k;
  g_popx = x;
  g_popy = y;
  if (a == g_sel.a && b == g_sel.b && g_sel.part == g_at.part) return;
  g_sel.part = g_at.part;
  g_sel.a = a;
  g_sel.b = b;
  g_sel.mark = -1;
  g_dirty = 1;
  redraw();
}
static void sel_word(double x, double y) {             /* a long touch, or the right button */
  float off;
  int k = char_at(x, y, &off);
  if (k < 0) return;
  if (g_set_on) g_set_on = 0, settings();
  g_sel.part = g_at.part;
  g_sel.mark = -1;
  part_word(cur(), k, &g_sel.a, &g_sel.b);
  g_sel.from = g_sel.a;
  g_popx = x;
  g_popy = y;
  g_dirty = 1;
  redraw();
}
static char *sel_text(void) {                          /* free */
  Buf o = {0};
  part_copy(cur(), g_sel.a, g_sel.b, &o);
  return o.p;
}
static void sel_mark(int colour) {                     /* marks the selection, or changes the colour of the passage */
  if (g_sel.mark < 0) {
    for (int i = 0; i < K->nmark; i++) if (K->mark[i].colour && K->mark[i].at.part == g_sel.part && K->mark[i].at.ch == g_sel.a && K->mark[i].end == g_sel.b) g_sel.mark = i;
  }
  if (g_sel.mark < 0) {
    Pos at = { g_sel.part, g_sel.a };
    Mk *m = mark_add(K, at);
    int n = g_sel.b - g_sel.a;
    m->end = g_sel.b;
    part_text(cur(), g_sel.a, n < 34 ? n : 34, m->text, sizeof m->text);
    if (!*m->text) snprintf(m->text, sizeof m->text, "%.110s", _("Picture"));
    one_line(m->text);
    g_sel.mark = (int)(m - K->mark);
  }
  K->mark[g_sel.mark].colour = colour;
  g_save = g_dirty = 1;
  g_drawn_side = -1;
}
static void note_save(void) {
  char *t = strdup(val("note"));
  if (!t) return;
  one_line(t);
  if (*t || g_sel.mark >= 0) {
    if (g_sel.mark < 0) sel_mark(1);
    Mk *m = &K->mark[g_sel.mark];
    if (strcmp(m->note ? m->note : "", t)) {
      free(m->note);
      m->note = *t ? strdup(t) : NULL;
      g_save = 1;
      g_drawn_side = -1;
    }
  }
  free(t);
}
static void sel_done(void) {                           /* a click elsewhere: what was typed is kept */
  if (g_pop == 2) note_save();
  sel_clear();
}

/* ── commands ──────────────────────────────────────────────────────── */
static void option(int *o, int v) {
  *o = v;
  g_save = 1;
  layout();
  g_dirty = 1;
  settings();
  theme_set();
  redraw();
}
static void run(const char *c) {
  const char *d = strrchr(c, '-');
  int n = d ? atoi(d + 1) : 0;
#define IS(s) (!strcmp(c, s))
#define PRE(s) (!strncmp(c, s, sizeof(s) - 1))
  if (PRE("open:")) book_show(c + 5);
  else if (IS("c-open")) ask_open();
  else if (IS("c-files-off")) g_files_on = 0, home();
#ifdef OWN_FILES
  else if (IS("f-up")) {
    char *s = strrchr(g_dir, '/');
    if (s) s[s == g_dir] = 0;
    home();
  }
  else if (PRE("f-") && n < g_nfile) {
    char p[1400];
    size_t l = strlen(g_file[n]);
    snprintf(p, sizeof p, "%s/%s", strcmp(g_dir, "/") ? g_dir : "", g_file[n]);
    if (g_file[n][l - 1] == '/') {
      if (strlen(p) < sizeof g_dir) {
        p[strlen(p) - 1] = 0;
        strcpy(g_dir, p);
      }
      home();
    } else book_show(p);
  }
#endif
  else if (PRE("k-") && n < g_nknown) {
    char p[1024];
    strcpy(p, g_known[n].path);
    book_show(p);
  }
  else if (IS("c-dark")) option(&O.theme, O.theme < 2 ? 2 : 0);
  else if (IS("c-full")) luna_platform_set_fullscreen(!luna_platform_is_fullscreen());
  else if (!B) return;
  else if (IS("c-next")) turn(1);
  else if (IS("c-prev")) turn(-1);
  else if (IS("c-toc") || IS("p-toc")) side_set(g_side == S_TOC && *c == 'c' ? S_NONE : S_TOC);
  else if (IS("c-find") || IS("p-find")) side_set(g_side == S_FIND && *c == 'c' ? S_NONE : S_FIND);
  else if (IS("p-marks")) side_set(S_MARKS);
  else if (IS("c-side")) side_set(S_NONE);
  else if (IS("c-go")) find_start();
  else if (IS("c-hprev") || IS("c-hnext")) {
    if (g_nhit) find_go((g_hit_at + (c[3] == 'n' ? 1 : g_hit_at < 0 ? 0 : g_nhit - 1)) % g_nhit);
  }
  else if (IS("c-set")) g_set_on = !g_set_on, settings();
  else if (IS("c-back")) {
    if (g_ntrail) {
      Pos p = g_trail[--g_ntrail];
      go(p.part, p.ch);
    }
  }
  else if (IS("c-mark")) {
    int i = marked();
    if (i >= 0) mark_del(i), toast(_("Bookmark removed"));
    else {
      Chap *q = cur();
      Pos at = { g_at.part, page_start(q, cur_page()) };
      Mk *m = mark_add(K, at);
      part_text(q, at.ch, 34, m->text, sizeof m->text);
      if (!*m->text) snprintf(m->text, sizeof m->text, "%.110s", _("Picture"));
      one_line(m->text);
      if (g_sel.mark >= m - K->mark) g_sel.mark++;
      g_save = g_dirty = 1;
      g_drawn_side = -1;
      toast(_("Bookmark added"));
    }
  }
  else if (PRE("h-") && sel_there()) sel_mark(CLAMP(n, 1, 4)), sel_clear();
  else if (IS("c-copy") && sel_there()) {
    char *t = sel_text();
    luna_clipboard_set(t);
    free(t);
    sel_clear();
    toast(_("Copied"));
  }
  else if (IS("c-note") && sel_there()) pop_show(2);
  else if (IS("c-noteok") && g_pop == 2) sel_done();
  else if (IS("c-unmark") && sel_there() && g_sel.mark >= 0) mark_del(g_sel.mark);
  else if (IS("c-lookup") && sel_there()) {
    char *t = sel_text(), u[200];
    one_line(t);
    snprintf(u, sizeof u, "%s", t);
    for (size_t l = strlen(u); l == sizeof u - 1 && l && (u[l] & 0xC0) == 0x80;) u[--l] = 0;
    free(t);
    sel_clear();
    side_set(S_FIND);
    luna_set_value(by_id("q"), u);
    find_start();
  }
  else if (IS("c-all") && !B->fixed && !alone(cur())) {
    Box st = el_box(g_el[E_STAGE]);
    sel_done();
    g_sel.part = g_at.part;
    g_sel.b = cur()->nchars;
    g_popx = st.x + st.w / 2;
    g_popy = st.y + st.h / 2;
    g_dirty = 1;
    pop_show(1);
  }
  else if (IS("c-smaller")) option(&O.size, CLAMP(O.size - (O.size > 30 ? 2 : 1), 10, 60));
  else if (IS("c-larger")) option(&O.size, CLAMP(O.size + (O.size >= 30 ? 2 : 1), 10, 60));
  else if (IS("c-tighter")) option(&O.pitch, CLAMP(O.pitch - 5, 140, 260));
  else if (IS("c-looser")) option(&O.pitch, CLAMP(O.pitch + 5, 140, 260));
  else if (PRE("s-font-")) option(&O.font, CLAMP(n, 0, 2));
  else if (PRE("s-wm-")) option(&O.wm, CLAMP(n, 0, 2));
  else if (PRE("s-two-")) option(&O.two, CLAMP(n, 0, 2));
  else if (PRE("s-margin-")) option(&O.margin, CLAMP(n, 0, 2));
  else if (PRE("s-ruby-")) option(&O.ruby, n != 0);
  else if (PRE("s-theme-")) option(&O.theme, CLAMP(n, 0, COUNT(themes) - 1));
  else if (PRE("t-") && n < B->ntoc && B->toc[n].part >= 0) {
    leave();
    g_at.part = B->toc[n].part;
    g_at.ch = 0;
    int a = B->toc[n].frag ? part_anchor(cur(), B->toc[n].frag) : 0;
    go(g_at.part, a > 0 ? a : 0);
    if (luna_window_width < 760) side_set(S_NONE);     /* the panel covers the page there */
  }
  else if (PRE("r-")) {
    find_go(n);
    if (luna_window_width < 760) side_set(S_NONE);
  }
  else if (PRE("m-") && n < K->nmark) {
    leave();
    go(K->mark[n].at.part, K->mark[n].at.ch);
    if (luna_window_width < 760) side_set(S_NONE);
  }
  else if (PRE("x-") && n < K->nmark) mark_del(n);
#undef IS
#undef PRE
}

/* ── pointer and keys ──────────────────────────────────────────────── */
static void slide(double x) {                          /* the line at the bottom: anywhere in the book */
  Box b = el_box(g_el[E_BAR]);
  double f = CLAMP((x - b.x) / (b.w > 1 ? b.w : 1), 0, 1);
  int p = 0;
  if (right_left()) f = 1 - f;
  while (p + 1 < B->nparts && B->part[p + 1].at <= f) p++;
  double z = p + 1 < B->nparts ? B->part[p + 1].at : 1, in = z > B->part[p].at ? (f - B->part[p].at) / (z - B->part[p].at) : 0;
  g_at.part = p;
  g_at.ch = 0;
  Chap *c = cur();
  go(p, page_start(c, part_page(c, (int)(in * c->nchars))));
}
static int over_page(double x, double y) {
  if (!B || !inside(el_box(g_el[E_STAGE]), x, y) || g_files_on) return 0;
  if (g_set_on && inside(el_box(g_el[E_SET]), x, y)) return 0;
  if (g_side && inside(el_box(g_el[E_SIDE]), x, y)) return 0;
  if (g_pop && inside(el_box(g_el[E_POP]), x, y)) return 0;
  return 1;
}
static void tap(double x, double y) {
  Box s = el_box(g_el[E_STAGE]);
  float px, py;
  if (g_set_on) {
    g_set_on = 0;
    settings();
    return;
  }
  if (sel_there()) {
    sel_done();
    return;
  }
  if (luna_focused_element() >= 0) luna_focus_element(-1);
  int p = page_at(x, y, &px, &py);
  const char *l = p >= 0 ? part_link(cur(), p, px, py) : NULL;
  if (l) {
    char t[900];
    snprintf(t, sizeof t, "%s", l);                    /* the part it is in may go */
    go_link(t);
    return;
  }
  float off = 1e9f;
  int k = char_at(x, y, &off);
  if (k >= 0 && off < V.size * .3f) for (int i = K->nmark - 1; i >= 0; i--) {   /* on a marked passage */
      const Mk *m = &K->mark[i];
      if (!m->colour || m->at.part != g_at.part || k < m->at.ch || k > m->end) continue;
      g_sel.part = g_at.part;
      g_sel.a = m->at.ch;
      g_sel.b = m->end;
      g_sel.mark = i;
      g_popx = x;
      g_popy = y;
      g_dirty = 1;
      pop_show(1);
      return;
    }
  int left = x < s.x + s.w / 2;
  turn(left == right_left() ? 1 : -1);
}
static int on_button(int button, int action, int mods, double x, double y, void *ud) {
  (void)mods;
  (void)ud;
  if (button == 3 && action == LUNA_PRESS) {           /* the side buttons of a mouse */
    post("c-back");
    return 1;
  }
  if (button == LUNA_MOUSE_BUTTON_RIGHT && over_page(x, y)) {
    if (action != LUNA_PRESS) return 1;
    if (!sel_there()) sel_word(x, y);
    g_popx = x;
    g_popy = y;
    if (sel_there() && !g_pop) pop_show(1);
    return 1;
  }
  if (button != LUNA_MOUSE_BUTTON_LEFT) return 0;
  if (action == LUNA_RELEASE) {
    int was = g_drag;
    g_drag = 0;
    if (was) redraw();
    if (was == 2) tap(x, y);                           /* the pointer has hardly moved */
    if (was == 3) {
      if (sel_there()) pop_show(1);
      else sel_clear();
    }
    return was;
  }
  Box b = el_box(g_el[E_BAR]);
  b.y -= 9;
  b.h += 18;
  if (B && !g_files_on && inside(b, x, y)) {
    leave();
    g_drag = 1;
    slide(x);
    return 1;
  }
  if (!over_page(x, y)) return 0;
  g_drag = 2;                                          /* the release belongs to it */
  sel_begin(x, y);
  return 1;
}
static int on_move(double x, double y, void *ud) {
  (void)ud;
  if (g_drag == 1) slide(x);
  if (g_drag == 2 && g_sel.from >= 0 && hypot(x - g_px0, y - g_py0) > 6) {
    if (sel_there()) sel_done();
    if (g_set_on) g_set_on = 0, settings();
    g_drag = 3;
  }
  if (g_drag == 3) sel_to(x, y);
  return g_drag != 0;
}
static int on_scroll(double dx, double dy, void *ud) {
  double x, y;
  (void)ud;
  luna_get_pointer(&x, &y);
  if (!over_page(x, y)) return 0;
  if (g_now - g_wheel_at > .4) g_wheel = 0;
  g_wheel_at = g_now;
  if (fabs(dx) > fabs(dy)) dy = right_left() ? -dx : dx;
  g_wheel -= (float)dy;
  if (fabsf(g_wheel) >= 1) {
    turn(g_wheel > 0 ? 1 : -1);
    g_wheel = 0;
  }
  return 1;
}
static int g_touch;                                     /* 1 a finger on the page, 2 on the line at the bottom, 3 it selects */
static double g_touch_at;
static int on_touch(const LunaTouchEvent *e, void *ud) {   /* a swipe turns the page, a tap does what a click does, a long touch selects */
  static int64_t id;
  (void)ud;
  if (e->phase == LUNA_TOUCH_DOWN) {
    Box b = el_box(g_el[E_BAR]);
    b.y -= 14;
    b.h += 28;
    if (g_touch) return 1;
    if (B && !g_files_on && inside(b, e->x, e->y)) leave(), g_touch = 2, slide(e->x);
    else if (over_page(e->x, e->y)) g_touch = 1;
    else return 0;
    id = e->id;
    sel_begin(e->x, e->y);
    g_touch_at = luna_platform_time();
    redraw();
    return 1;
  }
  if (!g_touch || e->id != id) return g_touch != 0;
  if (g_touch == 2 && e->phase == LUNA_TOUCH_MOVE) slide(e->x);
  if (e->phase == LUNA_TOUCH_MOVE && hypot(e->x - g_px0, e->y - g_py0) > 12) {
    if (g_touch == 3) sel_to(e->x, e->y);
    g_touch_at = 0;                                    /* it is a swipe */
  }
  if (e->phase == LUNA_TOUCH_CANCEL) g_touch = 0;
  if (e->phase == LUNA_TOUCH_UP) {
    double dx = e->x - g_px0, dy = e->y - g_py0;
    int was = g_touch;
    g_touch = 0;
    if (was == 2) return 1;
    if (was == 3) {
      if (sel_there()) pop_show(1);
      return 1;
    }
    if (fabs(dx) > 40 && fabs(dx) > fabs(dy)) turn((dx > 0) == right_left() ? 1 : -1);
    else if (fabs(dx) < 16 && fabs(dy) < 16) tap(e->x, e->y);
  }
  return 1;
}
static int on_key(int key, int sc, int action, int mods, void *ud) {
  int cmd = mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER), f = luna_focused_element();
  (void)sc;
  (void)ud;
  if (action == LUNA_RELEASE) return 0;
  if (key >= 'a' && key <= 'z') key -= 32;
  if (cmd && key == 'O') return post("c-open"), 1;
  if (cmd && key == 'F') return post("p-find"), 1;
  if (key == LUNA_KEY_ESCAPE) {
    if (g_set_on) g_set_on = 0, settings();
    else if (sel_there()) sel_clear();
    else if (g_files_on) post("c-files-off");
    else if (g_side) side_set(S_NONE);
    else if (luna_platform_is_fullscreen()) luna_platform_set_fullscreen(0);
    return 1;
  }
  if (f >= 0 && elements[f].is_input) {
    if ((key != LUNA_KEY_ENTER && key != LUNA_KEY_KP_ENTER) || luna_ime_composing()) return 0;
    if (g_pop == 2 && f == by_id("note")) return post("c-noteok"), 1;
    if (strcmp(g_find, val("q")) || !g_nhit) post("c-go");
    else post(mods & LUNA_MOD_SHIFT ? "c-hprev" : "c-hnext");
    return 1;
  }
  if (cmd && (key == '=' || key == '+' || key == ';')) return post("c-larger"), 1;
  if (cmd && key == '-') return post("c-smaller"), 1;
  if (cmd && key == 'C') return sel_there() ? post("c-copy"), 1 : 0;
  if (cmd && key == 'A') return post("c-all"), 1;
  if (cmd) return 0;
  switch (key) {
  case LUNA_KEY_LEFT: turn(right_left() ? 1 : -1); return 1;
  case LUNA_KEY_RIGHT: turn(right_left() ? -1 : 1); return 1;
  case LUNA_KEY_SPACE: turn(mods & LUNA_MOD_SHIFT ? -1 : 1); return 1;
  case LUNA_KEY_DOWN: case LUNA_KEY_PAGE_DOWN: turn(1); return 1;
  case LUNA_KEY_UP: case LUNA_KEY_PAGE_UP: turn(-1); return 1;
  case LUNA_KEY_HOME: if (B) leave(), go(0, 0); return 1;
  case LUNA_KEY_END: if (B) leave(), go(B->nparts - 1, 1 << 30); return 1;
  case LUNA_KEY_BACKSPACE: post("c-back"); return 1;
  case 'T': post("c-toc"); return 1;
  case 'F': case '/': post("p-find"); return 1;
  case 'B': post("c-mark"); return 1;
  case 'S': post("c-set"); return 1;
  case 'D': post("c-dark"); return 1;
  case 'V': option(&O.wm, B && cur() && cur()->vert ? WM_HORIZONTAL : WM_VERTICAL); return 1;
  case '=': case '+': case ';': post("c-larger"); return 1;
  case '-': post("c-smaller"); return 1;
  case LUNA_KEY_F11: post("c-full"); return 1;
  }
  return 0;
}

/* ── every frame ───────────────────────────────────────────────────── */
/* EP_UI with --shot, steps separated by ";": an id or command | #key,mods | ~text | @x,y a click | %x,y,x,y a drag | wait */
static void script(void) {
  static const char *s;
  char t[600];
  if (!s) s = g_script;
  if (g_frames < 8 || g_frames % 4) return;
  if (!*s) {
    if (!g_script_end) g_script_end = g_frames;
    return;
  }
  int n = (int)strcspn(s, ";"), k = 0, m = 0;
  snprintf(t, sizeof t, "%.*s", n, s);
  s += n + (s[n] == ';');
  if (*t == '~') {
    const char *q = t + 1;
    int c;
    while ((c = u8_get(&q))) luna_char((unsigned)c);
  }
  else if (*t == '#') {
    sscanf(t + 1, "%d,%d", &k, &m);
    on_key(k, 0, LUNA_PRESS, m, NULL);
  }
  else if (*t == '%') {
    double x = 0, y = 0, x1 = 0, y1 = 0;
    sscanf(t + 1, "%lf,%lf,%lf,%lf", &x, &y, &x1, &y1);
    on_button(0, LUNA_PRESS, 0, x, y, NULL);
    for (int i = 1; i <= 5; i++) on_move(x + (x1 - x) * i / 5, y + (y1 - y) * i / 5, NULL);
    on_button(0, LUNA_RELEASE, 0, x1, y1, NULL);
  }
  else if (*t == '@') {
    double x = 0, y = 0;
    sscanf(t + 1, "%lf,%lf", &x, &y);
    luna_mouse_move(x, y);
    if (!on_button(0, LUNA_PRESS, 0, x, y, NULL)) {
      luna_mouse_button(0, LUNA_PRESS, 0, x, y);
      luna_mouse_button(0, LUNA_RELEASE, 0, x, y);
    }
    on_button(0, LUNA_RELEASE, 0, x, y, NULL);
  }
  else if (strcmp(t, "wait")) post(t);
}
static void on_frame(double dt, void *ud) {
  static int narrow = -1;
  (void)dt;
  (void)ud;
  g_now = luna_platform_time();
  g_px = luna_platform_scale();
  if (g_px < .5f) g_px = 1;
  if (*g_shot) script();
  int n = g_ncmd;
  for (int i = 0; i < n; i++) {
    char c[1100];
    strcpy(c, g_cmds[i]);
    run(c);
  }
  if (n) {
    memmove(g_cmds, g_cmds + n, sizeof g_cmds[0] * (size_t)(g_ncmd - n));
    g_ncmd -= n;
  }
  if (narrow != (luna_window_width < 760)) {
    narrow = luna_window_width < 760;
    if (narrow) luna_add_class(g_el[E_APP], "narrow");
    else luna_remove_class(g_el[E_APP], "narrow");
  }
  if (g_find_part >= 0) find_step();
  if (g_touch == 1 && g_touch_at > 0) {
    if (g_now - g_touch_at > .45) {
      if (sel_there()) sel_done();
      sel_word(g_px0, g_py0);
      if (sel_there()) g_touch = 3;
      g_touch_at = 0;
    } else redraw();
  }
  if (B) {
    layout();
    if (g_dirty) {
      g_dirty = 0;
      draw_pages();
      bars();
      redraw();
    }
    if (g_side) {
      if (g_drawn_side != g_side) {
        int fresh = g_drawn_side < 0 && g_first != g_side;
        g_drawn_side = g_side;
        list_draw(1);
        if (fresh) g_scroll_in = 3;
        g_first = g_side;
      } else if (g_scroll_in && !--g_scroll_in) list_show_now();
      else list_draw(0);
      if (g_scroll_in) redraw();
    } else g_first = -1;
  }
  if (g_toast_end && g_now > g_toast_end) {
    g_toast_end = 0;
    show(E_TOAST, 0);
  }
  if (g_save && g_now - g_saved > 2) state_save();
}
static void on_render(int w, int h, void *ud) {
  (void)w;
  (void)h;
  (void)ud;
  g_frames++;
  if (g_frames < 6 || *g_shot || g_toast_end) redraw();
  if (!*g_shot) return;
  if (g_script_end && g_frames == g_script_end + 12) luna_request_screenshot(g_shot);
  luna_flush_pending_screenshot();
  if (g_script_end && g_frames > g_script_end + 16) {
    if (g_save) state_save();
#if !defined(__EMSCRIPTEN__) && !MOBILE
    media_clean();
#endif
    exit(0);
  }
}
static int on_close(void *ud) {
  (void)ud;
  if (g_pop == 2) note_save();
  if (g_save) state_save();
#if !defined(__EMSCRIPTEN__) && !MOBILE
  media_clean();
#endif
  return 1;
}
static void on_drop(int n, const char **p, void *ud) {
  char c[1100];
  (void)ud;
  if (n < 1) return;
  snprintf(c, sizeof c, "open:%s", p[0]);
  post(c);
}
static void on_focus(int f, void *ud) {
  (void)ud;
  if (!f && g_save) state_save();
}
static unsigned char *res(const char *p, size_t *n) {
  return g_luna_platform.read_resource ? g_luna_platform.read_resource(p, n) : NULL;
}
static unsigned char *role_font(int r, size_t *n) {
  return g_luna_platform.load_font ? g_luna_platform.load_font(r, n) : NULL;
}
static void on_init(void *ud) {
  (void)ud;
  font_resource = res;
  font_role = role_font;
  luna_register_js_handler("cmd", on_cmd);
  luna_wire_onclick_handlers();
  for (int i = 0; i < E_COUNT; i++) {
    g_el[i] = by_id(el_id[i]);
    luna_dom_track(&g_el[i]);
  }
  luna_platform_set_close_handler(on_close, NULL);
  luna_platform_set_drop_handler(on_drop, NULL);
  luna_platform_set_focus_handler(on_focus, NULL);
  luna_platform_set_size_limits(320, 380, LUNA_DONT_CARE, LUNA_DONT_CARE);
#ifdef __EMSCRIPTEN__
  web_setup();
#endif
  state_load();
  theme_set();
  home();
  if (*g_arg) book_show(g_arg);
}

static const char css[] =
  ":root{--bg:#ffffff;--bar:#f4f4f6;--fg:#24262b;--dim:#7b7f8a;--line:#dfe0e5;--hover:#e7e8ee;--on:#dde7fb;--accent:#2a63c8}"
  ".sepia{--bg:#f6efdf;--bar:#ece3cf;--fg:#3a2e20;--dim:#8b7a62;--line:#dccfb4;--hover:#e2d6bc;--on:#e6d0a4;--accent:#8a4b14}"
  ".dark{--bg:#2a2c30;--bar:#212327;--fg:#d6d7da;--dim:#8d9099;--line:#3b3e45;--hover:#363940;--on:#38465e;--accent:#8db6f0}"
  ".black{--bg:#000000;--bar:#0d0e10;--line:#24262b;--hover:#1f2125}"
  "*{box-sizing:border-box;margin:0;padding:0}html,body{width:100%;height:100%;overflow:hidden;font-size:14px;font-family:sans-serif}"
  "#app{position:absolute;left:0;top:0;width:100%;height:100%;display:flex;flex-direction:column;background:var(--bg);color:var(--fg)}.off{display:none!important}.dim{opacity:.5}.ic{font-size:15px}"
  "#top{height:44px;flex-shrink:0;background:var(--bar);border-bottom:1px solid var(--line);display:flex;align-items:center;padding:0 8px;gap:2px}"
  ".tb{min-width:36px;height:34px;padding:0 8px;border-radius:8px;display:flex;align-items:center;justify-content:center;cursor:pointer;flex-shrink:0;color:var(--dim)}.tb:hover{background:var(--hover);color:var(--fg)}.tb.on{color:var(--accent)}"
  "#title{flex:1;min-width:0;text-align:center;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;padding:0 10px;font-size:14px}"
  "#mid{position:absolute;left:0;top:44px;right:0;bottom:40px;display:flex}#stage{flex:1;min-width:0;height:100%;position:relative;overflow:hidden}#page{position:absolute;left:0;top:0;right:0;bottom:0;background-size:100% 100%}"
  "#side{width:340px;height:100%;flex-shrink:0;background:var(--bar);border-right:1px solid var(--line);display:flex;flex-direction:column}.narrow #side{position:absolute;left:0;top:0;width:100%;height:100%;z-index:20}"
  "#tabs{height:44px;flex-shrink:0;display:flex;align-items:center;padding:0 8px;gap:2px;border-bottom:1px solid var(--line)}.pt{flex:1;height:32px;border-radius:8px;display:flex;align-items:center;justify-content:center;cursor:pointer;color:var(--dim);white-space:nowrap}.pt:hover{background:var(--hover)}.pt.on{background:var(--on);color:var(--accent);font-weight:700}"
  "#fbox{height:50px;flex-shrink:0;display:flex;align-items:center;padding:0 8px;gap:2px}#q{flex:1;min-width:0;height:34px;border:1px solid var(--line);border-radius:8px;background:var(--bg);color:var(--fg);padding:0 10px;font-size:14px;caret-color:var(--accent)}#q:focus{border-color:var(--accent)}"
  "#list{flex:1;min-height:0;overflow-y:auto;overflow-x:hidden;display:flex;flex-direction:column}.row{height:40px;flex-shrink:0;display:flex;align-items:center;gap:8px;padding:0 12px 0 14px;cursor:pointer}.row:hover{background:var(--hover)}.row.on{background:var(--on);color:var(--accent);font-weight:700}.nm{flex:1;min-width:0;height:40px;line-height:40px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}.pc{color:var(--dim);font-size:12px;flex-shrink:0}.none{padding:26px 18px;color:var(--dim);line-height:1.7;text-align:center}"
  "#bottom{position:absolute;left:0;right:0;bottom:0;height:40px;background:var(--bar);border-top:1px solid var(--line);display:flex;align-items:center;padding:0 16px;gap:14px;color:var(--dim);font-size:12px}#bar{flex:1;height:4px;border-radius:2px;background:var(--line);position:relative;cursor:pointer}#fill{position:absolute;top:0;left:0;height:4px;width:0;border-radius:2px;background:var(--accent)}#info{width:48px;text-align:right}#left{white-space:nowrap}"
  "#set{position:absolute;right:12px;top:10px;width:380px;max-width:96%;background:var(--bar);border:1px solid var(--line);border-radius:14px;box-shadow:0 12px 40px rgba(0,0,0,.28);padding:14px 16px;z-index:30;display:flex;flex-direction:column;gap:11px}.sr{display:flex;align-items:center}.sl{width:96px;flex-shrink:0;color:var(--dim);font-size:13px}.segs{flex:1;display:flex;gap:6px;align-items:center;flex-wrap:wrap}"
  ".seg{height:32px;min-width:44px;padding:0 11px;border:1px solid var(--line);border-radius:8px;display:flex;align-items:center;justify-content:center;cursor:pointer;white-space:nowrap;font-size:13px}.seg:hover{background:var(--hover)}.seg.on{background:var(--on);border-color:var(--accent);color:var(--accent);font-weight:700}.num{width:48px;text-align:center}.sw{width:46px;height:34px;border-radius:8px;border:1px solid var(--line);display:flex;align-items:center;justify-content:center;cursor:pointer}.sw.on{border:2px solid var(--accent)}"
  "#home{position:absolute;left:0;top:0;width:100%;height:100%;background:var(--bg);overflow-y:auto;z-index:40}.hw{width:640px;max-width:94%;margin:0 auto;padding:48px 0 40px 0;display:flex;flex-direction:column;align-items:center}.big .ic{font-size:52px;color:var(--accent)}.h1{font-size:26px;font-weight:700;margin-top:12px}.h2{font-size:16px;font-weight:700}.sub{color:var(--dim);margin:8px 0 18px 0}"
  ".btn{height:38px;padding:0 18px;border-radius:9px;border:1px solid var(--line);display:flex;align-items:center;justify-content:center;cursor:pointer;white-space:nowrap}.btn:hover{background:var(--hover)}.btn.go{background:var(--accent);border-color:var(--accent);color:var(--bg);font-weight:700}.ht{width:100%;display:flex;align-items:center;justify-content:space-between}.path{width:100%;color:var(--dim);font-size:12px;margin:8px 0}"
  ".card{width:100%;height:46px;flex-shrink:0;display:flex;align-items:center;gap:12px;padding:0 14px;border-radius:9px;cursor:pointer}.card:hover{background:var(--hover)}.ci{color:var(--accent);width:20px}.cn{flex:1;min-width:0;height:46px;line-height:46px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}"
  "#toast{position:absolute;left:0;bottom:60px;width:100%;height:36px;display:flex;justify-content:center;z-index:50}.tt{height:36px;padding:0 20px;border-radius:18px;background:#25272d;color:#fff;display:flex;align-items:center;white-space:nowrap}"
  "#pop{position:absolute;background:var(--bar);border:1px solid var(--line);border-radius:12px;box-shadow:0 10px 32px rgba(0,0,0,.28);padding:8px 10px;z-index:25}.pr{width:100%;height:36px;display:flex;align-items:center;gap:8px}.dot{width:26px;height:26px;flex-shrink:0;border-radius:13px;border:1px solid var(--line);cursor:pointer}.dot.on{border:2px solid var(--accent)}.nt{width:100%;max-height:44px;overflow-y:auto;line-height:20px;margin-bottom:4px}"
  "#note{flex:1;min-width:0;height:34px;border:1px solid var(--line);border-radius:8px;background:var(--bg);color:var(--fg);padding:0 10px;font-size:14px;caret-color:var(--accent)}#note:focus{border-color:var(--accent)}.pen{width:12px;height:12px;flex-shrink:0;border-radius:3px}"
  ".narrow #left{display:none}.narrow #top{gap:0;padding:0 2px}.narrow .hw{padding-top:24px}";
static char *page(void) {
  Buf o = {0};
#define TB(id, title, icon) buf_fmt(&o, "<div class=\"tb\" id=\"%s\" title=\"%s\" onclick=\"cmd\"><span class=\"ic\">%s</span></div>", id, _(title), ic(icon))
  buf_str(&o, "<!DOCTYPE html><html><head><title>" EP_NAME "</title></head><body><div id=\"app\"><div id=\"top\">");
  TB("c-toc", "Contents (T)", 0xf0ca);
  TB("c-open", "Open a book", 0xf07c);
  buf_fmt(&o, "<div class=\"tb off\" id=\"c-back\" title=\"%s\" onclick=\"cmd\"><span class=\"ic\">%s</span></div><div id=\"title\" translate=\"no\">" EP_NAME "</div>", _("Back to where I was"), ic(0xf3e5));
  TB("c-find", "Search (F)", 0xf002);
  TB("c-mark", "Bookmark (B)", 0xf02e);
  TB("c-set", "Letters and layout (S)", 0xf031);
  TB("c-full", "Full screen (F11)", 0xf065);
  buf_fmt(&o, "</div><div id=\"mid\"><div id=\"side\" class=\"off\"><div id=\"tabs\"><div class=\"pt\" id=\"p-toc\" onclick=\"cmd\">%s</div><div class=\"pt\" id=\"p-find\" onclick=\"cmd\">%s</div><div class=\"pt\" id=\"p-marks\" onclick=\"cmd\">%s</div>", _("Contents"), _("Search"), _("Marks and notes"));
  TB("c-side", "Close", 0xf00d);
  buf_fmt(&o, "</div><div id=\"fbox\" class=\"off\"><input id=\"q\" type=\"text\" placeholder=\"%s\">", _("Search the whole book"));
  TB("c-go", "Search", 0xf002);
  TB("c-hprev", "Previous place", 0xf077);
  TB("c-hnext", "Next place", 0xf078);
  buf_str(&o, "</div><div id=\"list\" translate=\"no\"></div></div><div id=\"stage\"><div id=\"page\"></div></div><div id=\"set\" class=\"off\"></div><div id=\"pop\" class=\"off\"></div></div>");
  buf_str(&o, "<div id=\"bottom\"><span id=\"left\"></span><div id=\"bar\"><div id=\"fill\"></div></div><span id=\"info\"></span></div>");
  buf_str(&o, "<div id=\"home\"></div><div id=\"toast\" class=\"off\"></div></div></body></html>");
#undef TB
  return o.p;
}
LunaAppConfig luna_app_config(void) {
  static char *h;
  LunaAppConfig c;
  lang_start(NULL);
  text_tr = lang_tr;
  if (!h) h = page();
  memset(&c, 0, sizeof c);
  c.title = EP_NAME;
  c.width = 1200;
  c.height = 820;
  if (getenv("EP_SIZE")) sscanf(getenv("EP_SIZE"), "%dx%d", &c.width, &c.height);   /* for tests */
  c.resizable = 1;
  c.vsync = 1;
  c.html = h;
  c.css = css;
  c.frame_interval = 1. / 60;
  c.on_init = on_init;
  c.on_frame = on_frame;
  c.on_render = on_render;
  c.on_mouse_button = on_button;
  c.on_mouse_move = on_move;
  c.on_scroll = on_scroll;
  c.on_key = on_key;
  c.on_touch = on_touch;
  return c;
}
#ifndef __ANDROID__
static int app_main(int argc, char **argv) {
  const char *s;
  lang_start(NULL);
  text_tr = lang_tr;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--help")) {
      puts(_("bepub [BOOK.epub]\nbepub --text BOOK.epub OUT.txt\nbepub --toc BOOK.epub\nbepub --shot OUT.png [BOOK.epub]"));
      return 0;
    }
    if ((!strcmp(argv[i], "--text") && i + 2 < argc) || (!strcmp(argv[i], "--toc") && i + 1 < argc)) {
      char err[300] = "";
      size_t n;
      unsigned char *d = file_map(argv[i + 1], &n);
      Book *b = d ? book_open(d, n, err, sizeof err) : NULL;
      if (!b) {
        fprintf(stderr, "%s\n", d ? err : _("The file could not be read"));
        return 1;
      }
      if (argv[i][4] == 'c') for (int k = 0; k < b->ntoc; k++) printf("%*s%s\n", b->toc[k].level * 2, "", b->toc[k].title);
      else {
        Buf o = {0};
        buf_str(&o, "");
        for (int k = 0; k < b->nparts; k++) book_text(b, k, &o);
        if (!file_write(argv[i + 2], o.p, o.n)) {
          fprintf(stderr, "%s\n", _("The file could not be written"));
          return 1;
        }
        free(o.p);
      }
      book_free(b);
      file_unmap(d, n);
      return 0;
    }
    if (!strcmp(argv[i], "--shot") && i + 1 < argc) full_path(argv[++i], g_shot, sizeof g_shot);
    else if (argv[i][0] != '-') full_path(argv[i], g_arg, sizeof g_arg);
  }
  if ((s = getenv("EP_UI"))) snprintf(g_script, sizeof g_script, "%s", s);
  to_exe_dir();
  LunaAppConfig c = luna_app_config();
  return luna_app_run(&c);
}
#endif
