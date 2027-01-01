/*
 * bPdf
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * bpdf_core.h - bPdf's PDF tools without any user interface.
 *
 * One table (bp_tools) describes every tool: its texts, its options and the function that runs it.
 * The GUI, the command line and the workflow runner are all generated from that table.
 * Everything works on memory buffers: no tool reads or writes a file or uses the network.
 *
 * SPDX-License-Identifier: MPL-2.0
 */
#ifndef BPDF_CORE_H
#define BPDF_CORE_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

#define BPDF_VERSION "1.0.0"

typedef struct {
  char *name;
  unsigned char *data;
  size_t size;
} BpFile;

enum { BP_CAT_ORGANIZE, BP_CAT_EDIT, BP_CAT_TO_PDF, BP_CAT_FROM_PDF, BP_CAT_OPTIMIZE, BP_CAT_SECURE, BP_CAT_N };
enum { BP_IN_PDF = 1, BP_IN_IMAGE = 2, BP_IN_TEXT = 4, BP_IN_ANY = 8 };
typedef enum { BP_TEXT, BP_NUM, BP_CHECK, BP_SELECT, BP_COLOR, BP_PASS, BP_AREA, BP_FILE } BpParamType;

typedef struct {
  const char *key;
  BpParamType type;
  const char *en;     /* all texts are English and go through bp_tr() */
  const char *def;
  const char *opts;   /* BP_SELECT: "value=Label;value=..."; others: a hint or NULL */
} BpParam;

typedef struct BpJob BpJob;
typedef struct BpTool {
  const char *id;
  int cat;
  const char *icon;   /* a glyph of LunaSymbols-Solid, UTF-8 */
  const char *en, *den; /* name and description */
  int accept;         /* BP_IN_* */
  int min_files;      /* 1 = each file is processed on its own; 2 = needs several; 0 = takes any number as one job */
  const BpParam *params;
  int (*run)(BpJob *job);
  char *(*prefill)(BpJob *job, const char *key); /* the current value of an option in the first file, or NULL */
} BpTool;

struct BpJob {
  const BpTool *tool;
  const BpFile *in;
  int nin;
  char *keys[48], *vals[48];
  int nkv;
  BpFile pfile[48];             /* contents of BP_FILE options, same index as keys */
  BpFile *out;
  int nout;
  char err[400];
  int need_password;            /* the run failed because option "password" is missing or wrong */
  char *note;                   /* text for the user, or NULL */
  volatile float progress;      /* 0..1, written by the tool */
  volatile int cancel;          /* set by the caller */
  void (*sink)(BpJob *job);     /* or NULL: called after each new result, which it may write and free (data NULL) */
  void *sink_ctx;
};

extern const BpTool bp_tools[];
extern const int bp_tool_count;
extern const char *const bp_cat_names[BP_CAT_N];
extern const char *(*bp_tr)(const char *);         /* the translation of a text; as written unless an app sets it */

const BpTool *bp_tool_find(const char *id);
void bp_job_init(BpJob *job, const BpTool *tool, const BpFile *in, int nin);
void bp_job_set(BpJob *job, const char *key, const char *value);
void bp_job_set_file(BpJob *job, const char *key, const char *name, const unsigned char *data, size_t size);
const char *bp_job_get(const BpJob *job, const char *key); /* the set value or the default */
int  bp_job_run(BpJob *job);                               /* 1 = done; 0 = job->err says why */
void bp_job_free(BpJob *job);
/* "Runs tool ids one after the other": out of one step is the input of the next one.
 * spec: "id key=value key=value\nid ...", values with spaces in double quotes. */
int  bp_workflow_run(BpJob *job, const char *spec);
int  bp_zip(const BpFile *files, int n, BpFile *out);      /* all results as one download */

/* extra font files (the web build has no system fonts); role: "sans", "sans-bold", "serif", "mono", "cjk", "cjk-bold" */
void bp_font_add(const char *role, const char *path);

/* ---- the open document of the viewer / editor */
typedef struct BpDoc BpDoc;
typedef struct {
  double x0, y0, x1, y1;
  unsigned ch;
  int line;
} BpChar;
typedef enum { BP_A_TEXT, BP_A_RECT, BP_A_ELLIPSE, BP_A_LINE, BP_A_INK, BP_A_HIGHLIGHT, BP_A_UNDERLINE, BP_A_STRIKE, BP_A_ARROW } BpAnnotType;
typedef struct {
  BpAnnotType type;
  double x0, y0, x1, y1;       /* points, origin top left of the page as displayed */
  const double *pts;
  int npts; /* ink: x, y pairs */
  double r, g, b, width, opacity, font_size;
  const char *text;
} BpAnnot;

BpDoc *bp_doc_open(const unsigned char *data, size_t size, const char *password, char *err, size_t errn, int *need_password);
/* the same without a copy: data is from malloc with a 0 behind it, and belongs to the document unless this fails */
BpDoc *bp_doc_open_own(unsigned char *data, size_t size, const char *password, char *err, size_t errn, int *need_password);
void   bp_doc_free(BpDoc *d);
int    bp_doc_pages(const BpDoc *d);
int    bp_doc_page_size(BpDoc *d, int page, double *w, double *h);
unsigned char *bp_doc_render(BpDoc *d, int page, int w, int h);                                      /* RGBA, free() */
unsigned char *bp_doc_render_rect(BpDoc *d, int page, int w, int h, int x, int y, int rw, int rh);  /* RGBA, free() */
BpChar *bp_doc_text(BpDoc *d, int page, int *n);                                                     /* free() */
int    bp_doc_annot_add(BpDoc *d, int page, const BpAnnot *a);
int    bp_doc_annot_image(BpDoc *d, int page, const unsigned char *data, size_t size, double x0, double y0, double x1, double y1);
/* AcroForm widgets use the same page coordinates and indices as annotations. */
enum { BP_FIELD_TEXT = 1, BP_FIELD_MULTI, BP_FIELD_BUTTON, BP_FIELD_CHOICE };
typedef struct {
  int kind, limit, count, selected, editable;
  char *label, *value, **options;
} BpWidget;
int    bp_doc_widget_rect(BpDoc *d, int page, int index, double rect[4]);
int    bp_doc_widget_get(BpDoc *d, int page, int index, BpWidget *out);
void   bp_widget_free(BpWidget *field);
/* NULL text toggles a button or selects option (zero based). */
int    bp_doc_widget_set(BpDoc *d, int page, int index, const char *text, int option);
int    bp_doc_annot_count(BpDoc *d, int page);
int    bp_doc_annot_rect(BpDoc *d, int page, int i, double r[4], int *ours); /* ours: made in bPdf, may be moved */
int    bp_doc_annot_move(BpDoc *d, int page, int i, double x0, double y0, double x1, double y1);
int    bp_doc_annot_delete(BpDoc *d, int page, int i);
int    bp_doc_rotate(BpDoc *d, int page, int by);
int    bp_doc_page_delete(BpDoc *d, int page);
int    bp_doc_page_move(BpDoc *d, int from, int to);
int    bp_doc_page_dup(BpDoc *d, int page);
int    bp_doc_page_blank(BpDoc *d, int after);
int    bp_doc_modified(const BpDoc *d);
unsigned char *bp_doc_save(BpDoc *d, size_t *size);
int    bp_image_size(const unsigned char *data, size_t size, int *w, int *h);

#ifdef __cplusplus
}
#endif
#endif
