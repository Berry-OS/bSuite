/*
 * bPdf
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * bpdf.c - PDF tools, viewer and editor: window (luna-ui), files of every platform, command line.
 *
 * Everything happens on this device: the program contains no network code.
 * The tools themselves live in bpdf_core.c; this file builds its pages from their table.
 *
 * SPDX-License-Identifier: MPL-2.0
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bpdf_core.h"
#ifdef BPDF_CLI_ONLY
#define LANG_ALONE
#include "../common/lang.h"
#else
static const char *lang_tr(const char *s);
void luna_lang_set(const char *tag);
#endif

static unsigned char *slurp(const char *path, size_t *n);
static const char *base_name(const char *p)
{
  const char *b = p;
  for (; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
  return b;
}

/* ================================================================== command line */

#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__) && !defined(BPDF_IOS)
static int cli_usage(void)
{
  printf("bPdf " BPDF_VERSION "\n"
         "  bpdf [FILE.pdf]                                  opens the window\n"
         "  bpdf TOOL [-o OUT] [key=value | key=@file] FILE...\n"
         "  bpdf workflow [-o DIR] STEPS.txt FILE...         one tool per line: TOOL key=value key=\"a b\"\n"
         "  bpdf list | help TOOL                            (-ja / -en: language)\n"
         "OUT is a file when there is one result, else a folder that exists.\n");
  return 2;
}
static int cli_help(const char *id)
{
  const BpTool *t = bp_tool_find(id);
  if (!t) {
    fprintf(stderr, "unknown tool: %s\n", id);
    return 2;
  }
  printf("%s - %s\n", t->id, lang_tr(t->den));
  for (const BpParam *p = t->params; p->key; p++) {
    printf("  %-12s %s", p->key, lang_tr(p->en));
    if (p->def[0]) printf(" [%s]", p->def);
    if (p->type == BP_SELECT) {
      printf(" (");
      for (const char *s = p->opts; s && *s;) {
        printf("%s%.*s", s == p->opts ? "" : " | ", (int)strcspn(s, "="), s);
        s = strchr(s, ';');
        if (s) s++;
      }
      printf(")");
    }
    if (p->type == BP_CHECK) printf(" (0 | 1)");
    if (p->type == BP_FILE) printf(" (@file)");
    printf("\n");
  }
  return 0;
}
/* Results go to disk as they come, so that a thousand pages are not all held in memory: each into NAME.part
 * first, renamed when the whole job has worked (a failed job leaves no files and overwrites none). The first
 * result waits until a second one comes, because a single result goes to OUT itself. */
typedef struct {
  const char *out;
  char **part;
  int *err;                  /* errno when writing failed */
  int n, cap;
} CliSink;
static void cli_path(char *path, size_t size, const char *out, const char *name)
{
  if (out) snprintf(path, size, "%s/%s", out, name);
  else snprintf(path, size, "%s", name);
}
static void cli_sink(BpJob *j)
{
  CliSink *s = j->sink_ctx;
  if (j->nout < 2) return;
  for (; s->n < j->nout; s->n++) {
    BpFile *o = &j->out[s->n];
    char path[4096];
    FILE *f;
    if (s->n == s->cap) {
      s->cap = s->cap ? s->cap * 2 : 64;
      s->part = realloc(s->part, sizeof *s->part * (size_t)s->cap);
      s->err = realloc(s->err, sizeof *s->err * (size_t)s->cap);
    }
    cli_path(path, sizeof path - 5, s->out, o->name);
    strcat(path, ".part");
    s->part[s->n] = NULL;
    s->err[s->n] = 0;
    if (!(f = fopen(path, "wb"))) {                    /* reported when the files are renamed */
      s->err[s->n] = errno;
      continue;
    }
    int ok = fwrite(o->data, 1, o->size, f) == o->size;
    if (fclose(f) || !ok) {
      s->err[s->n] = errno ? errno : EIO;
      remove(path);
      continue;
    }
    s->part[s->n] = strdup(path);
    free(o->data);
    o->data = NULL;
  }
}
static void cli_sink_drop(CliSink *s)
{
  for (int i = 0; i < s->n; i++) if (s->part[i]) { remove(s->part[i]); free(s->part[i]); }
  free(s->part);
  free(s->err);
  memset(s, 0, sizeof *s);
}
/* -1: not a command, open the window */
static int cli_main(int argc, char **argv)
{
  const char *out = NULL, *tool = NULL, *steps = NULL;
  static BpFile in[4096];
  int nin = 0, rc = 0;
  BpJob j;
  bp_job_init(&j, NULL, in, 0);
  for (int i = 1; i < argc; i++) {
    char *a = argv[i], *e;
    if (!strcmp(a, "-ja") || !strcmp(a, "-en")) {
      luna_lang_set(a[1] == 'e' ? "en" : "ja");
      continue;
    }
    if (!strcmp(a, "-o") && i + 1 < argc) {
      out = argv[++i];
      continue;
    }
    if (!tool) {
      tool = a;
      if (!strcmp(a, "list")) {
        for (int c = 0; c < BP_CAT_N; c++) {
          printf("%s\n", lang_tr(bp_cat_names[c]));
          for (int k = 0; k < bp_tool_count; k++) if (bp_tools[k].cat == c) printf("  %-16s %s\n", bp_tools[k].id, lang_tr(bp_tools[k].den));
        }
        return 0;
      }
      if (!strcmp(a, "help") || !strcmp(a, "-h") || !strcmp(a, "--help")) return i + 1 < argc ? cli_help(argv[i + 1]) : cli_usage();
      if (strcmp(a, "workflow") && !(j.tool = bp_tool_find(a))) return -1;
      continue;
    }
    size_t n;
    int known = 0;
    e = strchr(a, '=');
    if (e) {
      *e = 0;
      if (!strcmp(a, "password")) known = 1;
      for (const BpParam *p = j.tool ? j.tool->params : NULL; p && p->key; p++) if (!strcmp(p->key, a)) known = 1;
    }
    if (known) {
      if (e[1] == '@') {
        unsigned char *d = slurp(e + 2, &n);
        if (!d) {
          perror(e + 2);
          return 1;
        }
        int file = 0;
        for (const BpParam *p = j.tool ? j.tool->params : NULL; p && p->key; p++) if (!strcmp(p->key, a) && p->type == BP_FILE) file = 1;
        if (file) bp_job_set_file(&j, a, base_name(e + 2), d, n);
        else bp_job_set(&j, a, (char *)d);
        free(d);
      } else bp_job_set(&j, a, e + 1);
      continue;
    }
    if (e) *e = '=';
    unsigned char *d = slurp(a, &n);
    if (!d) {
      perror(a);
      return 1;
    }
    if (!j.tool && !steps) {
      steps = (char *)d;
      continue;
    }
    if (nin < 4096) {
      in[nin].name = a;
      in[nin].data = d;
      in[nin++].size = n;
    }
  }
  if (!tool) return -1;
  j.nin = nin;
  CliSink sink = {out, NULL, NULL, 0, 0};
  if (j.tool) {                                        /* a workflow passes results from step to step */
    j.sink = cli_sink;
    j.sink_ctx = &sink;
  }
  if (!(j.tool ? bp_job_run(&j) : steps ? bp_workflow_run(&j, steps) : 0)) {
    cli_sink_drop(&sink);
    fprintf(stderr, "%s\n", j.err[0] ? j.err : "nothing to do");
    return j.need_password ? 3 : 1;
  }
  if (j.note) fprintf(stderr, "%s\n", j.note);
  for (int i = 0; i < j.nout; i++) {
    char path[4096];
    FILE *f = NULL;
    if (i < sink.n) {                                  /* already on disk, or its writing failed */
      cli_path(path, sizeof path, out, j.out[i].name);
      int moved = 0;
      if (sink.part[i]) {
#ifdef _WIN32
        remove(path);                                  /* rename does not replace a file there */
#endif
        moved = !rename(sink.part[i], path);
      } else errno = sink.err[i];
      if (!moved) {
        perror(path);
        rc = 1;
      }
      if (!rc) printf("%s\n", path);
      continue;
    }
    snprintf(path, sizeof path, "%s", out ? out : j.out[i].name);
    if (out && j.nout == 1) f = fopen(path, "wb"); /* fails for a folder */
    if (out && !f) snprintf(path, sizeof path, "%s/%s", out, j.out[i].name);
    if (!f) f = fopen(path, "wb");
    if (!f || fwrite(j.out[i].data, 1, j.out[i].size, f) != j.out[i].size) {
      perror(path);
      rc = 1;
    }
    if (f && fclose(f)) {
      perror(path);
      rc = 1;
    }
    if (!rc) printf("%s\n", path);
  }
  for (int i = 0; i < sink.n; i++) if (sink.part[i]) { remove(sink.part[i]); free(sink.part[i]); }
  free(sink.part);
  free(sink.err);
  bp_job_free(&j);
  for (int i = 0; i < nin; i++) free(in[i].data);
  free((void *)steps);
  return rc;
}
#endif

#ifdef BPDF_CLI_ONLY
static FILE *open_utf8(const char *path, const char *mode) {
  return fopen(path, mode);
}
int main(int argc, char **argv)
{
  lang_start(NULL);
  bp_tr = lang_tr;
  int r = cli_main(argc, argv);
  return r < 0 ? cli_usage() : r;
}
#else

/* ================================================================== window */

#define LUNA_UI_TEXT_CAP 4096 /* form values and bookmark lists are edited in text areas */
#ifndef LUNA_UI_SHARED_CLIENT
#define LUNA_UI_IMPLEMENTATION
#endif
#if defined(__ANDROID__)
#define LUNA_ANDROID_APP_CONFIG bpdf_config
#include <android/looper.h>
#define ALooper_pollAll ALooper_pollOnce /* luna-ui still uses the name that NDK 27 has removed */
#endif
#include "luna-ui.h"
#include "../common/lang.h"
#ifdef __APPLE__
#include <objc/runtime.h>
#endif

#if defined(_WIN32)
#include <commdlg.h>
#include <shlobj.h>
static wchar_t *wide(const char *s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
  wchar_t *w = malloc(sizeof(wchar_t) * (size_t)(n + 1));
  if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
  return w;
}
static void narrow(const wchar_t *w, char *o, int cap) {
  if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, o, cap, NULL, NULL)) o[0] = 0;
}
static FILE *open_utf8(const char *path, const char *mode) {
  wchar_t *p = wide(path), *m = wide(mode);
  FILE *f = p && m ? _wfopen(p, m) : NULL;
  free(p);
  free(m);
  return f;
}
#else
static FILE *open_utf8(const char *path, const char *mode) {
  return fopen(path, mode);
}
#endif
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <pthread.h>
#endif

#define L(s) lang_tr(s)

/* ---- strings */
typedef struct {
  char *s;
  size_t n, cap;
} Sb;
static void sb_add(Sb *b, const char *s, size_t n)
{
  if (b->n + n + 1 > b->cap) {
    size_t c = (b->n + n + 1) * 2;
    char *p = realloc(b->s, c);
    if (!p) return;
    b->s = p;
    b->cap = c;
  }
  memcpy(b->s + b->n, s, n);
  b->n += n;
  b->s[b->n] = 0;
}
static void sbf(Sb *b, const char *f, ...)
{
  char t[2048], *p = t;
  va_list a;
  va_start(a, f);
  int n = vsnprintf(t, sizeof t, f, a);
  va_end(a);
  if (n >= (int)sizeof t) {
    p = malloc((size_t)n + 1);
    if (!p) return;
    va_start(a, f);
    vsnprintf(p, (size_t)n + 1, f, a);
    va_end(a);
  }
  if (n > 0) sb_add(b, p, (size_t)n);
  if (p != t) free(p);
}
static void sbe(Sb *b, const char *s) /* escaped for HTML */
{
  for (; s && *s; s++) switch (*s) {
    case '&':
      sb_add(b, "&amp;", 5);
      break;
    case '<':
      sb_add(b, "&lt;", 4);
      break;
    case '>':
      sb_add(b, "&gt;", 4);
      break;
    case '"':
      sb_add(b, "&quot;", 6);
      break;
    default:
      sb_add(b, s, 1);
    }
}
static char *dup_n(const void *d, size_t n) {
  char *p = malloc(n + 1);
  if (p) {
    if (n) memcpy(p, d, n);
    p[n] = 0;
  }
  return p;
}
static char *dup_s(const char *s) {
  return dup_n(s ? s : "", s ? strlen(s) : 0);
}

/* ---- state */
enum { V_HOME, V_TOOL, V_EDIT, V_FLOW };
enum { PICK_ADD, PICK_OPEN, PICK_PARAM, PICK_IMAGE, PICK_FLOW };                    /* what a chosen file is for */
enum { D_NONE, D_TEXT, D_PASS, D_CLOSE, D_STEP };                                   /* dialogs */
enum { T_HAND, T_COPY, T_PICK, T_TEXT, T_HL, T_UL, T_ST, T_RECT, T_ELL, T_LINE, T_ARROW, T_PEN, T_IMG, T_N };
#define MAXP 24
#define MAXFILES 512
#define MAXSTEPS 24
#define WIN 160 /* pages laid out at a time */
typedef struct {
  int tool;
  char *val[MAXP];
  BpFile file[MAXP];
} Form;
typedef struct {
  double w, h;
  unsigned char *px;
  int tw, th, stale;
} Page; /* px: RGBA, bottom row first, as the texture */
typedef struct {
  unsigned char *d;
  size_t n;
  int page;
} Snap;

static struct {
  int view, dirty, dark, cat, compact;
  char query[128];
  Form form;                  /* the tool page */
  BpFile files[MAXFILES];
  int nfiles;
  BpFile *out;
  int nout;
  char *note, err[400];
  /* job */
  BpJob job;
  char *spec;
  int busy, ok, wait, from_flow;
  volatile int finished;
  double spin;
  /* workflow */
  Form step[MAXSTEPS];
  int nstep, cur;
  /* editor */
  BpDoc *doc;
  char *name;
  Page *pg;
  int npg, first, page, tool, color, width, fsize;
  int gen;                    /* of pg: changes when its pages do */
  int loading;                /* the notice that a file is being opened is shown */
  double zoom;
  int fit;
  double zoomed;
  int saved_mod, changed, fresh; /* fresh: made from an EPUB and not saved yet */
  int drag, panning, dpage;
  double x0, y0, x1, y1, px, py;
  int pts_n, pts_cap;
  double *pts;
  int sel_page, sel;
  double sr[4];
  int resize;
  /* selected text: from the place it was started at to the pointer; characters of a page, the end is not part of it */
  int ts_p0, ts_i0, ts_p1, ts_i1;
  int selecting, clicks;      /* selecting: 1 = pressed, 2 = the pointer has moved */
  double click_t, click_x, click_y;
  int hover;                  /* the page whose pointer is the text cursor, or -1 */
  int menu, menu_page, menu_annot; /* the menu is open; the note under it, or -1 */
  float menu_scroll;
  int finger;                 /* a finger is down: it scrolls, held still it selects a word */
  double hold, hold_x, hold_y;
  unsigned char *work;
  Snap undo[40];
  int nundo;
  char find[256];
  int hit_page, hit_i;
  BpChar *hit;
  int hit_n;
  unsigned char *thumb;
  int side;
  BpFile image;
  /* dialog and files */
  int dlg, field_page, field_index;
  BpWidget field;
  char field_valid[LUNA_UI_TEXT_CAP];
  BpFile pend;
  int pick, pick_i;
  int touch, top; /* top: show the start of the page (the result of a run) */
  double now, toast_until;
  float sw, sh;
} A;

static const double pal[8][3] = {{.86, .12, .12}, {.96, .55, .05}, {1, .87, 0}, {.10, .66, .28}, {.05, .65, .85}, {.15, .35, .90}, {.72, .25, .80}, {.10, .10, .10}};
static const char *const pal_hex[8] = {"#db1f1f", "#f58c0d", "#ffde00", "#1aa847", "#0da6d9", "#2659e6", "#b840cc", "#1a1a1a"};

static int el(const char *id) {
  return luna_get_element_by_id(id);
}
static void show(const char *id, int on) {
  int e = el(id);
  if (e < 0) return;
  if (on) luna_remove_class(e, "off");
  else luna_add_class(e, "off");
}
static void toast(const char *f, ...)
{
  char t[600];
  va_list a;
  va_start(a, f);
  vsnprintf(t, sizeof t, f, a);
  va_end(a);
  int e = el("toast");
  if (e < 0) return;
  luna_set_text(e, t);
  show("toast", 1);
  A.toast_until = A.now + 3.5 + (double)strlen(t) / 60;
}
static void redo(void) {
  A.dirty = 1;
}
static void file_free(BpFile *f) {
  free(f->name);
  free(f->data);
  memset(f, 0, sizeof *f);
}
static void out_free(void) {
  for (int i = 0; i < A.nout; i++) file_free(&A.out[i]);
  free(A.out);
  A.out = NULL;
  A.nout = 0;
  free(A.note);
  A.note = NULL;
  A.err[0] = 0;
}
static void form_free(Form *f) {
  for (int i = 0; i < MAXP; i++) {
    free(f->val[i]);
    file_free(&f->file[i]);
  }
  memset(f, 0, sizeof *f);
}
static const char *form_val(const Form *f, int i) {
  return f->val[i] ? f->val[i] : bp_tools[f->tool].params[i].def;
}
static void form_set(Form *f, int i, const char *v) {
  char *d = dup_s(v);
  free(f->val[i]);
  f->val[i] = d;
}
static Form *cur_form(void) {
  return A.view == V_TOOL ? &A.form : A.view == V_FLOW && A.nstep ? &A.step[A.cur] : NULL;
}
static int id_num(LunaElement *e) {
  const char *p = e->id;
  while (*p && (*p < '0' || *p > '9')) p++;
  return atoi(p);
}
static int is_pdf(const BpFile *f) {
  for (size_t i = 0; i + 5 < f->size && i < 1024; i++) if (!memcmp(f->data + i, "%PDF-", 5)) return 1;
  return 0;
}

/* ---- implemented by the platform part below */
static void plat_pick(int purpose, int index, int multi);
static void plat_save(const BpFile *f);
static int plat_save_all(const BpFile *f, int n); /* 0: no folders here, make a ZIP */
static void plat_init(void);
static void got_file(int purpose, int index, const char *name, unsigned char *data, size_t size); /* takes data */

/* ================================================================== pages of the window */

static const char *const app_html =
  "<body><div id=\"app\" translate=\"no\"><div id=\"top\"></div><div id=\"main\"></div><div id=\"menu\" class=\"off\"></div><div id=\"dlg\" class=\"off\"></div><div id=\"toast\" class=\"off\"></div></div></body>";

static const char *const app_css =
  "body{margin:0;width:100%;height:100%;overflow:hidden;font-size:14px;}"
  "#app{--bg:#f4f5f9;--card:#ffffff;--ink:#1d2230;--sub:#69718a;--line:#e0e3ec;--soft:#eceef6;--acc:#4f46e5;--accs:#e6e5fc;--stage:#dfe2ea;--bad:#c62828;--good:#1b7f4b;"
  "position:relative;display:flex;flex-direction:column;width:100%;height:100%;background:var(--bg);color:var(--ink);user-select:none;}"
  ".note,.bad{user-select:text;}"
  "#app.dark{--bg:#14161d;--card:#1f222c;--ink:#e9ebf3;--sub:#9aa2b8;--line:#333846;--soft:#292d3a;--acc:#8b85ff;--accs:#33325a;--stage:#0e1015;--bad:#ff8a80;--good:#7ddba5;}"
  ".off{display:none !important;}"
  "#top{display:flex;align-items:center;height:56px;padding:0 18px;background:var(--card);border-bottom:1px solid var(--line);flex-shrink:0;}"
  "#logo{display:flex;align-items:center;font-size:19px;font-weight:bold;cursor:pointer;margin-right:22px;}"
  "#mark{width:30px;height:30px;border-radius:9px;background:linear-gradient(135deg,#6366f1,#a855f7);color:#fff;display:flex;align-items:center;justify-content:center;font-size:15px;margin-right:9px;}"
  ".nav{padding:7px 14px;margin-right:4px;border-radius:9px;color:var(--sub);cursor:pointer;}"
  ".nav:hover{background:var(--soft);}"
  ".nav.on{background:var(--accs);color:var(--acc);font-weight:bold;}"
  ".sp{flex:1;}"
  ".tb{min-width:34px;height:34px;padding:0 9px;border-radius:9px;display:flex;align-items:center;justify-content:center;cursor:pointer;color:var(--sub);flex-shrink:0;white-space:nowrap;}"
  ".tb:hover{background:var(--soft);color:var(--ink);}"
  ".tb.on{background:var(--accs);color:var(--acc);}"
  "input,textarea{background:var(--card);color:var(--ink);border:1px solid var(--line);border-radius:9px;padding:0 11px;height:36px;font-size:14px;caret-color:var(--acc);box-sizing:border-box;}"
  "textarea{height:190px;padding:9px 11px;line-height:1.5;}"
  "input:focus,textarea:focus{border-color:var(--acc);}"
  "#main{flex:1;min-height:0;position:relative;display:flex;flex-direction:column;}"
  ".scroll{flex:1;min-height:0;overflow-y:auto;overflow-x:hidden;}"
  ".wrap{max-width:1180px;margin:0 auto;padding:22px 24px 40px 24px;box-sizing:border-box;}"
  "h1{font-size:25px;margin:0 0 5px 0;}"
  ".sub{color:var(--sub);line-height:1.6;}"
  ".chips{display:flex;flex-wrap:wrap;margin:16px 0 4px 0;}"
  ".chip{padding:7px 14px;margin:0 7px 7px 0;border-radius:18px;border:1px solid var(--line);background:var(--card);cursor:pointer;color:var(--sub);}"
  ".chip:hover{border-color:var(--acc);}"
  ".chip.on{background:var(--acc);border-color:var(--acc);color:#ffffff;}"
  ".dark .chip.on{color:#14161d;}"
  ".cat{font-size:15px;font-weight:bold;margin:20px 0 10px 0;}"
  ".grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(250px,1fr));gap:12px;}"
  ".card{display:flex;align-items:center;padding:13px;border-radius:14px;background:var(--card);border:1px solid var(--line);cursor:pointer;min-width:0;}"
  ".card:hover{border-color:var(--acc);box-shadow:0 5px 16px rgba(60,60,140,.13);}"
  ".ic{width:40px;height:40px;border-radius:11px;display:flex;align-items:center;justify-content:center;font-size:17px;color:#fff;margin-right:12px;flex-shrink:0;}"
  ".c0{background:#6366f1;}.c1{background:#db2777;}.c2{background:#059669;}.c3{background:#d97706;}.c4{background:#0284c7;}.c5{background:#dc2626;}"
  ".ct{font-weight:bold;margin-bottom:3px;}.cd{font-size:12px;color:var(--sub);line-height:1.45;}"
  ".tx{flex:1;min-width:0;}"
  ".cols{display:flex;align-items:flex-start;margin-top:18px;}"
  ".col{flex:1;min-width:0;}.colr{width:400px;flex-shrink:0;margin-left:18px;}"
  ".panel{background:var(--card);border:1px solid var(--line);border-radius:16px;padding:16px;margin-bottom:14px;box-sizing:border-box;}"
  ".ph{font-weight:bold;margin-bottom:12px;}"
  "#drop{border:2px dashed var(--line);border-radius:14px;padding:26px 14px;text-align:center;cursor:pointer;color:var(--sub);line-height:1.7;}"
  "#drop:hover{border-color:var(--acc);background:var(--accs);}"
  ".big{font-size:26px;color:var(--acc);}"
  ".row{display:flex;align-items:center;padding:7px 4px;border-bottom:1px solid var(--line);}"
  ".fn{flex:1;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;margin:0 8px;}"
  ".fs{font-size:12px;color:var(--sub);margin-right:6px;white-space:nowrap;}"
  ".lab{font-size:13px;color:var(--sub);margin:12px 0 5px 0;}"
  ".hint{font-size:12px;color:var(--sub);margin-top:4px;}"
  ".in{width:100%;}"
  ".opt{padding:6px 12px;margin:0 6px 6px 0;border-radius:9px;border:1px solid var(--line);cursor:pointer;font-size:13px;}"
  ".opt:hover{border-color:var(--acc);}"
  ".opt.on{background:var(--accs);border-color:var(--acc);color:var(--acc);}"
  ".opts{display:flex;flex-wrap:wrap;}"
  ".chk{display:flex;align-items:center;margin-top:12px;cursor:pointer;line-height:1.4;}"
  ".box{width:19px;height:19px;border-radius:6px;border:1.5px solid var(--sub);margin-right:9px;display:flex;align-items:center;justify-content:center;font-size:11px;color:transparent;flex-shrink:0;box-sizing:border-box;}"
  ".chk.on .box{background:var(--acc);border-color:var(--acc);color:#fff;}"
  ".sw{width:24px;height:24px;border-radius:12px;margin-right:7px;cursor:pointer;border:2px solid var(--card);box-sizing:border-box;flex-shrink:0;}"
  ".sw.on{border:3px solid var(--acc);}"
  ".btn{display:flex;align-items:center;justify-content:center;height:36px;padding:0 15px;border-radius:10px;border:1px solid var(--line);background:var(--card);cursor:pointer;margin-right:7px;white-space:nowrap;box-sizing:border-box;}"
  ".btn:hover{border-color:var(--acc);}"
  ".go{background:var(--acc);border-color:var(--acc);color:#fff;font-weight:bold;}"
  ".dark .go{color:#14161d;}"
  ".wide{width:100%;height:44px;font-size:15px;margin:18px 0 0 0;}"
  ".gl{margin-right:7px;}"
  ".bad{color:var(--bad);line-height:1.6;}.good{color:var(--good);font-weight:bold;}"
  ".note{white-space:pre-wrap;line-height:1.6;margin:8px 0;padding:10px 12px;border-radius:10px;background:var(--soft);font-size:13px;}"
  "#bar{height:8px;border-radius:4px;background:var(--soft);overflow:hidden;margin:10px 0;}"
  "#barin{height:8px;border-radius:4px;background:var(--acc);width:0%;}"
  "#toast{position:absolute;left:50%;bottom:30px;transform:translateX(-50%);max-width:80%;padding:11px 20px;border-radius:12px;background:#22252f;color:#fff;box-shadow:0 8px 28px rgba(0,0,0,.35);z-index:50;}"
  "#dlg{position:absolute;left:0;top:0;width:100%;height:100%;background:rgba(10,12,20,.45);display:flex;align-items:center;justify-content:center;z-index:40;}"
  "#dcard{width:470px;max-width:92%;max-height:88%;padding:20px;background:var(--card);border-radius:18px;box-sizing:border-box;overflow-y:auto;}"
  "#dbtn{display:flex;justify-content:flex-end;margin-top:16px;}"
  "#ebar{display:flex;flex-wrap:wrap;align-items:center;padding:5px 10px;background:var(--card);border-bottom:1px solid var(--line);flex-shrink:0;}"
  ".sep{width:1px;height:20px;background:var(--line);margin:0 7px;flex-shrink:0;}"
  "#body{flex:1;min-height:0;display:flex;}"
  "#side{width:134px;flex-shrink:0;overflow-y:auto;background:var(--card);border-right:1px solid var(--line);padding:8px 0;box-sizing:border-box;}"
  ".th{margin:3px 9px;padding:6px;border-radius:9px;cursor:pointer;display:flex;flex-direction:column;align-items:center;}"
  ".th:hover{background:var(--soft);}.th.on{background:var(--accs);}"
  ".ti{background-color:#fff;background-size:100% 100%;border:1px solid var(--line);}"
  ".tn{font-size:11px;color:var(--sub);margin-top:4px;}"
  "#stage{flex:1;min-width:0;overflow:auto;background:var(--stage);}"
  "#pages{display:flex;flex-direction:column;align-items:center;padding:14px;min-width:100%;box-sizing:border-box;}"
  ".pg{position:relative;background-color:#fff;background-size:100% 100%;margin-bottom:14px;flex-shrink:0;box-shadow:0 2px 9px rgba(0,0,0,.22);}"
  ".pg.txt{cursor:text;}"
  "#menu{position:absolute;left:0;top:0;width:250px;padding:5px;background:var(--card);border:1px solid var(--line);border-radius:11px;box-shadow:0 8px 28px rgba(0,0,0,.28);z-index:30;box-sizing:border-box;}"
  ".mi{display:flex;align-items:center;height:30px;padding:0 9px;border-radius:7px;cursor:pointer;white-space:nowrap;font-size:13px;}"
  ".mi:hover{background:var(--accs);color:var(--acc);}"
  ".mg{width:25px;color:var(--sub);flex-shrink:0;}.mk{margin-left:auto;font-size:12px;color:var(--sub);}"
  ".ms{height:1px;margin:4px 6px;background:var(--line);}"
  "#fieldEdit{position:absolute;background:#fff;color:#17172a;border:1px solid var(--acc);border-radius:2px;padding:0 2px;line-height:1.2;z-index:2;}"
  "#fieldList{position:absolute;background:var(--card);border:1px solid var(--acc);overflow-y:auto;z-index:3;box-sizing:border-box;}"
  "#fieldList .opt{margin:0;border:0;border-radius:0;flex-shrink:0;}"
  "#pno{width:54px;height:30px;text-align:center;}#find{width:150px;height:30px;}"
  "#empty{flex:1;display:flex;flex-direction:column;align-items:center;justify-content:center;}"
  "#empty .btn{margin-top:16px;height:44px;padding:0 24px;}"
  ".narrow .cols{flex-direction:column;align-items:stretch;}.narrow .colr{width:100%;margin-left:0;}"
  ".narrow .tb{padding:0 3px;min-width:31px;height:32px;}.narrow #ebar .sep{display:none;}.narrow #find{width:120px;}.narrow #side{display:none;}.narrow .word{display:none;}.narrow #q{width:110px;}.narrow .wrap{padding:16px 13px 40px 13px;}.narrow #top{padding:0 9px;}.narrow .nav{padding:7px 9px;margin-right:0;}.narrow #logo{margin-right:7px;}"
  "#q{width:210px;}";

static void draw_top(void)
{
  Sb b = {0};
  static const char *const ic[4] = {"\uf00a", "", "\uf304", "\uf542"};
  sbf(&b, "<div id=\"logo\" onclick=\"ui_nav\"><div id=\"mark\">\uf1c1</div><span class=\"word\">bPdf</span></div>");
  for (int v = 0; v < 4; v++) {
    if (v == V_TOOL) continue;
    int on = A.view == v || (v == V_HOME && A.view == V_TOOL);
    sbf(&b, "<div id=\"nav%d\" class=\"nav%s\" onclick=\"ui_nav\">%s<span class=\"word\"> %s</span></div>", v, on ? " on" : "", ic[v], v == V_HOME ? L("Tools") : v == V_EDIT ? L("Editor") : L("Workflow"));
  }
  sbf(&b, "<div class=\"sp\"></div>");
  if (A.view == V_HOME) {
    sbf(&b, "<input id=\"q\" type=\"text\" placeholder=\"%s\" value=\"", L("Search tools"));
    sbe(&b, A.query);
    sbf(&b, "\"/>");
  }
  sbf(&b, "<div class=\"tb\" onclick=\"ui_lang\">%s</div><div class=\"tb\" onclick=\"ui_dark\">%s</div>", lang_is_ja() ? "English" : "日本語", A.dark ? "\uf185" : "\uf186");
  luna_dom_set_inner_html(el("top"), b.s);
  free(b.s);
}

static int fold(int c) {
  return c >= 'A' && c <= 'Z' ? c + 32 : c;
}
static int has(const char *h, const char *n)
{
  for (; *h; h++) {
    size_t i = 0;
    while (n[i] && fold((unsigned char)h[i]) == fold((unsigned char)n[i])) i++;
    if (!n[i]) return 1;
  }
  return !*n;
}
static void tool_card(Sb *b, int i, const char *fn)
{
  const BpTool *t = &bp_tools[i];
  sbf(b, "<div id=\"t%d\" class=\"card\" onclick=\"%s\"><div class=\"ic c%d\">%s</div><div class=\"tx\"><div class=\"ct\">", i, fn, t->cat, t->icon);
  sbe(b, L(t->en));
  sbf(b, "</div><div class=\"cd\">");
  sbe(b, L(t->den));
  sbf(b, "</div></div></div>");
}
static void tool_list(Sb *b, const char *fn, const char *q)
{
  int any = 0;
  for (int c = 0; c < BP_CAT_N; c++) {
    int n = 0;
    if (A.cat && A.cat != c + 1 && !*q) continue;
    for (int i = 0; i < bp_tool_count; i++) {
      const BpTool *t = &bp_tools[i];
      if (t->cat != c || (*q && !has(L(t->en), q) && !has(t->en, q) && !has(L(t->den), q) && !has(t->den, q) && !has(t->id, q))) continue;
      if (!n++) sbf(b, "<div class=\"cat\">%s</div><div class=\"grid\">", L(bp_cat_names[c]));
      tool_card(b, i, fn);
      any = 1;
    }
    if (n) sbf(b, "</div>");
  }
  if (!any) sbf(b, "<div class=\"sub\">%s</div>", L("Nothing found"));
}
static void draw_home(void)
{
  Sb b = {0};
  sbf(&b, "<div id=\"home\" class=\"scroll\"><div class=\"wrap\"><h1>%s</h1><div class=\"sub\">%s</div><div class=\"chips\">",
      L("Everything for PDF, only on this device"), L("Your files are never sent anywhere. Drop a PDF here to open it in the editor."));
  for (int c = 0; c <= BP_CAT_N; c++) sbf(&b, "<div id=\"cat%d\" class=\"chip%s\" onclick=\"ui_cat\">%s</div>", c, A.cat == c ? " on" : "", c ? L(bp_cat_names[c - 1]) : L("All"));
  sbf(&b, "</div><div id=\"list\">");
  tool_list(&b, "ui_tool", A.query);
  sbf(&b, "</div></div></div>");
  luna_dom_set_inner_html(el("main"), b.s);
  free(b.s);
}

static void size_text(char *o, size_t n, size_t v) {
  if (v < 1024 * 1024) snprintf(o, n, "%.1f KB", (double)v / 1024);
  else snprintf(o, n, "%.1f MB", (double)v / 1048576);
}
static void draw_files(Sb *b, const BpTool *t)
{
  int need = t ? t->min_files : 0;
  sbf(b, "<div class=\"panel\"><div class=\"ph\">%s</div><div id=\"drop\" onclick=\"ui_add\"><div class=\"big\">\uf093</div><div>%s</div><div class=\"hint\">", L("Files"), L("Click to choose, or drop files here"));
  int a = t ? t->accept : BP_IN_ANY;
  sbf(b, "%s", a & BP_IN_ANY ? L("Any file") : a & BP_IN_IMAGE ? "JPG / PNG / BMP / GIF / PSD / TGA / SVG" : a & BP_IN_TEXT ? L("Text files") : "PDF");
  sbf(b, "%s</div></div>", need == 2 ? L(", two or more") : need == 1 ? L(", several at once are fine") : "");
  for (int i = 0; i < A.nfiles; i++) {
    char z[32];
    size_text(z, sizeof z, A.files[i].size);
    sbf(b, "<div class=\"row\"><span class=\"fs\">%d</span><div class=\"fn\">", i + 1);
    sbe(b, A.files[i].name);
    sbf(b, "</div><span class=\"fs\">%s</span>", z);
    if (A.nfiles > 1) sbf(b, "<div id=\"fu%d\" class=\"tb\" onclick=\"ui_fup\">\uf077</div><div id=\"fd%d\" class=\"tb\" onclick=\"ui_fdown\">\uf078</div>", i, i);
    sbf(b, "<div id=\"fx%d\" class=\"tb\" onclick=\"ui_fdel\">\uf00d</div></div>", i);
  }
  sbf(b, "</div>");
}
static int has_option(const BpParam *p, const char *v) {
  for (const char *s = p->opts; s && *s;) {
    size_t n = strcspn(s, "=");
    if (strlen(v) == n && !strncmp(s, v, n)) return 1;
    s = strchr(s, ';');
    if (s) s++;
  }
  return 0;
}
static void draw_form(Sb *b, Form *f)
{
  const BpTool *t = &bp_tools[f->tool];
  if (!t->params[0].key) sbf(b, "<div class=\"sub\">%s</div>", L("There is nothing to set"));
  for (int i = 0; t->params[i].key && i < MAXP; i++) {
    const BpParam *p = &t->params[i];
    const char *v = form_val(f, i);
    if (p->type == BP_CHECK) {
      sbf(b, "<div id=\"c%d\" class=\"chk%s\" onclick=\"ui_check\"><div class=\"box\">\uf00c</div><div>", i, atoi(v) ? " on" : "");
      sbe(b, L(p->en));
      sbf(b, "</div></div>");
      continue;
    }
    sbf(b, "<div class=\"lab\">");
    sbe(b, L(p->en));
    sbf(b, "</div>");
    if (p->type == BP_SELECT) {
      int k = 0;
      sbf(b, "<div class=\"opts\">");
      if (!has_option(p, v)) v = p->def;
      for (const char *s = p->opts; s && *s; k++) {
        size_t n = strcspn(s, "="), len = strcspn(s, ";");
        char lab[160];
        snprintf(lab, sizeof lab, "%.*s", (int)(len - n - 1), s + n + 1);
        sbf(b, "<div id=\"o%d\" class=\"opt%s\" onclick=\"ui_opt\">", i * 100 + k, strlen(v) == n && !strncmp(s, v, n) ? " on" : "");
        sbe(b, L(lab));
        sbf(b, "</div>");
        s += len;
        if (*s) s++;
      }
      sbf(b, "</div>");
    } else if (p->type == BP_AREA) {
      sbf(b, "<textarea id=\"p%d\" class=\"in\">", i);
      sbe(b, v);
      sbf(b, "</textarea>");
    } else if (p->type == BP_FILE) {
      sbf(b, "<div class=\"opts\"><div id=\"g%d\" class=\"btn\" onclick=\"ui_pfile\">%s</div><div class=\"fn\" style=\"margin-top:9px;\">", i, L("Choose a picture"));
      sbe(b, f->file[i].name ? f->file[i].name : "");
      sbf(b, "</div></div>");
    } else {
      if (p->type == BP_COLOR) {
        sbf(b, "<div class=\"opts\" style=\"margin-bottom:7px;\">");
        for (int k = 0; k < 8; k++) sbf(b, "<div id=\"k%d\" class=\"sw\" style=\"background:%s;\" onclick=\"ui_swatch\"></div>", i * 100 + k, pal_hex[k]);
        sbf(b, "</div>");
      }
      sbf(b, "<input id=\"p%d\" class=\"in\" type=\"%s\" value=\"", i, p->type == BP_PASS ? "password" : "text");
      sbe(b, v);
      sbf(b, "\"/>");
    }
    if (p->opts && p->type != BP_SELECT) {
      char h[300];
      if (p->type == BP_AREA) snprintf(h, sizeof h, "%s", L("e.g. Chapter 1 | 1"));
      else snprintf(h, sizeof h, "%s", L(p->opts));
      sbf(b, "<div class=\"hint\">");
      sbe(b, h);
      sbf(b, "</div>");
    }
  }
}
/* what the user typed -> the form */
static void pull(void)
{
  Form *f = cur_form();
  if (!f || A.busy) return;
  for (int i = 0; bp_tools[f->tool].params[i].key && i < MAXP; i++) {
    int t = bp_tools[f->tool].params[i].type;
    char id[16];
    if (t == BP_CHECK || t == BP_SELECT || t == BP_FILE) continue;
    snprintf(id, sizeof id, "p%d", i);
    int e = el(id);
    if (e >= 0 && strcmp(luna_get_value(e), form_val(f, i))) form_set(f, i, luna_get_value(e));
  }
}
static void draw_result(Sb *b)
{
  if (A.busy) sbf(b, "<div class=\"panel\"><div class=\"ph\">%s</div><div id=\"bar\"><div id=\"barin\"></div></div><div class=\"btn\" onclick=\"ui_cancel\">%s</div></div>", L("Working …"), L("Stop"));
  else if (A.err[0]) {
    sbf(b, "<div class=\"panel\"><div class=\"bad\">\uf071 ");
    sbe(b, A.err);
    sbf(b, "</div></div>");
  }
  else if (A.nout) {
    sbf(b, "<div class=\"panel\"><div class=\"ph good\">\uf058 %s</div>", L("Done"));
    if (A.note) {
      sbf(b, "<div class=\"note\">");
      sbe(b, A.note);
      sbf(b, "</div>");
    }
    int show_n = A.nout < 60 ? A.nout : 60;
    for (int i = 0; i < show_n; i++) {
      char z[32];
      size_text(z, sizeof z, A.out[i].size);
      sbf(b, "<div class=\"row\"><div class=\"fn\">");
      sbe(b, A.out[i].name);
      sbf(b, "</div><span class=\"fs\">%s</span>", z);
      if (is_pdf(&A.out[i])) sbf(b, "<div id=\"re%d\" class=\"tb\" onclick=\"ui_ropen\">\uf06e</div>", i);
      sbf(b, "<div id=\"rs%d\" class=\"btn go\" style=\"margin:0;\" onclick=\"ui_rsave\">%s</div></div>", i, L("Save"));
    }
    if (A.nout > show_n) sbf(b, "<div class=\"hint\">%s %d</div>", L("and more:"), A.nout - show_n);
    sbf(b, "<div class=\"opts\" style=\"margin-top:13px;\">");
    if (A.nout > 1) sbf(b, "<div class=\"btn\" onclick=\"ui_rall\">\uf0c7 %s</div>", L("Save all"));
    sbf(b, "<div class=\"btn\" onclick=\"ui_rnext\">\uf061 %s</div></div></div>", L("Use the result in another tool"));
  }
}
static void draw_tool(void)
{
  Sb b = {0};
  const BpTool *t = &bp_tools[A.form.tool];
  sbf(&b, "<div id=\"tool\" class=\"scroll\"><div class=\"wrap\"><div style=\"display:flex;align-items:center;\"><div class=\"tb\" onclick=\"ui_back\">\uf060</div><div class=\"ic c%d\" style=\"margin-left:7px;\">%s</div><div class=\"tx\"><h1 style=\"margin:0;\">", t->cat, t->icon);
  sbe(&b, L(t->en));
  sbf(&b, "</h1><div class=\"sub\">");
  sbe(&b, L(t->den));
  sbf(&b, "</div></div></div><div class=\"cols\"><div class=\"col\">");
  draw_files(&b, t);
  draw_result(&b);
  sbf(&b, "</div><div class=\"colr\"><div class=\"panel\"><div class=\"ph\">%s</div>", L("Options"));
  draw_form(&b, &A.form);
  sbf(&b, "<div class=\"btn go wide\" onclick=\"ui_run\"><span class=\"gl\">\uf04b</span>%s</div></div></div></div></div></div>", L("Run"));
  luna_dom_set_inner_html(el("main"), b.s);
  free(b.s);
}
static void draw_flow(void)
{
  Sb b = {0};
  sbf(&b, "<div id=\"flow\" class=\"scroll\"><div class=\"wrap\"><h1>%s</h1><div class=\"sub\">%s</div><div class=\"cols\"><div class=\"col\">", L("Workflow"),
      L("Chain tools: the result of each step goes into the next one."));
  sbf(&b, "<div class=\"panel\"><div class=\"ph\">%s</div>", L("Steps"));
  for (int i = 0; i < A.nstep; i++) {
    const BpTool *t = &bp_tools[A.step[i].tool];
    sbf(&b, "<div class=\"row\"><div id=\"st%d\" class=\"card tx\" style=\"padding:7px;%s\" onclick=\"ui_step\"><div class=\"ic c%d\" style=\"width:30px;height:30px;font-size:13px;\">%s</div><div class=\"tx\">%d. ", i, i == A.cur ? "border-color:var(--acc);" : "", t->cat, t->icon, i + 1);
    sbe(&b, L(t->en));
    sbf(&b, "</div></div><div id=\"su%d\" class=\"tb\" onclick=\"ui_sup\">\uf077</div><div id=\"sd%d\" class=\"tb\" onclick=\"ui_sdown\">\uf078</div><div id=\"sx%d\" class=\"tb\" onclick=\"ui_sdel\">\uf00d</div></div>", i, i, i);
  }
  sbf(&b, "<div class=\"opts\" style=\"margin-top:13px;\"><div class=\"btn\" onclick=\"ui_sadd\">\uf067 %s</div><div class=\"btn\" onclick=\"ui_fload\">\uf07c %s</div>", L("Add a step"), L("Load"));
  if (A.nstep) sbf(&b, "<div class=\"btn\" onclick=\"ui_fsave\">\uf0c7 %s</div>", L("Save"));
  sbf(&b, "</div></div>");
  draw_files(&b, A.nstep ? &bp_tools[A.step[0].tool] : NULL);
  draw_result(&b);
  sbf(&b, "</div><div class=\"colr\"><div class=\"panel\"><div class=\"ph\">");
  if (A.nstep) {
    const BpTool *t = &bp_tools[A.step[A.cur].tool];
    sbf(&b, "%d. ", A.cur + 1);
    sbe(&b, L(t->en));
    sbf(&b, "</div>");
    draw_form(&b, &A.step[A.cur]);
  }
  else sbf(&b, "%s</div><div class=\"sub\">%s</div>", L("Options"), L("Add steps and set them up here. Example: merge, page numbers, compress, encrypt"));
  if (A.nstep) sbf(&b, "<div class=\"btn go wide\" onclick=\"ui_run\"><span class=\"gl\">\uf04b</span>%s</div>", L("Run all"));
  sbf(&b, "</div></div></div></div></div>");
  luna_dom_set_inner_html(el("main"), b.s);
  free(b.s);
}

/* ================================================================== editor */

static const char *const tool_ic[T_N] = {"\uf256", "\uf246", "\uf245", "\uf031", "\uf591", "\uf0cd", "\uf0cc", "\uf0c8", "\uf111", "\uf068", "\uf061", "\uf304", "\uf5b7"};
static const char *const tool_nm[T_N] = {"Select text, scroll and fill forms", "Select and copy text", "Select and move annotations", "Add text", "Highlight", "Underline", "Strike out", "Rectangle", "Ellipse", "Line", "Arrow", "Pen", "Picture or signature"};

/* ---- work away from the window, so that it never stands still: reading a file, opening it, drawing a page.
 * One thing at a time. The engine has one user at a time as well, hence the doc_wait() in front of its functions below. */
enum { W_NONE, W_READ, W_OPEN, W_DRAW };
static struct {
  int kind, done, running;
  BpFile in;                  /* W_READ: its path and the contents; W_OPEN: the document */
  int purpose, index;
  char *password;
  BpDoc *doc;                 /* W_OPEN: the result; W_DRAW: the source */
  char err[300];
  int need, converted;
  int page, thumb, w, h, gen;
  unsigned char *px;
#if defined(_WIN32)
  HANDLE thread;
#elif !defined(__EMSCRIPTEN__)
  pthread_t thread;
#endif
} W;
static struct {               /* the file to open next: first its path, then its contents */
  char *path, *name, *password;
  unsigned char *data;
  size_t size;
  int purpose, index, first;  /* first: named on the command line */
  double since;
} R;
static unsigned char *flipped(unsigned char *d, int w, int h);
static void draw_dialog(void);

static void work_run(void)
{
  if (W.kind == W_READ) W.in.data = slurp(W.in.name, &W.in.size);
  else if (W.kind == W_OPEN) W.doc = bp_doc_open_own(W.in.data, W.in.size, W.password, W.err, sizeof W.err, &W.need);
  else W.px = flipped(bp_doc_render(W.doc, W.page, W.w, W.h), W.w, W.h);
  __atomic_store_n(&W.done, 1, __ATOMIC_RELEASE);
}
#if defined(_WIN32)
static DWORD WINAPI work_thread(LPVOID u) {
  (void)u;
  work_run();
  return 0;
}
#elif !defined(__EMSCRIPTEN__)
static void *work_thread(void *u) {
  (void)u;
  work_run();
  return NULL;
}
#endif
static void work_begin(int kind)
{
  W.kind = kind;
  W.done = W.running = 0;
#if defined(_WIN32)
  W.thread = CreateThread(NULL, 16u << 20, work_thread, NULL, 0, NULL);
  W.running = W.thread != NULL;
#elif !defined(__EMSCRIPTEN__)
  pthread_attr_t a;
  pthread_attr_init(&a);
  pthread_attr_setstacksize(&a, 16u << 20); /* the parser recurses */
  W.running = !pthread_create(&W.thread, &a, work_thread, NULL);
  pthread_attr_destroy(&a);
#endif
  if (!W.running) work_run();
}
static void work_join(void)
{
  if (!W.running) return;
#if defined(_WIN32)
  WaitForSingleObject(W.thread, INFINITE);
  CloseHandle(W.thread);
#elif !defined(__EMSCRIPTEN__)
  pthread_join(W.thread, NULL);
#endif
  W.running = 0;
}
static void doc_wait(void) {
  if (W.kind == W_OPEN || W.kind == W_DRAW) work_join();
}
static int opening(void) {
  return R.path || R.data || W.kind == W_READ || W.kind == W_OPEN;
}
#define bp_doc_open(...) (doc_wait(), bp_doc_open(__VA_ARGS__))
#define bp_doc_free(...) (doc_wait(), bp_doc_free(__VA_ARGS__))
#define bp_doc_pages(...) (doc_wait(), bp_doc_pages(__VA_ARGS__))
#define bp_doc_page_size(...) (doc_wait(), bp_doc_page_size(__VA_ARGS__))
#define bp_doc_render(...) (doc_wait(), bp_doc_render(__VA_ARGS__))
#define bp_doc_text(...) (doc_wait(), bp_doc_text(__VA_ARGS__))
#define bp_doc_save(...) (doc_wait(), bp_doc_save(__VA_ARGS__))
#define bp_doc_annot_add(...) (doc_wait(), bp_doc_annot_add(__VA_ARGS__))
#define bp_doc_annot_image(...) (doc_wait(), bp_doc_annot_image(__VA_ARGS__))
#define bp_doc_annot_count(...) (doc_wait(), bp_doc_annot_count(__VA_ARGS__))
#define bp_doc_annot_rect(...) (doc_wait(), bp_doc_annot_rect(__VA_ARGS__))
#define bp_doc_annot_move(...) (doc_wait(), bp_doc_annot_move(__VA_ARGS__))
#define bp_doc_annot_delete(...) (doc_wait(), bp_doc_annot_delete(__VA_ARGS__))
#define bp_doc_widget_rect(...) (doc_wait(), bp_doc_widget_rect(__VA_ARGS__))
#define bp_doc_widget_get(...) (doc_wait(), bp_doc_widget_get(__VA_ARGS__))
#define bp_doc_widget_set(...) (doc_wait(), bp_doc_widget_set(__VA_ARGS__))
#define bp_doc_rotate(...) (doc_wait(), bp_doc_rotate(__VA_ARGS__))
#define bp_doc_page_delete(...) (doc_wait(), bp_doc_page_delete(__VA_ARGS__))
#define bp_doc_page_move(...) (doc_wait(), bp_doc_page_move(__VA_ARGS__))
#define bp_doc_page_dup(...) (doc_wait(), bp_doc_page_dup(__VA_ARGS__))
#define bp_doc_page_blank(...) (doc_wait(), bp_doc_page_blank(__VA_ARGS__))

/* the characters of a page, kept for the pages used last; valid until the next call */
static struct {
  int on, page, n;
  unsigned used;
  BpChar *c;
} TC[6];
static unsigned tc_clock;
static int text_cached(int p) {
  for (int i = 0; i < 6; i++) if (TC[i].on && TC[i].page == p) return 1;
  return 0;
}
static const BpChar *page_text(int p, int *n)
{
  int k = 0;
  for (int i = 0; i < 6; i++) {
    if (TC[i].on && TC[i].page == p) {
      TC[i].used = ++tc_clock;
      *n = TC[i].n;
      return TC[i].c;
    }
    if (TC[i].used < TC[k].used) k = i;
  }
  free(TC[k].c);
  TC[k].c = bp_doc_text(A.doc, p, &TC[k].n);
  if (!TC[k].c) TC[k].n = 0;
  TC[k].on = 1;
  TC[k].page = p;
  TC[k].used = ++tc_clock;
  *n = TC[k].n;
  return TC[k].c;
}
static void text_forget(void)
{
  for (int i = 0; i < 6; i++) free(TC[i].c);
  memset(TC, 0, sizeof TC);
  A.ts_p0 = A.ts_i0 = A.ts_p1 = A.ts_i1 = A.selecting = 0;
  A.hover = -1;
}

static void pages_free(void) {
  text_forget();
  A.gen++; /* a page that is being drawn is not wanted any more */
  for (int i = 0; i < A.npg; i++) free(A.pg[i].px);
  free(A.pg);
  A.pg = NULL;
  A.npg = 0;
  free(A.thumb);
  A.thumb = NULL;
  free(A.work);
  A.work = NULL;
}
static void pages_read(void)
{
  for (int i = 0; i < A.npg; i++) if (A.pg[i].tw) {
      char k[32];
      snprintf(k, sizeof k, "bpdf://p%d", i);
      luna_invalidate_texture(k);
    }
  pages_free();
  A.npg = bp_doc_pages(A.doc);
  A.pg = calloc((size_t)A.npg + 1, sizeof *A.pg);
  A.thumb = calloc((size_t)A.npg + 1, 1);
  for (int i = 0; i < A.npg; i++) {
    A.pg[i].w = 595;
    A.pg[i].h = 842;
    bp_doc_page_size(A.doc, i, &A.pg[i].w, &A.pg[i].h);
  }
  if (A.page >= A.npg) A.page = A.npg - 1;
  if (A.page < 0) A.page = 0;
  A.sel = -1;
  A.drag = 0;
  A.hit_page = -1;
}
static void window_for(int p) {
  A.first = p < WIN ? 0 : p - WIN / 4;
  if (A.first + WIN > A.npg) A.first = A.npg > WIN ? A.npg - WIN : 0;
}
static void doc_close(void)
{
  bp_widget_free(&A.field);
  pages_free();
  bp_doc_free(A.doc);
  A.doc = NULL;
  free(A.name);
  A.name = NULL;
  for (int i = 0; i < A.nundo; i++) free(A.undo[i].d);
  A.nundo = 0;
  A.changed = A.fresh = 0;
  A.page = A.first = 0;
  free(A.hit);
  A.hit = NULL;
  A.hit_n = 0;
}
static void doc_open(const char *name, unsigned char *data, size_t size, const char *password) /* takes data */
{
  unsigned char *d = realloc(data, size + 1);
  if (!d || R.data || W.kind == W_OPEN) { /* one file at a time */
    free(d ? d : data);
    return;
  }
  d[size] = 0;
  R.data = d;
  R.size = size;
  R.name = dup_s(name);
  R.password = dup_s(password);
  if (!R.path) R.since = A.now;
}
static void doc_opened(void) /* W_OPEN is done */
{
  BpDoc *d = W.doc;
  char *nm = W.in.name;
  int wrong = W.need && *W.password;
  free(W.password);
  W.password = NULL;
  if (!d) {
    if (W.need) {
      file_free(&A.pend);
      A.pend = W.in;
      A.dlg = D_PASS;
      if (wrong) toast("%s", L("Wrong password"));
    }
    else {
      free(nm);
      free(W.in.data);
      toast("%s", W.err);
      if (R.first && !A.doc) A.view = V_HOME;
    }
    R.first = 0;
    redo();
    return;
  }
  if (W.converted) {
    char *dot = strrchr(nm, '.'), *pn = malloc(strlen(nm) + 5);
    sprintf(pn, "%.*s.pdf", (int)(dot && dot > nm ? dot - nm : (long)strlen(nm)), nm);
    free(nm);
    nm = pn;
  }
  R.first = 0;
  doc_close();
  A.doc = d;
  A.name = nm;
  A.changed = A.fresh = W.converted;
  A.view = V_EDIT;
  A.fit = 1;
  A.zoom = 1;
  A.tool = T_HAND;
  A.dlg = D_NONE;
  pages_read();
  redo();
}
/* size and picture of a page (p) or thumbnail (t) box */
static void box_css(char *o, size_t n, char kind, int i, int picture)
{
  double w = kind == 'p' ? A.pg[i].w * A.zoom : 88, h = kind == 'p' ? A.pg[i].h * A.zoom : fmin(150, 88 * A.pg[i].h / A.pg[i].w);
  int l = snprintf(o, n, "width:%dpx;height:%dpx;", (int)(w + .5), (int)(h + .5));
  if (picture) snprintf(o + l, n - (size_t)l, "background-image:url('bpdf://%c%d');", kind, i);
}
static void box_set(char kind, int i, int picture)
{
  char id[16], st[100];
  snprintf(id, sizeof id, kind == 'p' ? "pg%d" : "ti%d", i);
  box_css(st, sizeof st, kind, i, picture);
  if (el(id) >= 0) luna_dom_set_attr(el(id), "style", st);
}
static void draw_edit(void)
{
  char st[100];
  Sb b = {0};
  if (!A.doc && opening()) {
    luna_dom_set_inner_html(el("main"), "");
    return;
  }
  if (!A.doc) {
    sbf(&b, "<div id=\"empty\"><div class=\"big\" style=\"font-size:46px;\">\uf1c1</div><h1 style=\"margin-top:14px;\">%s</h1><div class=\"sub\">%s</div><div class=\"btn go\" onclick=\"ui_open\"><span class=\"gl\">\uf07c</span>%s</div></div>",
        L("Open a PDF to edit it"), L("Read, search, annotate, sign and rearrange pages"), L("Open a PDF"));
    luna_dom_set_inner_html(el("main"), b.s);
    free(b.s);
    return;
  }
  sbf(&b, "<div id=\"ebar\"><div class=\"tb\" onclick=\"ui_open\">\uf07c</div><div class=\"tb%s\" id=\"save\" onclick=\"ui_save\">\uf0c7<span class=\"word\">&nbsp;%s</span></div><div class=\"tb\" onclick=\"ui_undo\">\uf0e2</div><div class=\"sep\"></div>", A.changed ? " on" : "", L("Save"));
  for (int i = 0; i < T_N; i++) {
    sbf(&b, "<div id=\"tool%d\" class=\"tb%s\" title=\"%s\" onclick=\"ui_pen\">%s</div>", i, A.tool == i ? " on" : "", L(tool_nm[i]), tool_ic[i]);
  }
  sbf(&b, "<div class=\"sep\"></div>");
  for (int k = 0; k < 8; k++) sbf(&b, "<div id=\"pen%d\" class=\"sw%s\" style=\"background:%s;width:20px;height:20px;margin-right:4px;\" onclick=\"ui_color\"></div>", k, A.color == k ? " on" : "", pal_hex[k]);
  sbf(&b, "<div class=\"tb\" onclick=\"ui_width\">\uf1fc %d</div><div class=\"tb\" onclick=\"ui_fsize\">\uf035 %d</div><div class=\"sep\"></div>", A.width, A.fsize);
  sbf(&b, "<div class=\"tb\" onclick=\"ui_zout\">\uf010</div><div class=\"tb\" id=\"zoom\" onclick=\"ui_fit\">%d%%</div><div class=\"tb\" onclick=\"ui_zin\">\uf00e</div><div class=\"sep\"></div>", (int)(A.zoom * 75 + .5));
  sbf(&b, "<div class=\"tb\" onclick=\"ui_pprev\">\uf077</div><input id=\"pno\" type=\"text\" value=\"%d\"/><span class=\"fs\" style=\"margin-left:6px;\">/ %d</span><div class=\"tb\" onclick=\"ui_pnext\">\uf078</div><div class=\"sep\"></div>", A.page + 1, A.npg);
  sbf(&b, "<div class=\"tb\" onclick=\"ui_rotl\">\uf2ea</div><div class=\"tb\" onclick=\"ui_rotr\">\uf2f9</div><div class=\"tb\" onclick=\"ui_pup\">\uf062</div><div class=\"tb\" onclick=\"ui_pdown\">\uf063</div><div class=\"tb\" onclick=\"ui_pdup\">\uf24d</div><div class=\"tb\" onclick=\"ui_pnew\">\uf15b</div><div class=\"tb\" onclick=\"ui_pdel\">\uf2ed</div><div class=\"sep\"></div>");
  sbf(&b, "<input id=\"find\" type=\"text\" placeholder=\"%s\" value=\"", L("Find in document"));
  sbe(&b, A.find);
  sbf(&b, "\"/><div class=\"tb\" onclick=\"ui_find\">\uf002</div><div class=\"tb\" onclick=\"ui_use\">\uf0ad<span class=\"word\">&nbsp;%s</span></div></div>", L("Use in a tool"));
  sbf(&b, "<div id=\"body\"><div id=\"side\">");
  window_for(A.page);
  int last = A.first + WIN < A.npg ? A.first + WIN : A.npg;
  for (int i = A.first; i < last; i++) {
    box_css(st, sizeof st, 't', i, 0);
    sbf(&b, "<div id=\"th%d\" class=\"th%s\" onclick=\"ui_thumb\"><div id=\"ti%d\" class=\"ti\" style=\"%s\"></div><div class=\"tn\">%d</div></div>", i, i == A.page ? " on" : "", i, st, i + 1);
  }
  sbf(&b, "</div><div id=\"stage\"><div id=\"pages\">");
  for (int i = A.first; i < last; i++) {
    box_css(st, sizeof st, 'p', i, 0);
    sbf(&b, "<div id=\"pg%d\" class=\"pg\" style=\"%s\"></div>", i, st);
  }
  sbf(&b, "</div></div></div>");
  luna_dom_set_inner_html(el("main"), b.s);
  free(b.s);
  for (int i = 0; i < A.npg; i++) {
    A.pg[i].tw = 0;
    if (A.thumb[i] == 2) A.thumb[i] = 1;
  }
}

/* ---- drawing on the raster of a page: previews while the pointer moves, search hits */
static void dot(unsigned char *px, int w, int h, int x, int y, const double *c, double a)
{
  if (x < 0 || y < 0 || x >= w || y >= h) return;
  unsigned char *p = px + ((size_t)(h - 1 - y) * (size_t)w + (size_t)x) * 4;
  for (int k = 0; k < 3; k++) p[k] = (unsigned char)(p[k] * (1 - a) + c[k] * 255 * a);
}
static void box_fill(unsigned char *px, int w, int h, double x0, double y0, double x1, double y1, const double *c, double a)
{
  if (x0 > x1) {
    double t = x0;
    x0 = x1;
    x1 = t;
  }
  if (y0 > y1) {
    double t = y0;
    y0 = y1;
    y1 = t;
  }
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > w) x1 = w;
  if (y1 > h) y1 = h;
  for (int y = (int)y0; y < y1; y++) for (int x = (int)x0; x < x1; x++) dot(px, w, h, x, y, c, a);
}
static void seg(unsigned char *px, int w, int h, double x0, double y0, double x1, double y1, double t, const double *c)
{
  double l = hypot(x1 - x0, y1 - y0), r = t / 2 < .7 ? .7 : t / 2;
  int n = (int)(l / (r > 2 ? r / 2 : 1)) + 1, R = (int)ceil(r);
  if (n > 20000) n = 20000;
  for (int i = 0; i <= n; i++) {
    double x = x0 + (x1 - x0) * i / n, y = y0 + (y1 - y0) * i / n;
    for (int v = -R; v <= R; v++) for (int u = -R; u <= R; u++) if (u * u + v * v <= r * r + .3) dot(px, w, h, (int)(x + u), (int)(y + v), c, 1);
  }
}
/* characters between two points in reading order: [*a, *b) */
static int text_range(const BpChar *c, int n, double x0, double y0, double x1, double y1, int *a, int *b)
{
  int i0 = -1, i1 = -1;
  double d0 = 1e18, d1 = 1e18;
  for (int i = 0; i < n; i++) {
    double cy0 = y0 < c[i].y0 ? c[i].y0 - y0 : y0 > c[i].y1 ? y0 - c[i].y1 : 0, cx0 = x0 < c[i].x0 ? c[i].x0 - x0 : x0 > c[i].x1 ? x0 - c[i].x1 : 0;
    double cy1 = y1 < c[i].y0 ? c[i].y0 - y1 : y1 > c[i].y1 ? y1 - c[i].y1 : 0, cx1 = x1 < c[i].x0 ? c[i].x0 - x1 : x1 > c[i].x1 ? x1 - c[i].x1 : 0;
    double e0 = cy0 * cy0 * 9 + cx0 * cx0, e1 = cy1 * cy1 * 9 + cx1 * cx1;
    if (e0 < d0) {
      d0 = e0;
      i0 = i;
    }
    if (e1 < d1) {
      d1 = e1;
      i1 = i;
    }
  }
  if (i0 < 0 || i1 < 0 || (d0 > 3600 && d1 > 3600)) return 0;
  *a = i0 < i1 ? i0 : i1;
  *b = (i0 > i1 ? i0 : i1) + 1;
  return 1;
}
static int next_line(const BpChar *c, int *i, int b, double r[4]) /* the rectangle of the next run of one line in [*i, b) */
{
  while (*i < b && c[*i].x1 - c[*i].x0 <= 0) (*i)++;
  if (*i >= b) return 0;
  int l = c[*i].line;
  r[0] = r[1] = 1e18;
  r[2] = r[3] = -1e18;
  for (; *i < b && c[*i].line == l; (*i)++) {
    r[0] = fmin(r[0], c[*i].x0);
    r[1] = fmin(r[1], c[*i].y0);
    r[2] = fmax(r[2], c[*i].x1);
    r[3] = fmax(r[3], c[*i].y1);
  }
  return 1;
}
/* the selected text in reading order; 0: nothing is selected */
static int ts_range(int *p0, int *i0, int *p1, int *i1)
{
  int swap = A.ts_p1 < A.ts_p0 || (A.ts_p1 == A.ts_p0 && A.ts_i1 < A.ts_i0);
  *p0 = swap ? A.ts_p1 : A.ts_p0;
  *i0 = swap ? A.ts_i1 : A.ts_i0;
  *p1 = swap ? A.ts_p0 : A.ts_p1;
  *i1 = swap ? A.ts_i0 : A.ts_i1;
  return *p0 != *p1 || *i0 != *i1;
}
static const BpChar *ts_on(int p, int *a, int *b) /* its characters on a page: [*a, *b), or NULL */
{
  int p0, i0, p1, i1, n;
  if (!ts_range(&p0, &i0, &p1, &i1) || p < p0 || p > p1) return NULL;
  const BpChar *c = page_text(p, &n);
  *a = p == p0 ? i0 : 0;
  *b = p == p1 && i1 < n ? i1 : n;
  return *a < *b ? c : NULL;
}
static void upload(int p, const unsigned char *px) {
  char k[32];
  snprintf(k, sizeof k, "bpdf://p%d", p);
  luna_update_texture_rgba(k, A.pg[p].tw, A.pg[p].th, px);
}
static void paint(int p) /* the page with everything that is not part of the document yet */
{
  Page *g = &A.pg[p];
  if (!g->px || !g->tw) return;
  size_t n = (size_t)g->tw * (size_t)g->th * 4;
  int annots = A.tool == T_HAND ? bp_doc_annot_count(A.doc, p) : 0;
  int over = annots || (A.drag && A.dpage == p) || (A.sel >= 0 && A.sel_page == p) || (A.hit_page == p && A.hit), ta, tb;
  const BpChar *ts = ts_on(p, &ta, &tb);
  if (ts) over = 1;
  if (!over) {
    upload(p, g->px);
    return;
  }
  unsigned char *w = realloc(A.work, n);
  if (!w) return;
  A.work = w;
  memcpy(w, g->px, n);
  double k = g->tw / g->w;
  const double *c = pal[A.color], blue[3] = {.31, .27, .9}, orange[3] = {1, .6, 0};
  int W = g->tw, H = g->th;
  for (int i = 0; i < annots; i++) {
    double r[4];
    if (bp_doc_widget_rect(A.doc, p, i, r))
      box_fill(w, W, H, r[0] * k, r[1] * k, r[2] * k, r[3] * k, blue, .14);
  }
  if (A.hit_page == p && A.hit) {
    int qn = 0;
    for (const char *q = A.find; *q; q++) if ((*q & 0xC0) != 0x80 && *q != ' ') qn++;
    int e = A.hit_i, got = 0;
    while (e < A.hit_n && got < qn) {
      if (A.hit[e].ch != ' ') got++;
      e++;
    }
    double r[4];
    for (int i = A.hit_i; next_line(A.hit, &i, e, r);) box_fill(w, W, H, r[0] * k - 1, r[1] * k - 1, r[2] * k + 1, r[3] * k + 1, orange, .42);
  }
  if (ts) {
    double r[4];
    while (next_line(ts, &ta, tb, r)) box_fill(w, W, H, r[0] * k, r[1] * k, r[2] * k, r[3] * k, blue, .33);
  }
  if (A.sel >= 0 && A.sel_page == p) {
    double x0 = A.sr[0] * k, y0 = A.sr[1] * k, x1 = A.sr[2] * k, y1 = A.sr[3] * k;
    seg(w, W, H, x0, y0, x1, y0, 2, blue);
    seg(w, W, H, x1, y0, x1, y1, 2, blue);
    seg(w, W, H, x1, y1, x0, y1, 2, blue);
    seg(w, W, H, x0, y1, x0, y0, 2, blue);
    box_fill(w, W, H, x1 - 5, y1 - 5, x1 + 5, y1 + 5, blue, 1);
  }
  if (A.drag && A.dpage == p) {
    double x0 = A.x0 * k, y0 = A.y0 * k, x1 = A.x1 * k, y1 = A.y1 * k, t = A.width * k;
    switch (A.tool) {
    case T_RECT:
      seg(w, W, H, x0, y0, x1, y0, t, c);
      seg(w, W, H, x1, y0, x1, y1, t, c);
      seg(w, W, H, x1, y1, x0, y1, t, c);
      seg(w, W, H, x0, y1, x0, y0, t, c);
      break;
    case T_IMG:
      box_fill(w, W, H, x0, y0, x1, y1, blue, .25);
      break;
    case T_ELL:
      for (int i = 0; i < 72; i++) {
        double a = i * M_PI / 36, b = (i + 1) * M_PI / 36, cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, rx = (x1 - x0) / 2, ry = (y1 - y0) / 2;
        seg(w, W, H, cx + rx * cos(a), cy + ry * sin(a), cx + rx * cos(b), cy + ry * sin(b), t, c);
      }
      break;
    case T_ARROW: {
      double a = atan2(y1 - y0, x1 - x0), l = 5 * t + 6 * k;  /* fall through */
      seg(w, W, H, x1, y1, x1 - l * cos(a - .45), y1 - l * sin(a - .45), t, c);
      seg(w, W, H, x1, y1, x1 - l * cos(a + .45), y1 - l * sin(a + .45), t, c);
    }
    case T_LINE:
      seg(w, W, H, x0, y0, x1, y1, t, c);
      break;
    case T_PEN:
      for (int i = 1; i < A.pts_n; i++) seg(w, W, H, A.pts[2 * i - 2] * k, A.pts[2 * i - 1] * k, A.pts[2 * i] * k, A.pts[2 * i + 1] * k, t, c);
      break;
    case T_HL:
    case T_UL:
    case T_ST: {
      int n2, a, b;
      const BpChar *ch = page_text(p, &n2);
      double r[4];
      if (ch && text_range(ch, n2, A.x0, A.y0, A.x1, A.y1, &a, &b))
        while (next_line(ch, &a, b, r)) {
          if (A.tool == T_HL) box_fill(w, W, H, r[0] * k, r[1] * k, r[2] * k, r[3] * k, c, .33);
          else {
            double y = (A.tool == T_UL ? r[3] : (r[1] + r[3]) / 2) * k;
            seg(w, W, H, r[0] * k, y, r[2] * k, y, 1.5 * k, c);
          }
        }
      break;
    }
    default:
      break;
    }
  }
  upload(p, w);
}
static void page_stale(int p) {
  if (p >= 0 && p < A.npg) {
    A.pg[p].stale = 1;
    A.thumb[p] = 0;
  }
}

/* ---- changes to the document */
static int snapshot(void)
{
  size_t n, total = 0;
  unsigned char *d = bp_doc_save(A.doc, &n);
  if (!d) return 0;
  for (int i = 0; i < A.nundo; i++) total += A.undo[i].n;
  while (A.nundo && (A.nundo == 40 || total + n > (size_t)200 << 20)) {
    total -= A.undo[0].n;
    free(A.undo[0].d);
    memmove(A.undo, A.undo + 1, sizeof(Snap) * (size_t)--A.nundo);
  }
  A.undo[A.nundo].d = d;
  A.undo[A.nundo].n = n;
  A.undo[A.nundo++].page = A.page;
  return 1;
}
static void unsnap(void) {
  if (A.nundo) free(A.undo[--A.nundo].d);
}
static void changed(void) {
  A.changed = 1;
  int e = el("save");
  if (e >= 0) luna_add_class(e, "on");
}
static void scroll_to(int p)
{
  if (p < A.first || p >= A.first + WIN) {
    A.page = p;
    redo();
    return;
  }
  char id[16];
  float y = 0, sy = 0;
  snprintf(id, sizeof id, "pg%d", p);
  int e = el(id), s = el("stage");
  if (e < 0 || s < 0) return;
  luna_element_bounds(e, NULL, &y, NULL, NULL);
  luna_element_bounds(s, NULL, &sy, NULL, NULL);
  set_scroll_top(s, elements[s].scroll_top + y - sy - 12, 1);
  A.page = p;
}
static void undo(void)
{
  if (!A.nundo) {
    toast("%s", L("Nothing to undo"));
    return;
  }
  Snap s = A.undo[--A.nundo];
  BpDoc *d = bp_doc_open(s.d, s.n, "", NULL, 0, NULL);
  free(s.d);
  if (!d) return;
  bp_doc_free(A.doc);
  A.doc = d;
  A.page = s.page;
  pages_read();
  if (!A.nundo && !A.fresh) A.changed = 0;
  redo();
}
static void page_op(int ok, int go) {
  if (!ok) {
    unsnap();
    return;
  }
  A.changed = 1;
  A.page = go;
  pages_read();
  redo();
}
static void sel_refresh(void) {
  int ours;
  if (A.sel >= 0 && !bp_doc_annot_rect(A.doc, A.sel_page, A.sel, A.sr, &ours)) A.sel = -1;
}
static void add_annot(const char *text)
{
  BpAnnot a = {0};
  static const BpAnnotType ty[T_N] = {[T_TEXT] = BP_A_TEXT, [T_HL] = BP_A_HIGHLIGHT, [T_UL] = BP_A_UNDERLINE, [T_ST] = BP_A_STRIKE, [T_RECT] = BP_A_RECT, [T_ELL] = BP_A_ELLIPSE, [T_LINE] = BP_A_LINE, [T_ARROW] = BP_A_ARROW, [T_PEN] = BP_A_INK};
  int p = A.dpage, ok = 0;
  a.type = ty[A.tool];
  a.x0 = A.x0;
  a.y0 = A.y0;
  a.x1 = A.x1;
  a.y1 = A.y1;
  a.r = pal[A.color][0];
  a.g = pal[A.color][1];
  a.b = pal[A.color][2];
  a.width = A.width;
  a.opacity = A.tool == T_HL ? .4 : 1;
  a.font_size = A.fsize;
  a.text = text;
  if (A.tool != T_LINE && A.tool != T_ARROW) {
    if (a.x0 > a.x1) {
      double t = a.x0;
      a.x0 = a.x1;
      a.x1 = t;
    }
    if (a.y0 > a.y1) {
      double t = a.y0;
      a.y0 = a.y1;
      a.y1 = t;
    }
  }
  snapshot();
  if (A.tool == T_HL || A.tool == T_UL || A.tool == T_ST) {
    int n, i, b;
    double r[4];
    const BpChar *c = page_text(p, &n);
    if (c && text_range(c, n, A.x0, A.y0, A.x1, A.y1, &i, &b)) while (next_line(c, &i, b, r)) {
        a.x0 = r[0];
        a.y0 = r[1];
        a.x1 = r[2];
        a.y1 = r[3];
        ok |= bp_doc_annot_add(A.doc, p, &a);
      }
    else if (a.x1 - a.x0 > 3 && a.y1 - a.y0 > 3) ok = bp_doc_annot_add(A.doc, p, &a); /* a scan: mark the area itself */
  } else if (A.tool == T_IMG) ok = bp_doc_annot_image(A.doc, p, A.image.data, A.image.size, a.x0, a.y0, a.x1, a.y1);
  else {
    if (A.tool == T_PEN) {
      a.pts = A.pts;
      a.npts = A.pts_n;
    }
    ok = bp_doc_annot_add(A.doc, p, &a);
  }
  if (ok) {
    changed();
    page_stale(p);
  }
  else unsnap();
}

/* ---- pointer */
static int page_at(double x, double y)
{
  int s = el("stage");
  float a, b, w, h;
  if (s < 0) return -1;
  luna_element_bounds(s, &a, &b, &w, &h);
  if (x < a || y < b || x > a + w - 14 || y > b + h) return -1; /* 14: the scroll bar */
  for (int i = A.first; i < A.npg && i < A.first + WIN; i++) {
    char id[16];
    snprintf(id, sizeof id, "pg%d", i);
    int e = el(id);
    if (e < 0 || !luna_element_bounds(e, &a, &b, &w, &h)) continue;
    if (x >= a && y >= b && x < a + w && y < b + h) return i;
    if (b > y) break;
  }
  return -1;
}
static void to_page(int p, double mx, double my, double *x, double *y)
{
  char id[16];
  float a = 0, b = 0;
  snprintf(id, sizeof id, "pg%d", p);
  luna_element_bounds(el(id), &a, &b, NULL, NULL);
  *x = fmin(fmax((mx - a) / A.zoom, 0), A.pg[p].w);
  *y = fmin(fmax((my - b) / A.zoom, 0), A.pg[p].h);
}
static int field_at(int p, double mx, double my)
{
  if (p < 0) return -1;
  double x, y, r[4];
  to_page(p, mx, my, &x, &y);
  for (int i = bp_doc_annot_count(A.doc, p) - 1; i >= 0; i--)
    if (bp_doc_widget_rect(A.doc, p, i, r) && x >= r[0] && x <= r[2] && y >= r[1] && y <= r[3]) return i;
  return -1;
}
static int field_apply(const char *text, int option)
{
  if (!snapshot()) return 0;
  if (!bp_doc_widget_set(A.doc, A.field_page, A.field_index, text, option)) {
    unsnap();
    return 0;
  }
  changed();
  /* The same field can have widgets on several pages. */
  for (int i = 0; i < A.npg; i++) page_stale(i);
  return 1;
}
/* Keep the active input inside its page so the stage scrolls and clips it. */
static int field_parent(void)
{
  char id[24];
  snprintf(id, sizeof id, "pg%d", A.field_page);
  return el(id);
}
/* Reject an over-limit edit as a unit, including a paste or an IME commit. */
static void field_check_length(int e)
{
  if (e < 0 || A.field.limit <= 0 || luna_ime_composing()) return;
  const char *v = luna_get_value(e);
  if (!strcmp(v, A.field_valid)) return;
  int n = 0;
  for (const unsigned char *s = (const unsigned char *)v; *s; s++)
    if ((*s & 0xc0) != 0x80) n++;
  if (n <= A.field.limit) snprintf(A.field_valid, sizeof A.field_valid, "%s", v);
  else {
    luna_set_value(e, A.field_valid);
    toast(L("Enter at most %d characters"), A.field.limit);
  }
}
static int field_finish(int commit)
{
  if (!A.field.kind) return 1;
  int e = el("fieldEdit");
  if (commit && e >= 0) {
    field_check_length(e);
    const char *v = luna_get_value(e);
    if (strcmp(v, A.field.value) && !field_apply(v, -1)) {
      toast("%s", L("Could not update field"));
      luna_focus_element(e);
      return 0;
    }
  }
  if (e >= 0 && luna_focused_element() == e) luna_focus_element(-1);
  int page = field_parent();
  if (page >= 0) luna_dom_set_inner_html(page, "");
  bp_widget_free(&A.field);
  return 1;
}
static void field_layout(void)
{
  double r[4];
  if (!bp_doc_widget_rect(A.doc, A.field_page, A.field_index, r)) return;
  double z = A.zoom, x = r[0] * z, y = r[1] * z;
  double w = fmax(12, (r[2] - r[0]) * z), h = fmax(12, (r[3] - r[1]) * z);
  double fs = A.field.kind == BP_FIELD_MULTI ? 11 * z : fmin(14 * z, h * .62);
  char css[180];
  int e = el("fieldEdit");
  if (e >= 0) {
    snprintf(css, sizeof css, "left:%.0fpx;top:%.0fpx;width:%.0fpx;height:%.0fpx;font-size:%.0fpx;",
             x, y, w, h, fmax(9, fs));
    luna_dom_set_attr(e, "style", css);
  }
  int list = el("fieldList");
  if (list >= 0) {
    double height = fmin(200, 34.0 * A.field.count + 2);
    double top = y + (e >= 0 ? h : 0);
    if (top + height > A.pg[A.field_page].h * z && y >= height) top = y - height;
    snprintf(css, sizeof css, "left:%.0fpx;top:%.0fpx;width:%.0fpx;max-height:%.0fpx;",
             x, top, w, height);
    luna_dom_set_attr(list, "style", css);
  }
}
static void field_open(void)
{
  BpWidget *f = &A.field;
  int kind = f->kind;
  if (!kind) return;
  A.page = A.field_page;
  if (kind == BP_FIELD_BUTTON) {
    field_apply(NULL, -1);
    bp_widget_free(f);
    return;
  }
  if (strlen(f->value) >= LUNA_UI_TEXT_CAP) {
    toast("%s", L("This value is too long to edit"));
    bp_widget_free(f);
    return;
  }
  Sb b = {0};
  if (kind == BP_FIELD_MULTI) sbf(&b, "<textarea id=\"fieldEdit\"></textarea>");
  else if (kind == BP_FIELD_TEXT || f->editable) sbf(&b, "<input id=\"fieldEdit\" type=\"text\"/>");
  if (f->count) {
    sbf(&b, "<div id=\"fieldList\">");
    for (int i = 0; i < f->count; i++) {
      sbf(&b, "<div id=\"choice%d\" class=\"opt%s\" onclick=\"ui_choice\">", i, i == f->selected ? " on" : "");
      sbe(&b, f->options[i]);
      sbf(&b, "</div>");
    }
    sbf(&b, "</div>");
  }
  if (!b.s) {
    bp_widget_free(f);
    return;
  }
  luna_dom_set_inner_html(field_parent(), b.s);
  free(b.s);
  field_layout();
  if (f->count) luna_wire_onclick_handlers();
  int e = el("fieldEdit");
  if (e >= 0) {
    snprintf(A.field_valid, sizeof A.field_valid, "%s", f->value);
    luna_set_value(e, f->value);
    luna_focus_element(e);
    luna_input_select_all(e);
  }
}
/* ---- selected text */
static void ts_paint(int a, int b) /* the pages from a to b, in any order, that are on screen */
{
  int lo = a < b ? a : b, hi = a < b ? b : a;
  if (lo < A.first) lo = A.first;
  for (int i = lo; i <= hi && i < A.npg && i < A.first + WIN; i++) paint(i);
}
static void ts_set(int p0, int i0, int p1, int i1)
{
  int a, b, c, d, was = ts_range(&a, &b, &c, &d), op0 = A.ts_p0, oi0 = A.ts_i0, op1 = A.ts_p1;
  if (p0 == op0 && i0 == oi0 && p1 == op1 && i1 == A.ts_i1) return;
  A.ts_p0 = p0;
  A.ts_i0 = i0;
  A.ts_p1 = p1;
  A.ts_i1 = i1;
  if (was && p0 == op0 && i0 == oi0) ts_paint(op1, p1); /* only the end has moved */
  else {
    if (was) ts_paint(a, c);
    if (ts_range(&a, &b, &c, &d)) ts_paint(a, c);
  }
}
static void ts_clear(void) {
  ts_set(0, 0, 0, 0);
}
static int char_at(int p, double x, double y) /* the character under a point of the page, or -1 */
{
  int n;
  const BpChar *c = page_text(p, &n);
  for (int i = 0; i < n; i++) {
    double h = c[i].y1 - c[i].y0, mx = h * .3, my = h * .15; /* also the gaps between words and lines */
    if (x >= c[i].x0 - mx && x <= c[i].x1 + mx && y >= c[i].y0 - my && y <= c[i].y1 + my) {
      if (i + 1 < n && x > c[i].x1 && x >= c[i + 1].x0 && x <= c[i + 1].x1 && y >= c[i + 1].y0 && y <= c[i + 1].y1) i++;
      return i;
    }
  }
  return -1;
}
static int caret_at(int p, double x, double y) /* the gap between two characters that is nearest to a point */
{
  int n, a, b;
  const BpChar *c = page_text(p, &n);
  if (!n) return 0;
  double best = 1e18;
  a = 0;
  for (int i = 0; i < n; i++) {
    double dy = y < c[i].y0 ? c[i].y0 - y : y > c[i].y1 ? y - c[i].y1 : 0, dx = x < c[i].x0 ? c[i].x0 - x : x > c[i].x1 ? x - c[i].x1 : 0, d = dy * dy * 9 + dx * dx;
    if (d < best) {
      best = d;
      a = i;
    }
  }
  b = a + 1 < n && c[a + 1].line == c[a].line ? a + 1 : a > 0 && c[a - 1].line == c[a].line ? a - 1 : a;
  if (fabs(c[b].y0 - c[a].y0) > fabs(c[b].x0 - c[a].x0)) return a + (y > (c[a].y0 + c[a].y1) / 2); /* vertical writing */
  return a + (x > (c[a].x0 + c[a].x1) / 2);
}
static int char_kind(unsigned u)
{
  if ((u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || u == '_' || (u >= 0xC0 && u < 0x530) || (u >= 0xFF10 && u <= 0xFF5A)) return 1;
  if (u >= 0x3041 && u <= 0x309F) return 2;
  if ((u >= 0x30A1 && u <= 0x30FF) || (u >= 0xFF66 && u <= 0xFF9F)) return 3;
  if ((u >= 0x3400 && u <= 0x9FFF) || u == 0x3005 || (u >= 0xF900 && u <= 0xFAFF) || u >= 0x20000) return 4;
  if (u >= 0xAC00 && u <= 0xD7A3) return 5;
  return 0;
}
static int wide_gap(const BpChar *c, int i) /* a space that is not written in the file, before character i */
{
  double h = fmax(c[i].y1 - c[i].y0, 1);
  return c[i].x0 - c[i - 1].x1 > h * .25 && c[i].ch != ' ' && c[i - 1].ch != ' ';
}
static void ts_word(int p, int i, int line) /* selects the word or the line of a character */
{
  int n, a = i, b = i + 1;
  const BpChar *c = page_text(p, &n);
  if (i < 0 || i >= n) return;
  int k = char_kind(c[i].ch);
  while (a > 0 && c[a - 1].line == c[i].line && (line || (k && char_kind(c[a - 1].ch) == k && !wide_gap(c, a)))) a--;
  while (b < n && c[b].line == c[i].line && (line || (k && char_kind(c[b].ch) == k && !wide_gap(c, b)))) b++;
  ts_set(p, a, p, b);
}
static void copy_range(int p0, int i0, int p1, int i1)
{
  Sb s = {0};
  for (int p = p0; p <= p1 && p < A.npg; p++) {
    int n, a = p == p0 ? i0 : 0;
    const BpChar *c = page_text(p, &n);
    if (p == p1 && i1 < n) n = i1;
    if (s.n && a < n) sb_add(&s, "\n", 1);
    for (int i = a; i < n; i++) {
      unsigned u = c[i].ch;
      char t[4];
      int l = u < 0x80 ? 1 : u < 0x800 ? 2 : u < 0x10000 ? 3 : 4;
      if (i > a && c[i].line != c[i - 1].line) sb_add(&s, "\n", 1);
      else if (i > a && wide_gap(c, i)) sb_add(&s, " ", 1);
      if (!u || u > 0x10FFFF || (u >= 0xD800 && u < 0xE000)) continue;
      if (l == 1) t[0] = (char)u;
      else {
        for (int k = l - 1; k > 0; k--) {
          t[k] = (char)(0x80 | (u & 63));
          u >>= 6;
        }
        t[0] = (char)((l == 2 ? 0xC0 : l == 3 ? 0xE0 : 0xF0) | u);
      }
      sb_add(&s, t, (size_t)l);
    }
  }
  if (s.n) {
    luna_clipboard_set(s.s);
    toast("%s", L("Copied"));
  } else toast("%s", L("There is no text to copy (a scan has only pictures)"));
  free(s.s);
}
static int copy_text(void)
{
  int p0, i0, p1, i1;
  if (!ts_range(&p0, &i0, &p1, &i1)) return 0;
  copy_range(p0, i0, p1, i1);
  return 1;
}
static void select_all(void) {
  ts_set(0, 0, A.npg - 1, 1 << 30);
}
static void mark_text(int type, double opacity) /* highlights or underlines what is selected */
{
  int p0, i0, p1, i1, ok = 0;
  if (!ts_range(&p0, &i0, &p1, &i1) || !snapshot()) return;
  for (int p = p0; p <= p1 && p < A.npg; p++) {
    int i, b, done = 0;
    double r[4];
    const BpChar *c = ts_on(p, &i, &b);
    while (c && next_line(c, &i, b, r)) {
      BpAnnot a = {0};
      a.type = (BpAnnotType)type;
      a.x0 = r[0];
      a.y0 = r[1];
      a.x1 = r[2];
      a.y1 = r[3];
      a.r = pal[A.color][0];
      a.g = pal[A.color][1];
      a.b = pal[A.color][2];
      a.width = A.width;
      a.opacity = opacity;
      done |= bp_doc_annot_add(A.doc, p, &a);
    }
    if (done) page_stale(p);
    ok |= done;
  }
  if (ok) changed();
  else unsnap();
  ts_clear();
}
static int annot_at(int p, double x, double y, double r[4]) /* a note made in bPdf, or -1 */
{
  int ours;
  for (int i = bp_doc_annot_count(A.doc, p) - 1; i >= 0; i--)
    if (bp_doc_annot_rect(A.doc, p, i, r, &ours) && ours && x >= r[0] - 4 && y >= r[1] - 4 && x <= r[2] + 4 && y <= r[3] + 4) return i;
  return -1;
}
static void annot_delete(int p, int i)
{
  snapshot();
  if (bp_doc_annot_delete(A.doc, p, i)) {
    changed();
    page_stale(p);
  }
  else unsnap();
  A.sel = -1;
}

/* ---- the menu of the right button */
enum { M_COPY, M_ALL, M_COPYALL, M_COPYPAGE, M_HL, M_UL, M_ST, M_DEL, M_ZIN, M_ZOUT, M_FIT };
static void menu_close(void)
{
  if (!A.menu) return;
  A.menu = 0;
  show("menu", 0);
}
static void menu_item(Sb *b, int *h, int id, const char *icon, const char *text, const char *key)
{
  sbf(b, "<div id=\"mi%d\" class=\"mi\" onclick=\"ui_menu\"><div class=\"mg\">%s</div><div>%s</div><div class=\"mk\">%s</div></div>", id, icon, text, key);
  *h += 30;
}
static void menu_sep(Sb *b, int *h) {
  sbf(b, "<div class=\"ms\"></div>");
  *h += 9;
}
static void menu_open(double mx, double my)
{
#ifdef __APPLE__
#define CMD_KEY "⌘"
#else
#define CMD_KEY "Ctrl+"
#endif
  Sb b = {0};
  int p0, i0, p1, i1, h = 12, some = ts_range(&p0, &i0, &p1, &i1), e = el("menu"), s = el("stage");
  double x, y, r[4];
  if (e < 0 || s < 0) return;
  A.menu_page = page_at(mx, my);
  A.menu_annot = -1;
  if (A.menu_page >= 0) {
    to_page(A.menu_page, mx, my, &x, &y);
    A.menu_annot = annot_at(A.menu_page, x, y, r);
  }
  if (some) menu_item(&b, &h, M_COPY, "\uf0c5", L("Copy"), CMD_KEY "C");
  menu_item(&b, &h, M_ALL, "\uf246", L("Select all"), CMD_KEY "A");
  menu_item(&b, &h, M_COPYALL, "\uf0c5", L("Copy all text"), "");
  if (A.npg > 1) menu_item(&b, &h, M_COPYPAGE, "\uf15b", L("Copy the text of this page"), "");
  if (some) {
    menu_sep(&b, &h);
    menu_item(&b, &h, M_HL, tool_ic[T_HL], L("Highlight"), "");
    menu_item(&b, &h, M_UL, tool_ic[T_UL], L("Underline"), "");
    menu_item(&b, &h, M_ST, tool_ic[T_ST], L("Strike out"), "");
  }
  if (A.menu_annot >= 0) {
    menu_sep(&b, &h);
    menu_item(&b, &h, M_DEL, "\uf2ed", L("Delete annotation"), "");
  }
  menu_sep(&b, &h);
  menu_item(&b, &h, M_ZIN, "\uf00e", L("Zoom in"), CMD_KEY "+");
  menu_item(&b, &h, M_ZOUT, "\uf010", L("Zoom out"), CMD_KEY "-");
  menu_item(&b, &h, M_FIT, "\uf07e", L("Fit width"), CMD_KEY "0");
  luna_dom_set_inner_html(e, b.s);
  free(b.s);
  if (mx + 252 > A.sw) mx = fmax(2, A.sw - 252);
  if (my + h + 2 > A.sh) my = fmax(2, A.sh - h - 2);
  char css[100];
  snprintf(css, sizeof css, "left:%.0fpx;top:%.0fpx;height:%dpx;", mx, my, h);
  luna_dom_set_attr(e, "style", css);
  show("menu", 1);
  luna_wire_onclick_handlers();
  A.menu = 1;
  A.menu_scroll = elements[s].scroll_top;
}
static void menu_at(double mx, double my) /* for the text under the pointer, unless it is selected already */
{
  double x, y;
  int p = page_at(mx, my), a, b;
  if (p >= 0) {
    to_page(p, mx, my, &x, &y);
    int i = char_at(p, x, y);
    const BpChar *c = ts_on(p, &a, &b);
    if (i >= 0 && !(c && i >= a && i < b)) ts_word(p, i, 0);
  }
  menu_open(mx, my);
}
static int in_menu(int hit)
{
  int m = el("menu");
  for (int i = hit; i >= 0; i = elements[i].parent_idx) if (i == m) return 1;
  return 0;
}
static void ts_press(int p, double mx, double my, int extend)
{
  double x, y;
  int again = A.now - A.click_t < .4 && hypot(mx - A.click_x, my - A.click_y) < 5;
  to_page(p, mx, my, &x, &y);
  A.clicks = again ? A.clicks % 3 + 1 : 1;
  A.click_t = A.now;
  A.click_x = A.px = mx;
  A.click_y = A.py = my;
  A.selecting = 1;
  int i = A.clicks > 1 ? char_at(p, x, y) : -1;
  if (i >= 0) ts_word(p, i, A.clicks == 3);
  else {
    int c = caret_at(p, x, y), p0, i0, p1, i1;
    if (extend && ts_range(&p0, &i0, &p1, &i1)) ts_set(A.ts_p0, A.ts_i0, p, c);
    else ts_set(p, c, p, c);
  }
}
static void ts_motion(double mx, double my)
{
  int s = el("stage"), p = -1;
  float sx, sy, sw, sh, a, b;
  double best = 1e18, x, y;
  if (A.selecting == 1 && hypot(mx - A.px, my - A.py) < 3) return;
  A.selecting = 2;
  if (s < 0 || !luna_element_bounds(s, &sx, &sy, &sw, &sh)) return;
  double by = my < sy ? my - sy : my > sy + sh ? my - sy - sh : 0; /* beyond the edge: scrolls on */
  if (by) set_scroll_top(s, elements[s].scroll_top + (float)fmax(-40, fmin(40, by * .4)), 1);
  my = fmin(fmax(my, sy), sy + sh);
  for (int i = A.first; i < A.npg && i < A.first + WIN; i++) {
    char id[16];
    snprintf(id, sizeof id, "pg%d", i);
    int e = el(id);
    if (e < 0 || !luna_element_bounds(e, NULL, &a, NULL, &b)) continue;
    double d = my < a ? a - my : my > a + b ? my - a - b : 0;
    if (d < best) {
      best = d;
      p = i;
    }
  }
  if (p < 0) return;
  to_page(p, mx, my, &x, &y);
  ts_set(A.ts_p0, A.ts_i0, p, caret_at(p, x, y));
}
static int press(double mx, double my, int mods) /* 1: handled here */
{
  if (A.view != V_EDIT || !A.doc || A.dlg || opening() || A.dirty) return 0;
  int p = page_at(mx, my);
  if (A.sel >= 0 && p >= 0 && A.tool != T_PICK) {
    int q = A.sel_page;
    A.sel = -1;
    paint(q);
  }
  if (A.tool == T_HAND) {
    int s = el("stage");
    float x, y, w, h;
    luna_element_bounds(s, &x, &y, &w, &h);
    if (mx < x || my < y || mx > x + w - 14 || my > y + h - 14) return 0;
    A.field_page = p;
    A.field_index = field_at(p, mx, my);
    if (!A.finger) {
      if (p >= 0 && A.field_index < 0) {
        double x0, y0;
        to_page(p, mx, my, &x0, &y0);
        if (char_at(p, x0, y0) >= 0) {
          ts_press(p, mx, my, mods & LUNA_MOD_SHIFT);
          return 1;
        }
      }
      ts_clear();
    }
    A.panning = 1;
    A.px = mx;
    A.py = my;
    return 1;
  }
  if (p < 0) return 0;
  A.page = p;
  if (A.tool == T_COPY) {
    ts_press(p, mx, my, mods & LUNA_MOD_SHIFT);
    return 1;
  }
  ts_clear();
  A.dpage = p;
  to_page(p, mx, my, &A.x0, &A.y0);
  A.x1 = A.x0;
  A.y1 = A.y0;
  if (A.tool == T_TEXT) {
    A.dlg = D_TEXT;
    redo();
    return 1;
  }
  if (A.tool == T_IMG && !A.image.data) {
    plat_pick(PICK_IMAGE, 0, 0);
    return 1;
  }
  if (A.tool == T_PICK) {
    int old = A.sel, op = A.sel_page;
    A.resize = 0;
    if (A.sel >= 0 && p == A.sel_page && fabs(A.x0 - A.sr[2]) * A.zoom < 12 && fabs(A.y0 - A.sr[3]) * A.zoom < 12) A.resize = 1;
    else {
      double r[4];
      A.sel = annot_at(p, A.x0, A.y0, r);
      if (A.sel >= 0) {
        A.sel_page = p;
        memcpy(A.sr, r, sizeof r);
      }
    }
    if (old >= 0 && op != p) paint(op);
    A.drag = A.sel >= 0;
    paint(p);
    return 1;
  }
  A.pts_n = 0;
  A.drag = 1;
  return 1;
}
static void motion(double mx, double my)
{
  if (A.selecting) {
    ts_motion(mx, my);
    return;
  }
  if (A.panning) {
    int s = el("stage");
    if (s >= 0 && (mx != A.px || my != A.py)) {
      set_scroll_top(s, elements[s].scroll_top - (float)(my - A.py), 1);
      set_scroll_left(s, elements[s].scroll_left - (float)(mx - A.px), 1);
      A.px = mx;
      A.py = my;
    }
    return;
  }
  if (!A.drag) return;
  double x, y;
  to_page(A.dpage, mx, my, &x, &y);
  if (x == A.x1 && y == A.y1 && A.pts_n) return;
  if (A.tool == T_PICK) {
    double dx = x - A.x1, dy = y - A.y1;
    if (!dx && !dy) return;
    if (A.resize) {
      A.sr[2] = fmax(A.sr[0] + 6, A.sr[2] + dx);
      A.sr[3] = fmax(A.sr[1] + 6, A.sr[3] + dy);
    }
    else {
      A.sr[0] += dx;
      A.sr[2] += dx;
      A.sr[1] += dy;
      A.sr[3] += dy;
    }
  }
  A.x1 = x;
  A.y1 = y;
  if (A.pts_n == A.pts_cap) {
    int c = A.pts_cap ? A.pts_cap * 2 : 256;
    double *q = realloc(A.pts, sizeof(double) * 2 * (size_t)c);
    if (!q) return;
    A.pts = q;
    A.pts_cap = c;
  }
  A.pts[2 * A.pts_n] = x;
  A.pts[2 * A.pts_n + 1] = y;
  A.pts_n++;
  paint(A.dpage);
}
static void release(void)
{
  if (A.selecting) {
    A.selecting = 0;
    if (A.tool == T_COPY) copy_text();
    return;
  }
  if (A.panning) {
    A.panning = 0;
    return;
  }
  if (!A.drag) return;
  int moved = fabs(A.x1 - A.x0) > 1 || fabs(A.y1 - A.y0) > 1;
  if (A.tool == T_PICK) {
    if (moved) {
      snapshot();
      if (bp_doc_annot_move(A.doc, A.sel_page, A.sel, A.sr[0], A.sr[1], A.sr[2], A.sr[3])) {
        changed();
        page_stale(A.sel_page);
      }
      else unsnap();
      sel_refresh();
    }
  }
  else if (A.tool == T_IMG && !moved) { /* a click: the picture at a useful size, centred */
    int w, h;
    if (bp_image_size(A.image.data, A.image.size, &w, &h) && w > 0) {
      double W = A.pg[A.dpage].w * .3, H = W * h / w;
      if (H > A.pg[A.dpage].h * .5) {
        H = A.pg[A.dpage].h * .5;
        W = H * w / h;
      }
      A.x0 -= W / 2;
      A.x1 = A.x0 + W;
      A.y0 -= H / 2;
      A.y1 = A.y0 + H;
      add_annot(NULL);
    }
  } else if (moved) add_annot(NULL);
  A.drag = 0;
  paint(A.dpage);
}
static void press_hook(int hit, int button, int mods)
{
  double x, y;
  int right = button == LUNA_MOUSE_BUTTON_RIGHT;
  if ((button != LUNA_MOUSE_BUTTON_LEFT && !right) || A.touch) return;
  if (A.menu) {
    if (in_menu(hit)) {
      if (right) luna_consume_pointer_event();
      return;
    }
    menu_close();
    if (!right) return;
  }
  if (right) {
    if (hit >= 0 && elements[hit].is_input) return; /* luna-ui has a menu for these */
    if (A.view != V_EDIT || !A.doc || A.dlg || opening() || A.dirty || A.selecting || A.drag || A.panning) return;
    luna_consume_pointer_event();
    float sx, sy, sw, sh;
    luna_get_pointer(&x, &y);
    if (!luna_element_bounds(el("stage"), &sx, &sy, &sw, &sh) || x < sx || y < sy || x > sx + sw || y > sy + sh) return;
    if (A.field.kind && !field_finish(1)) return;
    menu_at(x, y);
    return;
  }
  if (A.field.kind) {
    for (int i = hit; i >= 0; i = elements[i].parent_idx)
      if (i == el("fieldEdit") || i == el("fieldList")) return;
    if (!field_finish(1)) return;
  }
  luna_get_pointer(&x, &y);
  press(x, y, mods);
}
static void release_hook(int hit, int moved) {
  (void)hit;
  if (!A.touch && A.panning && !moved && A.field_index >= 0 && A.doc && !A.dlg && A.view == V_EDIT) {
    double x, y;
    luna_get_pointer(&x, &y);
    if (page_at(x, y) == A.field_page && field_at(A.field_page, x, y) == A.field_index) {
      bp_doc_widget_get(A.doc, A.field_page, A.field_index, &A.field);
      field_open();
    }
  }
  if (!A.touch) release();
}
static int on_touch(const LunaTouchEvent *e, void *u)
{
  (void)u;
  if (e->phase == LUNA_TOUCH_DOWN) {
    float x, y, w, h;
    A.hold = A.finger ? 0 : A.now + .5; /* not with two fingers */
    A.hold_x = e->x;
    A.hold_y = e->y;
    A.finger = 1;
    if (A.menu && luna_element_bounds(el("menu"), &x, &y, &w, &h) && !(e->x >= x && e->y >= y && e->x < x + w && e->y < y + h)) {
      menu_close();
      A.hold = 0;
      return 1;
    }
    if (A.menu) {
      A.hold = 0;
      return 0;
    }
    if (A.touch || A.view != V_EDIT || A.tool == T_HAND || !press(e->x, e->y, 0)) return 0; /* the hand scrolls: luna-ui does that */
    A.touch = 1;
  } else {
    if (e->phase != LUNA_TOUCH_MOVE) A.finger = 0;
    if (!A.finger || hypot(e->x - A.hold_x, e->y - A.hold_y) > 9) A.hold = 0;
    if (!A.touch) return 0;
  }
  if (e->phase == LUNA_TOUCH_MOVE) motion(e->x, e->y);
  if (e->phase == LUNA_TOUCH_UP || e->phase == LUNA_TOUCH_CANCEL) {
    release();
    A.touch = 0;
  }
  return 1;
}

/* ---- search */
static unsigned next_char(const char **p)
{
  const unsigned char *s = (const unsigned char *)*p;
  unsigned u = *s++;
  int n = u >= 0xF0 ? 3 : u >= 0xE0 ? 2 : u >= 0xC0 ? 1 : 0;
  if (n) u &= 0x3Fu >> n;
  while (n-- && (*s & 0xC0) == 0x80) u = u << 6 | (*s++ & 63);
  *p = (const char *)s;
  return u;
}
static void find_next(void)
{
  int e = el("find");
  if (e >= 0) {
    if (strcmp(A.find, luna_get_value(e))) A.hit_page = -1;
    snprintf(A.find, sizeof A.find, "%s", luna_get_value(e));
  }
  unsigned q[256];
  int qn = 0;
  for (const char *p = A.find; *p && qn < 255;) {
    unsigned u = next_char(&p);
    if (u != ' ' && u != 0x3000) q[qn++] = u < 128 ? (unsigned)fold((int)u) : u;
  }
  if (!qn) return;
  int start = A.hit_page >= 0 ? A.hit_page : A.page, from = A.hit_page >= 0 ? A.hit_i + 1 : 0, old = A.hit_page;
  for (int k = 0; k <= A.npg; k++) {
    int p = (start + k) % A.npg, n;
    BpChar *c = bp_doc_text(A.doc, p, &n);
    for (int i = k ? 0 : from; c && i < n; i++) {
      int j = i, m = 0;
      if (c[i].ch == ' ') continue;
      for (; j < n && m < qn; j++) {
        unsigned u = c[j].ch;
        if (u == ' ' || u == 0x3000 || !u) continue;
        if ((u < 128 ? (unsigned)fold((int)u) : u) != q[m]) break;
        m++;
      }
      if (m < qn) continue;
      free(A.hit);
      A.hit = c;
      A.hit_n = n;
      A.hit_page = p;
      A.hit_i = i;
      if (old >= 0 && old != p) paint(old);
      scroll_to(p);
      paint(p);
      int s = el("stage");
      if (s >= 0 && !A.dirty) set_scroll_top(s, elements[s].scroll_top + (float)(c[i].y0 * A.zoom) - A.sh / 3, 1);
      return;
    }
    free(c);
  }
  toast("%s", L("Not found"));
}

/* ---- every frame */
static void zoom_to(double z)
{
  if (z < .15) z = .15;
  if (z > 8) z = 8;
  if (fabs(z - A.zoom) < 1e-4) return;
  int s = el("stage"), last = A.first + WIN < A.npg ? A.first + WIN : A.npg;
  float keep = s >= 0 ? elements[s].scroll_top : 0;
  double old = A.zoom;
  A.zoom = z;
  A.zoomed = A.now;
  for (int i = A.first; i < last; i++) box_set('p', i, A.pg[i].tw != 0);
  if (A.field.kind) field_layout();
  if (s >= 0) set_scroll_top(s, (float)(keep * z / old), 1);
  char t[16];
  snprintf(t, sizeof t, "%d%%", (int)(z * 75 + .5)); /* 100 % = 96 dpi */
  if (el("zoom") >= 0) luna_set_text(el("zoom"), t);
}
static unsigned char *flipped(unsigned char *d, int w, int h) /* luna-ui wants the bottom row first */
{
  size_t r = (size_t)w * 4;
  unsigned char *t = malloc(r);
  if (!d || !t) {
    free(t);
    return d;
  }
  for (int y = 0; y < h / 2; y++) {
    memcpy(t, d + r * (size_t)y, r);
    memcpy(d + r * (size_t)y, d + r * (size_t)(h - 1 - y), r);
    memcpy(d + r * (size_t)(h - 1 - y), t, r);
  }
  free(t);
  return d;
}
static void page_drawn(int i, int w, int h, unsigned char *px) /* takes px */
{
  Page *g = &A.pg[i];
  int fresh = !g->tw;
  g->tw = w;
  g->th = h;
  if (!px) return;
  free(g->px);
  g->px = px;
  paint(i);
  if (fresh) box_set('p', i, 1);
}
static void thumb_drawn(int i, int w, int h, const unsigned char *px)
{
  char key[32];
  snprintf(key, sizeof key, "bpdf://t%d", i);
  if (px) luna_update_texture_rgba(key, w, h, px);
  if (A.thumb[i]) A.thumb[i] = 2; /* 0: the page has changed since */
  box_set('t', i, 1);
}
static unsigned char *shrunk(const unsigned char *px, int w, int h, int tw, int th) /* each pixel is the mean of its area */
{
  unsigned char *d = malloc((size_t)tw * (size_t)th * 4);
  for (int y = 0; d && y < th; y++) for (int x = 0; x < tw; x++) {
      int x0 = (int)((long long)x * w / tw), x1 = (int)((long long)(x + 1) * w / tw), y0 = (int)((long long)y * h / th), y1 = (int)((long long)(y + 1) * h / th);
      unsigned c[4] = {0}, n = (unsigned)((x1 - x0) * (y1 - y0));
      for (int v = y0; v < y1; v++) {
        const unsigned char *p = px + ((size_t)v * (size_t)w + (size_t)x0) * 4;
        for (int u = x0; u < x1; u++, p += 4) for (int k = 0; k < 4; k++) c[k] += p[k];
      }
      for (int k = 0; k < 4; k++) d[((size_t)y * (size_t)tw + (size_t)x) * 4 + (size_t)k] = (unsigned char)((c[k] + n / 2) / n);
    }
  return d;
}
static void draw_begin(int page, int thumb, int w, int h)
{
  W.doc = A.doc;
  W.page = page;
  W.thumb = thumb;
  W.w = w;
  W.h = h;
  W.gen = A.gen;
  W.px = NULL;
  work_begin(W_DRAW);
}
static void work_poll(void) /* takes what is done and starts what waits */
{
  if (W.kind && __atomic_load_n(&W.done, __ATOMIC_ACQUIRE)) {
    int kind = W.kind;
    work_join();
    W.kind = W_NONE;
    if (kind == W_DRAW) {
      if (W.gen == A.gen && W.thumb) thumb_drawn(W.page, W.w, W.h, W.px);
      if (W.gen == A.gen && !W.thumb && W.page >= A.first && W.page < A.first + WIN) page_drawn(W.page, W.w, W.h, W.px);
      else free(W.px);
      W.px = NULL;
    } else if (kind == W_OPEN) doc_opened();
    else {
      char *path = W.in.name;
      if (!W.in.data && R.first) {
        A.view = V_HOME;
        R.first = 0;
        redo();
      }
      got_file(W.purpose, W.index, path, W.in.data, W.in.size);
      free(path);
    }
  }
  if (!W.kind && R.path) {
    W.in.name = R.path;
    W.in.data = NULL;
    W.in.size = 0;
    W.purpose = R.purpose;
    W.index = R.index;
    R.path = NULL;
    work_begin(W_READ);
  } else if (!W.kind && R.data && !A.busy) {
    W.in.name = R.name;
    W.in.data = R.data;
    W.in.size = R.size;
    W.password = R.password;
    R.name = R.password = NULL;
    R.data = NULL;
    W.doc = NULL;
    W.err[0] = 0;
    W.need = 0;
    W.converted = !is_pdf(&W.in); /* an EPUB: the document is a new PDF, not yet saved */
    work_begin(W_OPEN);
  }
  int show_it = opening() && !A.dlg && A.now - R.since > .2; /* not for files that open at once */
  if (show_it != A.loading) {
    A.loading = show_it;
    draw_dialog();
  }
}
static void text_cursor(void) /* over text that a drag would select */
{
  static double ox, oy;
  static float os;
  double mx, my, x, y;
  char id[16];
  int p = -1, s = el("stage");
  if (A.selecting || A.finger) return;
  luna_get_pointer(&mx, &my);
  if (mx == ox && my == oy && elements[s].scroll_top == os) return;
  if (!A.panning && !A.drag && !A.dlg && !A.menu && (A.tool == T_HAND || A.tool == T_COPY)) p = page_at(mx, my);
  if (p >= 0 && !text_cached(p) && W.kind) return; /* does not wait for a page that is being drawn */
  ox = mx;
  oy = my;
  os = elements[s].scroll_top;
  if (p >= 0) {
    to_page(p, mx, my, &x, &y);
    if (char_at(p, x, y) < 0 || (A.tool == T_HAND && field_at(p, mx, my) >= 0)) p = -1;
  }
  if (p == A.hover) return;
  snprintf(id, sizeof id, "pg%d", A.hover);
  if (A.hover >= 0 && el(id) >= 0) luna_remove_class(el(id), "txt");
  snprintf(id, sizeof id, "pg%d", p);
  if (p >= 0 && el(id) >= 0) luna_add_class(el(id), "txt");
  A.hover = p;
}
static void edit_frame(void)
{
  int s = el("stage");
  float sx, sy, sw, sh, y, h;
  if (s < 0 || !A.npg || !luna_element_bounds(s, &sx, &sy, &sw, &sh) || sh < 10) return;
  if (A.fit) {
    double mw = 0;
    for (int i = A.first; i < A.npg && i < A.first + WIN; i++) mw = fmax(mw, A.pg[i].w);
    double z = (sw - 46) / mw;
    if (A.fit == 2) z = fmin(z, (sh - 32) / A.pg[A.page].h);
    if (A.fit == 1 && z > 1.8) z = 1.8;
    if (fabs(z - A.zoom) > .004) {
      int p = A.page;
      zoom_to(z);
      if (!A.panning) A.page = p;
    }
  }
  double x0, y0;
  if (A.hold && A.now > A.hold) { /* a finger that stays where it is */
    A.hold = 0;
    if (A.tool == T_HAND && !A.field.kind && !A.dlg && page_at(A.hold_x, A.hold_y) >= 0) {
      A.panning = 0;
      menu_at(A.hold_x, A.hold_y);
    }
  }
  if (A.menu && fabsf(elements[s].scroll_top - A.menu_scroll) > 1) menu_close();
  text_cursor();
  if (!A.touch && (A.drag || A.panning || A.selecting)) {
    luna_get_pointer(&x0, &y0);
    motion(x0, y0);
  }
  float scale = luna_platform_scale();
  if (scale < 1) scale = 1;
  int cur = -1, last = A.first + WIN < A.npg ? A.first + WIN : A.npg, work = 0, next = -1, next_seen = 0, next_w = 0, next_h = 0;
  for (int i = A.first; i < last; i++) {
    char id[16], key[32];
    snprintf(id, sizeof id, "pg%d", i);
    int e = el(id);
    if (e < 0 || !luna_element_bounds(e, NULL, &y, NULL, &h)) continue;
    if (cur < 0 && y + h > sy + sh * .4f) cur = i;
    Page *g = &A.pg[i];
    int close_by = y < sy + sh * 1.5f && y + h > sy - sh * .5f;
    snprintf(key, sizeof key, "bpdf://p%d", i);
    if (!close_by) {
      if (g->tw && (y > sy + sh * 4 || y + h < sy - sh * 3)) {
        box_set('p', i, 0);
        luna_invalidate_texture(key);
        free(g->px);
        g->px = NULL;
        g->tw = 0;
      }
      continue;
    }
    double k = A.zoom * scale, big = fmax(g->w, g->h);
    if (big * k > 4096) k = 4096 / big;
    int tw = (int)(g->w * k + .5), th = (int)(g->h * k + .5);
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    if (work || A.busy || (g->tw == tw && g->th == th && !g->stale) || (g->tw && !g->stale && A.now - A.zoomed < .25)) continue;
    if (g->stale && g->tw) { /* an edit: at once, so that it replaces the preview */
      g->stale = 0;
      work = 1; /* one page per frame keeps scrolling smooth */
      page_drawn(i, tw, th, flipped(bp_doc_render(A.doc, i, tw, th), tw, th));
      continue;
    }
    int seen = y < sy + sh && y + h > sy;
    if (next < 0 || (seen && !next_seen)) { /* what can be seen comes first */
      next = i;
      next_seen = seen;
      next_w = tw;
      next_h = th;
    }
  }
  if (next >= 0) {
    work = 1;
    if (!W.kind && !opening()) {
      A.pg[next].stale = 0;
      draw_begin(next, 0, next_w, next_h);
    }
  }
  if (cur >= 0 && cur != A.page && !A.drag && !A.selecting) {
    char id[16], t[16];
    snprintf(id, sizeof id, "th%d", A.page);
    if (el(id) >= 0) luna_remove_class(el(id), "on");
    A.page = cur;
    snprintf(id, sizeof id, "th%d", cur);
    if (el(id) >= 0) luna_add_class(el(id), "on");
    snprintf(t, sizeof t, "%d", cur + 1);
    int f = el("pno");
    if (f >= 0 && luna_focused_element() != f) luna_set_value(f, t);
    if ((cur == A.first && A.first) || (cur == last - 1 && last < A.npg)) redo(); /* lay out the next pages */
  }
  int side = el("side");
  if (work || A.busy || side < 0 || A.compact) return;
  for (int i = A.first; i < last; i++) { /* one thumbnail that can be seen */
    char id[16];
    if (A.thumb[i] >= 2) continue; /* 2: shown, 3: being drawn */
    snprintf(id, sizeof id, "th%d", i);
    int e = el(id);
    if (e < 0 || !luna_element_bounds(e, NULL, &y, NULL, &h) || y > sy + sh + 200 || y + h < sy - 200) continue;
    if (!A.thumb[i]) {
      const Page *g = &A.pg[i];
      int tw = (int)(88 * scale), th = (int)(tw * g->h / g->w);
      if (th < 1) th = 1;
      if (th > 4000) th = 4000;
      if (g->px && !g->stale && g->tw >= tw && g->th >= th) {
        unsigned char *d = shrunk(g->px, g->tw, g->th, tw, th);
        A.thumb[i] = 3;
        thumb_drawn(i, tw, th, d);
        free(d);
      } else if (!W.kind && !opening()) {
        A.thumb[i] = 3;
        draw_begin(i, 1, tw, th);
      }
      break;
    }
    A.thumb[i] = 2;
    box_set('t', i, 1);
    break;
  }
}

/* ================================================================== dialogs */

static void draw_dialog(void)
{
  Sb b = {0};
  int e = el("dlg");
  if (!A.dlg && A.loading) {
    sbf(&b, "<div id=\"dcard\"><div class=\"ph\" style=\"margin:0;\">%s</div></div>", L("Opening …"));
    luna_dom_set_inner_html(e, b.s);
    free(b.s);
    show("dlg", 1);
    return;
  }
  if (!A.dlg) {
    luna_dom_set_inner_html(e, "");
    show("dlg", 0);
    return;
  }
  sbf(&b, "<div id=\"dcard\"><div class=\"ph\">");
  if (A.dlg == D_TEXT) sbf(&b, "%s</div><textarea id=\"dval\" class=\"in\" style=\"height:120px;\"></textarea>", L("Text to add"));
  if (A.dlg == D_PASS) {
    sbf(&b, "%s</div><div class=\"sub\">", L("A password is needed"));
    sbe(&b, A.pend.name);
    sbf(&b, "</div><input id=\"dval\" class=\"in\" style=\"margin-top:10px;\" type=\"password\"/>");
  }
  if (A.dlg == D_CLOSE) sbf(&b, "%s</div><div class=\"sub\">%s</div>", L("There are unsaved changes"), L("Discard them and open the other file?"));
  if (A.dlg == D_STEP) {
    sbf(&b, "%s</div>", L("Add a step"));
    int c = A.cat;
    A.cat = 0;
    tool_list(&b, "ui_stool", "");
    A.cat = c;
  }
  sbf(&b, "<div id=\"dbtn\"><div id=\"dno\" class=\"btn\" onclick=\"ui_dno\">%s</div>", L("Cancel"));
  if (A.dlg != D_STEP) sbf(&b, "<div id=\"dok\" class=\"btn go\" style=\"margin:0;\" onclick=\"ui_dok\">%s</div>", A.dlg == D_CLOSE ? L("Discard and open") : "OK");
  sbf(&b, "</div></div>");
  luna_dom_set_inner_html(e, b.s);
  free(b.s);
  show("dlg", 1);
  if (el("dval") >= 0) luna_focus_element(el("dval"));
}
static void dialog_ok(void)
{
  int d = A.dlg;
  char *v = dup_s(el("dval") >= 0 ? luna_get_value(el("dval")) : "");
  A.dlg = D_NONE;
  draw_dialog();
  if (d == D_TEXT && *v) { /* the box is sized for the text */
    double w = 0, h = 0;
    for (char *s = v;;) {
      char *n = strchr(s, '\n');
      if (n) *n = 0;
      w = fmax(w, luna_measure_text(s, (float)A.fsize, 0) * 1.12 + 10);
      h += A.fsize * 1.35;
      if (!n) break;
      *n = '\n';
      s = n + 1;
    }
    double room = A.pg[A.dpage].w - A.x0 - 4;
    if (room < 60) {
      A.x0 = fmax(4, A.pg[A.dpage].w - fmin(w, A.pg[A.dpage].w - 8) - 4);
      room = A.pg[A.dpage].w - A.x0 - 4;
    }
    if (w > room) {
      h *= ceil(w / room);
      w = room;
    }
    A.x1 = A.x0 + w;
    A.y1 = A.y0 + h + 8;
    add_annot(v);
  } else if (d == D_PASS || d == D_CLOSE) {
    BpFile f = A.pend;
    memset(&A.pend, 0, sizeof A.pend);
    if (f.data) doc_open(f.name, f.data, f.size, d == D_PASS ? v : "");
    free(f.name);
  }
  free(v);
}

/* ================================================================== running tools */

static void job_work(void)
{
  A.ok = A.spec ? bp_workflow_run(&A.job, A.spec) : bp_job_run(&A.job);
  A.finished = 1;
}
#if defined(_WIN32)
static DWORD WINAPI job_thread(LPVOID u) {
  (void)u;
  job_work();
  return 0;
}
#elif !defined(__EMSCRIPTEN__)
static void *job_thread(void *u) {
  (void)u;
  job_work();
  return NULL;
}
#endif
static void job_begin(void) /* two frames after the click, so that the progress bar is on screen in the web build */
{
  doc_wait();
#if defined(_WIN32)
  HANDLE t = CreateThread(NULL, 16u << 20, job_thread, NULL, 0, NULL);
  if (t) CloseHandle(t);
  else job_work();
#elif defined(__EMSCRIPTEN__)
  job_work();
#else
  pthread_t t;
  pthread_attr_t a;
  pthread_attr_init(&a);
  pthread_attr_setstacksize(&a, 16u << 20); /* the parser recurses */
  if (pthread_create(&t, &a, job_thread, NULL)) job_work();
  else pthread_detach(t);
  pthread_attr_destroy(&a);
#endif
}
static char *flow_spec(int secrets) /* a saved workflow has no passwords in it */
{
  Sb b = {0};
  for (int i = 0; i < A.nstep; i++) {
    const BpTool *t = &bp_tools[A.step[i].tool];
    sbf(&b, "%s", t->id);
    for (int k = 0; t->params[k].key && k < MAXP; k++) {
      const char *v = A.step[i].val[k];
      if (!v || !strcmp(v, t->params[k].def) || (t->params[k].type == BP_PASS && !secrets)) continue;
      sbf(&b, " %s=\"", t->params[k].key);
      for (; *v; v++) {
        if (*v == '\n') sb_add(&b, "\\n", 2);
        else {
          if (*v == '"' || *v == '\\') sb_add(&b, "\\", 1);
          sb_add(&b, v, 1);
        }
      }
      sbf(&b, "\"");
    }
    sbf(&b, "\n");
  }
  return b.s ? b.s : dup_s("");
}
static void flow_parse(const char *s) /* the inverse of flow_spec */
{
  for (int i = 0; i < A.nstep; i++) form_free(&A.step[i]);
  A.nstep = A.cur = 0;
  while (*s && A.nstep < MAXSTEPS) {
    char id[64];
    size_t n = strcspn(s, " \r\n");
    snprintf(id, sizeof id, "%.*s", (int)n, s);
    s += n;
    const BpTool *t = bp_tool_find(id);
    Form *f = t ? &A.step[A.nstep++] : NULL;
    if (f) f->tool = (int)(t - bp_tools);
    while (*s && *s != '\n') {
      while (*s == ' ' || *s == '\r') s++;
      const char *k = s;
      while (*s && !strchr("= \r\n", *s)) s++;
      size_t kn = (size_t)(s - k);
      if (*s != '=') continue;
      Sb v = {0};
      if (*++s == '"') {
        for (s++; *s && *s != '"'; s++) {
          if (*s == '\\' && s[1]) {
            s++;
            sb_add(&v, *s == 'n' ? "\n" : s, 1);
          }
          else sb_add(&v, s, 1);
        }
        if (*s) s++;
      }
      else while (*s && !strchr(" \r\n", *s)) sb_add(&v, s++, 1);
      for (int q = 0; f && t->params[q].key && q < MAXP; q++) if (strlen(t->params[q].key) == kn && !strncmp(t->params[q].key, k, kn)) form_set(f, q, v.s);
      free(v.s);
    }
    if (*s) s++;
  }
}
static void run_now(void)
{
  if (A.busy) return;
  pull();
  if (!A.nfiles) {
    toast("%s", L("Add a file first"));
    return;
  }
  out_free();
  free(A.spec);
  A.spec = NULL;
  A.from_flow = A.view == V_FLOW;
  Form *f = &A.form;
  bp_job_init(&A.job, A.from_flow ? NULL : &bp_tools[f->tool], A.files, A.nfiles);
  if (A.from_flow) {
    for (int i = 0; i < A.nstep; i++) for (int k = 0; k < MAXP; k++) if (A.step[i].file[k].data) {
          snprintf(A.err, sizeof A.err, "%s", L("Steps with a picture cannot run in a workflow"));
          redo();
          return;
        }
    A.spec = flow_spec(1);
  } else for (int i = 0; bp_tools[f->tool].params[i].key && i < MAXP; i++) {
      const char *key = bp_tools[f->tool].params[i].key;
      if (f->val[i]) bp_job_set(&A.job, key, f->val[i]);
      if (f->file[i].data) bp_job_set_file(&A.job, key, f->file[i].name, f->file[i].data, f->file[i].size);
    }
  A.busy = 1;
  A.top = 1;
  A.wait = 3;
  A.finished = 0;
  redo();
}
static void job_end(void)
{
  A.busy = 0;
  if (A.ok) {
    A.out = A.job.out;
    A.nout = A.job.nout;
    A.job.out = NULL;
    A.job.nout = 0;
    A.note = A.job.note ? dup_s(A.job.note) : NULL;
    if (!A.nout) snprintf(A.err, sizeof A.err, "%s", L("There is no result"));
  }
  else snprintf(A.err, sizeof A.err, "%s", A.job.err);
  bp_job_free(&A.job);
  redo();
}
static void prefill(void) /* current values of the first file, for tools that edit them */
{
  const BpTool *t = &bp_tools[A.form.tool];
  if (A.view != V_TOOL || !t->prefill || !A.nfiles) return;
  BpJob j;
  bp_job_init(&j, t, A.files, 1);
  pull();
  for (int i = 0; t->params[i].key && i < MAXP; i++) if (!strcmp(t->params[i].key, "password")) bp_job_set(&j, "password", form_val(&A.form, i));
  for (int i = 0; t->params[i].key && i < MAXP; i++) {
    if (t->params[i].type != BP_AREA && t->params[i].type != BP_TEXT) continue;
    char *v = t->prefill(&j, t->params[i].key);
    if (v) form_set(&A.form, i, v);
    free(v);
  }
  if (j.err[0]) toast("%s", j.err);
  bp_job_free(&j);
}

/* ================================================================== events */

static void set_view(int v) {
  pull();
  if (A.view != v) {
    if (!A.busy) out_free();
    A.view = v;
  }
  redo();
}
static void ui_nav(LunaElement *e) {
  set_view(!strncmp(e->id, "nav", 3) ? id_num(e) : V_HOME);
}
static void ui_lang(LunaElement *e) {
  (void)e;
  pull();
  luna_lang_set(lang_is_ja() ? "en" : "ja");
  redo();
}
static void ui_dark(LunaElement *e) {
  (void)e;
  pull();
  A.dark = !A.dark;
  redo();
}
static void ui_cat(LunaElement *e) {
  A.cat = id_num(e);
  redo();
}
static void tool_open(int i) {
  form_free(&A.form);
  A.form.tool = i;
  if (!A.busy) out_free();
  A.view = V_TOOL;
  prefill();
  redo();
}
static void ui_tool(LunaElement *e) {
  if (A.busy) {
    toast("%s", L("Please wait until the tool has finished"));
    return;
  }
  tool_open(id_num(e));
}
static void ui_back(LunaElement *e) {
  (void)e;
  if (!A.busy) set_view(V_HOME);
}
static void ui_add(LunaElement *e) {
  (void)e;
  if (!A.busy) plat_pick(PICK_ADD, 0, 1);
}
static void ui_fdel(LunaElement *e) {
  int i = id_num(e);
  if (A.busy || i >= A.nfiles) return;
  pull();
  file_free(&A.files[i]);
  memmove(A.files + i, A.files + i + 1, sizeof(BpFile) * (size_t)(--A.nfiles - i));
  redo();
}
static void file_swap(int a, int b) {
  if (A.busy || a < 0 || b >= A.nfiles) return;
  pull();
  BpFile t = A.files[a];
  A.files[a] = A.files[b];
  A.files[b] = t;
  redo();
}
static void ui_fup(LunaElement *e) {
  int i = id_num(e);
  file_swap(i - 1, i);
}
static void ui_fdown(LunaElement *e) {
  int i = id_num(e);
  file_swap(i, i + 1);
}
static void ui_check(LunaElement *e)
{
  Form *f = cur_form();
  int i = id_num(e), on = f && !atoi(form_val(f, i));
  if (!f || A.busy) return;
  form_set(f, i, on ? "1" : "0");
  int x = (int)(e - elements);
  if (on) luna_add_class(x, "on");
  else luna_remove_class(x, "on");
}
static void ui_opt(LunaElement *e)
{
  Form *f = cur_form();
  int i = id_num(e) / 100, k = id_num(e) % 100;
  if (!f || A.busy) return;
  const char *s = bp_tools[f->tool].params[i].opts;
  for (int q = 0; q < k && s; q++) {
    s = strchr(s, ';');
    if (s) s++;
  }
  if (!s) return;
  char v[64];
  snprintf(v, sizeof v, "%.*s", (int)strcspn(s, "="), s);
  form_set(f, i, v);
  for (int q = 0; q < 100; q++) {
    char id[16];
    snprintf(id, sizeof id, "o%d", i * 100 + q);
    int x = el(id);
    if (x < 0) break;
    if (q == k) luna_add_class(x, "on");
    else luna_remove_class(x, "on");
  }
}
static void ui_swatch(LunaElement *e) {
  char id[16];
  int n = id_num(e);
  snprintf(id, sizeof id, "p%d", n / 100);
  if (el(id) >= 0) luna_set_value(el(id), pal_hex[n % 100 & 7]);
}
static void ui_pfile(LunaElement *e) {
  if (!A.busy) plat_pick(PICK_PARAM, id_num(e), 0);
}
static void ui_run(LunaElement *e) {
  (void)e;
  run_now();
}
static void ui_cancel(LunaElement *e) {
  (void)e;
  A.job.cancel = 1;
}
static void ui_rsave(LunaElement *e) {
  int i = id_num(e);
  if (i < A.nout) plat_save(&A.out[i]);
}
static void ui_rall(LunaElement *e) {
  (void)e;
  if (A.nout && !plat_save_all(A.out, A.nout)) {
    BpFile z = {0};
    if (bp_zip(A.out, A.nout, &z)) plat_save(&z);
    file_free(&z);
  }
}
static void open_guarded(const char *name, unsigned char *data, size_t size)
{
  if (!field_finish(1)) {
    free(data);
    return;
  }
  if (A.doc && A.changed) {
    char *n = dup_s(name);
    file_free(&A.pend);
    A.pend.name = n;
    A.pend.data = data;
    A.pend.size = size;
    A.dlg = D_CLOSE;
    A.view = V_EDIT;
    redo();
  }
  else doc_open(name, data, size, "");
}
static void ui_ropen(LunaElement *e) {
  int i = id_num(e);
  if (i < A.nout) open_guarded(A.out[i].name, (unsigned char *)dup_n(A.out[i].data, A.out[i].size), A.out[i].size);
}
static void files_clear(void) {
  for (int i = 0; i < A.nfiles; i++) file_free(&A.files[i]);
  A.nfiles = 0;
}
static void ui_rnext(LunaElement *e)
{
  (void)e;
  if (A.busy || !A.nout) return;
  files_clear();
  for (int i = 0; i < A.nout && i < MAXFILES; i++) {
    A.files[A.nfiles++] = A.out[i];
    memset(&A.out[i], 0, sizeof(BpFile));
  }
  out_free();
  A.view = V_HOME;
  toast("%s", L("The result is ready as input: choose the next tool"));
  redo();
}
static void ui_step(LunaElement *e) {
  pull();
  A.cur = id_num(e);
  redo();
}
static void ui_sadd(LunaElement *e) {
  (void)e;
  if (A.busy) return;
  pull();
  if (A.nstep < MAXSTEPS) {
    A.dlg = D_STEP;
    redo();
  }
}
static void ui_stool(LunaElement *e) {
  A.dlg = D_NONE;
  memset(&A.step[A.nstep], 0, sizeof(Form));
  A.step[A.nstep].tool = id_num(e);
  A.cur = A.nstep++;
  redo();
}
static void step_swap(int a, int b) {
  if (A.busy || a < 0 || b >= A.nstep) return;
  pull();
  Form t = A.step[a];
  A.step[a] = A.step[b];
  A.step[b] = t;
  A.cur = A.cur == a ? b : A.cur == b ? a : A.cur;
  redo();
}
static void ui_sup(LunaElement *e) {
  int i = id_num(e);
  step_swap(i - 1, i);
}
static void ui_sdown(LunaElement *e) {
  int i = id_num(e);
  step_swap(i, i + 1);
}
static void ui_sdel(LunaElement *e) {
  int i = id_num(e);
  if (A.busy || i >= A.nstep) return;
  pull();
  form_free(&A.step[i]);
  memmove(A.step + i, A.step + i + 1, sizeof(Form) * (size_t)(--A.nstep - i));
  memset(&A.step[A.nstep], 0, sizeof(Form));
  if (A.cur >= i && A.cur) A.cur--;
  redo();
}
static void ui_fload(LunaElement *e) {
  (void)e;
  if (!A.busy) plat_pick(PICK_FLOW, 0, 0);
}
static void ui_fsave(LunaElement *e)
{
  (void)e;
  pull();
  char *s = flow_spec(0);
  BpFile f = {"workflow.txt", (unsigned char *)s, strlen(s)};
  plat_save(&f);
  free(s);
}
/* editor */
static void ui_open(LunaElement *e) {
  (void)e;
  plat_pick(PICK_OPEN, 0, 0);
}
static void ui_save(LunaElement *e)
{
  (void)e;
  if (!A.doc || !field_finish(1)) return;
  BpFile f = {A.name, NULL, 0};
  f.data = bp_doc_save(A.doc, &f.size);
  if (f.data) plat_save(&f);
  free(f.data);
}
static void saved(void) {
  if (A.view == V_EDIT) {
    A.changed = A.fresh = 0;
    int e = el("save");
    if (e >= 0) luna_remove_class(e, "on");
  }
}
static void ui_undo(LunaElement *e) {
  (void)e;
  if (A.doc) undo();
}
static void tool_set(int t)
{
  char id[16];
  if (A.sel >= 0) {
    int q = A.sel_page;
    A.sel = -1;
    paint(q);
  }
  snprintf(id, sizeof id, "tool%d", A.tool);
  luna_remove_class(el(id), "on");
  int repaint = (A.tool == T_HAND) != (t == T_HAND);
  A.tool = t;
  if (repaint && A.doc) for (int i = A.first; i < A.npg && i < A.first + WIN; i++) paint(i);
  snprintf(id, sizeof id, "tool%d", t);
  luna_add_class(el(id), "on");
  toast("%s", L(tool_nm[t]));
  if (t == T_IMG) plat_pick(PICK_IMAGE, 0, 0);
}
static void ui_pen(LunaElement *e) {
  tool_set(id_num(e));
}
static void ui_color(LunaElement *e) {
  char id[16];
  snprintf(id, sizeof id, "pen%d", A.color);
  luna_remove_class(el(id), "on");
  A.color = id_num(e);
  luna_add_class(luna_get_element_by_id(e->id), "on");
}
static void ui_width(LunaElement *e) {
  static const int w[] = {1, 2, 3, 5, 8, 12};
  int i = 0;
  while (i < 5 && w[i] != A.width) i++;
  A.width = w[(i + 1) % 6];
  char t[24];
  snprintf(t, sizeof t, "\uf1fc %d", A.width);
  luna_set_text((int)(e - elements), t);
}
static void ui_fsize(LunaElement *e) {
  static const int w[] = {9, 11, 14, 18, 24, 36, 48};
  int i = 0;
  while (i < 6 && w[i] != A.fsize) i++;
  A.fsize = w[(i + 1) % 7];
  char t[24];
  snprintf(t, sizeof t, "\uf035 %d", A.fsize);
  luna_set_text((int)(e - elements), t);
}
static void zoom_by(double k) {
  int p = A.page;
  A.fit = 0;
  zoom_to(A.zoom * k);
  A.page = p;
}
static void ui_zin(LunaElement *e) {
  (void)e;
  zoom_by(1.2);
}
static void ui_zout(LunaElement *e) {
  (void)e;
  zoom_by(1 / 1.2);
}
static void ui_fit(LunaElement *e) {
  (void)e;
  A.fit = A.fit == 1 ? 2 : 1;
}
static void ui_pprev(LunaElement *e) {
  (void)e;
  if (A.page > 0) scroll_to(A.page - 1);
}
static void ui_pnext(LunaElement *e) {
  (void)e;
  if (A.page + 1 < A.npg) scroll_to(A.page + 1);
}
static void ui_thumb(LunaElement *e) {
  scroll_to(id_num(e));
}
static void rot(int by) {
  snapshot();
  page_op(bp_doc_rotate(A.doc, A.page, by), A.page);
}
static void ui_rotl(LunaElement *e) {
  (void)e;
  rot(270);
}
static void ui_rotr(LunaElement *e) {
  (void)e;
  rot(90);
}
static void ui_pup(LunaElement *e) {
  (void)e;
  if (A.page > 0) {
    snapshot();
    page_op(bp_doc_page_move(A.doc, A.page, A.page - 1), A.page - 1);
  }
}
static void ui_pdown(LunaElement *e) {
  (void)e;
  if (A.page + 1 < A.npg) {
    snapshot();
    page_op(bp_doc_page_move(A.doc, A.page, A.page + 1), A.page + 1);
  }
}
static void ui_pdup(LunaElement *e) {
  (void)e;
  snapshot();
  page_op(bp_doc_page_dup(A.doc, A.page), A.page + 1);
}
static void ui_pnew(LunaElement *e) {
  (void)e;
  snapshot();
  page_op(bp_doc_page_blank(A.doc, A.page), A.page + 1);
}
static void ui_pdel(LunaElement *e)
{
  (void)e;
  if (A.npg < 2) {
    toast("%s", L("The last page cannot be deleted"));
    return;
  }
  snapshot();
  page_op(bp_doc_page_delete(A.doc, A.page), A.page);
}
static void ui_find(LunaElement *e) {
  (void)e;
  if (A.doc) find_next();
}
static void ui_use(LunaElement *e)
{
  (void)e;
  size_t n;
  if (A.busy) return;
  unsigned char *d = bp_doc_save(A.doc, &n);
  if (!d) return;
  files_clear();
  A.files[0].name = dup_s(A.name);
  A.files[0].data = d;
  A.files[0].size = n;
  A.nfiles = 1;
  A.view = V_HOME;
  toast("%s", L("Choose a tool"));
  redo();
}
static void ui_choice(LunaElement *e)
{
  int k = id_num(e);
  if (A.field.kind != BP_FIELD_CHOICE || k < 0 || k >= A.field.count) return;
  if (k != A.field.selected && !field_apply(NULL, k)) return;
  field_finish(0);
}
static void ui_menu(LunaElement *e)
{
  int id = id_num(e), i = A.menu_annot;
  menu_close();
  if (!A.doc) return;
  switch (id) {
  case M_COPY:
    copy_text();
    break;
  case M_ALL:
    select_all();
    break;
  case M_COPYALL:
    copy_range(0, 0, A.npg - 1, 1 << 30);
    break;
  case M_COPYPAGE: {
    int p = A.menu_page >= 0 ? A.menu_page : A.page;
    copy_range(p, 0, p, 1 << 30);
    break;
  }
  case M_HL:
    mark_text(BP_A_HIGHLIGHT, .4);
    break;
  case M_UL:
    mark_text(BP_A_UNDERLINE, 1);
    break;
  case M_ST:
    mark_text(BP_A_STRIKE, 1);
    break;
  case M_DEL:
    if (i >= 0) annot_delete(A.menu_page, i);
    break;
  case M_ZIN:
    zoom_by(1.2);
    break;
  case M_ZOUT:
    zoom_by(1 / 1.2);
    break;
  case M_FIT:
    A.fit = 1;
    break;
  }
}
static void ui_dok(LunaElement *e) {
  (void)e;
  dialog_ok();
}
static void ui_dno(LunaElement *e) {
  (void)e;
  A.dlg = D_NONE;
  draw_dialog();
}

static void got_file(int purpose, int index, const char *name, unsigned char *data, size_t size)
{
  name = base_name(name);
  if (!data) {
    toast("%s: %s", name, L("could not be read"));
    return;
  }
  if (purpose == PICK_ADD && A.view != V_TOOL && A.view != V_FLOW) purpose = PICK_OPEN; /* dropped on another page */
  BpFile f = {NULL, data, size};
  if (purpose == PICK_OPEN && !is_pdf(&f) && A.view == V_EDIT && A.doc && bp_image_size(data, size, &(int) {
    0
  }, &(int) {
    0
  })) purpose = PICK_IMAGE;
  switch (purpose) {
  case PICK_ADD:
    if (A.busy || A.nfiles == MAXFILES) {
      free(data);
      return;
    }
    pull();
    f.name = dup_s(name);
    A.files[A.nfiles++] = f;
    if (A.nfiles == 1) prefill();
    redo();
    break;
  case PICK_OPEN:
    open_guarded(name, data, size);
    break;
  case PICK_PARAM: {
    Form *m = cur_form();
    if (!m || index >= MAXP) {
      free(data);
      return;
    }
    pull();
    file_free(&m->file[index]);
    f.name = dup_s(name);
    m->file[index] = f;
    redo();
    break;
  }
  case PICK_IMAGE: {
    int w, h;
    if (!bp_image_size(data, size, &w, &h)) {
      free(data);
      toast("%s", L("This picture is not supported"));
      return;
    }
    file_free(&A.image);
    f.name = dup_s(name);
    A.image = f;
    if (A.tool != T_IMG) {
      char id[16];
      snprintf(id, sizeof id, "tool%d", A.tool);
      if (el(id) >= 0) luna_remove_class(el(id), "on");
      A.tool = T_IMG;
      snprintf(id, sizeof id, "tool%d", T_IMG);
      if (el(id) >= 0) luna_add_class(el(id), "on");
    }
    toast("%s", L("Click where it should go, or drag to set the size"));
    break;
  }
  case PICK_FLOW: {
    char *s = dup_n(data, size);
    free(data);
    flow_parse(s);
    free(s);
    if (!A.nstep) toast("%s", L("Not a workflow file"));
    redo();
    break;
  }
  default:
    free(data);
  }
}

static int on_key(int key, int scancode, int action, int mods, void *u)
{
  (void)scancode;
  (void)u;
  if (action == LUNA_RELEASE) return 0;
  if (opening()) return 1;
  if (A.menu) {
    menu_close();
    if (key == LUNA_KEY_ESCAPE) return 1;
  }
  int cmd = mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER), f = luna_focused_element(), typing = f >= 0 && elements[f].is_input;
  if (A.field.kind) {
    if (luna_ime_composing()) return 0;
    if (key == LUNA_KEY_ESCAPE) {
      field_finish(0);
      return 1;
    }
    if (key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER) {
      if (A.field.kind == BP_FIELD_MULTI && !cmd) return 0;
      field_finish(1);
      return 1;
    }
    if (key == LUNA_KEY_TAB) {
      int p = A.field_page, step = mods & LUNA_MOD_SHIFT ? -1 : 1;
      if (!field_finish(1)) return 1;
      int n = bp_doc_annot_count(A.doc, p);
      for (int k = 1; k <= n; k++) {
        int i = (A.field_index + k * step + n) % n;
        double r[4];
        if (!bp_doc_widget_rect(A.doc, p, i, r)) continue;
        int kind = bp_doc_widget_get(A.doc, p, i, &A.field);
        if (!kind || kind == BP_FIELD_BUTTON) {
          bp_widget_free(&A.field);
          continue;
        }
        A.field_index = i;
        field_open();
        break;
      }
      return 1;
    }
    if (cmd && (key == 'S' || key == 'O' || key == 'F' || key == 's' || key == 'o' || key == 'f')) {
      if (!field_finish(1)) return 1;
    } else return 0;
  }
  if (A.dlg) {
    if (key == LUNA_KEY_ESCAPE) {
      A.dlg = D_NONE;
      draw_dialog();
      return 1;
    }
    if (key == LUNA_KEY_ENTER && !luna_ime_composing() && (A.dlg == D_PASS || (A.dlg == D_TEXT && cmd))) {
      dialog_ok();
      return 1;
    }
    return 0;
  }
  if (cmd && (key == 'O' || key == 'o')) {
    if (A.view == V_TOOL || A.view == V_FLOW) ui_add(NULL);
    else ui_open(NULL);
    return 1;
  }
  if (A.view == V_TOOL && cmd && key == LUNA_KEY_ENTER) {
    run_now();
    return 1;
  }
  if (A.view != V_EDIT || !A.doc) return 0;
  if (cmd && (key == 'S' || key == 's')) {
    ui_save(NULL);
    return 1;
  }
  if (cmd && (key == 'F' || key == 'f')) {
    luna_focus_element(el("find"));
    return 1;
  }
  if (typing) {
    if (key != LUNA_KEY_ENTER || luna_ime_composing()) return 0;
    if (!strcmp(elements[f].id, "find")) find_next();
    if (!strcmp(elements[f].id, "pno")) {
      int p = atoi(luna_get_value(f));
      luna_focus_element(-1);
      if (p >= 1 && p <= A.npg) scroll_to(p - 1);
    }
    return 1;
  }
  if (cmd && (key == 'A' || key == 'a')) {
    select_all();
    return 1;
  }
  if (cmd && (key == 'C' || key == 'c') && copy_text()) return 1;
  if (cmd && (key == 'Z' || key == 'z')) {
    undo();
    return 1;
  }
  if (cmd && (key == '=' || key == '+' || key == ';')) {
    zoom_by(1.2);
    return 1;
  }
  if (cmd && key == '-') {
    zoom_by(1 / 1.2);
    return 1;
  }
  if (cmd && key == '0') {
    A.fit = 1;
    return 1;
  }
  if ((key == LUNA_KEY_DELETE || key == LUNA_KEY_BACKSPACE) && A.sel >= 0) {
    annot_delete(A.sel_page, A.sel);
    return 1;
  }
  int s = el("stage");
  if (s < 0) return 0;
  if (key == LUNA_KEY_PAGE_DOWN || key == LUNA_KEY_SPACE) {
    set_scroll_top(s, elements[s].scroll_top + elements[s].h * .9f, 0);
    return 1;
  }
  if (key == LUNA_KEY_PAGE_UP) {
    set_scroll_top(s, elements[s].scroll_top - elements[s].h * .9f, 0);
    return 1;
  }
  if (key == LUNA_KEY_DOWN || key == LUNA_KEY_UP) {
    set_scroll_top(s, elements[s].scroll_top + (key == LUNA_KEY_DOWN ? 60 : -60), 0);
    return 1;
  }
  if (key == LUNA_KEY_RIGHT) {
    ui_pnext(NULL);
    return 1;
  }
  if (key == LUNA_KEY_LEFT) {
    ui_pprev(NULL);
    return 1;
  }
  if (key == LUNA_KEY_HOME) {
    scroll_to(0);
    return 1;
  }
  if (key == LUNA_KEY_END) {
    scroll_to(A.npg - 1);
    return 1;
  }
  if (key == LUNA_KEY_ESCAPE) {
    int p0, i0, p1, i1;
    if (ts_range(&p0, &i0, &p1, &i1)) ts_clear();
    else tool_set(T_HAND);
    return 1;
  }
  return 0;
}

static float scroll_of(const char *id) {
  int e = el(id);
  return e >= 0 ? elements[e].scroll_top : -1;
}
static void draw(void)
{
  static int last_view = -1;
  static const char *const box[4] = {"home", "tool", "stage", "flow"};
  float keep = last_view == A.view ? scroll_of(box[A.view]) : -1;
  int app = el("app");
  A.dirty = 0;
  A.hover = -1; /* the pages are made anew */
  menu_close();
  if (A.dark) luna_add_class(app, "dark");
  else luna_remove_class(app, "dark");
  if (A.compact) luna_add_class(app, "narrow");
  else luna_remove_class(app, "narrow");
  draw_top();
  if (A.view == V_HOME) draw_home();
  else if (A.view == V_TOOL) draw_tool();
  else if (A.view == V_FLOW) draw_flow();
  else draw_edit();
  draw_dialog();
  luna_wire_onclick_handlers();
  if (A.view == V_EDIT) {
    if (A.doc) {
      luna_mark_layout_dirty();
      A.zoomed = -9;
      A.side = 2;
    }
  }
  else if (keep > 0 && !A.top && el(box[A.view]) >= 0) set_scroll_top(el(box[A.view]), keep, 1);
  last_view = A.view;
  A.top = 0;
}
#ifdef BPDF_SCRIPT
static void script_frame(void);
static void script_shot(int w, int h, void *u) {
  (void)w;
  (void)h;
  (void)u;
  luna_flush_pending_screenshot();
}
#endif
static void on_frame(double dt, void *u)
{
  (void)u;
  A.now += dt;
  int e = el("app");
  float w = 0, h = 0;
  if (e >= 0 && luna_element_bounds(e, NULL, NULL, &w, &h) && w > 10) {
    int c = w < 860;
    A.sw = w;
    A.sh = h;
    if (c != A.compact) {
      pull();
      A.compact = c;
      redo();
    }
  }
#ifdef BPDF_SCRIPT
  script_frame();
#endif
  work_poll();
  if (A.busy) {
    if (A.wait && !--A.wait) job_begin();
    if (A.finished) job_end();
    else if (!A.dirty && el("barin") >= 0) {
      char s[40];
      static int shown = -1;
      int v = (int)(A.job.progress * 100);
      if (v != shown) {
        snprintf(s, sizeof s, "width:%d%%;", v < 3 ? 3 : v);
        luna_dom_set_attr(el("barin"), "style", s);
        shown = v;
      }
    }
  }
  if (A.view == V_HOME && !A.dirty && el("q") >= 0 && strcmp(luna_get_value(el("q")), A.query)) {
    Sb b = {0};
    snprintf(A.query, sizeof A.query, "%s", luna_get_value(el("q")));
    tool_list(&b, "ui_tool", A.query);
    luna_dom_set_inner_html(el("list"), b.s);
    luna_wire_onclick_handlers();
    free(b.s);
  }
  if (A.field.kind && A.field.limit > 0) field_check_length(el("fieldEdit"));
  if (A.dirty && A.field.kind && !field_finish(1)) return;
  if (A.dirty) draw();
  else if (A.view == V_EDIT && A.doc) {
    if (A.side && !--A.side) {
      int p = A.page;  /* after the first layout */
      scroll_to(p);
    }
    else if (!A.side) edit_frame();
  }
  if (A.toast_until && A.now > A.toast_until) {
    A.toast_until = 0;
    show("toast", 0);
  }
}
static void on_init(void *u)
{
  static const struct {
    const char *n;
    LunaEventHandler f;
  } h[] = {
#define H(f) {#f, f}
    H(ui_nav), H(ui_lang), H(ui_dark), H(ui_cat), H(ui_tool), H(ui_back), H(ui_add), H(ui_fdel), H(ui_fup), H(ui_fdown), H(ui_check), H(ui_opt), H(ui_swatch), H(ui_pfile), H(ui_run), H(ui_cancel),
    H(ui_rsave), H(ui_rall), H(ui_ropen), H(ui_rnext), H(ui_step), H(ui_sadd), H(ui_stool), H(ui_sup), H(ui_sdown), H(ui_sdel), H(ui_fload), H(ui_fsave), H(ui_open), H(ui_save), H(ui_undo), H(ui_pen), H(ui_color),
    H(ui_width), H(ui_fsize), H(ui_zin), H(ui_zout), H(ui_fit), H(ui_pprev), H(ui_pnext), H(ui_thumb), H(ui_rotl), H(ui_rotr), H(ui_pup), H(ui_pdown), H(ui_pdup), H(ui_pnew), H(ui_pdel), H(ui_find), H(ui_use), H(ui_choice), H(ui_menu), H(ui_dok), H(ui_dno)
#undef H
  };
  (void)u;
  for (size_t i = 0; i < sizeof h / sizeof *h; i++) luna_register_js_handler(h[i].n, h[i].f);
  luna_set_mouse_press_hook(press_hook);
  luna_set_mouse_release_hook(release_hook);
  A.sel = -1;
  A.hit_page = -1;
  A.width = 2;
  A.fsize = 14;
  plat_init();
  draw();
}
#ifdef __ANDROID__
static void an_frame(double dt, void *u);
static int system_ja(void);
LunaAppConfig bpdf_config(void)
#else
static LunaAppConfig bpdf_config(void)
#endif
{
  LunaAppConfig c;
  luna_set_web_compat(1); /* plain HTML and CSS: grid auto-fill, inline boxes */
  memset(&c, 0, sizeof c);
  c.title = "bPdf";
  c.width = 1240;
  c.height = 820;
  c.resizable = 1;
  c.vsync = 1;
  c.html = app_html;
  c.css = app_css;
  c.on_init = on_init;
  c.on_frame = on_frame;
  c.on_key = on_key;
  c.on_touch = on_touch;
  c.frame_interval = 1.0 / 60;
#ifdef __ANDROID__
  c.on_frame = an_frame;
  lang_start(system_ja() ? "ja" : "en");
  bp_tr = lang_tr;
#endif
#ifdef BPDF_SCRIPT
  c.on_render = script_shot;
#endif
  return c;
}

/* ================================================================== files of the platforms */

static void open_path(int purpose, int index, const char *path)
{
  if (purpose == PICK_OPEN || (purpose == PICK_ADD && A.view != V_TOOL && A.view != V_FLOW)) {
    if (opening()) return;
    R.path = dup_s(path);
    R.purpose = purpose;
    R.index = index;
    R.since = A.now;
    return;
  }
  size_t n = 0;
  unsigned char *d = slurp(path, &n);
  got_file(purpose, index, path, d, n);
}
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__) && !defined(BPDF_IOS)
static int write_path(const char *path, const BpFile *f)
{
  FILE *o = open_utf8(path, "wb");
  int ok = o && fwrite(f->data, 1, f->size, o) == f->size;
  if (o && fclose(o)) ok = 0;
  if (!ok) toast("%s: %s", L("Could not save"), path);
  return ok;
}
static int write_all(const char *dir, const BpFile *f, int n) /* never replaces a file */
{
  int c = 0;
  for (int i = 0; i < n; i++) {
    char p[4096];
    const char *dot = strrchr(f[i].name, '.');
    int stem = dot ? (int)(dot - f[i].name) : (int)strlen(f[i].name);
    snprintf(p, sizeof p, "%s/%s", dir, f[i].name);
    for (int k = 2; k < 10000; k++) {
      FILE *t = open_utf8(p, "rb");
      if (!t) break;
      fclose(t);
      snprintf(p, sizeof p, "%s/%.*s (%d)%s", dir, stem, f[i].name, k, dot ? dot : "");
    }
    if (!write_path(p, &f[i])) return 1;
    c++;
  }
  toast(L("Saved %d files"), c);
  return 1;
}
static void on_drop(int n, const char **paths, void *u) {
  (void)u;
  for (int i = 0; i < n; i++) {
    open_path(PICK_ADD, 0, paths[i]);
    if (opening()) break;
  }
}
#endif

#if defined(__APPLE__) && !defined(BPDF_IOS) /* ---- macOS */
static void mac_open(int purpose, int index, int multi)
{
  @autoreleasepool {
    NSOpenPanel *p = [NSOpenPanel openPanel];
    p.allowsMultipleSelection = multi != 0;
    if ([p runModal] != NSModalResponseOK) return;
    for (NSURL *u in p.URLs) open_path(purpose, index, u.path.fileSystemRepresentation);
  }
}
/* after the event that asked for it: a modal panel inside a mouse handler would swallow the button release */
#ifdef BPDF_SCRIPT /* tests have nobody to answer a panel */
#define dispatch_async(q, ...) ((void)0)
#endif
static void plat_pick(int purpose, int index, int multi) {
  dispatch_async(dispatch_get_main_queue(), ^ { mac_open(purpose, index, multi); });
}
static void plat_save(const BpFile *f)
{
  BpFile c = {dup_s(f->name), (unsigned char *)dup_n(f->data, f->size), f->size};
  dispatch_async(dispatch_get_main_queue(), ^ {
    @autoreleasepool {
      NSSavePanel *p = [NSSavePanel savePanel];
      p.nameFieldStringValue = @(c.name) ?: @"bpdf.pdf";
      if ([p runModal] == NSModalResponseOK && write_path(p.URL.path.fileSystemRepresentation, &c)) {
        saved();
        toast("%s", L("Saved"));
      }
      BpFile d = c;
      file_free(&d);
    }
  });
}
static int plat_save_all(const BpFile *f, int n)
{
  (void)f;
  (void)n;
  dispatch_async(dispatch_get_main_queue(), ^ {
    @autoreleasepool {
      NSOpenPanel *p = [NSOpenPanel openPanel];
      p.canChooseDirectories = YES; p.canChooseFiles = NO; p.canCreateDirectories = YES;
      p.prompt = @(L("Save here"));
      if ([p runModal] == NSModalResponseOK) write_all(p.URL.path.fileSystemRepresentation, A.out, A.nout);
    }
  });
  return 1;
}
static NSDragOperation mac_drag(id self, SEL c, id<NSDraggingInfo> s) {
  (void)self;
  (void)c;
  (void)s;
  return NSDragOperationCopy;
}
static BOOL mac_dropped(id self, SEL c, id<NSDraggingInfo> s)
{
  (void)self;
  (void)c;
  const char *v[256];
  int n = 0;
  NSArray *a = [[s draggingPasteboard] readObjectsForClasses:@[[NSURL class]] options:@ {NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
  for (NSURL *u in a) if (n < 256) v[n++] = u.path.fileSystemRepresentation;
  if (n) on_drop(n, v, NULL);
  return n > 0;
}
static void mac_open_files(id self, SEL c, NSApplication *app, NSArray<NSString *> *files) {
  (void)self;
  (void)c;
  (void)app;
  for (NSString *f in files) {
    open_path(PICK_OPEN, 0, f.fileSystemRepresentation);
    break;
  }
}
static void plat_init(void)
{
  NSView *v = luna_macos_view();
  if (!v) return;
  class_addMethod([v class], @selector(draggingEntered:), (IMP)mac_drag, "Q@:@");
  class_addMethod([v class], @selector(performDragOperation:), (IMP)mac_dropped, "c@:@");
  [v registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
  if (NSApp.delegate) class_addMethod([(NSObject *)NSApp.delegate class], @selector(application:openFiles:), (IMP)mac_open_files, "v@:@@"); /* double click in Finder */
  A.dark = [[v.effectiveAppearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]] isEqual:NSAppearanceNameDarkAqua];
}
static int system_ja(void) {
  return [NSLocale.preferredLanguages.firstObject hasPrefix:@"ja"];
}

#elif defined(BPDF_IOS) /* ---- iOS */
@interface BpPicker : NSObject <UIDocumentPickerDelegate>
@property int purpose, index;
@end
@implementation BpPicker
- (void)documentPicker:(UIDocumentPickerViewController *)c didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls
{
  (void)c;
  if (self.purpose < 0) {
    saved();
    toast("%s", L("Saved"));
    return;
  }
  for (NSURL *u in urls) {
    BOOL s = [u startAccessingSecurityScopedResource];
    open_path(self.purpose, self.index, u.path.fileSystemRepresentation);
    if (s) [u stopAccessingSecurityScopedResource];
  }
}
@end
static BpPicker *ios_picker;
static void ios_show(UIDocumentPickerViewController *p) {
  p.delegate = ios_picker;
  [luna_ios_window().rootViewController presentViewController:p animated:YES completion:nil];
}
static void plat_pick(int purpose, int index, int multi)
{
  UIDocumentPickerViewController *p = [[UIDocumentPickerViewController alloc] initWithDocumentTypes:@[@"public.item"] inMode:UIDocumentPickerModeImport];
  p.allowsMultipleSelection = multi != 0;
  ios_picker.purpose = purpose;
  ios_picker.index = index;
  ios_show(p);
}
static void ios_export(const BpFile *f, int n)
{
  NSMutableArray *a = [NSMutableArray array];
  for (int i = 0; i < n; i++) {
    NSURL *u = [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:@(f[i].name)]];
    if ([[NSData dataWithBytes:f[i].data length:f[i].size] writeToURL:u atomically:YES]) [a addObject:u];
  }
  if (!a.count) return;
  ios_picker.purpose = -1;
  ios_show([[UIDocumentPickerViewController alloc] initWithURLs:a inMode:UIDocumentPickerModeExportToService]);
}
static void plat_save(const BpFile *f) {
  ios_export(f, 1);
}
static int plat_save_all(const BpFile *f, int n) {
  ios_export(f, n);
  return 1;
}
static void plat_init(void) {
  ios_picker = [BpPicker new];
  if (@available(iOS 13, *)) A.dark = luna_ios_view().traitCollection.userInterfaceStyle == UIUserInterfaceStyleDark;
}
static int system_ja(void) {
  return [NSLocale.preferredLanguages.firstObject hasPrefix:@"ja"];
}

#elif defined(_WIN32) /* ---- Windows */
static void plat_pick(int purpose, int index, int multi)
{
  static wchar_t buf[65536];
  OPENFILENAMEW o;
  memset(&o, 0, sizeof o);
  buf[0] = 0;
  o.lStructSize = sizeof o;
  o.hwndOwner = (HWND)luna_app_native_handle();
  o.lpstrFile = buf;
  o.nMaxFile = 65536;
  o.lpstrFilter = L"All files\0*.*\0PDF / EPUB\0*.pdf;*.epub\0";
  o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER | (multi ? OFN_ALLOWMULTISELECT : 0);
  if (!GetOpenFileNameW(&o)) return;
  char p[4096], dir[2048];
  wchar_t *w = buf + wcslen(buf) + 1;
  if (!multi || !*w) {
    narrow(buf, p, sizeof p);
    open_path(purpose, index, p);
    return;
  }
  narrow(buf, dir, sizeof dir); /* folder, then the names */
  for (; *w; w += wcslen(w) + 1) {
    char n[1024];
    narrow(w, n, sizeof n);
    snprintf(p, sizeof p, "%s\\%s", dir, n);
    open_path(purpose, index, p);
  }
}
static void plat_save(const BpFile *f)
{
  wchar_t buf[4096], *n = wide(f->name);
  OPENFILENAMEW o;
  memset(&o, 0, sizeof o);
  lstrcpynW(buf, n ? n : L"", 4096);
  free(n);
  o.lStructSize = sizeof o;
  o.hwndOwner = (HWND)luna_app_native_handle();
  o.lpstrFile = buf;
  o.nMaxFile = 4096;
  o.lpstrFilter = L"All files\0*.*\0";
  o.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR | OFN_EXPLORER;
  char p[8192];
  if (!GetSaveFileNameW(&o)) return;
  narrow(buf, p, sizeof p);
  if (write_path(p, f)) {
    saved();
    toast("%s", L("Saved"));
  }
}
static int plat_save_all(const BpFile *f, int n)
{
  BROWSEINFOW b;
  wchar_t w[MAX_PATH];
  char p[4096];
  memset(&b, 0, sizeof b);
  b.hwndOwner = (HWND)luna_app_native_handle();
  b.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
  PIDLIST_ABSOLUTE id = SHBrowseForFolderW(&b);
  if (id && SHGetPathFromIDListW(id, w)) {
    narrow(w, p, sizeof p);
    write_all(p, f, n);
  }
  if (id) CoTaskMemFree(id);
  return 1;
}
static void plat_init(void)
{
  DWORD v = 1, n = sizeof v;
  luna_platform_set_drop_handler(on_drop, NULL);
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &v, &n);
  A.dark = !v;
}
static int system_ja(void) {
  return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_JAPANESE;
}

#elif defined(__EMSCRIPTEN__) /* ---- browser */
EM_JS(void, web_init, (void), {
  const give = (purpose, index, files) => {
    for (const f of files) f.arrayBuffer().then(b => {
        const d = _malloc(b.byteLength + 1), l = lengthBytesUTF8(f.name) + 1, n = _malloc(l);
        if (!d || !n) return;
        HEAPU8.set(new Uint8Array(b), d); stringToUTF8(f.name, n, l);
        _bpdf_web_file(purpose, index, n, d, b.byteLength);
        _free(n);
      });
  };
  Module.bpdfGive = give;
  addEventListener('dragover', e => e.preventDefault());
  addEventListener('keydown', e => { if ((e.ctrlKey || e.metaKey) && 'sof'.includes(e.key.toLowerCase())) e.preventDefault(); }, true); /* not the browser's own save, open and find */
  addEventListener('drop', e => { e.preventDefault(); give(0, 0, e.dataTransfer.files); });
  addEventListener('paste', e => { const t = e.clipboardData && e.clipboardData.getData('text'); if (t && document.activeElement !== Module.lunaHiddenInput) {
      const l = lengthBytesUTF8(t) + 1, p = _malloc(l);
      stringToUTF8(t, p, l);
      _luna_web_commit_utf8(p);
      _free(p);
    }
  });
  addEventListener('beforeunload', e => { if (_bpdf_web_dirty()) e.preventDefault(); });
});
EM_JS(void, web_pick, (int purpose, int index, int multi), {
  const i = document.createElement('input');
  i.type = 'file'; i.multiple = !!multi;
  i.onchange = () => Module.bpdfGive(purpose, index, i.files);
  i.click();
});
EM_JS(void, web_save, (const char *name, const unsigned char *d, int n), {
  const a = document.createElement('a');
a.href = URL.createObjectURL(new Blob([HEAPU8.slice(d, d + n)], {type: 'application/octet-stream'}));
  a.download = UTF8ToString(name); a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 60000);
});
EM_JS(int, web_flag, (int which), { return which ? +matchMedia('(prefers-color-scheme: dark)').matches : +navigator.language.startsWith('ja'); });
EMSCRIPTEN_KEEPALIVE void bpdf_web_file(int purpose, int index, const char *name, unsigned char *d, int n) {
  got_file(purpose, index, name, d, (size_t)n);
}
EMSCRIPTEN_KEEPALIVE int bpdf_web_dirty(void) {
  return A.doc && A.changed;
}
static void plat_pick(int purpose, int index, int multi) {
  web_pick(purpose, index, multi);
}
static void plat_save(const BpFile *f) {
  web_save(f->name, f->data, (int)f->size);
  saved();
}
static int plat_save_all(const BpFile *f, int n) {
  (void)f;
  (void)n;
  return 0;
}
static void plat_init(void)
{
  web_init();
  A.dark = web_flag(1);
  bp_font_add("sans", "fonts/Inter-Regular.ttf");
  bp_font_add("mono", "fonts/FiraCode-Regular.ttf");
  bp_font_add("cjk", "fonts/NotoSansCJK-Regular.ttc");
}
static int system_ja(void) {
  return web_flag(0);
}

#elif defined(__ANDROID__) /* ---- Android: BpdfActivity (its Java source is in the Makefile) shows the system's file pages */
#include <android/configuration.h>
#include <jni.h>
/* files arrive on Java's UI thread and are handed over in plat_poll */
static struct {
  int purpose, index;
  BpFile f;
} an_in[MAXFILES];
static volatile int an_n;
static pthread_mutex_t an_lock = PTHREAD_MUTEX_INITIALIZER;
static JNIEnv *an_env(int *attached)
{
  JNIEnv *e = NULL;
  JavaVM *vm = luna_android_activity()->vm;
  *attached = 0;
  if ((*vm)->GetEnv(vm, (void **)&e, JNI_VERSION_1_6) != JNI_OK) {
    (*vm)->AttachCurrentThread(vm, &e, NULL);
    *attached = 1;
  }
  return e;
}
static jobject an_this(void) {
  return luna_android_activity()->clazz;
}
static void plat_pick(int purpose, int index, int multi)
{
  int at;
  JNIEnv *e = an_env(&at);
  jclass c = (*e)->GetObjectClass(e, an_this());
  (*e)->CallVoidMethod(e, an_this(), (*e)->GetMethodID(e, c, "pick", "(IIZ)V"), purpose, index, (jboolean)(multi != 0));
  (*e)->DeleteLocalRef(e, c);
  if (at) (*luna_android_activity()->vm)->DetachCurrentThread(luna_android_activity()->vm);
}
static void plat_save(const BpFile *f)
{
  int at;
  JNIEnv *e = an_env(&at);
  jclass c = (*e)->GetObjectClass(e, an_this());
  jbyteArray d = (*e)->NewByteArray(e, (jsize)f->size), n = (*e)->NewByteArray(e, (jsize)strlen(f->name));
  if (d && n) {
    (*e)->SetByteArrayRegion(e, d, 0, (jsize)f->size, (const jbyte *)f->data);
    (*e)->SetByteArrayRegion(e, n, 0, (jsize)strlen(f->name), (const jbyte *)f->name);
    (*e)->CallVoidMethod(e, an_this(), (*e)->GetMethodID(e, c, "save", "([B[B)V"), n, d);
    saved();
  }
  (*e)->ExceptionClear(e);
  if (at) (*luna_android_activity()->vm)->DetachCurrentThread(luna_android_activity()->vm);
}
static int plat_save_all(const BpFile *f, int n) {
  (void)f;
  (void)n;
  return 0;
}
JNIEXPORT void JNICALL Java_net_berrylab_bpdf_BpdfActivity_file(JNIEnv *e, jclass self, jint purpose, jint index, jbyteArray name, jbyteArray data)
{
  (void)self;
  jsize nl = (*e)->GetArrayLength(e, name), dl = (*e)->GetArrayLength(e, data);
  BpFile f = {calloc(1, (size_t)nl + 1), malloc((size_t)dl + 1), (size_t)dl};
  if (!f.name || !f.data) {
    file_free(&f);
    return;
  }
  (*e)->GetByteArrayRegion(e, name, 0, nl, (jbyte *)f.name);
  (*e)->GetByteArrayRegion(e, data, 0, dl, (jbyte *)f.data);
  pthread_mutex_lock(&an_lock);
  if (an_n < MAXFILES) {
    an_in[an_n].purpose = purpose;
    an_in[an_n].index = index;
    an_in[an_n].f = f;
    an_n++;
  }
  else file_free(&f);
  pthread_mutex_unlock(&an_lock);
}
static void an_frame(double dt, void *u)
{
  while (an_n) {
    pthread_mutex_lock(&an_lock);
    int p = an_in[0].purpose, i = an_in[0].index;
    BpFile f = an_in[0].f;
    memmove(an_in, an_in + 1, sizeof an_in[0] * (size_t)--an_n);
    pthread_mutex_unlock(&an_lock);
    got_file(p, i, f.name, f.data, f.size);
    free(f.name);
  }
  on_frame(dt, u);
}
static void plat_init(void) {}
static int system_ja(void)
{
  char l[4] = "";
  AConfiguration *c = AConfiguration_new();
  AConfiguration_fromAssetManager(c, luna_android_activity()->assetManager);
  AConfiguration_getLanguage(c, l);
  AConfiguration_delete(c);
  return !strncmp(l, "ja", 2);
}

#else /* ---- Linux: the desktop's own dialogs through zenity or kdialog */
#include <sys/wait.h>
#include <unistd.h>
/* runs a dialog program without a shell; its output, or NULL when it is missing or was cancelled (*missing) */
static char *lx_run(char *const argv[], int *missing)
{
  int p[2], st = 0;
  *missing = 0;
  if (pipe(p)) return NULL;
  pid_t pid = fork();
  if (!pid) {
    dup2(p[1], 1);
    close(p[0]);
    close(p[1]);
    execvp(argv[0], argv);
    _exit(127);
  }
  close(p[1]);
  Sb b = {0};
  char t[4096];
  ssize_t n;
  while (pid > 0 && (n = read(p[0], t, sizeof t)) > 0) sb_add(&b, t, (size_t)n);
  close(p[0]);
  if (pid > 0) waitpid(pid, &st, 0);
  if (pid < 0 || (WIFEXITED(st) && WEXITSTATUS(st) == 127)) *missing = 1;
  while (b.n && b.s[b.n - 1] == '\n') b.s[--b.n] = 0;
  if (*missing || !WIFEXITED(st) || WEXITSTATUS(st) || !b.n) {
    free(b.s);
    return NULL;
  }
  return b.s;
}
static char *lx_dialog(int kind, const char *name) /* 0 open, 1 open several, 2 save, 3 folder */
{
  int no;
  char fn[1100];
  snprintf(fn, sizeof fn, "--filename=%s", name ? name : "");
  char *z[8] = {"zenity", "--file-selection", kind == 1 ? "--multiple" : kind == 2 ? "--save" : kind == 3 ? "--directory" : NULL, kind == 1 ? "--separator=\n" : kind == 2 ? fn : NULL, NULL};
  char *r = lx_run(z, &no);
  if (!no) return r;
  char *k[8] = {"kdialog", kind == 2 ? "--getsavefilename" : kind == 3 ? "--getexistingdirectory" : "--getopenfilename", (char *)(name ? name : "."), NULL};
  if (kind == 1) {
    k[3] = "All files (*)";
    k[4] = "--multiple";
    k[5] = "--separate-output";
  }
  r = lx_run(k, &no);
  if (no) toast("%s", L("Install zenity or kdialog to choose files; you can also drop them on the window"));
  return r;
}
static void plat_pick(int purpose, int index, int multi)
{
  char *r = lx_dialog(multi ? 1 : 0, NULL);
  for (char *p = r ? strtok(r, "\n") : NULL; p; p = strtok(NULL, "\n")) open_path(purpose, index, p);
  free(r);
}
static void plat_save(const BpFile *f)
{
  char *r = lx_dialog(2, f->name);
  if (r) {
    if (write_path(r, f)) {
      saved();
      toast("%s", L("Saved"));
    }
  }
  free(r);
}
static int plat_save_all(const BpFile *f, int n) {
  char *r = lx_dialog(3, NULL);
  if (r) write_all(r, f, n);
  free(r);
  return 1;
}
static void plat_init(void) {
  luna_platform_set_drop_handler(on_drop, NULL);
}
static int system_ja(void) {
  const char *l = getenv("LC_ALL");
  if (!l || !*l) l = getenv("LANG");
  return l && !strncmp(l, "ja", 2);
}
#endif

#ifdef BPDF_SCRIPT /* drives the window from a text file for tests: BPDF_SCRIPT=file */
static void script_frame(void)
{
  static char *s;
  static int wait = 20, init;
  if (!init) {
    size_t n;
    init = 1;
    s = getenv("BPDF_SCRIPT") ? (char *)slurp(getenv("BPDF_SCRIPT"), &n) : NULL;
  }
  if (!s || !*s || A.dirty || A.busy || W.kind || opening() || --wait > 0) return;
  char line[1024], *a;
  size_t n = strcspn(s, "\n");
  snprintf(line, sizeof line, "%.*s", (int)n, s);
  s += n;
  if (*s) s++;
  wait = 12;
  if ((a = strchr(line, ' '))) *a++ = 0;
  else a = "";
  if (!strcmp(line, "click")) {
    int e = el(a);
    float x, y, w, h;
    if (e < 0) {
      printf("no element %s\n", a);
      return;
    }
    luna_element_bounds(e, &x, &y, &w, &h);
    luna_mouse_move(x + w / 2, y + h / 2);
    luna_mouse_button(0, LUNA_PRESS, 0, x + w / 2, y + h / 2);
    luna_mouse_button(0, LUNA_RELEASE, 0, x + w / 2, y + h / 2);
  }
  else if (!strcmp(line, "tool")) tool_open((int)(bp_tool_find(a) - bp_tools));
  else if (!strcmp(line, "view")) set_view(atoi(a));
  else if (!strcmp(line, "file")) open_path(PICK_ADD, 0, a);
  else if (!strcmp(line, "open")) open_path(PICK_OPEN, 0, a);
  else if (!strcmp(line, "image")) open_path(PICK_IMAGE, 0, a);
  else if (!strcmp(line, "flow")) open_path(PICK_FLOW, 0, a);
  else if (!strcmp(line, "type")) {
    char *v = strchr(a, ' ');
    if (v) {
      *v++ = 0;
      luna_focus_element(el(a));
      luna_set_value(el(a), "");
      while (*v) luna_char(next_char((const char **)&v));
    }
  }
  else if (!strcmp(line, "run")) run_now();
  else if (!strcmp(line, "down") || !strcmp(line, "move")) {
    double x, y;
    sscanf(a, "%lf %lf", &x, &y);
    luna_mouse_move(x, y);
    if (line[0] == 'd') luna_mouse_button(0, LUNA_PRESS, 0, x, y);
    wait = 3;
  }
  else if (!strcmp(line, "up")) {
    double x, y;
    luna_get_pointer(&x, &y);
    luna_mouse_button(0, LUNA_RELEASE, 0, x, y);
  }
  else if (!strcmp(line, "right")) {
    double x, y;
    sscanf(a, "%lf %lf", &x, &y);
    luna_mouse_move(x, y);
    luna_mouse_button(LUNA_MOUSE_BUTTON_RIGHT, LUNA_PRESS, 0, x, y);
    luna_mouse_button(LUNA_MOUSE_BUTTON_RIGHT, LUNA_RELEASE, 0, x, y);
  }
  else if (!strcmp(line, "ctrl")) {
    if (!on_key(a[0], 0, LUNA_PRESS, LUNA_MOD_CONTROL, NULL)) luna_key(a[0], 0, LUNA_PRESS, LUNA_MOD_CONTROL);
  }
  else if (!strcmp(line, "touch")) { /* phase x y */
    LunaTouchEvent t = {0};
    int phase;
    double x, y;
    sscanf(a, "%d %lf %lf", &phase, &x, &y);
    t.id = 1;
    t.phase = phase;
    t.x = x;
    t.y = y;
    if (!on_touch(&t, NULL)) luna_touch(&t);
    wait = 3;
  }
  else if (!strcmp(line, "clip")) {
    char *t = g_luna_platform.get_clipboard ? g_luna_platform.get_clipboard() : NULL;
    printf("clip %d [%.300s]\n", t ? (int)strlen(t) : -1, t ? t : "");
    free(t);
    luna_clipboard_set("-");
  }
  else if (!strcmp(line, "key")) on_key(atoi(a), 0, LUNA_PRESS, 0, NULL);
  else if (!strcmp(line, "dump")) {
    int e = el(a);
    if (e >= 0) printf("%s type=%s style=[%s] %g %g %g %g zoom %g page %d %gx%g\n", a, elements[e].type, element_inline_style(&elements[e]), elements[e].x, elements[e].y, elements[e].w, elements[e].h, A.zoom, A.page, A.pg ? A.pg[A.page].w : 0, A.pg ? A.pg[A.page].h : 0);
  }
  else if (!strcmp(line, "monkey")) { /* N random actions, seed */
    static int left;
    static unsigned x;
    static const int keys[] = {LUNA_KEY_ENTER, LUNA_KEY_ESCAPE, LUNA_KEY_DELETE, LUNA_KEY_DOWN, LUNA_KEY_PAGE_DOWN, LUNA_KEY_END, LUNA_KEY_HOME, LUNA_KEY_RIGHT, 'Z', 'F', '-', '=', 'A', 'C'};
    if (!left) sscanf(a, "%d %u", &left, &x);
#define RND(n) (int)(((x = x * 1103515245u + 12345u) >> 8) % (n))
    double px = RND(1240), py = RND(5) ? RND(820) : 60 + RND(70), qx = RND(1240), qy = RND(820);
    int k = RND(12);
    luna_mouse_move(px, py);
    if (!RND(8)) {
      luna_mouse_button(LUNA_MOUSE_BUTTON_RIGHT, LUNA_PRESS, 0, px, py);
      luna_mouse_button(LUNA_MOUSE_BUTTON_RIGHT, LUNA_RELEASE, 0, px, py);
    }
    if (k < 9) {
      luna_mouse_button(0, LUNA_PRESS, 0, px, py);
      if (k < 4) {
        luna_mouse_move(px = qx, py = qy);
        motion(qx, qy);
      }
      luna_mouse_button(0, LUNA_RELEASE, 0, px, py);
    } else if (k == 9) {
      int m = RND(2) ? LUNA_MOD_CONTROL : 0, v = keys[RND(14)];
      if (!on_key(v, 0, LUNA_PRESS, m, NULL)) luna_key(v, 0, LUNA_PRESS, m);
    } else if (k == 10) luna_char('0' + (unsigned)RND(60));
    else luna_scroll(0, RND(20) - 10);
    if (!RND(40)) set_view(V_EDIT);
    if (--left > 0) {
      s -= n + 1; /* this line again */
      wait = 1;
    }
  }
  else if (!strcmp(line, "dark")) ui_dark(NULL);
  else if (!strcmp(line, "lang")) ui_lang(NULL);
  else if (!strcmp(line, "wait")) wait = atoi(a);
  else if (!strcmp(line, "out")) printf("out=%d err=%s note=%s\n", A.nout, A.err, A.note ? A.note : "");
  else if (!strcmp(line, "result")) {
    FILE *o = fopen(a, "wb");
    if (o && A.nout) fwrite(A.out[0].data, 1, A.out[0].size, o);
    if (o) fclose(o);
  }
  else if (!strcmp(line, "doc")) {
    size_t z;
    unsigned char *d = bp_doc_save(A.doc, &z);
    FILE *o = fopen(a, "wb");
    if (o && d) fwrite(d, 1, z, o);
    if (o) fclose(o);
    free(d);
  }
  else if (!strcmp(line, "shot")) {
    luna_request_screenshot(a);
    luna_platform_request_redraw();
  }
  else if (!strcmp(line, "quit")) {
    fflush(stdout);
    _Exit(0);
  }
  fflush(stdout);
}
#endif

/* ================================================================== start */

#ifndef __ANDROID__ /* there luna-ui's host calls bpdf_config() */
int main(int argc, char **argv)
{
  lang_start(NULL);
  bp_tr = lang_tr;
#if !defined(__EMSCRIPTEN__) && !defined(BPDF_IOS)
  int r = cli_main(argc, argv);
  if (r >= 0) return r;
#endif
  LunaAppConfig c = bpdf_config();
#if !defined(__EMSCRIPTEN__) && !defined(BPDF_IOS)
  if (argc > 1 && argv[1][0] != '-') {
    R.first = 1;
    open_path(PICK_OPEN, 0, argv[1]);
    A.view = V_EDIT;
  }
#endif
  return luna_app_run(&c);
}
#endif
#endif /* BPDF_CLI_ONLY */

/* the whole file and a 0 behind it */
static unsigned char *slurp(const char *path, size_t *n)
{
  FILE *f = open_utf8(path, "rb");
  if (!f) return NULL;
  size_t cap = 65536, l = 0, r;
  long all = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
  rewind(f);
  if (all > 0) cap = (size_t)all + 2; /* large files are not copied from one buffer to the next */
  unsigned char *b = malloc(cap);
  while (b && (r = fread(b + l, 1, cap - l - 1, f)) > 0) {
    l += r;
    if (l + 1 >= cap) {
      unsigned char *q = realloc(b, cap *= 2);
      if (!q) free(b);
      b = q;
    }
  }
  int bad = ferror(f);
  fclose(f);
  if (bad) {
    free(b);
    return NULL;
  }
  if (b) b[l] = 0;
  *n = l;
  return b;
}
