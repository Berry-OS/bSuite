/*
 * bDesign
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * bdesign.c - bDesign: page layout for the desktop, phones and the web.
 *
 * Part 1: the editor (every action is a named command, so menus, shortcuts and scripts
 *         share one implementation).   Part 2: tools and canvas.   Part 3: the luna-ui
 *         interface.   Part 4: start-up and the command line.
 */
#ifdef __ANDROID__                                                     /* recent NDKs refuse ALooper_pollAll */
#include <android/looper.h>
#define ALooper_pollAll ALooper_pollOnce
#endif
#ifndef LUNA_UI_SHARED_CLIENT
#define LUNA_UI_IMPLEMENTATION
#endif
#include "luna-ui.h"
#include "bd.h"
#include <stdarg.h>
#include <time.h>
#undef T

#define T(ja, en) (ed->lang ? (en) : (ja))
enum { D_NONE, D_MOVE, D_RESIZE, D_ROTATE, D_MARQUEE, D_CREATE, D_TEXT, D_PAN, D_GUIDE, D_PEN, D_POINT, D_CONTENT, D_CELLS };
enum { H_NONE, H_NW, H_N, H_NE, H_E, H_SE, H_S, H_SW, H_W, H_ROT, H_IN, H_OUT };
static const double hx[9] = {0, 0, .5, 1, 1, 1, .5, 0, 0}, hy[9] = {0, 0, 0, 0, .5, 1, 1, 1, .5};

/* ════════ part 1: editor ════════ */
void bd_ed_touch(BdEd *ed) {
  ed->rev++;
}
void bd_ed_status(BdEd *ed, int bad, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(ed->status, sizeof ed->status, fmt, ap);
  va_end(ap);
  ed->status_bad = bad;
  ed->status_time = ed->now;
  ed->rev++;
}
static void drop_undo(BdEd *ed, int from) {
  while (ed->nundo > from) bd_doc_free(ed->undo[--ed->nundo].d);
}
static void refresh(BdEd *ed) {          /* after the document changed in any way */
  int w = 0;
  for (int i = 0; i < ed->nsel; i++) if (bd_item(ed->doc, ed->sel[i])) ed->sel[w++] = ed->sel[i];
  ed->nsel = w;
  BdItem *t = bd_item(ed->doc, ed->text_item);
  if (!t || t->content != BD_C_TEXT) ed->text_item = 0;
  else {
    BdStory *s = bd_story(ed->doc, t->story);
    ed->caret = BD_CLAMP(ed->caret, 0, s->n - 1);
    ed->anchor = BD_CLAMP(ed->anchor, 0, s->n - 1);
  }
  if (!ed->text_item || !bd_item(ed->doc, ed->cell_to)) ed->cell_to = 0;
  if (!bd_item(ed->doc, ed->pen_item)) ed->pen_item = 0;
  if (!bd_item(ed->doc, ed->thread_from)) ed->thread_from = 0;
  if (!bd_layer(ed->doc, ed->cur_layer)) ed->cur_layer = ed->doc->layer[ed->doc->nlayer - 1].id;
  if (ed->parent_edit && !bd_parent(ed->doc, ed->parent_edit)) ed->parent_edit = 0;
  bd_tables_update(ed->comp, ed->doc);
  bd_proof(ed->doc);
  bd_ed_layout(ed);
  ed->rev++;
}
void bd_ed_begin(BdEd *ed) {
  bd_doc_free(ed->dsnap);
  ed->dsnap = bd_doc_clone(ed->doc);
}
void bd_ed_rollback(BdEd *ed) {
  if (!ed->dsnap) return;
  bd_doc_free(ed->doc);
  ed->doc = ed->dsnap;
  ed->dsnap = NULL;
  refresh(ed);
}
void bd_ed_commit(BdEd *ed, const char *label, const char *merge) {
  if (!ed->dsnap) return;
  if (merge && ed->npos && ed->npos == ed->nundo && !strcmp(ed->merge, merge) && ed->now - ed->merge_time < 1.5) bd_doc_free(ed->dsnap);
  else {
    drop_undo(ed, ed->npos);
    size_t total = 0;
    int keep = ed->nundo;
    while (keep > 0 && ed->nundo - keep < 199) {
      total += bd_doc_size(ed->undo[keep - 1].d);
      if (total > (size_t)128 << 20) break;
      keep--;
    }
    for (int i = 0; i < keep; i++) bd_doc_free(ed->undo[i].d);
    memmove(ed->undo, ed->undo + keep, (size_t)(ed->nundo - keep) * sizeof ed->undo[0]);
    ed->nundo -= keep;
    ed->undo[ed->nundo].d = ed->dsnap;
    bd_copy(ed->undo[ed->nundo].label, sizeof ed->undo[0].label, label);
    ed->npos = ++ed->nundo;
  }
  ed->dsnap = NULL;
  bd_copy(ed->merge, sizeof ed->merge, merge ? merge : "");
  ed->merge_time = ed->now;
  ed->dirty = 1;
  refresh(ed);
}
static int history(BdEd *ed, int dir) {
  if (dir < 0 ? !ed->npos : ed->npos == ed->nundo) return 0;
  int i = dir < 0 ? --ed->npos : ed->npos++;
  BdDoc *t = ed->undo[i].d;
  ed->undo[i].d = ed->doc;
  ed->doc = t;
  ed->dirty = 1;
  ed->merge[0] = 0;
  ed->point = -1;
  ed->pen_item = 0;
  refresh(ed);
  bd_ed_status(ed, 0, "%s: %s", dir < 0 ? T("取り消し", "Undo") : T("やり直し", "Redo"), ed->undo[i].label);
  return 1;
}

int bd_ed_selected(const BdEd *ed, int id) {
  for (int i = 0; i < ed->nsel; i++) if (ed->sel[i] == id) return 1;
  return 0;
}
static void sel_put(BdEd *ed, int id) {
  if (bd_ed_selected(ed, id)) return;
  BD_NEED(ed->sel, ed->csel, ed->nsel + 1);
  ed->sel[ed->nsel++] = id;
}
static void sel_drop(BdEd *ed, int id) {
  int w = 0;
  for (int i = 0; i < ed->nsel; i++) if (ed->sel[i] != id) ed->sel[w++] = ed->sel[i];
  ed->nsel = w;
}
void bd_ed_select(BdEd *ed, int id, int add) {
  BdItem *cell = bd_item(ed->doc, id);
  int was = bd_ed_selected(ed, cell && cell->table ? cell->table : id);
  if (!add) ed->nsel = 0;
  ed->point = -1;
  ed->rev++;
  BdItem *it = bd_item(ed->doc, id);
  if (it && it->table) it = bd_item(ed->doc, id = it->table);
  if (!it) return;
  int g = ed->tool == BD_T_DIRECT ? 0 : bd_group_root(ed->doc, it->group);
  for (int i = 0; i < ed->doc->nitem; i++) {
    BdItem *o = &ed->doc->item[i];
    if (o->id != id && !(g && bd_group_root(ed->doc, o->group) == g)) continue;
    if (add && was) sel_drop(ed, o->id);
    else sel_put(ed, o->id);
  }
  ed->cur_layer = it->layer;
}
BdStory *bd_ed_story(const BdEd *ed) {
  BdItem *t = bd_item(ed->doc, ed->text_item);
  return t ? bd_story(ed->doc, t->story) : NULL;
}
void bd_ed_text_range(const BdEd *ed, int *a, int *b) {
  *a = BD_MIN(ed->caret, ed->anchor);
  *b = BD_MAX(ed->caret, ed->anchor);
}
void bd_ed_begin_text(BdEd *ed, int item, int caret) {
  BdItem *it = bd_item(ed->doc, item);
  if (!it || it->content != BD_C_TEXT) return;
  ed->nsel = 0;
  sel_put(ed, it->table ? it->table : item);
  ed->cell_to = 0;
  ed->text_item = item;
  ed->caret = ed->anchor = caret;
  ed->typing_ca = -1;
  ed->goal = -1;
  ed->tool = BD_T_TEXT;
  ed->rev++;
  refresh(ed);
}
void bd_ed_end_text(BdEd *ed) {
  ed->text_item = ed->cell_to = 0;
  ed->preedit[0] = 0;
  ed->typing_ca = -1;
  ed->rev++;
}

/* ── arguments: key=value, values may be quoted ── */
int bd_arg(const BdArgs *a, const char *key, char *out, size_t cap) {
  const char *s = a->s;
  size_t kl = strlen(key);
  if (cap) out[0] = 0;
  while (*s) {
    while (*s == ' ') s++;
    const char *k = s;
    while (*s && *s != '=' && *s != ' ') s++;
    int hit = (size_t)(s - k) == kl && !memcmp(k, key, kl);
    if (*s != '=') {
      if (hit && kl) {
        bd_copy(out, cap, "1");
        return 1;
      }
      continue;
    }
    s++;
    BdBuf v = {0};
    if (*s == '"') {
      for (s++; *s && *s != '"'; s++) {
        char c = *s;
        if (c == '\\' && s[1]) {
          c = *++s;
          if (c == 'n') c = '\n';
          if (c == 't') c = '\t';
        }
        if (hit) bd_buf_put(&v, &c, 1);
      }
      if (*s) s++;
    } else for (; *s && *s != ' '; s++) if (hit) bd_buf_put(&v, s, 1);
    if (hit) {
      bd_copy(out, cap, v.s ? v.s : "");
      bd_buf_free(&v);
      return 1;
    }
  }
  return 0;
}
double bd_arg_num(const BdArgs *a, const char *key, double def) {
  char t[64];
  double v;
  const char *e;
  if (!bd_arg(a, key, t, sizeof t)) return def;
  v = bd_strtod(t, &e);
  if (e != t && !*e) return v;
  return bd_unit_parse(t, BD_U_PT, &v) ? v : def;
}
int bd_arg_int(const BdArgs *a, const char *key, int def) {
  return (int)lround(bd_arg_num(a, key, def));
}

/* ── text attributes ── */
void bd_ed_text_attrs(const BdEd *ed, BdCAttr *ca, BdPAttr *pa) {
  BdStory *s = bd_ed_story(ed);
  int at = 0;
  if (s) {
    int a, b;
    bd_ed_text_range(ed, &a, &b);
    at = a == b && a > bd_para_start(s, a) ? a - 1 : a;
  }
  else for (int i = 0; i < ed->nsel && !s; i++) {
      BdItem *it = bd_item(ed->doc, ed->sel[i]);
      if (it && it->content == BD_C_TABLE) it = bd_cell(ed->doc, it->id, 0, 0);
      if (it && it->content == BD_C_TEXT) s = bd_story(ed->doc, it->story);
    }
  if (!s) {
    BdPAttr p;
    memset(&p, 0, sizeof p);
    *ca = ed->def_ca;
    *pa = p;
    bd_pattr_resolve(ed->doc, -1, pa);
    return;
  }
  int p = s->c[bd_para_end(s, at)].pa;
  bd_cattr_resolve(ed->doc, ed->typing_ca >= 0 && ed->text_item ? ed->typing_ca : s->c[at].ca, p, ca);
  bd_pattr_resolve(ed->doc, p, pa);
}
#define CA_RUBY (1u << 12)
#define CA_STYLE 0x2fffu            /* what a style takes from the text: all but ruby */
typedef struct {
  const BdField *f;
  int idx, para;
  double v;
  char s[64];
  int style;
} Set;
static int set_ca(BdDoc *d, int ca, const Set *q, int n) {
  BdCAttr a = d->ca[ca];
  for (int i = 0; i < n; i++) {
    if (q[i].para) continue;
    if (q[i].f) {
      bd_field_set(q[i].f, &a, q[i].v, q[i].s);
      a.mask |= 1u << q[i].idx;
    }
    else {
      a.style = q[i].style;
      a.mask = 0;
    }
  }
  return bd_ca_intern(d, &a);
}
static int set_pa(BdDoc *d, int pa, const Set *q, int n) {
  BdPAttr a = d->pa[pa];
  for (int i = 0; i < n; i++) {
    if (!q[i].para) continue;
    if (q[i].f) {
      bd_field_set(q[i].f, &a, q[i].v, q[i].s);
      a.mask |= 1u << q[i].idx;
    }
    else {
      a.style = q[i].style;
      a.mask = 0;
    }
  }
  return bd_pa_intern(d, &a);
}
static void set_range(BdEd *ed, BdStory *s, int a, int b, const Set *q, int n) {
  int nc = 0, np = 0, from = -1, to = -1;
  for (int i = 0; i < n; i++) if (q[i].para) np++;
    else nc++;
  if (nc) for (int i = a; i < b; i++) {
      if (s->c[i].ca != from) {
        from = s->c[i].ca;
        to = set_ca(ed->doc, from, q, n);
      }
      s->c[i].ca = to;
    }
  from = to = -1;
  if (np) for (int i = bd_para_start(s, a), e = bd_para_end(s, BD_MAX(b - 1, a)); i <= e; i++) {
      if (s->c[i].pa != from) {
        from = s->c[i].pa;
        to = set_pa(ed->doc, from, q, n);
      }
      s->c[i].pa = to;
    }
  s->rev++;
}
static int apply_text(BdEd *ed, const Set *q, int n) {
  BdStory *s = bd_ed_story(ed);
  if (!n) return 0;
  if (ed->cell_to) {
    const BdItem *a = bd_item(ed->doc, ed->text_item), *b = bd_item(ed->doc, ed->cell_to);
    int r0 = BD_MIN(a->row, b->row), c0 = BD_MIN(a->col, b->col), r1 = BD_MAX(a->row + a->rspan, b->row + b->rspan), c1 = BD_MAX(a->col + a->cspan, b->col + b->cspan);
    for (int i = 0; i < ed->doc->nitem; i++) {
      const BdItem *c = &ed->doc->item[i];
      if (c->table != a->table || c->row >= r1 || c->row + c->rspan <= r0 || c->col >= c1 || c->col + c->cspan <= c0) continue;
      s = bd_story(ed->doc, c->story);
      set_range(ed, s, 0, s->n, q, n);
    }
    return 1;
  }
  if (s) {
    int a, b;
    bd_ed_text_range(ed, &a, &b);
    if (a == b) {
      int cur = ed->typing_ca >= 0 ? ed->typing_ca : s->c[a > bd_para_start(s, a) ? a - 1 : a].ca;
      ed->typing_ca = set_ca(ed->doc, cur, q, n);
      if (bd_para_start(s, a) == bd_para_end(s, a)) s->c[a].ca = ed->typing_ca;
    }
    set_range(ed, s, a, b, q, n);
    return 1;
  }
  int any = 0;
  for (int i = 0; i < ed->nsel; i++) {
    BdItem *it = bd_item(ed->doc, ed->sel[i]);
    if (it && it->content == BD_C_TABLE) {
      for (int k = 0; k < ed->doc->nitem; k++) if (ed->doc->item[k].table == it->id) {
          s = bd_story(ed->doc, ed->doc->item[k].story);
          set_range(ed, s, 0, s->n, q, n);
        }
      any = 1;
    }
    if (!it || it->content != BD_C_TEXT) continue;
    int dup = 0;
    for (int k = 0; k < i; k++) {
      BdItem *o = bd_item(ed->doc, ed->sel[k]);
      if (o && o->content == BD_C_TEXT && o->story == it->story) dup = 1;
    }
    if (!dup) {
      s = bd_story(ed->doc, it->story);
      set_range(ed, s, 0, s->n, q, n);
    }
    any = 1;
  }
  if (any) return 1;
  for (int i = 0; i < n; i++) if (!q[i].para && q[i].f) {
      bd_field_set(q[i].f, &ed->def_ca, q[i].v, q[i].s);
      ed->def_ca.mask |= 1u << q[i].idx;
    }
  ed->rev++;
  return 0;
}
static int c_text_set(BdEd *ed, const BdArgs *a) {
  Set q[24];
  int n = 0;
  char t[128];
  for (int p = 0; p < 2; p++) {
    const BdField *f = p ? bd_pattr_fields : bd_cattr_fields;
    for (int i = 0; f[i].name && n < 24; i++) if (strcmp(f[i].name, "ruby") && bd_arg(a, f[i].name, t, sizeof t)) {
        Set *s = &q[n++];
        memset(s, 0, sizeof *s);
        s->f = &f[i];
        s->idx = i;
        s->para = p;
        bd_copy(s->s, sizeof s->s, t);
        s->v = bd_arg_num(a, f[i].name, 0);
        if (!strcmp(f[i].name, "size")) s->v = BD_CLAMP(s->v, 1, 1296);
        if (!strcmp(f[i].name, "dropcap")) s->v = BD_CLAMP(s->v, 0, 12);
        if (f[i].type == BD_F_SWATCH && s->v != 0 && !bd_swatch(ed->doc, (int)s->v)) return 0;
      }
  }
  return apply_text(ed, q, n);
}
static int c_text_toggle(BdEd *ed, const BdArgs *a) {
  char k[24], t[48];
  BdCAttr ca;
  BdPAttr pa;
  int i;
  bd_arg(a, "k", k, sizeof k);
  bd_ed_text_attrs(ed, &ca, &pa);
  const BdField *f = bd_field_find(bd_cattr_fields, k, &i);
  const void *o = &ca;
  if (!f) {
    f = bd_field_find(bd_pattr_fields, k, &i);
    o = &pa;
  }
  if (!f || f->type != BD_F_INT) return 0;
  snprintf(t, sizeof t, "%s=%d", k, !(int)bd_field_num(f, o));
  BdArgs b = {t};
  return c_text_set(ed, &b);
}
static int c_bold(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdArgs b = {"k=bold"};
  return c_text_toggle(ed, &b);
}
static int c_italic(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdArgs b = {"k=italic"};
  return c_text_toggle(ed, &b);
}
static int c_underline(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdArgs b = {"k=underline"};
  return c_text_toggle(ed, &b);
}
static int c_text_size(BdEd *ed, const BdArgs *a) {
  BdCAttr ca;
  BdPAttr pa;
  char t[48];
  bd_ed_text_attrs(ed, &ca, &pa);
  snprintf(t, sizeof t, "size=%d", (int)BD_MAX(lround(ca.size) + bd_arg_int(a, "by", 1), 1));
  BdArgs b = {t};
  return c_text_set(ed, &b);
}
static int c_size_up(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdArgs b = {"by=2"};
  return c_text_size(ed, &b);
}
static int c_size_down(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdArgs b = {"by=-2"};
  return c_text_size(ed, &b);
}

static int type_ca(const BdEd *ed, const BdStory *s, int at) {
  if (ed->typing_ca >= 0) return ed->typing_ca;
  int ca = s->c[at > bd_para_start(s, at) ? at - 1 : at].ca;
  if (!(ed->doc->ca[ca].mask & CA_RUBY) || (at > 0 && s->c[at].ca == ca && s->c[at - 1].ca == ca)) return ca;
  BdCAttr k = ed->doc->ca[ca];                       /* typing beside a reading does not extend it */
  k.mask &= ~CA_RUBY;
  return bd_ca_intern(ed->doc, &k);
}
/* The characters the ruby command acts on: the selection, or the run with a reading around the caret. */
static int ruby_range(const BdEd *ed, int *a, int *b) {
  BdStory *s = bd_ed_story(ed);
  if (!s) return 0;
  bd_ed_text_range(ed, a, b);
  if (*a == *b) {
    int i = *a > 0 && (*a >= s->n || !(ed->doc->ca[s->c[*a].ca].mask & CA_RUBY)) ? *a - 1 : *a, ca = s->c[i].ca;
    if (!(ed->doc->ca[ca].mask & CA_RUBY)) return 0;
    for (*a = i; *a > 0 && s->c[*a - 1].ca == ca && s->c[*a - 1].cp != '\n'; --*a) {}
    for (*b = i; *b < s->n && s->c[*b].ca == ca && s->c[*b].cp != '\n'; ++*b) {}
  }
  while (*b > *a && s->c[*b - 1].cp == '\n') --*b;
  for (int i = *a; i < *b; i++) if (s->c[i].cp == '\n') return 0;
  return *b > *a;
}
static int c_ruby(BdEd *ed, const BdArgs *a) {
  int x, y, i;
  char t[128];
  if (!ruby_range(ed, &x, &y)) {
    bd_ed_status(ed, 1, "%s", T("ルビを振る文字を 1 段落の中で選択してください", "Select the characters for the ruby inside one paragraph"));
    return 0;
  }
  if (!bd_arg(a, "s", t, sizeof t)) {
    if (ed->ui) ed->ui(ed, "text.ruby");
    return 0;
  }
  BdStory *s = bd_ed_story(ed);
  char *w = t;                                         /* one space between the parts */
  for (const char *q = t; *q;) {
    int full = !strncmp(q, "\xE3\x80\x80", 3), sp = full || *q == ' ';
    if (sp) {
      if (w > t && w[-1] != ' ') *w++ = ' ';
      q += full ? 3 : 1;
    } else *w++ = *q++;
  }
  while (w > t && w[-1] == ' ') w--;
  *w = 0;
  const BdField *f = bd_field_find(bd_cattr_fields, "ruby", &i);
  for (int k = x; k < y; k++) {
    BdCAttr c = ed->doc->ca[s->c[k].ca];
    if (*t) {
      bd_field_set(f, &c, 0, t);
      c.mask |= CA_RUBY;
    } else c.mask &= ~CA_RUBY;
    s->c[k].ca = bd_ca_intern(ed->doc, &c);
  }
  s->rev++;
  return 1;
}
static int insert_text(BdEd *ed, const char *u) {
  BdStory *s = bd_ed_story(ed);
  int a, b, n;
  if (!s) return 0;
  bd_ed_text_range(ed, &a, &b);
  int ca = a == b ? type_ca(ed, s, a) : s->c[a].ca, pa = s->c[bd_para_end(s, a)].pa;
  int last = s->c[bd_para_end(s, b)].pa;
  bd_story_delete(s, a, b - a);
  bd_story_insert_utf8(s, a, u, ca, pa, &n);
  if (a != b) for (int i = bd_para_start(s, a + n), e = bd_para_end(s, a + n); i <= e; i++) s->c[i].pa = memchr(u, '\n', strlen(u)) ? last : pa;
  ed->caret = ed->anchor = a + n;
  ed->goal = -1;
  return n > 0 || a != b;
}
void bd_ed_insert_text(BdEd *ed, const char *u) {
  if (!bd_ed_story(ed)) return;
  if (ed->cell_to) bd_cmd(ed, "edit.delete", "");
  ed->cell_to = 0;
  bd_ed_begin(ed);
  if (insert_text(ed, u)) bd_ed_commit(ed, T("入力", "Typing"), strchr(u, '\n') ? NULL : "type");
  else bd_ed_rollback(ed);
  ed->typing_ca = -1;
}
static int c_text_insert(BdEd *ed, const BdArgs *a) {
  BdBuf t = {0};
  BD_NEED(t.s, t.cap, (int)strlen(a->s) + 8);
  bd_arg(a, "s", t.s, (size_t)t.cap);
  int r = insert_text(ed, t.s);
  free(t.s);
  return r;
}
static int insert_cp(BdEd *ed, uint32_t cp) {
  char t[8] = {0};
  bd_utf8_encode(cp, t);
  return insert_text(ed, t);
}
static int c_pagenum(BdEd *ed, const BdArgs *a) {
  (void)a;
  return insert_cp(ed, BD_CH_PAGENUM);
}
static int c_colbreak(BdEd *ed, const BdArgs *a) {
  (void)a;
  return insert_cp(ed, BD_CH_COLBREAK);
}
static int c_framebreak(BdEd *ed, const BdArgs *a) {
  (void)a;
  return insert_cp(ed, BD_CH_FRAMEBREAK);
}
static int target_page(BdEd *ed);
static int c_place(BdEd *ed, const BdArgs *a);
static BdItem *sel_text(BdEd *ed) {
  BdItem *t = bd_item(ed->doc, ed->text_item);
  for (int i = 0; !t && i < ed->nsel; i++) {
    BdItem *o = bd_item(ed->doc, ed->sel[i]);
    if (o && o->content == BD_C_TABLE) o = bd_cell(ed->doc, o->id, 0, 0);
    if (o && o->content == BD_C_TEXT) t = o;
  }
  return t;
}
/* ── tables ── */
typedef struct {
  int t, r0, c0, r1, c1;
} Range;
/* The cells a command acts on: the marked range, the cell being typed in, or a selected table. */
static int cell_range(const BdEd *ed, Range *q) {
  const BdItem *a = bd_item(ed->doc, ed->text_item), *b = bd_item(ed->doc, ed->cell_to);
  memset(q, 0, sizeof *q);
  if (ed->text_item) {
    if (!a || !a->table) return 0;
    if (!b || b->table != a->table) b = a;
    *q = (Range) {
      a->table, BD_MIN(a->row, b->row), BD_MIN(a->col, b->col), BD_MAX(a->row + a->rspan, b->row + b->rspan) - 1, BD_MAX(a->col + a->cspan, b->col + b->cspan) - 1
    };
    return 1;
  }
  for (int i = 0; i < ed->nsel; i++) {
    a = bd_item(ed->doc, ed->sel[i]);
    if (!a || a->content != BD_C_TABLE) continue;
    *q = (Range) {
      a->id, 0, 0, a->nrow - 1, a->ncol - 1
    };
    return 1;
  }
  return 0;
}
static int in_range(const Range *q, const BdItem *c) {
  return c->table == q->t && c->row <= q->r1 && c->row + c->rspan > q->r0 && c->col <= q->c1 && c->col + c->cspan > q->c0;
}
#define CELLS(q, c) for (int i_ = 0; i_ < ed->doc->nitem; i_++) for (BdItem *c = in_range(q, &ed->doc->item[i_]) ? &ed->doc->item[i_] : NULL; c; c = NULL)
static int c_vertical(BdEd *ed, const BdArgs *a) {
  BdItem *t = sel_text(ed);
  if (!t) return 0;
  BdStory *s = bd_story(ed->doc, t->story);
  int v = s->vertical = bd_arg_int(a, "on", !s->vertical) != 0;
  Range q;
  if (cell_range(ed, &q)) CELLS(&q, c) bd_story(ed->doc, c->story)->vertical = v;
  return 1;
}
static int c_placeholder(BdEd *ed, const BdArgs *a) {
  static const char *const ja[] = {"春の庭に朝の光が差し込み、石畳のうえに枝の影がゆっくりと伸びていく。", "窓をあけると、遠くの港から低い汽笛がひとつ聞こえた。", "紙と文字のあいだには、いつも少しだけ風の通る道がある。", "机の上の地図をたたみ、わたしたちは坂道をのぼりはじめた。", "雨あがりの町は、磨いたばかりの食器のように明るい。"};
  static const char *const en[] = {"Morning light crosses the courtyard and draws long shadows on the stone. ", "Somewhere beyond the harbour a low horn answers another. ", "Between paper and letters there is always a narrow path for the wind. ", "We folded the map, left it on the table and began to climb the hill. ", "After the rain the town shone like a freshly polished cup. "};
  (void)a;
  BdItem *t = sel_text(ed);
  if (!t) return 0;
  BdStory *s = bd_story(ed->doc, t->story);
  BdCAttr ca;
  bd_cattr_resolve(ed->doc, s->c[s->n - 1].ca, s->c[s->n - 1].pa, &ca);
  int jp = !ed->lang || strstr(ca.family, "JP") || s->vertical, k = 0;
  for (int i = 0; i < 400; i++) {
    const BdLayout *l = bd_compose(ed->comp, ed->doc, s->id, 0);
    if (l->overset >= 0) {
      int cut = l->overset;
      while (cut > 0 && s->c[cut - 1].cp == ' ') cut--;
      if (i) bd_story_delete(s, cut, s->n);
      break;
    }
    BdBuf b = {0};
    for (int q = 0; q < 6; q++, k++) {
      bd_buf_str(&b, (jp ? ja : en)[(k * 3 + k / 5) % 5]);
      if (k % 9 == 8) bd_buf_str(&b, "\n");
    }
    bd_story_insert_utf8(s, s->n - 1, b.s, s->c[s->n - 1].ca, s->c[s->n - 1].pa, NULL);
    bd_buf_free(&b);
  }
  return 1;
}
static int c_unthread(BdEd *ed, const BdArgs *a) {        /* cuts the link that leaves the frame */
  (void)a;
  BdItem *t = sel_text(ed);
  if (!t || !t->next) return 0;
  const BdLayout *l = bd_compose(ed->comp, ed->doc, t->story, 0);
  int id = t->id, next = t->next, cut = -1;
  BdStory *s = bd_story(ed->doc, t->story);
  for (int i = 0; i < l->nl; i++) if (l->l[i].frame == id) cut = l->l[i].end;
  if (cut < 0) cut = 0;
  BdStory *n = bd_story_add(ed->doc);
  int nid = n->id;
  s = bd_story(ed->doc, bd_item(ed->doc, id)->story);
  n->vertical = s->vertical;
  if (cut < s->n - 1) {
    bd_story_insert(n, 0, s->c + cut, s->n - cut);
    bd_story_delete(n, n->n - 1, 1);
    n->n--;
    bd_story_delete(s, cut, s->n - 1 - cut);
  }
  bd_item(ed->doc, id)->next = 0;
  bd_item(ed->doc, next)->prev = 0;
  for (BdItem *p = bd_item(ed->doc, next); p; p = bd_item(ed->doc, p->next)) p->story = nid;
  return 1;
}
static int thread(BdEd *ed, int from, int to) {
  BdDoc *d = ed->doc;
  BdItem *a = bd_item(d, from), *b = bd_item(d, to);
  if (!a || !b || a == b || a->table || b->table || a->content != BD_C_TEXT || a->next || b->prev || (b->content != BD_C_TEXT && b->content != BD_C_NONE) || (b->content == BD_C_TEXT && b->story == a->story)) return 0;
  if (b->content == BD_C_TEXT) {
    int old = b->story;
    BdStory *o = bd_story(d, old), *s = bd_story(d, a->story);
    if (o->n > 1) bd_story_insert(s, s->n, o->c, o->n);
    for (BdItem *p = b; p; p = bd_item(d, p->next)) p->story = a->story;
    for (int k = 0; k < d->nstory; k++) if (d->story[k].id == old) {
        free(d->story[k].c);
        memmove(d->story + k, d->story + k + 1, (size_t)(d->nstory - k - 1) * sizeof *d->story);
        memset(&d->story[--d->nstory], 0, sizeof *d->story);
        break;
      }
  }
  b->content = BD_C_TEXT;
  b->story = a->story;
  a->next = to;
  b->prev = from;
  return 1;
}
static int c_thread(BdEd *ed, const BdArgs *a) {
  return thread(ed, bd_arg_int(a, "from", 0), bd_arg_int(a, "to", 0));
}

/* ── table commands ── */
static void enter_cell(BdEd *ed, int id, int all) {
  BdItem *c = bd_item(ed->doc, id);
  if (!c) return;
  int n = bd_story(ed->doc, c->story)->n - 1;
  bd_ed_begin_text(ed, id, n);
  if (all) ed->anchor = 0;
}
static int c_table_add(BdEd *ed, const BdArgs *a) {
  if (!*a->s && ed->ui) {
    ed->ui(ed, "table.add");
    return 0;
  }
  BdRect m;
  int pg = target_page(ed), n = bd_arg_int(a, "page", 0), rows = BD_CLAMP(bd_arg_int(a, "rows", 4), 1, BD_ROWS_MAX), cols = BD_CLAMP(bd_arg_int(a, "cols", 3), 1, BD_COLS_MAX);
  if (n > 0 && n <= ed->doc->npage) pg = ed->doc->page[n - 1].id;
  bd_page_margins(ed->doc, pg, &m);
  double w = bd_arg_num(a, "w", m.w), h = bd_arg_num(a, "h", BD_MIN(rows * 22, m.h));
  bd_ed_end_text(ed);
  int id = bd_table_add(ed->doc, pg, ed->cur_layer, bd_arg_num(a, "x", m.x + (m.w - w) / 2), bd_arg_num(a, "y", m.y), w, h, rows, cols);
  BdItem *t = bd_item(ed->doc, id);
  t->head = BD_CLAMP(bd_arg_int(a, "head", 0), 0, rows);
  if (t->head) {
    t->headfill = BD_SW_BLACK;
    t->headtint = 0.12f;
  }
  int ca = bd_ca_intern(ed->doc, &ed->def_ca);
  for (int i = 0; i < ed->doc->nitem; i++) if (ed->doc->item[i].table == id) bd_story(ed->doc, ed->doc->item[i].story)->c[0].ca = ca;
  ed->nsel = 0;
  sel_put(ed, id);
  bd_tables_update(ed->comp, ed->doc);
  enter_cell(ed, bd_cell(ed->doc, id, 0, 0)->id, 0);
  return 1;
}
static int c_table_insert(BdEd *ed, const BdArgs *a) {      /* k=row|col  after=0|1  n= */
  Range q;
  char k[8];
  bd_arg(a, "k", k, sizeof k);
  if (!cell_range(ed, &q)) return 0;
  int rows = k[0] != 'c', after = bd_arg_int(a, "after", 1), at = rows ? after ? q.r1 + 1 : q.r0 : after ? q.c1 + 1 : q.c0;
  return bd_table_insert(ed->doc, q.t, rows, bd_arg_int(a, "at", at), BD_CLAMP(bd_arg_int(a, "n", 1), 1, BD_ROWS_MAX));
}
static int c_table_delete(BdEd *ed, const BdArgs *a) {
  Range q;
  char k[8];
  bd_arg(a, "k", k, sizeof k);
  if (!cell_range(ed, &q) || (!ed->text_item && !strstr(a->s, "at="))) return 0;
  int rows = k[0] != 'c', at = bd_arg_int(a, "at", rows ? q.r0 : q.c0), n = bd_arg_int(a, "n", rows ? q.r1 - q.r0 + 1 : q.c1 - q.c0 + 1), text = ed->text_item;
  if (!bd_table_delete(ed->doc, q.t, rows, at, n)) return 0;
  if (text && !bd_item(ed->doc, text)) {
    BdItem *t = bd_item(ed->doc, q.t), *c = bd_cell(ed->doc, q.t, BD_MIN(q.r0, t->nrow - 1), BD_MIN(q.c0, t->ncol - 1));
    if (c) enter_cell(ed, c->id, 0);
  }
  ed->cell_to = 0;
  return 1;
}
#define ROWCOL(fn, call, arg) static int fn(BdEd *ed, const BdArgs *a) { (void)a; BdArgs b = {arg}; return call(ed, &b); }
ROWCOL(c_row_above, c_table_insert, "k=row after=0") ROWCOL(c_row_below, c_table_insert, "k=row after=1")
ROWCOL(c_col_left, c_table_insert, "k=col after=0") ROWCOL(c_col_right, c_table_insert, "k=col after=1")
ROWCOL(c_row_delete, c_table_delete, "k=row") ROWCOL(c_col_delete, c_table_delete, "k=col")
static int c_table_merge(BdEd *ed, const BdArgs *a) {
  Range q;
  if (!cell_range(ed, &q)) return 0;
  int id = bd_table_merge(ed->doc, q.t, bd_arg_int(a, "r0", q.r0), bd_arg_int(a, "c0", q.c0), bd_arg_int(a, "r1", q.r1), bd_arg_int(a, "c1", q.c1));
  if (!id) return 0;
  if (ed->text_item) enter_cell(ed, id, 0);
  return 1;
}
static int c_table_split(BdEd *ed, const BdArgs *a) {
  Range q;
  int n = 0, ids[256], k = 0;
  (void)a;
  if (!cell_range(ed, &q)) return 0;
  CELLS(&q, c) if (k < 256) ids[k++] = c->id;
  for (int i = 0; i < k; i++) n += bd_table_split(ed->doc, ids[i]);
  return n > 0;
}
static int c_table_cell(BdEd *ed, const BdArgs *a) {         /* cell attributes for the range; rh, cw: row height, column width */
  static const char *const ok[] = {"fill", "fill_tint", "fill_angle", "valign", "in_t", "in_l", "in_b", "in_r", "stroke", "bt", "bl", "bb", "br"};
  Range q;
  char t[64];
  int n = 0;
  if (!cell_range(ed, &q)) return 0;
  for (size_t i = 0; i < sizeof ok / sizeof *ok; i++) {
    const BdField *f = bd_field_find(bd_item_fields, ok[i], NULL);
    if (!bd_arg(a, ok[i], t, sizeof t)) continue;
    double v = bd_arg_num(a, ok[i], 0);
    if (f->type == BD_F_SWATCH && v != 0 && !bd_swatch(ed->doc, (int)v)) continue;
    if (!strcmp(ok[i], "fill_tint")) v = BD_CLAMP(v, 0, 1);
    else if (ok[i][0] == 'b') v = BD_CLAMP(v, -1, 100);
    else if (ok[i][0] == 'i') v = BD_CLAMP(v, 0, 1000);
    CELLS(&q, c) n += bd_field_set(f, c, v, t);
  }
  BdItem *b = bd_item(ed->doc, q.t);
  float *tw = b->tw;
  double rh = bd_arg_num(a, "rh", 0), cw = bd_arg_num(a, "cw", 0);
  if (rh > 0) for (int i = q.r0; i <= q.r1; i++, n++) tw[b->ncol + i] = (float)BD_CLAMP(rh, 2, 5000);
  if (cw > 0) {
    b->w = 0;
    for (int i = q.c0; i <= q.c1; i++, n++) tw[i] = (float)BD_CLAMP(cw, 4, 5000);
    for (int i = 0; i < b->ncol; i++) b->w += tw[i];
  }
  return n > 0;
}
/* side=top|left|bottom|right|all  w= width; without it the line is switched off and on. */
static int c_table_border(BdEd *ed, const BdArgs *a) {
  Range q;
  char s[8];
  bd_arg(a, "side", s, sizeof s);
  if (!cell_range(ed, &q)) return 0;
  const BdItem *f = bd_cell(ed->doc, q.t, q.r0, q.c0);
  float cur = s[0] == 't' || s[0] == 'a' ? f->bt : s[0] == 'l' ? f->bl : s[0] == 'b' ? bd_cell(ed->doc, q.t, q.r1, q.c0)->bb : bd_cell(ed->doc, q.t, q.r0, q.c1)->br;
  float v = (float)BD_CLAMP(bd_arg_num(a, "w", cur == 0 ? -1 : 0), -1, 100);
  for (int i = 0; i < ed->doc->nitem; i++) {
    BdItem *c = &ed->doc->item[i];
    if (c->table != q.t) continue;
    int r = c->row, k = c->col, re = r + c->rspan - 1, ke = k + c->cspan - 1, inr = r <= q.r1 && re >= q.r0, inc = k <= q.c1 && ke >= q.c0, in = inr && inc, all = s[0] == 'a';
    /* the neighbour's side of the same line is set as well */
    if (all ? in || (inc && r == q.r1 + 1) : s[0] == 't' ? in && r <= q.r0 : s[0] == 'b' && inc && r == q.r1 + 1) c->bt = v;
    if (all ? in || (inc && re == q.r0 - 1) : s[0] == 'b' ? in && re >= q.r1 : s[0] == 't' && inc && re == q.r0 - 1) c->bb = v;
    if (all ? in || (inr && k == q.c1 + 1) : s[0] == 'l' ? in && k <= q.c0 : s[0] == 'r' && inr && k == q.c1 + 1) c->bl = v;
    if (all ? in || (inr && ke == q.c0 - 1) : s[0] == 'r' ? in && ke >= q.c1 : s[0] == 'l' && inr && ke == q.c0 - 1) c->br = v;
  }
  return 1;
}
static int c_table_even(BdEd *ed, const BdArgs *a) {         /* k=row|col: equal sizes in the range */
  Range q;
  char k[8];
  double s = 0;
  if (!cell_range(ed, &q)) return 0;
  BdItem *t = bd_item(ed->doc, q.t);
  bd_arg(a, "k", k, sizeof k);
  if (k[0] == 'c') {
    for (int i = q.c0; i <= q.c1; i++) s += t->tw[i];
    for (int i = q.c0; i <= q.c1; i++) t->tw[i] = (float)(s / (q.c1 - q.c0 + 1));
  } else {
    float *h = t->tw + t->ncol;
    for (int i = q.r0; i <= q.r1; i++) s += h[t->nrow + i];
    for (int i = q.r0; i <= q.r1; i++) h[i] = (float)(s / (q.r1 - q.r0 + 1));
  }
  return 1;
}
ROWCOL(c_even_cols, c_table_even, "k=col") ROWCOL(c_even_rows, c_table_even, "k=row")
static int c_table_head(BdEd *ed, const BdArgs *a) {
  Range q;
  if (!cell_range(ed, &q)) return 0;
  BdItem *t = bd_item(ed->doc, q.t);
  int n = BD_CLAMP(bd_arg_int(a, "n", t->head ? 0 : 1), 0, t->nrow);
  if (n && !t->headfill) {
    t->headfill = BD_SW_BLACK;
    t->headtint = 0.12f;
  }
  t->head = n;
  return 1;
}
/* Cells of a tab- or comma-separated text, "quoted" ones may hold line ends; returns rows, *cols the widest. */
static int split_cells(const char *u, char ***out, int *cols) {
  int tabs = strchr(u, '\t') != NULL, n = 0, cap = 0, rows = 0, col = 0, wide = 0;
  char **v = NULL;
  int *at = NULL, na = 0, ca = 0;                                    /* row starts */
  char sep = tabs ? '\t' : ',';
  if (!strncmp(u, "\xEF\xBB\xBF", 3)) u += 3;
  while (*u) {
    BdBuf b = {0};
    if (!col) {
      BD_NEED(at, ca, na + 1);
      at[na++] = n;
    }
    if (*u == '"') {
      for (u++; *u && !(*u == '"' && u[1] != '"'); u++) {
        if (*u == '"') u++;
        bd_buf_put(&b, u, 1);
      }
      if (*u) u++;
    }
    while (*u && *u != sep && *u != '\n' && *u != '\r') bd_buf_put(&b, u++, 1);
    BD_NEED(v, cap, n + 1);
    v[n++] = b.s ? b.s : bd_strdup("");
    col++;
    wide = BD_MAX(wide, col);
    if (*u == sep) {
      u++;
      if (*u) continue;
    }
    if (*u == '\r') u++;
    if (*u == '\n') u++;
    rows++;
    col = 0;
  }
  char **g = bd_alloc((size_t)(rows * wide + 1) * sizeof *g);
  for (int r = 0; r < rows; r++) for (int i = at[r], e = r + 1 < rows ? at[r + 1] : n; i < e; i++) g[r * wide + i - at[r]] = v[i];
  free(v);
  free(at);
  *out = g;
  *cols = wide;
  return rows;
}
static void set_cell_text(BdEd *ed, BdItem *c, const char *u) {
  BdStory *s = bd_story(ed->doc, c->story);
  bd_story_delete(s, 0, s->n);
  bd_story_insert_utf8(s, 0, u, s->c[0].ca, s->c[0].pa, NULL);
}
static int paste_cells(BdEd *ed, const char *u) {             /* a block from a spreadsheet goes into the cells from the caret on */
  Range q;
  char **v;
  int cols, rows;
  if (!strchr(u, '\t') || !ed->text_item || !cell_range(ed, &q)) return 0;
  rows = split_cells(u, &v, &cols);
  BdItem *t = bd_item(ed->doc, q.t);
  if (q.r0 + rows > t->nrow) bd_table_insert(ed->doc, q.t, 1, t->nrow, q.r0 + rows - t->nrow);
  t = bd_item(ed->doc, q.t);
  if (q.c0 + cols > t->ncol) bd_table_insert(ed->doc, q.t, 0, t->ncol, q.c0 + cols - t->ncol);
  for (int i = 0; i < rows * cols; i++) {
    BdItem *c = bd_cell(ed->doc, q.t, q.r0 + i / cols, q.c0 + i % cols);
    if (c && v[i]) set_cell_text(ed, c, v[i]);
    free(v[i]);
  }
  free(v);
  ed->caret = ed->anchor = 0;
  ed->cell_to = 0;
  return 1;
}
static int place_cells(BdEd *ed, const char *u) {             /* a CSV or TSV file becomes a table */
  char **v, t[48];
  int cols, rows = split_cells(u, &v, &cols), r = 0;
  if (rows && cols <= BD_COLS_MAX && rows <= BD_ROWS_MAX && rows * cols <= BD_CELLS_MAX) {
    snprintf(t, sizeof t, "rows=%d cols=%d head=%d", rows, cols, rows > 1);
    BdArgs b = {t};
    c_table_add(ed, &b);
    int id = bd_item(ed->doc, ed->text_item)->table;
    for (int i = 0; i < rows * cols; i++) if (v[i]) set_cell_text(ed, bd_cell(ed->doc, id, i / cols, i % cols), v[i]);
    bd_ed_end_text(ed);
    ed->tool = BD_T_SELECT;
    r = 1;
  } else bd_ed_status(ed, 1, "%s", T("表にできない大きさです", "Too large for a table"));
  for (int i = 0; i < rows * cols; i++) free(v[i]);
  free(v);
  return r;
}
static int c_table_from_text(BdEd *ed, const BdArgs *a) {    /* paragraphs become rows, tabs (or commas) separate cells */
  BdItem *f = sel_text(ed);
  (void)a;
  if (!f || f->table || f->next || f->prev) {
    bd_ed_status(ed, 1, "%s", T("連結していないテキスト枠を選択してください", "Select a text frame that is not threaded"));
    return 0;
  }
  BdStory *s = bd_story(ed->doc, f->story);
  int rows = 0, cols = 1, tabs = 0;
  for (int i = 0; i < s->n; i++) tabs |= s->c[i].cp == '\t';
  uint32_t sep = tabs ? '\t' : ',';
  int n = s->n;
  while (n > 1 && s->c[n - 2].cp == '\n') n--;                       /* empty lines at the end */
  for (int i = 0, k = 1; i < n; i++) {
    if (s->c[i].cp == sep) k++, cols = BD_MAX(cols, k);
    if (s->c[i].cp == '\n') rows++, k = 1;
  }
  if (cols > BD_COLS_MAX || rows > BD_ROWS_MAX || rows * cols > BD_CELLS_MAX) return 0;
  BdItem k = *f;
  BdChar *t = bd_alloc((size_t)n * sizeof *t);
  memcpy(t, s->c, (size_t)n * sizeof *t);
  int vert = s->vertical, id = bd_table_add(ed->doc, k.page, k.layer, k.x, k.y, k.w, BD_MIN(k.h, rows * 14.0), rows, cols);
  bd_item(ed->doc, id)->rot = 0;
  for (int i = 0, st = 0, r = 0, c = 0; i < n; i++) {
    if (t[i].cp != sep && t[i].cp != '\n') continue;
    BdStory *o = bd_story(ed->doc, bd_cell(ed->doc, id, r, c)->story);
    int e = i;
    while (e < n - 1 && t[e].cp != '\n') e++;
    o->vertical = vert;
    o->c[0] = (BdChar) {
      '\n', t[i].ca, t[e].pa
    };
    bd_story_insert(o, 0, t + st, i - st);
    st = i + 1;
    c++;
    if (t[i].cp == '\n') r++, c = 0;
  }
  free(t);
  bd_ed_end_text(ed);
  bd_item_remove(ed->doc, k.id);
  ed->nsel = 0;
  sel_put(ed, id);
  return 1;
}
static int c_table_to_text(BdEd *ed, const BdArgs *a) {
  Range q;
  (void)a;
  if (!cell_range(ed, &q)) return 0;
  BdItem k = *bd_item(ed->doc, q.t);
  int st = bd_story_add(ed->doc)->id, id = bd_item_add(ed->doc, k.page, k.layer, BD_RECT, k.x, k.y, k.w, k.h)->id;
  BdItem *f = bd_item(ed->doc, id);
  BdStory *s = bd_story(ed->doc, st);
  f->content = BD_C_TEXT;
  f->story = st;
  s->n = 0;
  for (int r = 0; r < k.nrow; r++) for (int c = 0; c < k.ncol; c++) {
      BdItem *o = bd_cell(ed->doc, k.id, r, c);
      BdStory *w = bd_story(ed->doc, o->story);
      BdChar sep = w->c[w->n - 1];
      sep.cp = c + 1 < k.ncol ? '\t' : '\n';
      if (o->row == r && o->col == c) for (int i = 0; i < w->n - 1; i++) {
          BdChar z = w->c[i];
          if (z.cp == '\n') z.cp = BD_CH_LINE;
          bd_story_insert(s, s->n, &z, 1);
        }
      bd_story_insert(s, s->n, &sep, 1);
    }
  bd_ed_end_text(ed);
  bd_item_remove(ed->doc, k.id);
  ed->nsel = 0;
  sel_put(ed, id);
  return 1;
}

/* ── copying objects, also between documents ── */
static int map_swatch(BdDoc *d, const BdDoc *s, int id) {
  BdSwatch *w = bd_swatch(s, id), *o = bd_swatch(d, id);
  if (!w || s == d) return id;
  if (o && o->mode == w->mode && !memcmp(o->c, w->c, sizeof w->c) && !memcmp(o->stop, w->stop, sizeof w->stop)) return id;
  for (int i = 0; i < d->nswatch; i++) {
    o = &d->swatch[i];
    if (o->mode == w->mode && !strcmp(o->name, w->name) && !memcmp(o->c, w->c, sizeof w->c) && !memcmp(o->stop, w->stop, sizeof w->stop)) return o->id;
  }
  BdSwatch copy = *w;
  BdSwatch *n = bd_swatch_add(d, copy.name, copy.mode, NULL);
  copy.id = n->id;
  *n = copy;
  return copy.id;
}
static int map_ca(BdDoc *d, const BdDoc *s, BdCAttr a);
static int map_pstyle(BdDoc *d, const BdDoc *s, int id, int depth) {
  BdPStyle *p = bd_pstyle(s, id);
  if (!p || s == d || depth > 16) return p ? id : d->pstyle[0].id;
  for (int i = 0; i < d->npstyle; i++) if (!strcmp(d->pstyle[i].name, p->name)) return d->pstyle[i].id;
  int based = p->based ? map_pstyle(d, s, p->based, depth + 1) : 0;
  BdPStyle *n = bd_pstyle_add(d, p->name, based);
  int nid = n->id;
  n->pa = p->pa;
  n->ca = p->ca;
  int c = map_swatch(d, s, p->ca.color), r = map_swatch(d, s, p->pa.rule_color);
  n = bd_pstyle(d, nid);
  n->ca.color = c;
  n->pa.rule_color = r;
  return nid;
}
static int map_ca(BdDoc *d, const BdDoc *s, BdCAttr a) {
  a.color = map_swatch(d, s, a.color);
  BdCStyle *c = bd_cstyle(s, a.style);
  if (c && s != d) {
    int id = 0;
    for (int i = 0; i < d->ncstyle; i++) if (!strcmp(d->cstyle[i].name, c->name)) id = d->cstyle[i].id;
    if (!id) {
      BdCAttr v = c->ca;
      v.color = map_swatch(d, s, v.color);
      BD_NEED(d->cstyle, d->ccstyle, d->ncstyle + 1);
      BdCStyle *n = &d->cstyle[d->ncstyle++];
      *n = *c;
      n->ca = v;
      id = n->id = d->next_id++;
    }
    a.style = id;
  }
  return bd_ca_intern(d, &a);
}
static int map_pa(BdDoc *d, const BdDoc *s, BdPAttr a) {
  a.style = map_pstyle(d, s, a.style, 0);
  a.rule_color = map_swatch(d, s, a.rule_color);
  return bd_pa_intern(d, &a);
}
static void copy_chars(BdDoc *d, const BdDoc *s, BdChar *c, int n) {
  int ca = -1, pa = -1, na = 0, np = 0;
  if (s == d) return;
  for (int i = 0; i < n; i++) {
    if (c[i].ca != ca) {
      ca = c[i].ca;
      na = map_ca(d, s, s->ca[ca]);
    }
    if (c[i].pa != pa) {
      pa = c[i].pa;
      np = map_pa(d, s, s->pa[pa]);
    }
    c[i].ca = na;
    c[i].pa = np;
  }
}
/* Copies the items `ids` of `s` to page (0: keep) and selects the copies. */
static int import_items(BdEd *ed, const BdDoc *s, const int *ids, int n, int page, double dx, double dy) {
  BdDoc *d = ed->doc;
  int *all = bd_alloc((size_t)(s->nitem + n + 1) * sizeof(int)), na = 0;       /* tables bring their cells */
  for (int k = 0; k < n; k++) if (bd_item(s, ids[k]) && !bd_item(s, ids[k])->table) all[na++] = ids[k];
  for (int k = 0, e = na; k < e; k++) if (bd_item(s, all[k])->content == BD_C_TABLE) for (int q = 0; q < s->nitem; q++) if (s->item[q].table == all[k]) all[na++] = s->item[q].id;
  ids = all;
  n = na;
  int *map = bd_alloc((size_t)(n + 1) * sizeof(int)), made = 0;
  struct {
    int o, n;
  } *st = bd_alloc((size_t)(s->nstory + 1) * sizeof *st), gr[256];
  int ns = 0, ng = 0;
  ed->nsel = 0;
  for (int k = 0; k < s->nitem; k++) {                               /* in stacking order */
    int q = 0;
    while (q < n && ids[q] != s->item[k].id) q++;
    if (q == n) continue;
    BdItem c = s->item[k];
    int layer = bd_layer(d, c.layer) ? c.layer : ed->cur_layer;
    BdItem *it = bd_item_add(d, page ? page : c.page, layer, c.shape, 0, 0, 1, 1);
    int id = it->id;
    map[q] = id;
    c.id = id;
    c.layer = layer;
    c.page = it->page;
    c.x += dx;
    c.y += dy;
    c.next = c.prev = 0;
    if (c.npt) {
      BdAnchor *p = bd_alloc((size_t)c.npt * sizeof *p);
      memcpy(p, c.pt, (size_t)c.npt * sizeof *p);
      c.pt = p;
    }
    if (c.tw) {
      float *w = bd_alloc((size_t)(c.ncol + 2 * c.nrow) * sizeof *w);
      memcpy(w, c.tw, (size_t)(c.ncol + 2 * c.nrow) * sizeof *w);
      c.tw = w;
      c.tkey = 0;
    }
    c.hline = map_swatch(d, s, c.hline);
    c.vline = map_swatch(d, s, c.vline);
    c.headfill = map_swatch(d, s, c.headfill);
    c.alt = map_swatch(d, s, c.alt);
    c.fill = map_swatch(d, s, c.fill);
    c.stroke = map_swatch(d, s, c.stroke);
    c.sh_color = map_swatch(d, s, c.sh_color);
    if (c.content == BD_C_IMAGE && s != d) {
      BdImage *im = bd_image(s, c.image);
      c.image = im ? bd_image_add(d, im->name, im->blob->bytes, im->blob->len) : 0;
    }
    if (c.group) {
      int i = 0;
      while (i < ng && gr[i].o != c.group) i++;
      if (i == ng && ng < 256) {
        BD_NEED(d->group, d->cgroup, d->ngroup + 1);
        d->group[d->ngroup] = (BdGroup) {
          d->next_id++, 0
        };
        gr[ng].o = c.group;
        gr[ng++].n = d->group[d->ngroup++].id;
      }
      c.group = i < ng ? gr[i].n : 0;
    }
    if (c.content == BD_C_TEXT) {
      int i = 0;
      while (i < ns && st[i].o != c.story) i++;
      if (i == ns) {
        BdStory *o = bd_story(s, c.story);
        BdChar *t = bd_alloc((size_t)o->n * sizeof *t);
        int tn = o->n, v = o->vertical;
        memcpy(t, o->c, (size_t)tn * sizeof *t);
        copy_chars(d, s, t, tn);
        BdStory *w = bd_story_add(d);
        w->vertical = v;
        w->n = 0;
        bd_story_insert(w, 0, t, tn);
        st[ns].o = c.story;
        st[ns++].n = w->id;
        free(t);
      }
      c.story = st[i].n;
    }
    *bd_item(d, id) = c;
    made++;
    if (!c.table) sel_put(ed, id);
  }
  for (int q = 0; q < n; q++) {                                      /* threads inside the copied set */
    BdItem *o = bd_item(s, ids[q]);
    if (!o || o->content != BD_C_TEXT) continue;
    for (int guard = 0, nx = o->next; nx && guard++ < s->nitem;) {
      int r = 0;
      while (r < n && ids[r] != nx) r++;
      if (r < n) {
        bd_item(d, map[q])->next = map[r];
        bd_item(d, map[r])->prev = map[q];
        break;
      }
      nx = bd_item(s, nx)->next;
    }
  }
  for (int q = 0; q < n; q++) {
    BdItem *o = bd_item(s, ids[q]);
    if (!o->table) continue;
    int r = 0;
    while (r < n && ids[r] != o->table) r++;
    bd_item(d, map[q])->table = map[r];
  }
  free(st);
  free(all);
  free(map);
  return made;
}

static int text_copy(BdEd *ed) {
  BdStory *s = bd_ed_story(ed);
  int a, b;
  if (!s) return 0;
  bd_ed_text_range(ed, &a, &b);
  if (a == b) return 1;
  free(ed->clip_text);
  free(ed->clip_chars);
  bd_doc_free(ed->clip_chars_doc);
  bd_doc_free(ed->clip);
  ed->clip = NULL;
  ed->clip_text = bd_story_utf8(s, a, b);
  ed->nclip_chars = b - a;
  ed->clip_chars = bd_alloc((size_t)(b - a) * sizeof(BdChar));
  memcpy(ed->clip_chars, s->c + a, (size_t)(b - a) * sizeof(BdChar));
  ed->clip_chars_doc = bd_doc_clone(ed->doc);
  if (ed->set_clipboard) ed->set_clipboard(ed->clip_text);
  return 1;
}
static int *clip_ids;
static int nclip_ids;
static int c_copy(BdEd *ed, const BdArgs *a) {
  (void)a;
  if (text_copy(ed)) return 1;
  if (!ed->nsel) return 0;
  bd_doc_free(ed->clip);
  ed->clip = bd_doc_clone(ed->doc);
  free(clip_ids);
  nclip_ids = ed->nsel;
  clip_ids = bd_alloc((size_t)ed->nsel * sizeof(int));
  memcpy(clip_ids, ed->sel, (size_t)ed->nsel * sizeof(int));
  char t[64];
  snprintf(t, sizeof t, "bDesign: %d object%s", ed->nsel, ed->nsel > 1 ? "s" : "");
  free(ed->clip_text);
  ed->clip_text = bd_strdup(t);
  if (ed->set_clipboard) ed->set_clipboard(t);
  bd_ed_status(ed, 0, T("%d 個のオブジェクトをコピーしました", "Copied %d object(s)"), ed->nsel);
  return 1;
}
static int c_delete(BdEd *ed, const BdArgs *a) {
  (void)a;
  if (ed->text_item) {
    int x, y;
    if (ed->cell_to) {                                               /* the marked cells become empty */
      Range q;
      cell_range(ed, &q);
      CELLS(&q, c) {
        BdStory *s = bd_story(ed->doc, c->story);
        bd_story_delete(s, 0, s->n);
      }
      ed->caret = ed->anchor = 0;
      return 1;
    }
    bd_ed_text_range(ed, &x, &y);
    if (x == y) return 0;
    bd_story_delete(bd_ed_story(ed), x, y - x);
    ed->caret = ed->anchor = x;
    return 1;
  }
  BdItem *it = ed->nsel == 1 ? bd_item(ed->doc, ed->sel[0]) : NULL;
  int k = ed->point / 3;
  if (it && it->shape == BD_PATH && ed->tool == BD_T_DIRECT && ed->point >= 0 && k < it->npt && it->npt > 2) {
    memmove(it->pt + k, it->pt + k + 1, (size_t)(it->npt - k - 1) * sizeof *it->pt);
    it->npt--;
    bd_item_fit_path(it);
    ed->point = -1;
    return 1;
  }
  int n = ed->nsel;
  for (int i = 0; i < n; i++) bd_item_remove(ed->doc, ed->sel[i]);
  ed->nsel = 0;
  return n > 0;
}
static int c_cut(BdEd *ed, const BdArgs *a) {
  return c_copy(ed, a) && c_delete(ed, a);
}
static int target_page(BdEd *ed) {
  if (ed->parent_edit) {
    BdParent *p = bd_parent(ed->doc, ed->parent_edit);
    return p->page[0];
  }
  return ed->doc->page[BD_CLAMP(ed->cur_page, 0, ed->doc->npage - 1)].id;
}
static int paste(BdEd *ed, double off) {
  char *sys = ed->get_clipboard ? ed->get_clipboard() : NULL;
  int own = !sys || !*sys || (ed->clip_text && !strcmp(sys, ed->clip_text)), r = 0;
  if (own && ed->clip && !ed->text_item) {
    int pg = target_page(ed), same = 0;
    for (int i = 0; i < nclip_ids; i++) {
      BdItem *o = bd_item(ed->clip, clip_ids[i]);
      if (o && bd_ed_place_of(ed, o->page)) same = 1;
    }
    r = import_items(ed, ed->clip, clip_ids, nclip_ids, same && off == 0 ? 0 : pg, off, off);
    for (int i = 0; i < ed->nsel; i++) {
      BdItem *o = bd_item(ed->doc, ed->sel[i]);
      if (!bd_ed_place_of(ed, o->page)) o->page = pg;
    }
  } else if (ed->text_item) {
    BdStory *s = bd_ed_story(ed);
    if (own && ed->clip_chars) {
      int x, y;
      bd_ed_text_range(ed, &x, &y);
      BdChar *c = bd_alloc((size_t)ed->nclip_chars * sizeof *c);
      memcpy(c, ed->clip_chars, (size_t)ed->nclip_chars * sizeof *c);
      copy_chars(ed->doc, ed->clip_chars_doc, c, ed->nclip_chars);
      for (int i = 0; i < ed->nclip_chars; i++) {
        BdCAttr k = ed->clip_chars_doc->ca[ed->clip_chars[i].ca];
        c[i].ca = map_ca(ed->doc, ed->clip_chars_doc, k);
        c[i].pa = map_pa(ed->doc, ed->clip_chars_doc, ed->clip_chars_doc->pa[ed->clip_chars[i].pa]);
      }
      int pa = s->c[bd_para_end(s, x)].pa, last = ed->nclip_chars;
      while (last > 0 && c[last - 1].cp != '\n') c[--last].pa = pa;
      bd_story_delete(s, x, y - x);
      bd_story_insert(s, x, c, ed->nclip_chars);
      ed->caret = ed->anchor = x + ed->nclip_chars;
      free(c);
      r = 1;
    } else if (sys && *sys) r = paste_cells(ed, sys) || insert_text(ed, sys);
  } else if (sys && *sys) {
    BdRect m;
    int pg = target_page(ed);
    bd_page_margins(ed->doc, pg, &m);
    int st = bd_story_add(ed->doc)->id;
    BdItem *it = bd_item_add(ed->doc, pg, ed->cur_layer, BD_RECT, m.x, m.y, m.w, m.h / 2);
    it->content = BD_C_TEXT;
    it->story = st;
    int id = it->id;
    BdStory *s = bd_story(ed->doc, st);
    s->c[0].ca = bd_ca_intern(ed->doc, &ed->def_ca);
    bd_story_insert_utf8(s, 0, sys, s->c[0].ca, s->c[0].pa, NULL);
    ed->nsel = 0;
    sel_put(ed, id);
    r = 1;
  }
  free(sys);
  return r;
}
static int c_paste(BdEd *ed, const BdArgs *a) {
  (void)a;
  return paste(ed, 12);
}
static int c_paste_place(BdEd *ed, const BdArgs *a) {
  (void)a;
  return paste(ed, 0);
}
static int c_duplicate(BdEd *ed, const BdArgs *a) {
  if (!ed->nsel) return 0;
  BdDoc *c = bd_doc_clone(ed->doc);
  int n = ed->nsel, *ids = bd_alloc((size_t)n * sizeof(int));
  memcpy(ids, ed->sel, (size_t)n * sizeof(int));
  double dx = bd_arg_num(a, "dx", 12), dy = bd_arg_num(a, "dy", 12);
  int k = BD_CLAMP(bd_arg_int(a, "n", 1), 1, 200), r = 0;
  int *all = NULL, na = 0, ca = 0;
  for (int i = 1; i <= k; i++) {
    r |= import_items(ed, c, ids, n, 0, dx * i, dy * i);
    for (int q = 0; q < ed->nsel; q++) {
      BD_NEED(all, ca, na + 1);
      all[na++] = ed->sel[q];
    }
  }
  ed->nsel = 0;
  for (int i = 0; i < na; i++) sel_put(ed, all[i]);
  free(all);
  free(ids);
  bd_doc_free(c);
  return r;
}
static int visible_item(const BdEd *ed, const BdItem *it) {
  BdLayer *l = bd_layer(ed->doc, it->layer);
  return l && l->visible && !l->locked && !it->hidden && !it->locked && bd_ed_place_of(ed, it->page);
}
static int c_select_all(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdStory *s = bd_ed_story(ed);
  if (s) {
    ed->anchor = 0;
    ed->caret = s->n - 1;
    ed->rev++;
    return 0;
  }
  const BdPlace *p = bd_ed_place_of(ed, target_page(ed));
  ed->nsel = 0;
  for (int i = 0; i < ed->doc->nitem; i++) {
    BdItem *it = &ed->doc->item[i];
    const BdPlace *q = bd_ed_place_of(ed, it->page);
    if (!it->table && visible_item(ed, it) && p && q && q->spread == p->spread) sel_put(ed, it->id);
  }
  ed->rev++;
  return 0;
}
static int c_deselect(BdEd *ed, const BdArgs *a) {
  (void)a;
  bd_ed_end_text(ed);
  ed->nsel = 0;
  ed->tool = ed->tool == BD_T_TEXT ? BD_T_SELECT : ed->tool;
  return 0;
}
static int c_select(BdEd *ed, const BdArgs *a) {
  bd_ed_end_text(ed);
  bd_ed_select(ed, bd_arg_int(a, "id", 0), bd_arg_int(a, "add", 0));
  return 0;
}
static int c_undo(BdEd *ed, const BdArgs *a) {
  (void)a;
  history(ed, -1);
  return 0;
}
static int c_redo(BdEd *ed, const BdArgs *a) {
  (void)a;
  history(ed, 1);
  return 0;
}

/* ── objects ── */
static BdRect union_box(const BdEd *ed) {            /* of the selection, world coordinates */
  double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
  for (int i = 0; i < ed->nsel; i++) {
    BdItem *it = bd_item(ed->doc, ed->sel[i]);
    const BdPlace *p = it ? bd_ed_place_of(ed, it->page) : NULL;
    BdRect r;
    if (!p) continue;
    bd_item_bounds(it, &r);
    r.x += p->x;
    r.y += p->y;
    x0 = BD_MIN(x0, r.x);
    y0 = BD_MIN(y0, r.y);
    x1 = BD_MAX(x1, r.x + r.w);
    y1 = BD_MAX(y1, r.y + r.h);
  }
  return x1 < x0 ? (BdRect) {
    0, 0, 0, 0
} : (BdRect) {
    x0, y0, x1 - x0, y1 - y0
  };
}
static int c_item_set(BdEd *ed, const BdArgs *a) {
  static const char *const ro[] = {"id", "page", "layer", "group", "shape", "content", "story", "next", "prev", "image", "table", "row", "col", "rspan", "cspan", "nrow", "ncol", "bt", "bl", "bb", "br"};
  int n = 0;
  char t[128];
  for (int i = 0; bd_item_fields[i].name; i++) {
    const BdField *f = &bd_item_fields[i];
    int skip = 0;
    for (size_t k = 0; k < sizeof ro / sizeof *ro; k++) skip |= !strcmp(ro[k], f->name);
    if (skip || !bd_arg(a, f->name, t, sizeof t)) continue;
    double v = bd_arg_num(a, f->name, f->def);
    if (f->type == BD_F_SWATCH && v != 0 && !bd_swatch(ed->doc, (int)v)) continue;
    if (!strcmp(f->name, "cols")) v = BD_CLAMP(v, 1, 40);
    if (!strcmp(f->name, "sides")) v = BD_CLAMP(v, 3, 100);
    if (!strcmp(f->name, "head")) v = BD_CLAMP(v, 0, BD_ROWS_MAX);
    if (strstr(f->name, "tint") || strstr(f->name, "opacity") || !strcmp(f->name, "star")) v = BD_CLAMP(v, 0, 1);
    if (!strcmp(f->name, "w") || !strcmp(f->name, "h") || strstr(f->name, "e_w") || !strcmp(f->name, "sh_blur") || !strcmp(f->name, "radius")) v = BD_CLAMP(v, 0, 14400);
    if (!strcmp(f->name, "img_s")) v = BD_CLAMP(v, 1e-4, 1000);
    double first = 0;
    for (int k = 0; k < ed->nsel; k++) {
      BdItem *it = bd_item(ed->doc, ed->sel[k]);
      if (!k) first = bd_field_num(f, it);
      if (f->name[1] == 0 && (f->name[0] == 'x' || f->name[0] == 'y')) {
        n += bd_field_set(f, it, bd_field_num(f, it) + v - first, t);
        continue;
      }
      if (!strcmp(f->name, "w")) {
        if (it->w != v) {
          bd_item_resize(it, it->x, it->y, v, it->h);
          n++;
        }
        continue;
      }
      if (!strcmp(f->name, "h")) {
        if (it->h != v) {
          bd_item_resize(it, it->x, it->y, it->w, v);
          n++;
        }
        continue;
      }
      n += bd_field_set(f, it, v, t);
      if (!strcmp(f->name, "wrap") && v && it->wrap_off == 0) it->wrap_off = 8;
    }
    if (!ed->nsel && (f->type == BD_F_SWATCH || strstr(f->name, "stroke") || strstr(f->name, "fill"))) bd_field_set(f, &ed->def, v, t);
  }
  ed->rev++;
  return n > 0;
}
static int c_item_add(BdEd *ed, const BdArgs *a) {
  static const char *const sh[] = {"rect", "ellipse", "polygon", "line", "text", "image"};
  char t[16];
  int k = 0, pg = target_page(ed), n = bd_arg_int(a, "page", 0);
  bd_arg(a, "shape", t, sizeof t);
  while (k < 6 && strcmp(t, sh[k])) k++;
  if (k == 6) return 0;
  if (n > 0 && n <= ed->doc->npage) pg = ed->doc->page[n - 1].id;
  int story = k == 4 ? bd_story_add(ed->doc)->id : 0;
  BdItem *it = bd_item_add(ed->doc, pg, ed->cur_layer, k < 4 ? k : BD_RECT, bd_arg_num(a, "x", 0), bd_arg_num(a, "y", 0), bd_arg_num(a, "w", 100), bd_arg_num(a, "h", 100));
  if (k == 4) {
    it->content = BD_C_TEXT;
    it->story = story;
  }
  else if (k == 5) it->content = BD_C_IMAGE;
  else {
    it->fill = k == 3 ? 0 : ed->def.fill;
    it->stroke = ed->def.stroke;
    it->stroke_w = ed->def.stroke_w;
  }
  if (k == 3) it->closed = 0;
  ed->nsel = 0;
  sel_put(ed, it->id);
  if (k == 4) {
    ed->text_item = it->id;
    ed->caret = ed->anchor = 0;
    ed->typing_ca = -1;
  }
  c_item_set(ed, a);
  return 1;
}
static int c_nudge(BdEd *ed, const BdArgs *a) {
  double dx = bd_arg_num(a, "dx", 0), dy = bd_arg_num(a, "dy", 0);
  for (int i = 0; i < ed->nsel; i++) {
    BdItem *it = bd_item(ed->doc, ed->sel[i]);
    it->x += dx;
    it->y += dy;
  }
  return ed->nsel > 0;
}
static int c_order(BdEd *ed, const BdArgs *a) {            /* to: 2 front, 1 forward, -1 backward, -2 back */
  int to = bd_arg_int(a, "to", 0), n = ed->doc->nitem, k = 0;
  BdItem *v = ed->doc->item, *o = bd_alloc((size_t)n * sizeof *o);
  if (!ed->nsel || !to) {
    free(o);
    return 0;
  }
  if (to == 2 || to == -2) {
    for (int pass = 0; pass < 2; pass++) for (int i = 0; i < n; i++) if (bd_ed_selected(ed, v[i].id) == (to == 2 ? pass : !pass)) o[k++] = v[i];
    memcpy(v, o, (size_t)n * sizeof *v);
  } else if (to == 1) {
    for (int i = n - 2; i >= 0; i--) if (bd_ed_selected(ed, v[i].id)) for (int j = i + 1; j < n; j++) if (v[j].page == v[i].page && !v[j].table) {
            if (!bd_ed_selected(ed, v[j].id)) {
              BdItem t = v[i];
              memmove(v + i, v + i + 1, (size_t)(j - i) * sizeof t);
              v[j] = t;
            }
            break;
          }
  }
  else for (int i = 1; i < n; i++) if (bd_ed_selected(ed, v[i].id)) for (int j = i - 1; j >= 0; j--) if (v[j].page == v[i].page && !v[j].table) {
            if (!bd_ed_selected(ed, v[j].id)) {
              BdItem t = v[i];
              memmove(v + j + 1, v + j, (size_t)(i - j) * sizeof t);
              v[j] = t;
            }
            break;
          }
  free(o);
  return 1;
}
static int c_front(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdArgs b = {"to=2"};
  return c_order(ed, &b);
}
static int c_forward(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdArgs b = {"to=1"};
  return c_order(ed, &b);
}
static int c_backward(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdArgs b = {"to=-1"};
  return c_order(ed, &b);
}
static int c_back(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdArgs b = {"to=-2"};
  return c_order(ed, &b);
}
static int c_group(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdDoc *d = ed->doc;
  if (ed->nsel < 2) return 0;
  BD_NEED(d->group, d->cgroup, d->ngroup + 1);
  int g = d->next_id++;
  d->group[d->ngroup++] = (BdGroup) {
    g, 0
  };
  for (int i = 0; i < ed->nsel; i++) {
    BdItem *it = bd_item(d, ed->sel[i]);
    int r = bd_group_root(d, it->group);
    if (!r) it->group = g;
    else if (r != g) for (int k = 0; k < d->ngroup; k++) if (d->group[k].id == r) d->group[k].parent = g;
  }
  return 1;
}
static int c_ungroup(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdDoc *d = ed->doc;
  int n = 0;
  for (int i = 0; i < ed->nsel; i++) {
    BdItem *it = bd_item(d, ed->sel[i]);
    int r = bd_group_root(d, it->group);
    if (!r) continue;
    for (int k = 0; k < d->ngroup; k++) if (d->group[k].parent == r) d->group[k].parent = 0;
    for (int k = 0; k < d->nitem; k++) if (d->item[k].group == r) d->item[k].group = 0;
    for (int k = 0; k < d->ngroup; k++) if (d->group[k].id == r) {
        d->group[k] = d->group[--d->ngroup];
        break;
      }
    n++;
  }
  return n > 0;
}
static int c_lock(BdEd *ed, const BdArgs *a) {
  (void)a;
  int n = ed->nsel;
  for (int i = 0; i < n; i++) bd_item(ed->doc, ed->sel[i])->locked = 1;
  ed->nsel = 0;
  return n > 0;
}
static int c_unlock(BdEd *ed, const BdArgs *a) {
  (void)a;
  int n = 0;
  for (int i = 0; i < ed->doc->nitem; i++) if (ed->doc->item[i].locked) {
      ed->doc->item[i].locked = 0;
      n++;
    }
  return n > 0;
}
static int c_hide(BdEd *ed, const BdArgs *a) {
  (void)a;
  int n = ed->nsel;
  for (int i = 0; i < n; i++) bd_item(ed->doc, ed->sel[i])->hidden = 1;
  ed->nsel = 0;
  return n > 0;
}
static int c_show(BdEd *ed, const BdArgs *a) {
  (void)a;
  int n = 0;
  for (int i = 0; i < ed->doc->nitem; i++) if (ed->doc->item[i].hidden) {
      ed->doc->item[i].hidden = 0;
      n++;
    }
  return n > 0;
}
static int c_align(BdEd *ed, const BdArgs *a) {
  char k[12];
  bd_arg(a, "k", k, sizeof k);
  BdRect u = union_box(ed);
  int n = ed->nsel;
  if (!n) return 0;
  if (n == 1 || bd_arg_int(a, "page", 0)) {
    BdItem *it = bd_item(ed->doc, ed->sel[0]);
    const BdPlace *p = bd_ed_place_of(ed, it->page);
    BdRect m;
    bd_page_margins(ed->doc, it->page, &m);
    u = (BdRect) {
      p->x + m.x, p->y + m.y, m.w, m.h
    };
  }
  int horiz = !strcmp(k, "hdist"), vert = !strcmp(k, "vdist");
  if (horiz || vert) {
    if (n < 3) return 0;
    struct {
      int id;
      double c, s;
    } v[512];
    double sum = 0;
    int m = BD_MIN(n, 512);
    for (int i = 0; i < m; i++) {
      BdItem *it = bd_item(ed->doc, ed->sel[i]);
      const BdPlace *p = bd_ed_place_of(ed, it->page);
      BdRect r;
      bd_item_bounds(it, &r);
      v[i].id = it->id;
      v[i].s = horiz ? r.w : r.h;
      v[i].c = horiz ? r.x + p->x : r.y + p->y;
      sum += v[i].s;
    }
    for (int i = 1; i < m; i++) for (int j = i; j > 0 && v[j].c + v[j].s / 2 < v[j - 1].c + v[j - 1].s / 2; j--) {
        __typeof__(v[0]) t = v[j];
        v[j] = v[j - 1];
        v[j - 1] = t;
      }
    double lo = v[0].c, hi = v[m - 1].c + v[m - 1].s, gap = (hi - lo - sum) / (m - 1), at = lo;
    for (int i = 0; i < m; i++) {
      BdItem *it = bd_item(ed->doc, v[i].id);
      if (horiz) it->x += at - v[i].c;
      else it->y += at - v[i].c;
      at += v[i].s + gap;
    }
    return 1;
  }
  for (int i = 0; i < n; i++) {
    BdItem *it = bd_item(ed->doc, ed->sel[i]);
    const BdPlace *p = bd_ed_place_of(ed, it->page);
    BdRect r;
    if (!p) continue;
    bd_item_bounds(it, &r);
    r.x += p->x;
    r.y += p->y;
    if (!strcmp(k, "left")) it->x += u.x - r.x;
    else if (!strcmp(k, "center")) it->x += u.x + u.w / 2 - r.x - r.w / 2;
    else if (!strcmp(k, "right")) it->x += u.x + u.w - r.x - r.w;
    else if (!strcmp(k, "top")) it->y += u.y - r.y;
    else if (!strcmp(k, "middle")) it->y += u.y + u.h / 2 - r.y - r.h / 2;
    else if (!strcmp(k, "bottom")) it->y += u.y + u.h - r.y - r.h;
    else return 0;
  }
  return 1;
}
static int c_rotate(BdEd *ed, const BdArgs *a) {
  double g = bd_arg_num(a, "by", 90), r = g * BD_PI / 180;
  BdRect u = union_box(ed);
  BdPt c = {u.x + u.w / 2, u.y + u.h / 2};
  for (int i = 0; i < ed->nsel; i++) {
    BdItem *it = bd_item(ed->doc, ed->sel[i]);
    const BdPlace *p = bd_ed_place_of(ed, it->page);
    if (!p) continue;
    double x = it->x + it->w / 2 + p->x - c.x, y = it->y + it->h / 2 + p->y - c.y;
    it->x += x * cos(r) - y * sin(r) - x;
    it->y += x * sin(r) + y * cos(r) - y;
    it->rot = fmod(it->rot + g, 360);
    if (it->rot > 180) it->rot -= 360;
    if (it->rot <= -180) it->rot += 360;
  }
  return ed->nsel > 0;
}
static int c_fit(BdEd *ed, const BdArgs *a) {
  int n = 0;
  for (int i = 0; i < ed->nsel; i++) {
    BdItem *it = bd_item(ed->doc, ed->sel[i]);
    if (it->content == BD_C_IMAGE) {
      bd_image_fit(ed->doc, it, bd_arg_int(a, "mode", 0));
      n++;
    }
  }
  return n > 0;
}
static int c_fit_text(BdEd *ed, const BdArgs *a) {          /* frame height = its text */
  (void)a;
  int n = 0;
  for (int i = 0; i < ed->nsel; i++) {
    BdItem *it = bd_item(ed->doc, ed->sel[i]);
    if (it->content != BD_C_TEXT || it->next) continue;
    BdStory *s = bd_story(ed->doc, it->story);
    double *dim = s->vertical ? &it->w : &it->h, lo = 4, hi = 14400, right = it->x + it->w;
    for (int k = 0; k < 24; k++) {
      *dim = (lo + hi) / 2;
      if (bd_compose(ed->comp, ed->doc, it->story, 0)->overset >= 0) lo = *dim;
      else hi = *dim;
    }
    *dim = hi;
    if (s->vertical) it->x = right - it->w;
    n++;
  }
  return n > 0;
}
static int c_to_path(BdEd *ed, const BdArgs *a) {
  (void)a;
  int n = 0;
  const double K = 0.5522847498;
  for (int i = 0; i < ed->nsel; i++) {
    BdItem *it = bd_item(ed->doc, ed->sel[i]);
    if (it->shape == BD_PATH || it->content == BD_C_TABLE) continue;
    BdPath p = {0};
    int smooth = it->shape == BD_ELLIPSE;
    if (!smooth) {
      bd_item_outline(it, &p, it->corner == BD_CORNER_ROUND || it->corner == BD_CORNER_INSET ? 0.6 : 0.1);
    }
    int m = smooth ? 4 : p.n;
    it->pt = bd_alloc((size_t)m * sizeof(BdAnchor));
    it->npt = m;
    if (smooth) {
      double x = it->w / 2, y = it->h / 2;
      const double cx[4] = {1, 0, -1, 0}, cy[4] = {0, 1, 0, -1};
      for (int k = 0; k < 4; k++) {
        BdPt q = {x + cx[k] * x, y + cy[k] * y};
        double tx = -cy[k] * x * K, ty = cx[k] * y * K;
        it->pt[k] = (BdAnchor) {
          q, {q.x - tx, q.y - ty}, {q.x + tx, q.y + ty}
        };
      }
    } else for (int k = 0; k < m; k++) it->pt[k] = (BdAnchor) {
        p.p[k], p.p[k], p.p[k]
      };
    if (it->shape == BD_LINE) it->closed = 0;
    else it->closed = 1;
    it->shape = BD_PATH;
    it->corner = 0;
    bd_path_free(&p);
    n++;
  }
  return n > 0;
}
static int c_color(BdEd *ed, const BdArgs *a) {             /* t=fill|stroke|text  id=swatch | hex=rrggbb */
  char t[12], h[16], c[96];
  int id = bd_arg_int(a, "id", 0);
  bd_arg(a, "t", t, sizeof t);
  if (bd_arg(a, "hex", h, sizeof h)) {
    char *e;
    const char *s = h[0] == '#' ? h + 1 : h;
    unsigned long v = strtoul(s, &e, 16);
    if (strlen(s) != 6 || *e) {
      bd_ed_status(ed, 1, T("色は RRGGBB で入力してください", "Type a colour as RRGGBB"));
      return 0;
    }
    float f[4] = {(float)(v >> 16 & 255) / 255, (float)(v >> 8 & 255) / 255, (float)(v & 255) / 255, 0};
    id = bd_swatch_for(ed->doc, BD_SW_RGB, f);
  }
  if (id && !bd_swatch(ed->doc, id)) return 0;
  if (!strcmp(t, "text")) {
    snprintf(c, sizeof c, "color=%d", id);
    BdArgs b = {c};
    return c_text_set(ed, &b) || h[0];
  }
  if (!strcmp(t, "line")) snprintf(c, sizeof c, "hline=%d vline=%d", id, id);
  else snprintf(c, sizeof c, "%s=%d", !strcmp(t, "stroke") ? "stroke" : !strcmp(t, "head") ? "headfill" : !strcmp(t, "alt") ? "alt" : "fill", id);
  BdArgs b = {c};
  if (!strcmp(t, "cell")) return c_table_cell(ed, &b) || h[0];
  return c_item_set(ed, &b) || h[0];
}

/* ── swatches and styles ── */
static int c_swatch_new(BdEd *ed, const BdArgs *a) {        /* c=/m=/y=/k= in %, or hex=, or grad=linear|radial */
  char n[48], h[16], g[12];
  bd_arg(a, "name", n, sizeof n);
  BdSwatch *s;
  float f[4] = {0};
  if (bd_arg(a, "grad", g, sizeof g)) {
    s = bd_swatch_add(ed->doc, *n ? n : T("新規グラデーション", "New gradient"), !strcmp(g, "radial") ? BD_SW_RADIAL : BD_SW_LINEAR, NULL);
    s->nstop = 2;
    int sid = s->id;
    int ids[2] = {bd_arg_int(a, "from", BD_SW_PAPER), bd_arg_int(a, "to", BD_SW_BLACK)};
    for (int i = 0; i < 2; i++) {
      BdSwatch *q = bd_swatch(ed->doc, ids[i]);
      BdStop *t = &bd_swatch(ed->doc, sid)->stop[i];
      t->pos = (float)i;
      t->cmyk = 0;
      if (q && q->mode <= BD_SW_CMYK) {
        t->cmyk = q->mode == BD_SW_CMYK;
        memcpy(t->c, q->c, sizeof t->c);
      }
      else bd_swatch_rgb(ed->doc, ids[i], 1, t->c);
    }
    return 1;
  }
  if (bd_arg(a, "hex", h, sizeof h)) {
    unsigned long v = strtoul(h[0] == '#' ? h + 1 : h, NULL, 16);
    for (int i = 0; i < 3; i++) f[i] = (float)(v >> (16 - 8 * i) & 255) / 255;
    bd_swatch_add(ed->doc, n, BD_SW_RGB, f);
  }
  else {
    f[0] = (float)bd_arg_num(a, "c", 0) / 100;
    f[1] = (float)bd_arg_num(a, "m", 0) / 100;
    f[2] = (float)bd_arg_num(a, "y", 0) / 100;
    f[3] = (float)bd_arg_num(a, "k", 0) / 100;
    bd_swatch_add(ed->doc, n, BD_SW_CMYK, f);
  }
  return 1;
}
static int c_swatch_edit(BdEd *ed, const BdArgs *a) {
  BdSwatch *s = bd_swatch(ed->doc, bd_arg_int(a, "id", 0));
  char t[48];
  if (!s || s->id == BD_SW_PAPER || s->id == BD_SW_BLACK) return 0;
  int st = bd_arg_int(a, "stop", -1);
  float *c = s->c;
  int *cm = NULL;
  if (s->nstop) {
    if (st < 0 || st >= s->nstop) st = -1;
    else {
      c = s->stop[st].c;
      cm = &s->stop[st].cmyk;
      s->stop[st].pos = (float)BD_CLAMP(bd_arg_num(a, "pos", s->stop[st].pos * 100) / 100, 0, 1);
    }
  }
  if (bd_arg(a, "name", t, sizeof t) && *t) bd_copy(s->name, sizeof s->name, t);
  if (s->nstop && st < 0) return 1;
  static const char *const kn[4] = {"c", "m", "y", "k"};
  int any = 0;
  for (int i = 0; i < 4; i++) if (bd_arg(a, kn[i], t, sizeof t)) any = 1;
  if (any) {
    if (cm ? !*cm : s->mode != BD_SW_CMYK) memset(c, 0, 4 * sizeof *c);
    for (int i = 0; i < 4; i++) c[i] = (float)BD_CLAMP(bd_arg_num(a, kn[i], c[i] * 100) / 100, 0, 1);
    if (cm) *cm = 1;
    else s->mode = BD_SW_CMYK;
  }
  if (bd_arg(a, "hex", t, sizeof t)) {
    unsigned long v = strtoul(t[0] == '#' ? t + 1 : t, NULL, 16);
    for (int i = 0; i < 3; i++) c[i] = (float)(v >> (16 - 8 * i) & 255) / 255;
    c[3] = 0;
    if (cm) *cm = 0;
    else s->mode = BD_SW_RGB;
  }
  return 1;
}
static int c_swatch_delete(BdEd *ed, const BdArgs *a) {
  BdDoc *d = ed->doc;
  int id = bd_arg_int(a, "id", 0), to = BD_SW_BLACK;
  if (id == BD_SW_PAPER || id == BD_SW_BLACK || !bd_swatch(d, id)) return 0;
  for (int i = 0; i < d->nitem; i++) {
    BdItem *it = &d->item[i];
    if (it->fill == id) it->fill = to;
    if (it->stroke == id) it->stroke = to;
    if (it->sh_color == id) it->sh_color = to;
    if (it->hline == id) it->hline = to;
    if (it->vline == id) it->vline = to;
    if (it->headfill == id) it->headfill = to;
    if (it->alt == id) it->alt = to;
  }
  for (int i = 0; i < d->nca; i++) if (d->ca[i].color == id) d->ca[i].color = to;
  for (int i = 0; i < d->npa; i++) if (d->pa[i].rule_color == id) d->pa[i].rule_color = to;
  for (int i = 0; i < d->npstyle; i++) {
    if (d->pstyle[i].ca.color == id) d->pstyle[i].ca.color = to;
    if (d->pstyle[i].pa.rule_color == id) d->pstyle[i].pa.rule_color = to;
  }
  for (int i = 0; i < d->ncstyle; i++) if (d->cstyle[i].ca.color == id) d->cstyle[i].ca.color = to;
  if (ed->def.fill == id) ed->def.fill = to;
  if (ed->def.stroke == id) ed->def.stroke = to;
  if (ed->def_ca.color == id) ed->def_ca.color = to;
  for (int i = 0; i < d->nswatch; i++) if (d->swatch[i].id == id) {
      memmove(d->swatch + i, d->swatch + i + 1, (size_t)(d->nswatch - i - 1) * sizeof *d->swatch);
      d->nswatch--;
      break;
    }
  return 1;
}
static int c_style_apply(BdEd *ed, const BdArgs *a) {
  Set q;
  memset(&q, 0, sizeof q);
  int id = bd_arg_int(a, "id", 0);
  q.para = bd_arg_int(a, "para", 1);
  q.style = id;
  if (q.para ? !bd_pstyle(ed->doc, id) : id && !bd_cstyle(ed->doc, id)) return 0;
  if (q.para) {                                          /* clears local character overrides of the text as well */
    Set v[2] = {q, q};
    v[1].para = 0;
    v[1].style = 0;
    return apply_text(ed, v, 2);
  }
  return apply_text(ed, &q, 1);
}
static int c_style_new(BdEd *ed, const BdArgs *a) {
  BdDoc *d = ed->doc;
  char n[48];
  int para = bd_arg_int(a, "para", 1);
  BdCAttr ca;
  BdPAttr pa;
  if (!bd_arg(a, "name", n, sizeof n) || !*n) snprintf(n, sizeof n, "%s %d", para ? T("段落スタイル", "Paragraph Style") : T("文字スタイル", "Character Style"), (para ? d->npstyle : d->ncstyle + 1));
  bd_ed_text_attrs(ed, &ca, &pa);
  for (int i = 0; i < (para ? d->npstyle : d->ncstyle); i++) if (!strcmp(para ? d->pstyle[i].name : d->cstyle[i].name, n)) {
      bd_ed_status(ed, 1, T("同じ名前のスタイルがあります", "A style with this name exists"));
      return 0;
    }
  if (para) {
    BdPStyle *s = bd_pstyle_add(d, n, d->pstyle[0].id);
    s->pa = pa;
    s->ca = ca;
    s->pa.mask = 0x7fff;
    s->ca.mask = CA_STYLE;
    s->pa.style = s->ca.style = 0;
    char t[32];
    snprintf(t, sizeof t, "para=1 id=%d", s->id);
    BdArgs b = {t};
    if (sel_text(ed)) c_style_apply(ed, &b);
    return 1;
  }
  BD_NEED(d->cstyle, d->ccstyle, d->ncstyle + 1);
  BdCStyle *s = &d->cstyle[d->ncstyle++];
  memset(s, 0, sizeof *s);
  s->id = d->next_id++;
  bd_copy(s->name, sizeof s->name, n);
  s->ca = ca;
  s->ca.style = 0;
  s->ca.mask = CA_STYLE & ~(1u << 4);
  char t[32];
  snprintf(t, sizeof t, "para=0 id=%d", s->id);
  BdArgs b = {t};
  if (sel_text(ed)) c_style_apply(ed, &b);
  return 1;
}
/* Takes the attributes at the caret into the style and removes the overrides that are now equal. */
static int c_style_redefine(BdEd *ed, const BdArgs *a) {
  BdDoc *d = ed->doc;
  int id = bd_arg_int(a, "id", 0), para = bd_arg_int(a, "para", 1);
  BdCAttr ca;
  BdPAttr pa;
  bd_ed_text_attrs(ed, &ca, &pa);
  if (!sel_text(ed)) return 0;
  if (para) {
    BdPStyle *s = bd_pstyle(d, id);
    if (!s) return 0;
    s->pa = pa;
    s->ca = ca;
    s->pa.mask = 0x7fff;
    s->ca.mask = CA_STYLE;
    s->pa.style = s->ca.style = 0;
  }
  else {
    BdCStyle *s = bd_cstyle(d, id);
    if (!s) return 0;
    s->ca = ca;
    s->ca.style = 0;
    s->ca.mask = CA_STYLE & ~(1u << 4);
  }
  BdArgs b = *a;
  return c_style_apply(ed, &b);
}
static int c_style_rename(BdEd *ed, const BdArgs *a) {
  int id = bd_arg_int(a, "id", 0);
  char n[48];
  BdPStyle *p = bd_pstyle(ed->doc, id);
  BdCStyle *c = bd_cstyle(ed->doc, id);
  if (!bd_arg(a, "name", n, sizeof n) || !*n) return 0;
  if (p) bd_copy(p->name, sizeof p->name, n);
  else if (c) bd_copy(c->name, sizeof c->name, n);
  else return 0;
  return 1;
}
static int c_style_delete(BdEd *ed, const BdArgs *a) {
  BdDoc *d = ed->doc;
  int id = bd_arg_int(a, "id", 0), base = d->pstyle[0].id;
  for (int i = 1; i < d->npstyle; i++) if (d->pstyle[i].id == id) {
      int up = d->pstyle[i].based;
      for (int k = 0; k < d->npstyle; k++) if (d->pstyle[k].based == id) d->pstyle[k].based = up;
      for (int k = 0; k < d->npa; k++) if (d->pa[k].style == id) d->pa[k].style = base;
      memmove(d->pstyle + i, d->pstyle + i + 1, (size_t)(d->npstyle - i - 1) * sizeof *d->pstyle);
      d->npstyle--;
      return 1;
    }
  for (int i = 0; i < d->ncstyle; i++) if (d->cstyle[i].id == id) {
      for (int k = 0; k < d->nca; k++) if (d->ca[k].style == id) d->ca[k].style = 0;
      memmove(d->cstyle + i, d->cstyle + i + 1, (size_t)(d->ncstyle - i - 1) * sizeof *d->cstyle);
      d->ncstyle--;
      return 1;
    }
  return 0;
}

/* ── pages, parents, layers, guides, document ── */
void bd_ed_goto(BdEd *ed, int i) {
  ed->cur_page = BD_CLAMP(i, 0, ed->doc->npage - 1);
  if (ed->parent_edit) {
    ed->parent_edit = 0;
    bd_ed_layout(ed);
  }
  const BdPlace *p = bd_ed_place_of(ed, ed->doc->page[ed->cur_page].id);
  if (!p) return;
  double vh = ed->vh / ed->zoom, x0 = p->x, x1 = p->x + p->w;
  for (int k = 0; k < ed->nplace; k++) if (ed->place[k].spread == p->spread) {
      x0 = BD_MIN(x0, ed->place[k].x);
      x1 = BD_MAX(x1, ed->place[k].x + ed->place[k].w);
    }
  double fits = (x1 - x0) * ed->zoom <= ed->vw - 20;
  ed->panx = ed->vw / 2.0 - (fits ? (x0 + x1) / 2 : p->x + p->w / 2) * ed->zoom;
  ed->pany = vh >= p->h ? ed->vh / 2.0 - (p->y + p->h / 2) * ed->zoom : 24 - p->y * ed->zoom;
  ed->rev++;
}
static int c_page_add(BdEd *ed, const BdArgs *a) {
  int at = bd_arg_int(a, "at", ed->cur_page + 1), n = BD_CLAMP(bd_arg_int(a, "n", 1), 1, 500), par = bd_arg_int(a, "parent", ed->doc->page[ed->cur_page].parent);
  if (!par && !strstr(a->s, "parent")) par = ed->doc->parent[0].id;
  for (int i = 0; i < n; i++) bd_page_insert(ed->doc, at + i, par);
  bd_ed_layout(ed);
  bd_ed_goto(ed, at + n - 1);
  return 1;
}
static int c_page_delete(BdEd *ed, const BdArgs *a) {
  if (ed->doc->npage < 2) return 0;
  bd_page_remove(ed->doc, bd_arg_int(a, "n", ed->cur_page + 1) - 1);
  bd_ed_layout(ed);
  bd_ed_goto(ed, ed->cur_page);
  return 1;
}
static int c_page_dup(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdDoc *d = ed->doc;
  int i = ed->cur_page, from = d->page[i].id, *ids = NULL, n = 0, cap = 0;
  bd_page_insert(d, i + 1, d->page[i].parent);
  for (int k = 0; k < d->nitem; k++) if (d->item[k].page == from && !d->item[k].table) {
      BD_NEED(ids, cap, n + 1);
      ids[n++] = d->item[k].id;
    }
  BdDoc *c = bd_doc_clone(d);
  if (n) import_items(ed, c, ids, n, d->page[i + 1].id, 0, 0);
  bd_doc_free(c);
  free(ids);
  ed->nsel = 0;
  bd_ed_layout(ed);
  bd_ed_goto(ed, i + 1);
  return 1;
}
static int c_page_move(BdEd *ed, const BdArgs *a) {
  BdDoc *d = ed->doc;
  int f = bd_arg_int(a, "n", ed->cur_page + 1) - 1, t = bd_arg_int(a, "to", 0) - 1;
  if (strstr(a->s, "by=")) t = f + bd_arg_int(a, "by", 0);
  if (f < 0 || t < 0 || f >= d->npage || t >= d->npage || f == t) return 0;
  BdPage p = d->page[f];
  memmove(d->page + f, d->page + f + 1, (size_t)(d->npage - f - 1) * sizeof p);
  memmove(d->page + t + 1, d->page + t, (size_t)(d->npage - 1 - t) * sizeof p);
  d->page[t] = p;
  bd_ed_layout(ed);
  bd_ed_goto(ed, t);
  return 1;
}
static int c_page_parent(BdEd *ed, const BdArgs *a) {
  int id = bd_arg_int(a, "id", 0);
  if (id && !bd_parent(ed->doc, id)) return 0;
  ed->doc->page[ed->cur_page].parent = id;
  return 1;
}
static int c_goto(BdEd *ed, const BdArgs *a) {
  bd_ed_end_text(ed);
  bd_ed_goto(ed, bd_arg_int(a, "n", 1) - 1);
  return 0;
}
static int c_next(BdEd *ed, const BdArgs *a) {
  (void)a;
  bd_ed_goto(ed, ed->cur_page + 1);
  return 0;
}
static int c_prev(BdEd *ed, const BdArgs *a) {
  (void)a;
  bd_ed_goto(ed, ed->cur_page - 1);
  return 0;
}
static int c_parent_new(BdEd *ed, const BdArgs *a) {
  BdDoc *d = ed->doc;
  char n[32];
  BD_NEED(d->parent, d->cparent, d->nparent + 1);
  BdParent *p = &d->parent[d->nparent];
  memset(p, 0, sizeof *p);
  if (!bd_arg(a, "name", n, sizeof n)) snprintf(n, sizeof n, "%c-Parent", 'A' + d->nparent % 26);
  p->id = d->next_id++;
  p->npage = d->facing ? 2 : 1;
  p->page[0] = d->next_id++;
  p->page[1] = d->next_id++;
  bd_copy(p->name, sizeof p->name, n);
  d->nparent++;
  return 1;
}
static int c_parent_edit(BdEd *ed, const BdArgs *a) {
  int id = bd_arg_int(a, "id", 0);
  if (id && !bd_parent(ed->doc, id)) return 0;
  bd_ed_end_text(ed);
  ed->nsel = 0;
  ed->parent_edit = id;
  bd_ed_layout(ed);
  if (id) bd_ed_fit(ed, 1);
  else bd_ed_goto(ed, ed->cur_page);
  return 0;
}
static int c_parent_delete(BdEd *ed, const BdArgs *a) {
  BdDoc *d = ed->doc;
  int id = bd_arg_int(a, "id", 0);
  BdParent *p = bd_parent(d, id);
  if (!p || d->nparent < 2) return 0;
  for (int i = d->nitem - 1; i >= 0; i--) if (d->item[i].page == p->page[0] || d->item[i].page == p->page[1]) bd_item_remove(d, d->item[i].id);
  for (int i = 0; i < d->npage; i++) if (d->page[i].parent == id) d->page[i].parent = 0;
  int k = (int)(p - d->parent);
  memmove(p, p + 1, (size_t)(d->nparent - k - 1) * sizeof *p);
  d->nparent--;
  return 1;
}
static int c_layer_new(BdEd *ed, const BdArgs *a) {
  static const uint32_t col[] = {0x4f9de8, 0xe8604c, 0x46b26b, 0xb668e0, 0xe0a030, 0x30b8c0};
  BdDoc *d = ed->doc;
  char n[48];
  BD_NEED(d->layer, d->clayer, d->nlayer + 1);
  BdLayer *l = &d->layer[d->nlayer];
  memset(l, 0, sizeof *l);
  if (!bd_arg(a, "name", n, sizeof n)) snprintf(n, sizeof n, T("レイヤー %d", "Layer %d"), d->nlayer + 1);
  l->id = d->next_id++;
  l->visible = 1;
  l->color = col[d->nlayer % 6];
  bd_copy(l->name, sizeof l->name, n);
  d->nlayer++;
  ed->cur_layer = l->id;
  return 1;
}
static int c_layer_delete(BdEd *ed, const BdArgs *a) {
  BdDoc *d = ed->doc;
  int id = bd_arg_int(a, "id", ed->cur_layer);
  if (d->nlayer < 2 || !bd_layer(d, id)) return 0;
  for (int i = d->nitem - 1; i >= 0; i--) if (d->item[i].layer == id) bd_item_remove(d, d->item[i].id);
  BdLayer *l = bd_layer(d, id);
  int k = (int)(l - d->layer);
  memmove(l, l + 1, (size_t)(d->nlayer - k - 1) * sizeof *l);
  d->nlayer--;
  return 1;
}
static int c_layer_select(BdEd *ed, const BdArgs *a) {
  int id = bd_arg_int(a, "id", 0);
  if (bd_layer(ed->doc, id)) ed->cur_layer = id;
  ed->rev++;
  return 0;
}
static int c_layer_set(BdEd *ed, const BdArgs *a) {
  BdLayer *l = bd_layer(ed->doc, bd_arg_int(a, "id", 0));
  char t[48];
  if (!l) return 0;
  if (bd_arg(a, "visible", t, sizeof t)) l->visible = t[0] == 't' ? !l->visible : t[0] != '0';
  if (bd_arg(a, "locked", t, sizeof t)) l->locked = t[0] == 't' ? !l->locked : t[0] != '0';
  if (bd_arg(a, "name", t, sizeof t) && *t) bd_copy(l->name, sizeof l->name, t);
  for (int i = ed->nsel - 1; i >= 0; i--) {
    BdItem *it = bd_item(ed->doc, ed->sel[i]);
    if (it->layer == l->id && (!l->visible || l->locked)) sel_drop(ed, it->id);
  }
  return 1;
}
static int c_layer_move(BdEd *ed, const BdArgs *a) {
  BdDoc *d = ed->doc;
  BdLayer *l = bd_layer(d, bd_arg_int(a, "id", ed->cur_layer));
  if (!l) return 0;
  int i = (int)(l - d->layer), j = i + bd_arg_int(a, "by", 1);
  if (j < 0 || j >= d->nlayer) return 0;
  BdLayer t = d->layer[i];
  d->layer[i] = d->layer[j];
  d->layer[j] = t;
  return 1;
}
static int c_layer_take(BdEd *ed, const BdArgs *a) {
  (void)a;
  for (int i = 0; i < ed->nsel; i++) bd_item(ed->doc, ed->sel[i])->layer = ed->cur_layer;
  return ed->nsel > 0;
}
static int c_guide_add(BdEd *ed, const BdArgs *a) {
  BdDoc *d = ed->doc;
  BD_NEED(d->guide, d->cguide, d->nguide + 1);
  d->guide[d->nguide++] = (BdGuide) {
    target_page(ed), bd_arg_int(a, "vertical", 0) != 0, bd_arg_num(a, "pos", 0)
  };
  return 1;
}
static int c_guides_clear(BdEd *ed, const BdArgs *a) {
  (void)a;
  int n = ed->doc->nguide;
  ed->doc->nguide = 0;
  return n > 0;
}
static int c_doc_set(BdEd *ed, const BdArgs *a) {
  BdDoc *d = ed->doc;
  char t[96];
  if (bd_arg(a, "title", t, sizeof t) && *t) bd_copy(d->title, sizeof d->title, t);
  d->w = BD_CLAMP(bd_arg_num(a, "w", d->w), 20, 14400);
  d->h = BD_CLAMP(bd_arg_num(a, "h", d->h), 20, 14400);
  d->m_t = BD_CLAMP(bd_arg_num(a, "m_t", d->m_t), 0, d->h / 2 - 1);
  d->m_b = BD_CLAMP(bd_arg_num(a, "m_b", d->m_b), 0, d->h / 2 - 1);
  d->m_in = BD_CLAMP(bd_arg_num(a, "m_in", d->m_in), 0, d->w / 2 - 1);
  d->m_out = BD_CLAMP(bd_arg_num(a, "m_out", d->m_out), 0, d->w / 2 - 1);
  d->bleed = BD_CLAMP(bd_arg_num(a, "bleed", d->bleed), 0, 200);
  d->cols = BD_CLAMP(bd_arg_int(a, "cols", d->cols), 1, 20);
  d->gutter = BD_CLAMP(bd_arg_num(a, "gutter", d->gutter), 0, 500);
  d->facing = bd_arg_int(a, "facing", d->facing) != 0;
  d->rtl = bd_arg_int(a, "rtl", d->rtl) != 0;
  d->first_page = BD_CLAMP(bd_arg_int(a, "first_page", d->first_page), 1, 99999);
  d->grid_start = bd_arg_num(a, "grid_start", d->grid_start);
  d->grid_step = BD_CLAMP(bd_arg_num(a, "grid_step", d->grid_step), 2, 500);
  for (int i = 0; i < d->nparent; i++) if (d->facing) d->parent[i].npage = 2;
  int pages = BD_CLAMP(bd_arg_int(a, "pages", d->npage), 1, 2000);
  while (d->npage < pages) bd_page_insert(d, d->npage, d->parent[0].id);
  return 1;
}

/* ── view ── */
static int c_fit_page(BdEd *ed, const BdArgs *a) {
  (void)a;
  bd_ed_fit(ed, 0);
  return 0;
}
static int c_fit_spread(BdEd *ed, const BdArgs *a) {
  (void)a;
  bd_ed_fit(ed, 1);
  return 0;
}
static int c_zoom(BdEd *ed, const BdArgs *a) {
  double p = bd_arg_num(a, "pct", 100);
  bd_ed_zoom_at(ed, p / 100 * 96 / 72, ed->vw / 2.0, ed->vh / 2.0);
  return 0;
}
static int c_zoom_in(BdEd *ed, const BdArgs *a) {
  (void)a;
  bd_ed_zoom_at(ed, ed->zoom * 1.25, ed->vw / 2.0, ed->vh / 2.0);
  return 0;
}
static int c_zoom_out(BdEd *ed, const BdArgs *a) {
  (void)a;
  bd_ed_zoom_at(ed, ed->zoom / 1.25, ed->vw / 2.0, ed->vh / 2.0);
  return 0;
}
static int c_actual(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdArgs b = {"pct=100"};
  return c_zoom(ed, &b);
}
#define TOGGLE(fn, field) static int fn(BdEd *ed, const BdArgs *a) { (void)a; ed->field = !ed->field; ed->rev++; return 0; }
TOGGLE(c_v_guides, show_guides) TOGGLE(c_v_grid, show_grid) TOGGLE(c_v_edges, show_edges) TOGGLE(c_v_rulers, show_rulers) TOGGLE(c_v_snap, snap) TOGGLE(c_v_preview, preview) TOGGLE(c_lang, lang)
static int c_unit(BdEd *ed, const BdArgs *a) {
  ed->unit = BD_CLAMP(bd_arg_int(a, "u", (ed->unit + 1) % BD_U_COUNT), 0, BD_U_COUNT - 1);
  ed->rev++;
  return 0;
}
static int c_tool(BdEd *ed, const BdArgs *a) {
  int t = BD_CLAMP(bd_arg_int(a, "t", 0), 0, BD_T_COUNT - 1);
  if (t != BD_T_TEXT && ed->text_item) bd_ed_end_text(ed);
  ed->pen_item = 0;
  ed->thread_from = 0;
  ed->tool = t;
  ed->point = -1;
  ed->rev++;
  return 0;
}

/* ── find / change ── */
static uint32_t fold(uint32_t c, int cs) {
  return !cs && c < 128 && c >= 'A' && c <= 'Z' ? c + 32 : c;
}
static int match_at(const BdStory *s, int i, const uint32_t *w, int n, int cs) {
  if (i + n > s->n - 1) return 0;
  for (int k = 0; k < n; k++) if (fold(s->c[i + k].cp, cs) != fold(w[k], cs)) return 0;
  return 1;
}
static int decode(const char *u, uint32_t *w, int cap) {
  int n = 0, c;
  while (n < cap && (c = bd_utf8_decode(&u))) w[n++] = (uint32_t)c;
  return n;
}
static void show_caret(BdEd *ed) {
  BdStory *s = bd_ed_story(ed);
  if (!s) return;
  const BdLayout *l = bd_compose(ed->comp, ed->doc, s->id, 0);
  int f;
  BdPt a, b;
  if (!l || !bd_caret_line(ed->doc, l, ed->caret, &f, &a, &b)) return;
  ed->text_item = f;
  ed->nsel = 0;
  sel_put(ed, f);
  BdItem *it = bd_item(ed->doc, f);
  int pi = bd_page_index(ed->doc, it->page);
  if (pi >= 0) ed->cur_page = pi;
  const BdPlace *p = bd_ed_place_of(ed, it->page);
  if (!p) return;
  BdMat m;
  bd_item_matrix(it, &m);
  BdPt q = bd_mat_pt(m, a.x, a.y), v = bd_ed_view(ed, q.x + p->x, q.y + p->y);
  double mg = 40;
  if (v.x < mg) ed->panx += mg - v.x;
  if (v.x > ed->vw - mg) ed->panx -= v.x - ed->vw + mg;
  if (v.y < mg) ed->pany += mg - v.y;
  if (v.y > ed->vh - mg) ed->pany -= v.y - ed->vh + mg;
}
static int find_next(BdEd *ed, const uint32_t *w, int n, int cs) {
  BdDoc *d = ed->doc;
  BdStory *cur = bd_ed_story(ed);
  int si = cur ? (int)(cur - d->story) : 0, at = cur ? BD_MAX(ed->caret, ed->anchor) : 0;
  if (n) for (int k = 0; k <= d->nstory; k++) {
      BdStory *s = &d->story[(si + k) % d->nstory];
      int h = bd_story_head(d, s->id);
      if (h && bd_ed_place_of(ed, bd_item(d, h)->page)) for (int i = k ? 0 : at; i < s->n - 1; i++) if (match_at(s, i, w, n, cs)) {
            bd_ed_begin_text(ed, h, i);
            ed->anchor = i;
            ed->caret = i + n;
            show_caret(ed);
            ed->rev++;
            return 1;
          }
    }
  bd_ed_status(ed, 1, T("見つかりませんでした", "Not found"));
  return 0;
}
static int c_find(BdEd *ed, const BdArgs *a) {
  char t[256];
  uint32_t w[256];
  bd_arg(a, "s", t, sizeof t);
  find_next(ed, w, decode(t, w, 256), bd_arg_int(a, "case", 0));
  return 0;
}
static int c_replace(BdEd *ed, const BdArgs *a) {
  char t[256], r[256];
  uint32_t w[256];
  int cs = bd_arg_int(a, "case", 0), n, done = 0, m;
  bd_arg(a, "s", t, sizeof t);
  bd_arg(a, "r", r, sizeof r);
  n = decode(t, w, 256);
  if (!n) return 0;
  if (!bd_arg_int(a, "all", 0)) {
    BdStory *s = bd_ed_story(ed);
    int x, y;
    if (s) bd_ed_text_range(ed, &x, &y);
    if (s && y - x == n && match_at(s, x, w, n, cs)) {
      insert_text(ed, r);
      done = 1;
    }
    find_next(ed, w, n, cs);
    return done;
  }
  for (int k = 0; k < ed->doc->nstory; k++) {
    BdStory *s = &ed->doc->story[k];
    for (int i = 0; i < s->n - 1; i++) if (match_at(s, i, w, n, cs)) {
        int ca = s->c[i].ca, pa = s->c[i].pa;
        bd_story_delete(s, i, n);
        bd_story_insert_utf8(s, i, r, ca, pa, &m);
        i += m - 1;
        done++;
      }
  }
  bd_ed_status(ed, 0, T("%d 件を置換しました", "Replaced %d"), done);
  return done > 0;
}

int bd_preflight(BdEd *ed, BdProblem *o, int cap) {
  BdDoc *d = ed->doc;
  int n = 0;
#define ADD(K, IT, ...) do { if (n < cap) { o[n].kind = K; o[n].item = (IT)->id; o[n].page = bd_page_index(d, (IT)->page); snprintf(o[n].text, sizeof o[n].text, __VA_ARGS__); n++; } } while (0)
  for (int i = 0; i < d->nstory; i++) {
    const BdLayout *l = bd_compose(ed->comp, d, d->story[i].id, 0);
    int h = bd_story_head(d, d->story[i].id);
    char told[4][32] = {""};
    int nt = 0;
    const BdStory *s = &d->story[i];
    for (int k = 0; h && k < s->n && nt < 4; k++) {                       /* fonts that are not here */
      BdCAttr a;
      if (k && s->c[k].ca == s->c[k - 1].ca && s->c[k].pa == s->c[k - 1].pa) continue;
      bd_cattr_resolve(d, s->c[k].ca, s->c[k].pa, &a);
      int seen = bd_font_has(a.family);
      for (int q = 0; q < nt; q++) seen |= !strcmp(told[q], a.family);
      if (seen) continue;
      bd_copy(told[nt++], sizeof told[0], a.family);
      BdItem *it = bd_item(d, h);
      ADD(BD_P_FONT, it, T("フォント「%s」がないため代わりのフォントで表示しています", "Font \"%s\" is missing and replaced"), a.family);
    }
    if (!h || !l || l->overset < 0 || l->overset >= d->story[i].n - 1) continue;
    BdItem *it = bd_item(d, h);
    for (int g = 0; it->next && g < d->nitem; g++) it = bd_item(d, it->next);
    ADD(BD_P_OVERSET, it, T("テキストがあふれています (%d 文字)", "Overset text (%d characters)"), d->story[i].n - 1 - l->overset);
  }
  for (int i = 0; i < d->nitem; i++) {
    BdItem *it = &d->item[i];
    BdRect r;
    int pi = bd_page_index(d, it->page);
    if (it->hidden || it->table) continue;
    if (it->content == BD_C_IMAGE) {
      BdImage *im = bd_image(d, it->image);
      if (!im || !bd_blob_decode(im->blob)) ADD(BD_P_MISSING, it, "%s", T("画像が配置されていません", "Empty picture frame"));
      else if (72 / it->img_s < 200) ADD(BD_P_LOWRES, it, T("画像の解像度が低めです (%d ppi)", "Low picture resolution (%d ppi)"), (int)(72 / it->img_s));
    }
    bd_item_bounds(it, &r);
    double b = d->bleed + 1;
    if (pi >= 0 && !d->facing && (r.x > d->w + b || r.y > d->h + b || r.x + r.w < -b || r.y + r.h < -b)) ADD(BD_P_OUTSIDE, it, "%s", T("ページの外にあります", "Outside the page"));
  }
#undef ADD
  return n;
}

/* ── files ── */
static const char *base_name(const char *p) {
  const char *b = p;
  for (; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
  return b;
}
void bd_ed_set_doc(BdEd *ed, BdDoc *d, const char *path) {
  bd_doc_free(ed->doc);
  bd_doc_free(ed->dsnap);
  ed->dsnap = NULL;
  drop_undo(ed, 0);
  ed->npos = 0;
  ed->merge[0] = 0;
  ed->doc = d;
  bd_copy(ed->path, sizeof ed->path, path ? path : "");
  ed->dirty = 0;
  ed->nsel = 0;
  ed->text_item = 0;
  ed->pen_item = ed->thread_from = 0;
  ed->point = -1;
  ed->typing_ca = -1;
  ed->parent_edit = 0;
  ed->cur_page = 0;
  ed->drag = D_NONE;
  ed->cur_layer = d->layer[d->nlayer - 1].id;
  ed->def.fill = 0;
  ed->def.stroke = BD_SW_BLACK;
  ed->def.stroke_w = 1;
  ed->def_ca.color = BD_SW_BLACK;
  bd_composer_free(ed->comp);
  ed->comp = bd_composer_new();
  bd_tables_update(ed->comp, d);
  bd_proof(d);
  bd_ed_layout(ed);
  bd_ed_fit(ed, 0);
}
int bd_ed_open_memory(BdEd *ed, const void *data, size_t n, const char *name) {
  char err[120] = "IDML";
  static const uint8_t indd[] = {0x06, 0x06, 0xED, 0xF5, 0xD8, 0x1D, 0x46, 0xE5};
  if (n > 16 && !memcmp(data, indd, sizeof indd)) {
    bd_ed_status(ed, 1, "%s", T("INDD は非公開の形式なので読めません。InDesign で IDML に書き出してから開いてください", "INDD is a closed format. Export the file as IDML from InDesign and open that"));
    return 0;
  }
  int idml = bd_is_idml(data, n), lost = 0;
  BdDoc *d = idml ? bd_idml_load(data, n, name, &lost) : bd_doc_load(data, n, err, sizeof err);
  if (!d) {
    bd_ed_status(ed, 1, T("開けません: %s", "Cannot open: %s"), err);
    return 0;
  }
  if (idml) {                                                            /* saving goes to a file of our own */
    static const char *const ja[] = {"見つからない画像", "入れ子のオブジェクト", "脚注・注釈", "描画モードなどの効果", "回転・反転した画像", "枠をまたぐ表", "ページごとの寸法", "親ページの親", "7 色以上のグラデーション", "壊れた部分"};
    static const char *const en[] = {"missing pictures", "nested objects", "notes", "blend modes and effects", "turned pictures", "tables across frames", "different page sizes", "parents of parents", "gradients of 7 or more colours", "damaged parts"};
    char l[400] = "";
    for (int i = 0; i < 10; i++) if (lost >> i & 1) {
        if (l[0]) strcat(l, T("、", ", "));
        strcat(l, (ed->lang ? en : ja)[i]);
      }
    bd_ed_set_doc(ed, d, "");
    ed->dirty = 1;
    if (l[0]) bd_ed_status(ed, 1, T("%s を取り込みました。再現できないもの: %s", "Imported %s. Not reproduced: %s"), base_name(name), l);
    else bd_ed_status(ed, 0, T("%s を取り込みました", "Imported %s"), base_name(name));
    return 1;
  }
  bd_ed_set_doc(ed, d, name);
  bd_ed_status(ed, 0, T("%s を開きました", "Opened %s"), base_name(name));
  return 1;
}
int bd_ed_open(BdEd *ed, const char *path) {
  size_t n;
  uint8_t *d = bd_read_file(path, &n);
  if (!d) {
    bd_ed_status(ed, 1, T("%s を読めません", "Cannot read %s"), path);
    return 0;
  }
  int r = bd_ed_open_memory(ed, d, n, path);
  free(d);
  return r;
}
static int put_file(BdEd *ed, const char *path, const void *data, size_t n) {
  int ok = 1;
  if (ed->save_bytes) ed->save_bytes(ed, base_name(path), data, n);
  else ok = bd_write_file(path, data, n);
  if (ok) bd_ed_status(ed, 0, T("%s を保存しました", "Saved %s"), base_name(path));
  else bd_ed_status(ed, 1, T("%s に書き込めません", "Cannot write %s"), path);
  return ok;
}
int bd_ed_save(BdEd *ed, const char *path) {
  BdBuf b = {0};
  bd_doc_save(ed->doc, &b);
  int ok = put_file(ed, path, b.s, (size_t)b.n);
  bd_buf_free(&b);
  if (ok) {
    bd_copy(ed->path, sizeof ed->path, path);
    ed->dirty = 0;
    ed->merge[0] = 0;
  }
  return ok;
}
int bd_ed_place_image(BdEd *ed, const char *name, const void *data, size_t n, const BdPt *at) {
  bd_ed_begin(ed);
  BdDoc *d = ed->doc;
  int im = bd_image_add(d, base_name(name), data, n);
  if (!im) {
    bd_ed_rollback(ed);
    bd_ed_status(ed, 1, T("%s は対応していない画像です", "%s is not a supported picture"), base_name(name));
    return 0;
  }
  BdItem *it = ed->nsel == 1 ? bd_item(d, ed->sel[0]) : NULL;
  if (at || !it || it->content == BD_C_TEXT || it->shape == BD_LINE) {
    int pg = target_page(ed);
    BdRect m;
    bd_page_margins(d, pg, &m);
    BdBlob *b = bd_image(d, im)->blob;
    double s = BD_MIN(BD_MIN(m.w * 0.6 / b->w, m.h * 0.6 / b->h), 0.24), x = m.x + (m.w - b->w * s) / 2, y = m.y + (m.h - b->h * s) / 2;
    if (at) {
      BdPt w = bd_ed_world(ed, at->x, at->y);
      for (int i = 0; i < ed->nplace; i++) {
        BdPlace *p = &ed->place[i];
        if (w.x >= p->x && w.x < p->x + p->w && w.y >= p->y && w.y < p->y + p->h) {
          pg = p->page;
          x = w.x - p->x;
          y = w.y - p->y;
        }
      }
    }
    it = bd_item_add(d, pg, ed->cur_layer, BD_RECT, x, y, b->w * s, b->h * s);
  }
  it->content = BD_C_IMAGE;
  it->image = im;
  int id = it->id;
  bd_image_fit(d, it, 0);
  ed->nsel = 0;
  ed->text_item = 0;
  sel_put(ed, id);
  ed->tool = BD_T_SELECT;
  bd_ed_commit(ed, T("画像を配置", "Place picture"), NULL);
  bd_ed_status(ed, 0, T("%s を配置しました", "Placed %s"), base_name(name));
  return 1;
}
static int set_profile(BdEd *ed, const uint8_t *data, size_t n) {
  bd_ed_begin(ed);
  if (!bd_doc_profile(ed->doc, data, n)) {
    bd_ed_rollback(ed);
    bd_ed_status(ed, 1, "%s", T("CMYK の印刷用プロファイルではありません", "This is not a CMYK printing profile"));
    return 0;
  }
  bd_ed_commit(ed, data ? T("印刷プロファイル", "Printing profile") : T("プロファイルを外す", "Remove profile"), NULL);
  if (data) bd_ed_status(ed, 0, T("CMYK を「%s」で表示・書き出しします", "CMYK is shown and exported with \"%s\""), bd_profile_name(ed->doc));
  return 1;
}
static int c_icc(BdEd *ed, const BdArgs *a) {
  return c_place(ed, a);
}
static int c_icc_clear(BdEd *ed, const BdArgs *a) {
  (void)a;
  if (ed->doc->icc) set_profile(ed, NULL, 0);
  return 0;
}
int bd_ed_drop(BdEd *ed, const char *name, uint8_t *data, size_t n, const BdPt *at) {
  char fam[32];
  int r = 0;
  if (n > 20 && (data[0] == '{' || bd_is_idml(data, n) || (data[0] == 6 && data[1] == 6 && data[2] == 0xED))) r = bd_ed_open_memory(ed, data, n, name);
  else if (n > 4 && (!memcmp(data, "\0\1\0\0", 4) || !memcmp(data, "OTTO", 4) || !memcmp(data, "ttcf", 4) || !memcmp(data, "true", 4))) {
    r = bd_font_add_memory(data, n, fam, sizeof fam);
    data = NULL;
    if (r) bd_ed_status(ed, 0, T("フォント「%s」を追加しました", "Added font \"%s\""), fam);
    else bd_ed_status(ed, 1, "%s", T("フォントを読めません", "Cannot read this font"));
  } else if (n > 128 && !memcmp(data + 36, "acsp", 4)) r = set_profile(ed, data, n);
  else {
    const char *e = strrchr(name, '.');
    if (e && (!strcmp(e, ".csv") || !strcmp(e, ".tsv"))) {
      bd_ed_begin(ed);
      r = place_cells(ed, (char *)data);
      if (r) bd_ed_commit(ed, T("表を配置", "Place table"), NULL);
      else bd_ed_rollback(ed);
    } else if (e && (!strcmp(e, ".txt") || !strcmp(e, ".md"))) {
      char *u = (char *)data;
      char *(*g)(void) = ed->get_clipboard;
      (void)g;
      bd_ed_begin(ed);
      if (ed->text_item) insert_text(ed, u);
      else {
        BdRect m;
        int pg = target_page(ed), st = bd_story_add(ed->doc)->id;
        bd_page_margins(ed->doc, pg, &m);
        BdItem *it = bd_item_add(ed->doc, pg, ed->cur_layer, BD_RECT, m.x, m.y, m.w, m.h);
        it->content = BD_C_TEXT;
        it->story = st;
        int id = it->id;
        BdStory *s = bd_story(ed->doc, st);
        s->c[0].ca = bd_ca_intern(ed->doc, &ed->def_ca);
        bd_story_insert_utf8(s, 0, u, s->c[0].ca, s->c[0].pa, NULL);
        ed->nsel = 0;
        sel_put(ed, id);
      }
      bd_ed_commit(ed, T("テキストを配置", "Place text"), NULL);
      r = 1;
    } else r = bd_ed_place_image(ed, name, data, n, at);
  }
  free(data);
  return r;
}
static void out_name(BdEd *ed, const BdArgs *a, const char *ext, char *o, size_t cap) {
  if (bd_arg(a, "path", o, cap) && *o) return;
  char t[1024];
  bd_copy(t, sizeof t, ed->path[0] ? ed->path : ed->doc->title);
  char *dot = strrchr(t, '.');
  if (ed->path[0] && dot && dot > base_name(t)) *dot = 0;
  snprintf(o, cap, "%s%s", t, ext);
}
static int c_save(BdEd *ed, const BdArgs *a) {
  char p[1024];
  if (bd_arg(a, "path", p, sizeof p)) return bd_ed_save(ed, p) ? 1 : -2;
  if (ed->path[0] && !ed->save_bytes) return bd_ed_save(ed, ed->path) ? 1 : -2;
  if (ed->ui) ed->ui(ed, "file.save_as");
  return 0;
}
static int c_open(BdEd *ed, const BdArgs *a) {
  char p[1024];
  if (bd_arg(a, "path", p, sizeof p)) return bd_ed_open(ed, p) ? 0 : -2;
  if (ed->ui) ed->ui(ed, "file.open");
  return 0;
}
static int c_new(BdEd *ed, const BdArgs *a) {
  if (!*a->s && ed->ui) {
    ed->ui(ed, "file.new");
    return 0;
  }
  BdDocSetup s = {.w = bd_arg_num(a, "w", 595.276), .h = bd_arg_num(a, "h", 841.89), .m_t = bd_arg_num(a, "m_t", 42.5197), .m_b = bd_arg_num(a, "m_b", 42.5197), .m_in = bd_arg_num(a, "m_in", 42.5197), .m_out = bd_arg_num(a, "m_out", 42.5197), .bleed = bd_arg_num(a, "bleed", 8.50394), .gutter = bd_arg_num(a, "gutter", 14.1732), .cols = bd_arg_int(a, "cols", 1), .pages = bd_arg_int(a, "pages", 1), .facing = bd_arg_int(a, "facing", 0), .rtl = bd_arg_int(a, "rtl", 0)};
  BdDoc *d = bd_doc_new(&s);
  bd_arg(a, "title", d->title, sizeof d->title);
  if (!d->title[0]) bd_copy(d->title, sizeof d->title, T("名称未設定", "Untitled"));
  bd_ed_set_doc(ed, d, "");
  return 0;
}
static int c_place(BdEd *ed, const BdArgs *a) {
  char p[1024];
  size_t n;
  if (!bd_arg(a, "path", p, sizeof p)) {
    if (ed->ui) ed->ui(ed, "file.place");
    return 0;
  }
  uint8_t *d = bd_read_file(p, &n);
  if (!d) {
    bd_ed_status(ed, 1, T("%s を読めません", "Cannot read %s"), p);
    return -2;
  }
  return bd_ed_drop(ed, p, d, n, NULL) ? 0 : -2;
}
static int c_pdf(BdEd *ed, const BdArgs *a) {
  char p[1024];
  if (!*a->s && ed->ui) {
    ed->ui(ed, "export.pdf");
    return 0;
  }
  out_name(ed, a, ".pdf", p, sizeof p);
  BdPdfOpt o = {bd_arg_int(a, "marks", 0), bd_arg_int(a, "bleed", 0), bd_arg_int(a, "from", 1) - 1, bd_arg_int(a, "to", ed->doc->npage) - 1, bd_arg_int(a, "x", 0), bd_arg_int(a, "cmyk", 0)};
  int tr = o.x == 1 ? bd_pdf_transparent(ed->doc, o.from, o.to) : 0;
  if (tr) {
    bd_ed_status(ed, 1, T("%d ページに透明効果(不透明度・影・透過画像)があるため PDF/X-1a にできません。PDF/X-4 を使ってください", "Page %d has transparency (opacity, shadow or a transparent picture), which PDF/X-1a forbids. Use PDF/X-4"), tr);
    return -2;
  }
  size_t n;
  uint8_t *d = bd_export_pdf(ed->comp, ed->doc, &o, &n);
  int ok = put_file(ed, p, d, n);
  free(d);
  return ok ? 0 : -2;
}
static int c_idml(BdEd *ed, const BdArgs *a) {
  char p[1024];
  if (!*a->s && ed->ui) {
    ed->ui(ed, "export.idml");
    return 0;
  }
  out_name(ed, a, ".idml", p, sizeof p);
  size_t n;
  uint8_t *d = bd_idml_save(ed->doc, &n);
  int ok = put_file(ed, p, d, n);
  free(d);
  return ok ? 0 : -2;
}
static int c_png(BdEd *ed, const BdArgs *a) {
  char p[1024];
  if (!*a->s && ed->ui) {
    ed->ui(ed, "export.png");
    return 0;
  }
  out_name(ed, a, ".png", p, sizeof p);
  size_t n;
  uint8_t *d = bd_export_png(ed->comp, ed->doc, BD_CLAMP(bd_arg_int(a, "page", ed->cur_page + 1), 1, ed->doc->npage) - 1, bd_arg_num(a, "dpi", 150), &n);
  int ok = put_file(ed, p, d, n);
  free(d);
  return ok ? 0 : -2;
}
static int c_sample(BdEd *ed, const BdArgs *a) {
  BdDoc *d;
  bd_sample(&d, bd_arg_int(a, "n", 0));
  bd_ed_set_doc(ed, d, "");
  bd_ed_goto(ed, 1);
  bd_ed_fit(ed, 1);
  return 0;
}
static int c_sample2(BdEd *ed, const BdArgs *a) {
  (void)a;
  BdArgs b = {"n=1"};
  return c_sample(ed, &b);
}
static int c_font_add(BdEd *ed, const BdArgs *a) {
  char p[1024], f[32];
  if (!bd_arg(a, "path", p, sizeof p)) {
    if (ed->ui) ed->ui(ed, "file.place");
    return 0;
  }
  if (!bd_font_add_file(p, f, sizeof f)) return -2;
  bd_ed_status(ed, 0, T("フォント「%s」を追加しました", "Added font \"%s\""), f);
  return 0;
}
#define UI(fn, name) static int fn(BdEd *ed, const BdArgs *a) { (void)a; if (ed->ui) ed->ui(ed, name); return 0; }
UI(c_ui_saveas, "file.save_as") UI(c_ui_setup, "doc.setup") UI(c_ui_find, "edit.find") UI(c_ui_about, "help.about") UI(c_ui_keys, "help.keys") UI(c_ui_quit, "app.quit")

#define E BD_CF_EDIT
#define S BD_CF_SEL
#define M BD_CF_MERGE
const BdCommand bd_commands[] = {
  {"file.new", "新規ドキュメント…", "New Document…", "Ctrl+N", 0, c_new}, {"file.open", "開く…", "Open…", "Ctrl+O", 0, c_open},
  {"file.save", "保存", "Save", "Ctrl+S", 0, c_save}, {"file.save_as", "別名で保存…", "Save As…", "Ctrl+Shift+S", 0, c_ui_saveas},
  {"file.place", "配置(画像・テキスト・フォント)…", "Place Picture, Text or Font…", "Ctrl+D", 0, c_place}, {"font.add", "フォントを追加…", "Add Font…", "", 0, c_font_add},
  {"export.pdf", "PDF 書き出し…", "Export PDF…", "Ctrl+E", 0, c_pdf}, {"export.png", "PNG 書き出し…", "Export PNG…", "Ctrl+Shift+E", 0, c_png},
  {"doc.setup", "ドキュメント設定…", "Document Setup…", "Ctrl+Alt+P", 0, c_ui_setup}, {"doc.set", "ドキュメント設定", "Document Setup", "", E, c_doc_set}, {"app.quit", "終了", "Quit", "Ctrl+Q", 0, c_ui_quit},
  {"edit.undo", "取り消し", "Undo", "Ctrl+Z", 0, c_undo}, {"edit.redo", "やり直し", "Redo", "Ctrl+Shift+Z", 0, c_redo},
  {"edit.cut", "カット", "Cut", "Ctrl+X", E, c_cut}, {"edit.copy", "コピー", "Copy", "Ctrl+C", 0, c_copy}, {"edit.paste", "ペースト", "Paste", "Ctrl+V", E, c_paste}, {"edit.paste_place", "元の位置にペースト", "Paste in Place", "Ctrl+Shift+V", E, c_paste_place},
  {"edit.duplicate", "複製", "Duplicate", "Ctrl+Shift+D", E | S, c_duplicate}, {"edit.delete", "削除", "Delete", "Delete", E, c_delete}, {"edit.select_all", "すべてを選択", "Select All", "Ctrl+A", 0, c_select_all}, {"edit.deselect", "選択を解除", "Deselect All", "Ctrl+Shift+A", 0, c_deselect}, {"edit.select", "選択", "Select", "", 0, c_select},
  {"edit.find", "検索と置換…", "Find/Change…", "Ctrl+F", 0, c_ui_find}, {"find.next", "次を検索", "Find Next", "", 0, c_find}, {"find.replace", "置換", "Change", "", E, c_replace},
  {"item.set", "属性の変更", "Change Attributes", "", E | M, c_item_set}, {"item.add", "オブジェクトを作成", "Create Object", "", E, c_item_add}, {"item.nudge", "移動", "Move", "", E | S | M, c_nudge}, {"item.order", "重ね順", "Arrange", "", E | S, c_order},
  {"item.front", "最前面へ", "Bring to Front", "Ctrl+Shift+]", E | S, c_front}, {"item.forward", "前面へ", "Bring Forward", "Ctrl+]", E | S, c_forward}, {"item.backward", "背面へ", "Send Backward", "Ctrl+[", E | S, c_backward}, {"item.back", "最背面へ", "Send to Back", "Ctrl+Shift+[", E | S, c_back},
  {"item.group", "グループ化", "Group", "Ctrl+G", E | S, c_group}, {"item.ungroup", "グループ解除", "Ungroup", "Ctrl+Shift+G", E | S, c_ungroup}, {"item.lock", "ロック", "Lock", "Ctrl+L", E | S, c_lock}, {"item.unlock", "すべてのロックを解除", "Unlock All", "Ctrl+Alt+L", E, c_unlock},
  {"item.hide", "隠す", "Hide", "Ctrl+3", E | S, c_hide}, {"item.show", "すべて表示", "Show All", "Ctrl+Alt+3", E, c_show}, {"item.align", "整列", "Align", "", E | S, c_align}, {"item.rotate", "90° 回転", "Rotate 90°", "", E | S, c_rotate},
  {"item.fit", "画像をフレームに合わせる", "Fit Picture", "", E | S, c_fit}, {"item.fit_text", "フレームをテキストに合わせる", "Fit Frame to Text", "Ctrl+Alt+C", E | S, c_fit_text}, {"item.to_path", "パスに変換", "Convert to Path", "", E | S, c_to_path}, {"color.apply", "カラーを適用", "Apply Colour", "", E, c_color},
  {"text.set", "書式の変更", "Format Text", "", E | M, c_text_set}, {"text.toggle", "書式の変更", "Format Text", "", E, c_text_toggle}, {"text.bold", "太字", "Bold", "Ctrl+B", E, c_bold}, {"text.italic", "斜体", "Italic", "Ctrl+I", E, c_italic}, {"text.underline", "下線", "Underline", "Ctrl+U", E, c_underline},
  {"text.ruby", "ルビ…", "Ruby…", "Ctrl+Alt+R", E, c_ruby}, {"text.larger", "文字を大きく", "Larger", "Ctrl+Shift+.", E, c_size_up}, {"text.smaller", "文字を小さく", "Smaller", "Ctrl+Shift+,", E, c_size_down}, {"text.insert", "入力", "Insert Text", "", E, c_text_insert},
  {"text.pagenum", "ページ番号を挿入", "Insert Page Number", "Ctrl+Alt+N", E, c_pagenum}, {"text.colbreak", "段の改段", "Column Break", "", E, c_colbreak}, {"text.framebreak", "次のフレームへ", "Frame Break", "", E, c_framebreak},
  {"text.vertical", "縦組み / 横組み", "Vertical / Horizontal", "Ctrl+Alt+V", E, c_vertical}, {"text.placeholder", "サンプルテキストを流し込む", "Fill with Placeholder Text", "", E, c_placeholder}, {"text.thread", "テキストフレームを連結", "Thread Frames", "", E, c_thread}, {"text.unthread", "連結を解除", "Break Thread", "", E, c_unthread},
  {"export.idml", "IDML 書き出し (InDesign)…", "Export IDML (InDesign)…", "", 0, c_idml}, {"doc.icc", "印刷プロファイルを読み込む…", "Load Printing Profile…", "", 0, c_icc}, {"doc.icc_clear", "印刷プロファイルを外す", "Remove Printing Profile", "", 0, c_icc_clear},
  {"table.add", "表を作成…", "New Table…", "Ctrl+Alt+T", E, c_table_add}, {"table.insert", "行・列を挿入", "Insert Rows or Columns", "", E, c_table_insert}, {"table.delete", "行・列を削除", "Delete Rows or Columns", "", E, c_table_delete},
  {"table.row_above", "上に行を挿入", "Insert Row Above", "", E, c_row_above}, {"table.row_below", "下に行を挿入", "Insert Row Below", "", E, c_row_below}, {"table.col_left", "左に列を挿入", "Insert Column Left", "", E, c_col_left}, {"table.col_right", "右に列を挿入", "Insert Column Right", "", E, c_col_right},
  {"table.row_delete", "行を削除", "Delete Rows", "", E, c_row_delete}, {"table.col_delete", "列を削除", "Delete Columns", "", E, c_col_delete}, {"table.merge", "セルを結合", "Merge Cells", "", E, c_table_merge}, {"table.split", "セルの結合を解除", "Unmerge Cells", "", E, c_table_split},
  {"table.cell", "セルの属性", "Cell Attributes", "", E | M, c_table_cell}, {"table.border", "セルの罫線", "Cell Borders", "", E, c_table_border}, {"table.even_cols", "列の幅を揃える", "Distribute Columns", "", E, c_even_cols}, {"table.even_rows", "行の高さを揃える", "Distribute Rows", "", E, c_even_rows},
  {"table.head", "見出し行", "Header Rows", "", E, c_table_head}, {"table.from_text", "テキストを表に変換", "Convert Text to Table", "", E, c_table_from_text}, {"table.to_text", "表をテキストに変換", "Convert Table to Text", "", E, c_table_to_text},
  {"style.new", "新規スタイル", "New Style", "", E, c_style_new}, {"style.apply", "スタイルを適用", "Apply Style", "", E, c_style_apply}, {"style.redefine", "スタイルを再定義", "Redefine Style", "", E, c_style_redefine}, {"style.rename", "スタイル名を変更", "Rename Style", "", E, c_style_rename}, {"style.delete", "スタイルを削除", "Delete Style", "", E, c_style_delete},
  {"swatch.new", "新規スウォッチ", "New Swatch", "", E, c_swatch_new}, {"swatch.edit", "スウォッチの変更", "Edit Swatch", "", E | M, c_swatch_edit}, {"swatch.delete", "スウォッチを削除", "Delete Swatch", "", E, c_swatch_delete},
  {"page.add", "ページを追加", "Add Page", "Ctrl+Shift+P", E, c_page_add}, {"page.duplicate", "ページを複製", "Duplicate Page", "", E, c_page_dup}, {"page.delete", "ページを削除", "Delete Page", "", E, c_page_delete}, {"page.move", "ページを移動", "Move Page", "", E, c_page_move}, {"page.parent", "親ページを適用", "Apply Parent", "", E, c_page_parent},
  {"page.goto", "ページへ移動", "Go to Page", "", 0, c_goto}, {"page.next", "次のページ", "Next Page", "PageDown", 0, c_next}, {"page.prev", "前のページ", "Previous Page", "PageUp", 0, c_prev},
  {"parent.new", "新規親ページ", "New Parent", "", E, c_parent_new}, {"parent.edit", "親ページを編集", "Edit Parent", "", 0, c_parent_edit}, {"parent.delete", "親ページを削除", "Delete Parent", "", E, c_parent_delete},
  {"layer.new", "新規レイヤー", "New Layer", "", E, c_layer_new}, {"layer.delete", "レイヤーを削除", "Delete Layer", "", E, c_layer_delete}, {"layer.select", "レイヤーを選択", "Select Layer", "", 0, c_layer_select}, {"layer.set", "レイヤーの変更", "Change Layer", "", E, c_layer_set}, {"layer.move", "レイヤーを移動", "Move Layer", "", E, c_layer_move}, {"layer.take", "選択をこのレイヤーへ", "Move Selection Here", "", E | S, c_layer_take},
  {"guide.add", "ガイドを追加", "Add Guide", "", E, c_guide_add}, {"guides.clear", "ガイドをすべて削除", "Delete All Guides", "", E, c_guides_clear},
  {"view.fit", "ページ全体", "Fit Page", "Ctrl+0", 0, c_fit_page}, {"view.fit_spread", "スプレッド全体", "Fit Spread", "Ctrl+Alt+0", 0, c_fit_spread}, {"view.zoom_in", "ズームイン", "Zoom In", "Ctrl+=", 0, c_zoom_in}, {"view.zoom_out", "ズームアウト", "Zoom Out", "Ctrl+-", 0, c_zoom_out}, {"view.actual", "100%", "Actual Size", "Ctrl+1", 0, c_actual}, {"view.zoom", "表示倍率", "Zoom", "", 0, c_zoom},
  {"view.preview", "プレビュー", "Preview", "W", 0, c_v_preview}, {"view.guides", "ガイドと余白", "Guides and Margins", "Ctrl+;", 0, c_v_guides}, {"view.grid", "ベースライングリッド", "Baseline Grid", "Ctrl+Alt+'", 0, c_v_grid}, {"view.edges", "フレーム枠", "Frame Edges", "Ctrl+H", 0, c_v_edges}, {"view.rulers", "定規", "Rulers", "Ctrl+R", 0, c_v_rulers}, {"view.snap", "スナップ", "Snap", "Ctrl+Shift+;", 0, c_v_snap}, {"view.unit", "単位を切り替え", "Change Units", "", 0, c_unit}, {"view.lang", "English", "日本語", "", 0, c_lang},
  {"tool.set", "ツール", "Tool", "", 0, c_tool}, {"help.sample", "サンプル: 雑誌", "Sample: Magazine", "", 0, c_sample}, {"help.sample2", "サンプル: 縦組みの冊子", "Sample: Vertical Japanese", "", 0, c_sample2}, {"help.keys", "ショートカット一覧", "Keyboard Shortcuts", "F1", 0, c_ui_keys}, {"help.about", "bDesign について", "About bDesign", "", 0, c_ui_about}, {0}
};
#undef E
#undef S
#undef M
const BdCommand *bd_command(const char *id) {
  for (const BdCommand *c = bd_commands; c->id; c++) if (!strcmp(c->id, id)) return c;
  return NULL;
}
int bd_cmd(BdEd *ed, const char *id, const char *args) {
  const BdCommand *c = bd_command(id);
  BdArgs a = {args ? args : ""};
  if (!c) return -1;
  if (ed->drag) bd_ed_cancel(ed);
  if ((c->flags & BD_CF_SEL) && !ed->nsel) return 0;
  if (!(c->flags & BD_CF_EDIT)) return c->run(ed, &a);
  bd_ed_begin(ed);
  int r = c->run(ed, &a);
  if (r <= 0) {
    bd_doc_free(ed->doc);
    ed->doc = ed->dsnap;
    ed->dsnap = NULL;
    refresh(ed);
    return r;
  }
  char key[40];
  snprintf(key, sizeof key, "%s:%.20s", id, a.s);
  char *eq = strchr(key, '=');
  if (eq) *eq = 0;
  bd_ed_commit(ed, T(c->ja, c->en), c->flags & BD_CF_MERGE ? key : NULL);
  return r;
}
int bd_cmd_line(BdEd *ed, const char *line) {
  char id[48];
  int n = 0;
  while (*line == ' ') line++;
  while (line[n] && line[n] != ' ' && n < 47) {
    id[n] = line[n];
    n++;
  }
  id[n] = 0;
  while (line[n] == ' ') n++;
  return bd_cmd(ed, id, line + n);
}
int bd_script(BdEd *ed, const char *text, FILE *log) {
  int bad = 0, no = 0;
  while (*text) {
    const char *e = text;
    while (*e && *e != '\n') e++;
    size_t n = (size_t)(e - text);
    char *l = bd_alloc(n + 1);
    memcpy(l, text, n);
    no++;
    while (n && (l[n - 1] == '\r' || l[n - 1] == ' ')) l[--n] = 0;
    char *p = l;
    while (*p == ' ') p++;
    if (*p && *p != '#') {
      ed->status[0] = 0;
      ed->now += 10;
      int r = bd_cmd_line(ed, p);
      if (r < 0) {
        bad++;
        if (log) fprintf(log, "line %d: %s: %s\n", no, r == -1 ? "unknown command" : "failed", r == -1 ? p : ed->status);
      }
    }
    free(l);
    text = *e ? e + 1 : e;
  }
  return bad;
}

/* ════════ part 2: canvas and tools ════════ */
#define RULER 18
BdEd *bd_ed_new(void) {
  BdEd *ed = bd_alloc(sizeof *ed);
  BdDocSetup s = {.w = 595.276, .h = 841.89, .m_t = 42.5197, .m_b = 42.5197, .m_in = 42.5197, .m_out = 42.5197, .bleed = 8.50394, .gutter = 14.1732, .cols = 1, .pages = 1};
  ed->comp = bd_composer_new();
  ed->zoom = 1;
  ed->dpr = 1;
  ed->vw = 900;
  ed->vh = 700;
  ed->show_guides = ed->show_edges = ed->show_rulers = ed->snap = 1;
  ed->def_ca.color = BD_SW_BLACK;
  ed->def.sides = 6;
  BdDoc *d = bd_doc_new(&s);
  bd_copy(d->title, sizeof d->title, "名称未設定");
  bd_ed_set_doc(ed, d, "");
  return ed;
}
void bd_ed_free(BdEd *ed) {
  if (!ed) return;
  drop_undo(ed, 0);
  bd_doc_free(ed->doc);
  bd_doc_free(ed->dsnap);
  bd_doc_free(ed->clip);
  bd_doc_free(ed->clip_chars_doc);
  bd_composer_free(ed->comp);
  free(ed->sel);
  free(ed->place);
  free(ed->clip_text);
  free(ed->clip_chars);
  free(ed);
}
void bd_ed_layout(BdEd *ed) {
  const BdDoc *d = ed->doc;
  int n = 0;
  if (ed->parent_edit) {
    BdParent *p = bd_parent(d, ed->parent_edit);
    int k = d->facing ? p->npage : 1;
    BD_NEED(ed->place, ed->cplace, 2);
    for (int i = 0; i < k; i++) ed->place[n++] = (BdPlace) {
      p->page[i], i * d->w, 0, d->w, d->h, 0, i
    };
    ed->nplace = n;
    return;
  }
  BD_NEED(ed->place, ed->cplace, d->npage + 1);
  int spread = -1;
  for (int i = 0; i < d->npage; i++) {
    int side = bd_page_side(d, i), second = d->facing && i && side == (d->rtl ? 0 : 1);
    if (!second) spread++;
    ed->place[n++] = (BdPlace) {
      d->page[i].id, d->facing ? side * d->w : 0, spread * (d->h + 48), d->w, d->h, spread, side
    };
  }
  ed->nplace = n;
}
const BdPlace *bd_ed_place_of(const BdEd *ed, int page) {
  for (int i = 0; i < ed->nplace; i++) if (ed->place[i].page == page) return &ed->place[i];
  return NULL;
}
BdPt bd_ed_world(const BdEd *ed, double x, double y) {
  return (BdPt) {
    (x - ed->panx) / ed->zoom, (y - ed->pany) / ed->zoom
  };
}
BdPt bd_ed_view(const BdEd *ed, double x, double y) {
  return (BdPt) {
    x * ed->zoom + ed->panx, y * ed->zoom + ed->pany
  };
}
void bd_ed_resize(BdEd *ed, int vw, int vh, double dpr) {
  if (vw == ed->vw && vh == ed->vh && dpr == ed->dpr) return;
  ed->panx += (vw - ed->vw) / 2.0;
  ed->pany += (vh - ed->vh) / 2.0;
  ed->vw = vw;
  ed->vh = vh;
  ed->dpr = dpr;
  ed->rev++;
}
void bd_ed_zoom_at(BdEd *ed, double z, double x, double y) {
  z = BD_CLAMP(z, 0.05, 64);
  BdPt w = bd_ed_world(ed, x, y);
  ed->zoom = z;
  ed->panx = x - w.x * z;
  ed->pany = y - w.y * z;
  ed->rev++;
}
static void fit_rect(BdEd *ed, double x, double y, double w, double h, double pad) {
  double r = ed->show_rulers && !ed->preview ? RULER : 0;
  ed->zoom = BD_CLAMP(BD_MIN((ed->vw - r - 2 * pad) / w, (ed->vh - r - 2 * pad) / h), 0.05, 64);
  ed->panx = r + (ed->vw - r) / 2 - (x + w / 2) * ed->zoom;
  ed->pany = r + (ed->vh - r) / 2 - (y + h / 2) * ed->zoom;
  ed->rev++;
}
void bd_ed_fit(BdEd *ed, int spread) {
  const BdPlace *p = bd_ed_place_of(ed, target_page(ed));
  if (!p) return;
  double x0 = p->x, x1 = p->x + p->w;
  for (int i = 0; spread && i < ed->nplace; i++) if (ed->place[i].spread == p->spread) {
      x0 = BD_MIN(x0, ed->place[i].x);
      x1 = BD_MAX(x1, ed->place[i].x + ed->place[i].w);
    }
  fit_rect(ed, x0, p->y, x1 - x0, p->h, ed->vw < 600 ? 10 : 28);
}

/* ── geometry of items on the view ── */
static int item_view(const BdEd *ed, const BdItem *it, BdMat *m) {     /* item-local to view */
  const BdPlace *p = bd_ed_place_of(ed, it->page);
  BdMat q;
  if (!p) return 0;
  bd_item_matrix(it, &q);
  *m = bd_mat_mul((BdMat) {
    ed->zoom, 0, 0, ed->zoom, ed->panx + p->x * ed->zoom, ed->pany + p->y * ed->zoom
  }, q);
  return 1;
}
static double seg_dist(BdPt a, BdPt b, double x, double y) {
  double dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy, t = l > 0 ? BD_CLAMP(((x - a.x) * dx + (y - a.y) * dy) / l, 0, 1) : 0;
  return hypot(a.x + t * dx - x, a.y + t * dy - y);
}
static int item_hit(const BdEd *ed, const BdItem *it, double vx, double vy, double slack) {
  BdMat m;
  if (!item_view(ed, it, &m)) return 0;
  BdPt q = bd_mat_pt(bd_mat_inv(m), vx, vy);
  double tol = slack / ed->zoom + (it->stroke ? it->stroke_w / 2 : 0);
  if (q.x < -tol || q.y < -tol || q.x > it->w + tol || q.y > it->h + tol) return 0;
  if (it->content == BD_C_TEXT || it->content == BD_C_TABLE) return 1;
  BdPath p = {0};
  bd_item_outline(it, &p, 0.3 / ed->zoom);
  int in = 0, hit = 0;
  for (int s = 0; s < p.ns; s++) {
    int a = p.start[s], e = s + 1 < p.ns ? p.start[s + 1] : p.n;
    for (int i = a; i < e; i++) {
      BdPt u = p.p[i], v = p.p[i + 1 < e ? i + 1 : a];
      if ((i + 1 < e || p.closed[s]) && seg_dist(u, v, q.x, q.y) <= tol) hit = 1;
      if ((u.y > q.y) != (v.y > q.y) && q.x < (v.x - u.x) * (q.y - u.y) / (v.y - u.y) + u.x) in = !in;
    }
  }
  bd_path_free(&p);
  return hit || (in && (it->fill || it->content == BD_C_IMAGE) && it->shape != BD_LINE);
}
static BdItem *table_at(const BdEd *ed, const BdItem *t, double x, double y) {      /* the cell under a point, or the nearest */
  BdMat m;
  if (!item_view(ed, t, &m)) return NULL;
  BdPt q = bd_mat_pt(bd_mat_inv(m), x, y);
  const float *w = t->tw, *h = w + t->ncol + t->nrow;
  int r = 0, c = 0;
  double e = w[0], f = h[0];
  while (c < t->ncol - 1 && q.x >= e) e += w[++c];
  while (r < t->nrow - 1 && q.y >= f) f += h[++r];
  return bd_cell(ed->doc, t->id, r, c);
}
/* A line of the table under the pointer: column boundary 1..ncol, row boundary -1..-nrow, 0 none. */
static int table_line_at(BdEd *ed, double x, double y, int *table) {
  int text = ed->tool == BD_T_TEXT;
  BdItem *t = !text && ed->nsel == 1 ? bd_item(ed->doc, ed->sel[0]) : NULL;
  BdMat m;
  if (ed->preview || (!text && ed->tool != BD_T_SELECT)) return 0;
  for (int i = ed->doc->nitem - 1; text && !t && i >= 0; i--) if (ed->doc->item[i].content == BD_C_TABLE && visible_item(ed, &ed->doc->item[i]) && item_hit(ed, &ed->doc->item[i], x, y, 4)) t = &ed->doc->item[i];
  if (!t || t->content != BD_C_TABLE || !visible_item(ed, t) || !item_view(ed, t, &m)) return 0;
  BdPt q = bd_mat_pt(bd_mat_inv(m), x, y);
  double tol = 3 / ed->zoom, p = 0;
  *table = t->id;
  if (q.x < -tol || q.y < -tol || q.x > t->w + tol || q.y > t->h + tol) return 0;
  int c = 0, r = 0, hc = 0, hr = 0;
  for (; c < t->ncol; c++) if (fabs((p += t->tw[c]) - q.x) <= tol && (text || c + 1 < t->ncol)) hc = c + 1;
  for (p = 0; r < t->nrow; r++) if (fabs((p += t->tw[t->ncol + t->nrow + r]) - q.y) <= tol && (text || r + 1 < t->nrow)) hr = r + 1;
  BdItem *a = table_at(ed, t, x - 5, y), *b = table_at(ed, t, x + 5, y);
  if (hc && (a != b || hc == t->ncol)) return hc;                       /* not inside a merged cell */
  a = table_at(ed, t, x, y - 5), b = table_at(ed, t, x, y + 5);
  return hr && (a != b || hr == t->nrow) ? -hr : 0;
}
static BdItem *pick(BdEd *ed, double x, double y, int text_only) {
  BdDoc *d = ed->doc;
  for (int l = d->nlayer - 1; l >= 0; l--)
    for (int i = d->nitem - 1; i >= 0; i--) {
      BdItem *it = &d->item[i];
      if (it->layer != d->layer[l].id || it->table || !visible_item(ed, it) || (text_only && it->content != BD_C_TEXT && it->content != BD_C_TABLE)) continue;
      if (!item_hit(ed, it, x, y, 4)) continue;
      if (text_only && it->content == BD_C_TABLE) return table_at(ed, it, x, y);
      return it;
    }
  return NULL;
}
/* The frame that carries the handles: one item, or the box around several. */
static int handle_frame(const BdEd *ed, BdMat *m, double *w, double *h) {
  if (!ed->nsel || ed->text_item || ed->preview) return 0;
  if (ed->nsel == 1) {
    BdItem *it = bd_item(ed->doc, ed->sel[0]);
    if (!it || !item_view(ed, it, m)) return 0;
    *w = it->w;
    *h = it->h;
    return 1;
  }
  BdRect u = union_box(ed);
  *m = (BdMat) {
    ed->zoom, 0, 0, ed->zoom, ed->panx + u.x * ed->zoom, ed->pany + u.y * ed->zoom
  };
  *w = u.w;
  *h = u.h;
  return u.w > 0 || u.h > 0;
}
static BdPt handle_pos(const BdEd *ed, BdMat m, double w, double h, int k) {
  if (k == H_ROT) {
    return bd_mat_pt(m, w / 2, -26 / ed->zoom);
  }
  if (k == H_IN) return bd_mat_pt(m, 0, BD_MIN(14 / ed->zoom, h / 4));
  if (k == H_OUT) return bd_mat_pt(m, w, h - BD_MIN(14 / ed->zoom, h / 4));
  return bd_mat_pt(m, hx[k] * w, hy[k] * h);
}
static int handle_at(const BdEd *ed, double x, double y) {
  BdMat m;
  double w, h, best = 9;
  int hit = 0;
  if (ed->tool != BD_T_SELECT && ed->tool != BD_T_DIRECT) return 0;
  if (!handle_frame(ed, &m, &w, &h)) return 0;
  BdItem *it = ed->nsel == 1 ? bd_item(ed->doc, ed->sel[0]) : NULL;
  if (it && ed->tool == BD_T_DIRECT && it->shape == BD_PATH) return 0;
  for (int k = H_OUT; k >= H_NW; k--) {
    if (k >= H_IN && (!it || it->content != BD_C_TEXT)) continue;
    if (it && it->shape == BD_LINE && k != H_NW && k != H_NE && k != H_SE && k != H_SW && k != H_ROT) continue;
    if (it && it->shape == BD_LINE && k != H_ROT && (it->closed ? k == H_NW || k == H_SE : k == H_NE || k == H_SW)) continue;
    if ((k == H_N || k == H_S) && w * ed->zoom < 24) continue;
    if ((k == H_E || k == H_W) && h * ed->zoom < 24) continue;
    BdPt p = handle_pos(ed, m, w, h, k);
    double r = hypot(p.x - x, p.y - y);
    if (r < best) {
      best = r;
      hit = k;
    }
  }
  return hit;
}
static int point_at(const BdEd *ed, const BdItem *it, double x, double y) {
  BdMat m;
  int hit = -1;
  double best = 8;
  if (it->shape != BD_PATH || !item_view(ed, it, &m)) return -1;
  for (int i = 0; i < it->npt; i++)
    for (int k = 0; k < 3; k++) {
      BdPt q = k == 0 ? it->pt[i].p : k == 1 ? it->pt[i].in : it->pt[i].out;
      if (k && ((q.x == it->pt[i].p.x && q.y == it->pt[i].p.y) || ed->point / 3 != i || ed->point < 0)) continue;
      q = bd_mat_pt(m, q.x, q.y);
      double r = hypot(q.x - x, q.y - y) + (k ? 0 : 0.5);
      if (r < best) {
        best = r;
        hit = 3 * i + k;
      }
    }
  return hit;
}

/* ── snapping ── */
typedef struct {
  double v[1024];
  int n;
} Snaps;
static void snap_add(Snaps *s, double v) {
  if (s->n < 1024) s->v[s->n++] = v;
}
static void snap_targets(const BdEd *ed, Snaps *X, Snaps *Y, int skip_sel) {
  const BdDoc *d = ed->doc;
  const BdPlace *cp = NULL;
  BdPt w = bd_ed_world(ed, ed->dlast.x, ed->dlast.y);
  X->n = Y->n = 0;
  for (int i = 0; i < ed->nplace; i++) if (w.y >= ed->place[i].y - 24 && w.y < ed->place[i].y + ed->place[i].h + 24) {
      cp = &ed->place[i];
      break;
    }
  if (!cp) return;
  for (int i = 0; i < ed->nplace; i++) {
    const BdPlace *p = &ed->place[i];
    if (p->spread != cp->spread) continue;
    BdRect m;
    bd_page_margins(d, p->page, &m);
    snap_add(X, p->x);
    snap_add(X, p->x + p->w);
    snap_add(X, p->x + p->w / 2);
    snap_add(Y, p->y);
    snap_add(Y, p->y + p->h);
    snap_add(Y, p->y + p->h / 2);
    snap_add(X, p->x + m.x);
    snap_add(X, p->x + m.x + m.w);
    snap_add(Y, p->y + m.y);
    snap_add(Y, p->y + m.y + m.h);
    snap_add(X, p->x - d->bleed);
    snap_add(X, p->x + p->w + d->bleed);
    snap_add(Y, p->y - d->bleed);
    snap_add(Y, p->y + p->h + d->bleed);
    double cw = (m.w - d->gutter * (d->cols - 1)) / d->cols;
    for (int c = 1; c < d->cols; c++) {
      snap_add(X, p->x + m.x + c * (cw + d->gutter));
      snap_add(X, p->x + m.x + c * (cw + d->gutter) - d->gutter);
    }
    for (int g = 0; g < d->nguide; g++) if (d->guide[g].page == p->page) snap_add(d->guide[g].vertical ? X : Y, d->guide[g].pos + (d->guide[g].vertical ? p->x : p->y));
    for (int k = 0; k < d->nitem; k++) {
      const BdItem *it = &d->item[k];
      BdRect r;
      if (it->page != p->page || it->hidden || it->table || (skip_sel && bd_ed_selected(ed, it->id))) continue;
      bd_item_bounds(it, &r);
      for (int e = 0; e < 3; e++) {
        snap_add(X, p->x + r.x + r.w * e / 2);
        snap_add(Y, p->y + r.y + r.h * e / 2);
      }
    }
  }
}
static int snap1(const Snaps *s, const double *cand, int n, double tol, double *delta, double *at) {
  double best = tol;
  int hit = 0;
  for (int i = 0; i < s->n; i++) for (int k = 0; k < n; k++) if (fabs(s->v[i] - cand[k]) < best) {
        best = fabs(s->v[i] - cand[k]);
        *delta = s->v[i] - cand[k];
        *at = s->v[i];
        hit = 1;
      }
  return hit;
}
static void snap_box(BdEd *ed, BdRect r, int centres, double *dx, double *dy, int skip) {
  static Snaps X, Y;
  double tol = 6 / ed->zoom, a[3] = {r.x, r.x + r.w, r.x + r.w / 2}, b[3] = {r.y, r.y + r.h, r.y + r.h / 2};
  *dx = *dy = 0;
  ed->has_snapx = ed->has_snapy = 0;
  if (!ed->snap || (ed->dmods & BD_MOD_CTRL)) return;
  snap_targets(ed, &X, &Y, skip);
  ed->has_snapx = snap1(&X, a, centres ? 3 : 2, tol, dx, &ed->snapx.x);
  ed->has_snapy = snap1(&Y, b, centres ? 3 : 2, tol, dy, &ed->snapy.x);
}
static BdPt snap_pt(BdEd *ed, double wx, double wy, int skip) {
  double dx, dy;
  snap_box(ed, (BdRect) {
    wx, wy, 0, 0
  }, 0, &dx, &dy, skip);
  return (BdPt) {
    wx + dx, wy + dy
  };
}
static const BdPlace *place_near(const BdEd *ed, double wx, double wy) {
  const BdPlace *b = NULL;
  double best = 1e18;
  for (int i = 0; i < ed->nplace; i++) {
    const BdPlace *p = &ed->place[i];
    double dx = BD_MAX(BD_MAX(p->x - wx, wx - p->x - p->w), 0), dy = BD_MAX(BD_MAX(p->y - wy, wy - p->y - p->h), 0);
    if (hypot(dx, dy) < best) {
      best = hypot(dx, dy);
      b = p;
    }
  }
  return b;
}
static int guide_at(const BdEd *ed, double x, double y) {
  if (!ed->show_guides || ed->preview) return -1;
  for (int i = 0; i < ed->doc->nguide; i++) {
    const BdGuide *g = &ed->doc->guide[i];
    const BdPlace *p = bd_ed_place_of(ed, g->page);
    if (!p) continue;
    BdPt a = bd_ed_view(ed, p->x + (g->vertical ? g->pos : 0), p->y + (g->vertical ? 0 : g->pos));
    if (g->vertical ? fabs(a.x - x) < 4 && y >= a.y && y <= a.y + p->h * ed->zoom : fabs(a.y - y) < 4 && x >= a.x && x <= a.x + p->w * ed->zoom) return i;
  }
  return -1;
}

/* ── gestures ── */
static int text_point(BdEd *ed, int frame, double x, double y) {
  BdItem *it = bd_item(ed->doc, frame);
  BdMat m;
  if (!it || !item_view(ed, it, &m)) return ed->caret;
  BdPt q = bd_mat_pt(bd_mat_inv(m), x, y);
  return bd_text_hit(ed->doc, bd_compose(ed->comp, ed->doc, it->story, it->page), frame, q.x, q.y);
}
static int char_class(uint32_t c) {
  if (c == ' ' || c == '\t' || c == '\n' || c == 0x3000) return 0;
  if (c >= 0x3041 && c <= 0x309F) return 2;
  if ((c >= 0x30A0 && c <= 0x30FF)) return 3;
  if (c >= 0x4E00 && c <= 0x9FFF) return 4;
  if (c < 0x80 && !((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '\'')) return 5;
  return c >= 0x3000 && c <= 0x303F ? 5 : 1;
}
static void set_page_from(BdEd *ed, const BdItem *it) {
  int i = bd_page_index(ed->doc, it->page);
  if (i >= 0) ed->cur_page = i;
}
static void start_drag(BdEd *ed, int kind, double x, double y) {
  ed->drag = kind;
  ed->d0 = ed->dlast = (BdPt) {
    x, y
  };
  ed->moved = 0;
}
static int start_line_drag(BdEd *ed, double x, double y) {
  int t, k = table_line_at(ed, x, y, &t);
  if (!k) return 0;
  start_drag(ed, D_CELLS, x, y);
  ed->dhandle = k;
  ed->dguide = t;
  return 1;
}
static BdItem *new_item(BdEd *ed, int tool, double wx, double wy) {
  const BdPlace *p = place_near(ed, wx, wy);
  int shape = tool == BD_T_LINE ? BD_LINE : tool == BD_T_ELLIPSE ? BD_ELLIPSE : tool == BD_T_POLYGON ? BD_POLYGON : BD_RECT;
  int story = tool == BD_T_TEXT ? bd_story_add(ed->doc)->id : 0;
  BdItem *it = bd_item_add(ed->doc, p->page, ed->cur_layer, shape, wx - p->x, wy - p->y, 0, 0);
  if (story) {
    BdStory *s = bd_story(ed->doc, story);
    it->content = BD_C_TEXT;
    it->story = story;
    s->c[0].ca = bd_ca_intern(ed->doc, &ed->def_ca);
  } else if (tool == BD_T_FRAME) it->content = BD_C_IMAGE;
  else {
    it->fill = shape == BD_LINE ? 0 : ed->def.fill;
    it->stroke = ed->def.stroke ? ed->def.stroke : shape == BD_LINE || !it->fill ? BD_SW_BLACK : 0;
    it->stroke_w = ed->def.stroke_w;
    if (shape == BD_POLYGON) {
      it->sides = ed->def.sides ? ed->def.sides : 6;
      it->star = ed->def.star;
    }
  }
  int pi = bd_page_index(ed->doc, p->page);
  if (pi >= 0) ed->cur_page = pi;
  ed->nsel = 0;
  sel_put(ed, it->id);
  return it;
}
static void pen_finish(BdEd *ed) {
  BdItem *it = bd_item(ed->doc, ed->pen_item);
  ed->pen_item = 0;
  if (it && it->npt < 2) {
    bd_ed_begin(ed);
    bd_item_remove(ed->doc, it->id);
    bd_ed_commit(ed, T("パス", "Path"), NULL);
  }
  ed->rev++;
}
void bd_ed_cancel(BdEd *ed) {
  if (ed->drag) {
    if (ed->dsnap) bd_ed_rollback(ed);
    ed->drag = D_NONE;
    ed->has_snapx = ed->has_snapy = 0;
    ed->rev++;
  }
}
static int over_ruler(const BdEd *ed, double x, double y) {
  if (!ed->show_rulers || ed->preview) return 0;
  return y < RULER && x >= RULER ? 1 : x < RULER && y >= RULER ? 2 : 0;
}
void bd_ed_down(BdEd *ed, double x, double y, int button, int mods, int clicks) {
  if (ed->drag) return;
  ed->dmods = mods;
  ed->rev++;
  BdPt w = bd_ed_world(ed, x, y);
  if (button == 1 || ed->space_pan || ed->tool == BD_T_HAND) {
    start_drag(ed, D_PAN, x, y);
    return;
  }
  if (button) return;
  int rul = over_ruler(ed, x, y);
  if (rul) {
    start_drag(ed, D_GUIDE, x, y);
    ed->dguide = -rul;
    return;
  }
  BdItem *it;
  if (ed->thread_from) {                         /* a loaded out port: thread into a frame, or draw one */
    int from = ed->thread_from;
    it = pick(ed, x, y, 0);
    ed->thread_from = 0;
    if (it && it->id != from) {
      int to = it->id;
      bd_ed_begin(ed);
      if (thread(ed, from, to)) {
        bd_ed_commit(ed, T("テキストフレームを連結", "Thread Frames"), NULL);
        bd_ed_select(ed, to, 0);
        bd_ed_status(ed, 0, "%s", T("フレームを連結しました", "Frames threaded"));
      } else {
        bd_ed_rollback(ed);
        bd_ed_status(ed, 1, "%s", T("このフレームには連結できません", "These frames cannot be threaded"));
      }
      return;
    }
    if (it) return;
    bd_ed_begin(ed);
    BdItem *a = bd_item(ed->doc, from);
    if (!a || a->next) {
      bd_ed_rollback(ed);
      return;
    }
    BdPt s = snap_pt(ed, w.x, w.y, 0);
    BdItem *n = new_item(ed, BD_T_RECT, s.x, s.y);
    n->fill = n->stroke = 0;
    thread(ed, from, n->id);
    start_drag(ed, D_CREATE, x, y);
    ed->dbox = (BdRect) {
      s.x, s.y, 0, 0
    };
    return;
  }
  switch (ed->tool) {
  case BD_T_ZOOM:
    start_drag(ed, D_MARQUEE, x, y);
    return;
  case BD_T_EYEDROP:
    it = pick(ed, x, y, 0);
    if (!it) return;
    {
      BdItem s = *it;
      ed->def.fill = s.fill;
      ed->def.stroke = s.stroke;
      ed->def.stroke_w = s.stroke_w;
      if (!ed->nsel || bd_ed_selected(ed, s.id)) {
        bd_ed_status(ed, 0, "%s", T("塗りと線を取得しました", "Picked up fill and stroke"));
        return;
      }
      bd_ed_begin(ed);
      for (int i = 0; i < ed->nsel; i++) {
        BdItem *o = bd_item(ed->doc, ed->sel[i]);
        o->fill = s.fill;
        o->fill_tint = s.fill_tint;
        o->fill_angle = s.fill_angle;
        o->stroke = s.stroke;
        o->stroke_tint = s.stroke_tint;
        o->stroke_w = s.stroke_w;
        o->dash = s.dash;
        o->opacity = s.opacity;
        o->shadow = s.shadow;
        o->sh_x = s.sh_x;
        o->sh_y = s.sh_y;
        o->sh_blur = s.sh_blur;
        o->sh_opacity = s.sh_opacity;
        o->sh_color = s.sh_color;
      }
      bd_ed_commit(ed, T("スポイト", "Eyedropper"), NULL);
    }
    return;
  case BD_T_PEN: {
    it = bd_item(ed->doc, ed->pen_item);
    BdPt s = snap_pt(ed, w.x, w.y, 1);
    bd_ed_begin(ed);
    if (it) {
      const BdPlace *p = bd_ed_place_of(ed, it->page);
      BdPt q = {s.x - p->x - it->x, s.y - p->y - it->y};
      if (it->npt > 1 && hypot(it->pt[0].p.x - q.x, it->pt[0].p.y - q.y) * ed->zoom < 8) {
        it->closed = 1;
        it->fill = ed->def.fill;
        bd_item_fit_path(it);
        ed->pen_item = 0;
        bd_ed_commit(ed, T("パスを閉じる", "Close path"), NULL);
        return;
      }
      it->pt = realloc(it->pt, (size_t)(it->npt + 1) * sizeof *it->pt);
      if (!it->pt) abort();
      it->pt[it->npt++] = (BdAnchor) {
        q, q, q
      };
    } else {
      const BdPlace *p = place_near(ed, s.x, s.y);
      it = bd_item_add(ed->doc, p->page, ed->cur_layer, BD_PATH, s.x - p->x, s.y - p->y, 0, 0);
      it->pt = bd_alloc(sizeof *it->pt);
      it->npt = 1;
      it->closed = 0;
      it->stroke = ed->def.stroke ? ed->def.stroke : BD_SW_BLACK;
      it->stroke_w = ed->def.stroke_w;
      ed->pen_item = it->id;
    }
    ed->nsel = 0;
    sel_put(ed, it->id);
    start_drag(ed, D_PEN, x, y);
    return;
  }
  case BD_T_TEXT:
    if (start_line_drag(ed, x, y)) return;
    it = pick(ed, x, y, 1);
    if (it) {
      int c = text_point(ed, it->id, x, y), same = ed->text_item && bd_ed_story(ed)->id == it->story, anchor = ed->anchor;
      set_page_from(ed, it);
      bd_ed_begin_text(ed, it->id, c);
      BdStory *s = bd_ed_story(ed);
      if ((mods & BD_MOD_SHIFT) && same) ed->anchor = anchor;
      if (clicks == 2) {
        int k = char_class(s->c[c].cp), a = c, b = c;
        while (a > 0 && char_class(s->c[a - 1].cp) == k && s->c[a - 1].cp != '\n') a--;
        while (b < s->n - 1 && char_class(s->c[b].cp) == k && s->c[b].cp != '\n') b++;
        ed->anchor = a;
        ed->caret = b;
      } else if (clicks > 2) {
        ed->anchor = bd_para_start(s, c);
        ed->caret = bd_para_end(s, c);
      }
      if (clicks < 2) start_drag(ed, D_TEXT, x, y);
      return;
    }
    bd_ed_end_text(ed);
    __attribute__((fallthrough));                 /* draw a frame */
  case BD_T_LINE:
  case BD_T_FRAME:
  case BD_T_RECT:
  case BD_T_ELLIPSE:
  case BD_T_POLYGON: {
    bd_ed_begin(ed);
    BdPt s = snap_pt(ed, w.x, w.y, 0);
    new_item(ed, ed->tool, s.x, s.y);
    start_drag(ed, D_CREATE, x, y);
    ed->dbox = (BdRect) {
      s.x, s.y, 0, 0
    };
    return;
  }
  }
  /* selection and direct selection */
  int h = handle_at(ed, x, y);
  if (h == H_OUT || h == H_IN) {
    BdItem *t = bd_item(ed->doc, ed->sel[0]);
    int other = h == H_OUT ? t->next : t->prev;
    if (other) {
      bd_ed_select(ed, other, 0);
      set_page_from(ed, bd_item(ed->doc, other));
    } else if (h == H_OUT) {
      ed->thread_from = t->id;
      bd_ed_status(ed, 0, "%s", T("続きを流し込むフレームをクリック、または空白でドラッグ", "Click the frame to continue in, or drag a new one"));
    }
    return;
  }
  if (h) {
    start_drag(ed, h == H_ROT ? D_ROTATE : D_RESIZE, x, y);
    ed->dhandle = h;
    return;
  }
  if (start_line_drag(ed, x, y)) return;
  BdItem *one = ed->nsel == 1 ? bd_item(ed->doc, ed->sel[0]) : NULL;
  if (ed->tool == BD_T_DIRECT && one) {
    int k = point_at(ed, one, x, y);
    if (k >= 0) {
      if (mods & BD_MOD_ALT && k % 3 == 0) {     /* corner <-> smooth */
        bd_ed_begin(ed);
        BdAnchor *a = &one->pt[k / 3], *n = &one->pt[(k / 3 + 1) % one->npt], *p = &one->pt[(k / 3 + one->npt - 1) % one->npt];
        if (a->in.x != a->p.x || a->in.y != a->p.y || a->out.x != a->p.x || a->out.y != a->p.y) a->in = a->out = a->p;
        else {
          double dx = (n->p.x - p->p.x) / 6, dy = (n->p.y - p->p.y) / 6;
          a->in = (BdPt) {
            a->p.x - dx, a->p.y - dy
          };
          a->out = (BdPt) {
            a->p.x + dx, a->p.y + dy
          };
        }
        bd_item_fit_path(one);
        bd_ed_commit(ed, T("ポイントの種類", "Convert point"), NULL);
        ed->point = k;
        return;
      }
      ed->point = k;
      start_drag(ed, D_POINT, x, y);
      return;
    }
  }
  it = pick(ed, x, y, 0);
  if (it && clicks == 2 && ed->tool == BD_T_SELECT) {
    if (it->content == BD_C_TABLE) it = table_at(ed, it, x, y);
    if (it->content == BD_C_TEXT) {
      bd_ed_begin_text(ed, it->id, text_point(ed, it->id, x, y));
      return;
    }
    if (it->content == BD_C_IMAGE || it->shape == BD_PATH) {
      int id = it->id;
      ed->tool = BD_T_DIRECT;
      bd_ed_select(ed, id, 0);
      return;
    }
  }
  if (!it) {
    int g = guide_at(ed, x, y);
    if (g >= 0) {
      start_drag(ed, D_GUIDE, x, y);
      ed->dguide = g;
      return;
    }
    if (!(mods & BD_MOD_SHIFT)) bd_ed_select(ed, 0, 0);
    const BdPlace *p = place_near(ed, w.x, w.y);
    int pi = p ? bd_page_index(ed->doc, p->page) : -1;
    if (pi >= 0) ed->cur_page = pi;
    start_drag(ed, D_MARQUEE, x, y);
    return;
  }
  set_page_from(ed, it);
  if (mods & BD_MOD_SHIFT) bd_ed_select(ed, it->id, 1);
  else if (!bd_ed_selected(ed, it->id)) bd_ed_select(ed, it->id, 0);
  if (!bd_ed_selected(ed, it->id)) return;
  start_drag(ed, ed->tool == BD_T_DIRECT && it->content == BD_C_IMAGE && it->image ? D_CONTENT : D_MOVE, x, y);
}

static BdPt rotv(double x, double y, double deg) {
  double a = deg * BD_PI / 180;
  return (BdPt) {
    x * cos(a) - y * sin(a), x * sin(a) + y * cos(a)
  };
}
static void do_resize(BdEd *ed, double x, double y) {
  int k = ed->dhandle, shift = ed->dmods & BD_MOD_SHIFT, alt = ed->dmods & BD_MOD_ALT;
  double sx = hx[k] * 2 - 1, sy = hy[k] * 2 - 1;                  /* which side moves: -1, 0, 1 */
  BdPt a = bd_ed_world(ed, ed->d0.x, ed->d0.y), b = bd_ed_world(ed, x, y);
  if (ed->nsel == 1) {
    const BdItem *o = bd_item(ed->dsnap, ed->sel[0]);
    BdItem *it = bd_item(ed->doc, ed->sel[0]);
    const BdPlace *p = bd_ed_place_of(ed, o->page);
    if (o->rot == 0 && !shift) {
      double ex = p->x + o->x + hx[k] * o->w + b.x - a.x, ey = p->y + o->y + hy[k] * o->h + b.y - a.y;
      BdPt s = snap_pt(ed, ex, ey, 1);
      if (sx != 0) b.x += s.x - ex;
      else ed->has_snapx = 0;
      if (sy != 0) b.y += s.y - ey;
      else ed->has_snapy = 0;
    } else ed->has_snapx = ed->has_snapy = 0;
    BdPt d = rotv(b.x - a.x, b.y - a.y, -o->rot);
    double w = o->w + sx * d.x * (alt ? 2 : 1), h = o->h + sy * d.y * (alt ? 2 : 1), min = o->shape == BD_LINE ? 0 : 1;
    if (o->shape == BD_LINE) {                   /* an end point may cross the other one */
      int flip = (w < 0) != (h < 0);
      if (shift) {
        if (fabs(w) > fabs(h) * 2) h = 0;
        else if (fabs(h) > fabs(w) * 2) w = 0;
        else h = copysign(fabs(w), h);
      }
      double lx = w < 0 ? (sx > 0 ? o->x + w : o->x + o->w) : (sx > 0 ? o->x : o->x + o->w - w), ly = h < 0 ? (sy > 0 ? o->y + h : o->y + o->h) : (sy > 0 ? o->y : o->y + o->h - h);
      it->closed = o->closed ^ flip;
      if (o->rot == 0) {
        bd_item_resize(it, lx, ly, fabs(w), fabs(h));
        return;
      }
      w = fabs(w);
      h = fabs(h);
      it->closed = o->closed;
    }
    w = BD_MAX(w, min);
    h = BD_MAX(h, min);
    if (shift && o->w > 0 && o->h > 0 && o->shape != BD_LINE) {
      double r = sx == 0 ? h / o->h : sy == 0 ? w / o->w : BD_MAX(w / o->w, h / o->h);
      w = o->w * r;
      h = o->h * r;
    }
    BdPt c = rotv(alt ? 0 : sx * (w - o->w) / 2, alt ? 0 : sy * (h - o->h) / 2, o->rot);
    double nx = o->x + o->w / 2 + c.x - w / 2, ny = o->y + o->h / 2 + c.y - h / 2;
    if (o->npt) memcpy(it->pt, o->pt, (size_t)o->npt * sizeof *o->pt);
    if (o->tw) memcpy(it->tw, o->tw, (size_t)(o->ncol + 2 * o->nrow) * sizeof *o->tw), it->th = o->th;
    it->w = o->w;
    it->h = o->h;
    bd_item_resize(it, nx, ny, w, h);
    if (o->content == BD_C_IMAGE && shift && o->w > 0) {          /* picture scales with a proportional resize */
      it->img_s = o->img_s * w / o->w;
      it->img_x = o->img_x * w / o->w;
      it->img_y = o->img_y * w / o->w;
    } else if (o->content == BD_C_IMAGE && !alt) {                 /* otherwise it stays where it is on the page */
      it->img_x = o->img_x - (sx < 0 ? o->w - w : 0);
      it->img_y = o->img_y - (sy < 0 ? o->h - h : 0);
    }
    return;
  }
  BdRect u = ed->dbox;
  double w = BD_MAX(u.w + sx * (b.x - a.x), 1), h = BD_MAX(u.h + sy * (b.y - a.y), 1), fx = sx ? w / BD_MAX(u.w, 1e-6) : 1, fy = sy ? h / BD_MAX(u.h, 1e-6) : 1;
  if (shift) fx = fy = sx == 0 ? fy : sy == 0 ? fx : BD_MAX(fx, fy);
  double ox = sx < 0 ? u.x + u.w : u.x, oy = sy < 0 ? u.y + u.h : u.y;
  for (int i = 0; i < ed->nsel; i++) {
    const BdItem *o = bd_item(ed->dsnap, ed->sel[i]);
    BdItem *it = bd_item(ed->doc, ed->sel[i]);
    const BdPlace *p = bd_ed_place_of(ed, o->page);
    if (!p) continue;
    double r = fmod(fabs(o->rot), 180), ix = r > 45 && r < 135 ? fy : fx, iy = r > 45 && r < 135 ? fx : fy;
    double cx = ox + (p->x + o->x + o->w / 2 - ox) * fx - p->x, cy = oy + (p->y + o->y + o->h / 2 - oy) * fy - p->y;
    if (o->npt) memcpy(it->pt, o->pt, (size_t)o->npt * sizeof *o->pt);
    if (o->tw) memcpy(it->tw, o->tw, (size_t)(o->ncol + 2 * o->nrow) * sizeof *o->tw), it->th = o->th;
    it->w = o->w;
    it->h = o->h;
    bd_item_resize(it, cx - o->w * ix / 2, cy - o->h * iy / 2, o->w * ix, o->h * iy);
    if (o->content == BD_C_IMAGE) {
      double s = BD_MAX(ix, iy);
      it->img_s = o->img_s * s;
      it->img_x = o->img_x * s;
      it->img_y = o->img_y * s;
    }
  }
}
static void rehome(BdEd *ed) {                   /* an item belongs to the page under its centre */
  for (int i = 0; i < ed->nsel; i++) {
    BdItem *it = bd_item(ed->doc, ed->sel[i]);
    const BdPlace *p = it ? bd_ed_place_of(ed, it->page) : NULL;
    if (!p) continue;
    double x = p->x + it->x + it->w / 2, y = p->y + it->y + it->h / 2;
    for (int k = 0; k < ed->nplace; k++) {
      const BdPlace *q = &ed->place[k];
      if (q == p || x < q->x || y < q->y || x >= q->x + q->w || y >= q->y + q->h) continue;
      if (x >= p->x && x < p->x + p->w && y >= p->y && y < p->y + p->h) break;
      it->x += p->x - q->x;
      it->y += p->y - q->y;
      it->page = q->page;
      break;
    }
  }
}
void bd_ed_move(BdEd *ed, double x, double y, int mods) {
  if (!ed->drag) {
    BdItem *h = ed->tool == BD_T_SELECT || ed->tool == BD_T_DIRECT || ed->thread_from ? pick(ed, x, y, 0) : NULL;
    int id = h ? h->id : 0;
    if (id != ed->hover_item) {
      ed->hover_item = id;
      ed->rev++;
    }
    if (ed->pen_item && ed->tool == BD_T_PEN) ed->rev++;
    ed->dlast = (BdPt) {
      x, y
    };
    return;
  }
  BdPt last = ed->dlast;
  ed->dlast = (BdPt) {
    x, y
  };
  ed->dmods = mods;
  if (ed->drag == D_PAN) {
    ed->panx += x - last.x;
    ed->pany += y - last.y;
    ed->rev++;
    return;
  }
  if (!ed->moved && hypot(x - ed->d0.x, y - ed->d0.y) < 3) return;
  int first = !ed->moved;
  ed->moved = 1;
  ed->rev++;
  BdPt a = bd_ed_world(ed, ed->d0.x, ed->d0.y), b = bd_ed_world(ed, x, y);
  switch (ed->drag) {
  case D_MOVE:
    if (first) {
      if (mods & BD_MOD_ALT) {
        bd_cmd(ed, "edit.duplicate", "dx=0 dy=0");
        ed->drag = D_MOVE;
      }
      bd_ed_begin(ed);
      ed->dbox = union_box(ed);
    }
    {
      double dx = b.x - a.x, dy = b.y - a.y, sx, sy;
      if (mods & BD_MOD_SHIFT) {
        if (fabs(dx) > fabs(dy)) dy = 0;
        else dx = 0;
      }
      BdRect r = ed->dbox;
      r.x += dx;
      r.y += dy;
      snap_box(ed, r, 1, &sx, &sy, 1);
      dx += sx;
      dy += sy;
      for (int i = 0; i < ed->nsel; i++) {
        const BdItem *o = bd_item(ed->dsnap, ed->sel[i]);
        BdItem *it = bd_item(ed->doc, ed->sel[i]);
        it->x = o->x + dx;
        it->y = o->y + dy;
      }
    }
    break;
  case D_RESIZE:
    if (first) {
      bd_ed_begin(ed);
      ed->dbox = union_box(ed);
    }
    do_resize(ed, x, y);
    break;
  case D_ROTATE: {
    if (first) {
      bd_ed_begin(ed);
      ed->dbox = union_box(ed);
    }
    BdPt c = {ed->dbox.x + ed->dbox.w / 2, ed->dbox.y + ed->dbox.h / 2};
    double g = (atan2(b.y - c.y, b.x - c.x) - atan2(a.y - c.y, a.x - c.x)) * 180 / BD_PI;
    const BdItem *o0 = bd_item(ed->dsnap, ed->sel[0]);
    if (mods & BD_MOD_SHIFT) g = round((o0->rot + g) / 15) * 15 - o0->rot;
    else g = round((o0->rot + g) * 2) / 2 - o0->rot;
    for (int i = 0; i < ed->nsel; i++) {
      const BdItem *o = bd_item(ed->dsnap, ed->sel[i]);
      BdItem *it = bd_item(ed->doc, ed->sel[i]);
      const BdPlace *p = bd_ed_place_of(ed, o->page);
      if (!p) continue;
      double px = o->x + o->w / 2 + p->x - c.x, py = o->y + o->h / 2 + p->y - c.y;
      BdPt q = rotv(px, py, g);
      it->x = o->x + q.x - px;
      it->y = o->y + q.y - py;
      it->rot = remainder(o->rot + g, 360);
    }
    ed->dangle = bd_item(ed->doc, ed->sel[0])->rot;
    break;
  }
  case D_CREATE: {
    BdItem *it = bd_item(ed->doc, ed->sel[0]);
    const BdPlace *p = bd_ed_place_of(ed, it->page);
    BdPt s = snap_pt(ed, b.x, b.y, 1);
    double ox = ed->dbox.x, oy = ed->dbox.y, w = s.x - ox, h = s.y - oy;
    if (mods & BD_MOD_SHIFT) {
      if (it->shape == BD_LINE) {
        double an = round(atan2(h, w) / (BD_PI / 4)) * (BD_PI / 4), l = hypot(w, h);
        w = l * cos(an);
        h = l * sin(an);
      } else {
        double m = BD_MAX(fabs(w), fabs(h));
        w = copysign(m, w);
        h = copysign(m, h);
      }
    }
    double x0 = w < 0 ? ox + w : ox, y0 = h < 0 ? oy + h : oy, W = fabs(w), H = fabs(h);
    if (mods & BD_MOD_ALT) {
      x0 = ox - W;
      y0 = oy - H;
      W *= 2;
      H *= 2;
    }
    if (it->shape == BD_LINE) it->closed = (w < 0) != (h < 0) && W > 1e-9 && H > 1e-9;
    it->x = x0 - p->x;
    it->y = y0 - p->y;
    it->w = W;
    it->h = H;
    break;
  }
  case D_MARQUEE:
    ed->dbox = (BdRect) {
      BD_MIN(a.x, b.x), BD_MIN(a.y, b.y), fabs(a.x - b.x), fabs(a.y - b.y)
    };
    break;
  case D_TEXT: {
    BdItem *it = pick(ed, x, y, 1);
    BdStory *s = bd_ed_story(ed);
    int f = it && s && it->story == s->id ? it->id : ed->text_item;
    const BdItem *from = bd_item(ed->doc, ed->text_item);
    if (it && from && from->table && it->table == from->table && (it->id != from->id || ed->cell_to)) {     /* marks whole cells */
      ed->cell_to = it->id;
      break;
    }
    ed->caret = text_point(ed, f, x, y);
    break;
  }
  case D_PEN: {
    BdItem *it = bd_item(ed->doc, ed->pen_item);
    const BdPlace *p = it ? bd_ed_place_of(ed, it->page) : NULL;
    if (!p) break;
    BdAnchor *k = &it->pt[it->npt - 1];
    k->out = (BdPt) {
      b.x - p->x - it->x, b.y - p->y - it->y
    };
    k->in = (BdPt) {
      2 * k->p.x - k->out.x, 2 * k->p.y - k->out.y
    };
    break;
  }
  case D_POINT: {
    BdItem *it = bd_item(ed->doc, ed->sel[0]);
    if (first) bd_ed_begin(ed);
    const BdItem *o = bd_item(ed->dsnap, ed->sel[0]);
    BdPt d = rotv(b.x - a.x, b.y - a.y, -o->rot);
    int i = ed->point / 3, k = ed->point % 3;
    if (i >= it->npt) break;
    BdAnchor q = o->pt[i];
    if (k == 0) {
      q.p.x += d.x, q.p.y += d.y, q.in.x += d.x, q.in.y += d.y, q.out.x += d.x, q.out.y += d.y;
    } else {
      BdPt *m = k == 1 ? &q.in : &q.out, *n = k == 1 ? &q.out : &q.in, u = q.p;
      double l = hypot(n->x - u.x, n->y - u.y), c0 = (m->x - u.x) * (n->y - u.y) - (m->y - u.y) * (n->x - u.x);
      int smooth = l > 1e-6 && fabs(c0) < 1e-3 * l * hypot(m->x - u.x, m->y - u.y) && !(mods & BD_MOD_ALT);
      m->x += d.x, m->y += d.y;
      double r = hypot(m->x - u.x, m->y - u.y);
      if (smooth && r > 1e-6) *n = (BdPt) {
        u.x - (m->x - u.x) * l / r, u.y - (m->y - u.y) * l / r
      };
    }
    it->pt[i] = q;
    break;
  }
  case D_CELLS: {
    if (first) bd_ed_begin(ed);
    const BdItem *o = bd_item(ed->dsnap, ed->dguide);
    BdItem *it = bd_item(ed->doc, ed->dguide);
    BdPt d = rotv(b.x - a.x, b.y - a.y, -o->rot);
    int k = ed->dhandle;
    if (k > 0) {
      double v = BD_MAX(d.x, 6 - o->tw[k - 1]), top = 0;
      if (k < o->ncol && !(mods & BD_MOD_SHIFT)) {                        /* Shift: the table grows instead */
        v = BD_MIN(v, o->tw[k] - 6);
        it->tw[k] = (float)(o->tw[k] - v);
      }
      it->tw[k - 1] = (float)(o->tw[k - 1] + v);
      for (int i = 0; i < o->ncol; i++) top += it->tw[i];
      BdPt c = rotv((top - o->w) / 2, 0, o->rot);                         /* the left side stays */
      it->x = o->x + c.x - (top - o->w) / 2;
      it->y = o->y + c.y;
      it->w = top;
    } else it->tw[o->ncol - k - 1] = (float)BD_MAX(o->tw[o->ncol + o->nrow - k - 1] + d.y, 4);
    break;
  }
  case D_CONTENT: {
    BdItem *it = bd_item(ed->doc, ed->sel[0]);
    if (first) bd_ed_begin(ed);
    const BdItem *o = bd_item(ed->dsnap, ed->sel[0]);
    BdPt d = rotv(b.x - a.x, b.y - a.y, -o->rot);
    it->img_x = o->img_x + d.x;
    it->img_y = o->img_y + d.y;
    break;
  }
  }
  bd_tables_update(ed->comp, ed->doc);
}
void bd_ed_up(BdEd *ed, double x, double y, int mods) {
  int k = ed->drag;
  if (!k) return;
  if (ed->moved) bd_ed_move(ed, x, y, mods);
  ed->drag = D_NONE;
  ed->has_snapx = ed->has_snapy = 0;
  ed->rev++;
  switch (k) {
  case D_MOVE:
  case D_RESIZE:
  case D_ROTATE:
    if (!ed->moved) break;
    if (k == D_MOVE) rehome(ed);
    bd_ed_commit(ed, k == D_MOVE ? T("移動", "Move") : k == D_RESIZE ? T("サイズ変更", "Resize") : T("回転", "Rotate"), NULL);
    break;
  case D_CREATE: {
    BdItem *it = bd_item(ed->doc, ed->sel[0]);
    if (!ed->moved || (it->w < 2 && it->h < 2)) {
      double w = it->content == BD_C_TEXT ? 200 : 100, h = it->shape == BD_LINE ? 0 : it->content == BD_C_TEXT ? 80 : 100;
      it->w = w;
      it->h = h;
    } else if (it->shape != BD_LINE) {
      it->w = BD_MAX(it->w, 2);
      it->h = BD_MAX(it->h, 2);
    }
    int id = it->id, text = it->content == BD_C_TEXT && !it->prev;
    bd_ed_commit(ed, T("オブジェクトを作成", "Create Object"), NULL);
    if (text) bd_ed_begin_text(ed, id, 0);
    else ed->tool = BD_T_SELECT;
    break;
  }
  case D_MARQUEE:
    if (ed->tool == BD_T_ZOOM) {
      if (ed->moved && ed->dbox.w > 1 && ed->dbox.h > 1) fit_rect(ed, ed->dbox.x, ed->dbox.y, ed->dbox.w, ed->dbox.h, 4);
      else bd_ed_zoom_at(ed, mods & BD_MOD_ALT ? ed->zoom / 1.5 : ed->zoom * 1.5, x, y);
    } else if (ed->moved) {
      BdRect r = ed->dbox;
      for (int i = 0; i < ed->doc->nitem; i++) {
        BdItem *it = &ed->doc->item[i];
        const BdPlace *p = bd_ed_place_of(ed, it->page);
        BdRect q;
        if (it->table || !visible_item(ed, it)) continue;
        bd_item_bounds(it, &q);
        q.x += p->x;
        q.y += p->y;
        if (q.x > r.x + r.w || q.x + q.w < r.x || q.y > r.y + r.h || q.y + q.h < r.y) continue;
        if (q.x <= r.x && q.y <= r.y && q.x + q.w >= r.x + r.w && q.y + q.h >= r.y + r.h) continue;   /* started inside a background */
        if (!bd_ed_selected(ed, it->id)) bd_ed_select(ed, it->id, 1);
      }
    }
    break;
  case D_GUIDE: {
    BdDoc *d = ed->doc;
    int vert = ed->dguide >= 0 ? d->guide[ed->dguide].vertical : ed->dguide == -2;
    if (!ed->moved) break;
    BdPt w = bd_ed_world(ed, x, y);
    const BdPlace *p = place_near(ed, w.x, w.y);
    int gone = over_ruler(ed, x, y) || x < 0 || y < 0;
    if (gone && ed->dguide < 0) break;
    bd_ed_begin(ed);
    if (gone) memmove(d->guide + ed->dguide, d->guide + ed->dguide + 1, (size_t)(d->nguide-- - ed->dguide - 1) * sizeof *d->guide);
    else {
      if (ed->dguide < 0) {
        BD_NEED(d->guide, d->cguide, d->nguide + 1);
        ed->dguide = d->nguide++;
      }
      d->guide[ed->dguide] = (BdGuide) {
        p->page, vert, vert ? w.x - p->x : w.y - p->y
      };
    }
    bd_ed_commit(ed, T("ガイド", "Guide"), NULL);
    break;
  }
  case D_PEN: {
    BdItem *it = bd_item(ed->doc, ed->pen_item);
    int keep = ed->pen_item;
    if (it) bd_item_fit_path(it);
    bd_ed_commit(ed, T("ペン", "Pen"), NULL);
    ed->pen_item = keep;
    break;
  }
  case D_POINT:
    if (!ed->moved) break;
    bd_item_fit_path(bd_item(ed->doc, ed->sel[0]));
    bd_ed_commit(ed, T("ポイントを移動", "Move point"), NULL);
    break;
  case D_CELLS:
    if (ed->moved) bd_ed_commit(ed, T("表の行と列", "Table rows and columns"), NULL);
    else if (ed->tool == BD_T_TEXT) {                                     /* a click on a line still means the cell */
      BdItem *t = bd_item(ed->doc, ed->dguide), *c = t ? table_at(ed, t, x, y) : NULL;
      if (c) bd_ed_begin_text(ed, c->id, text_point(ed, c->id, x, y));
    }
    break;
  case D_CONTENT:
    if (ed->moved) bd_ed_commit(ed, T("画像の位置", "Move picture"), NULL);
    break;
  }
}
int bd_ed_cursor(const BdEd *ed, double x, double y, int mods) {
  (void)mods;
  if (ed->drag == D_PAN || ed->space_pan || ed->tool == BD_T_HAND) return BD_CUR_HAND;
  if (ed->drag == D_CELLS) return ed->dhandle > 0 ? BD_CUR_EW : BD_CUR_NS;
  if (ed->drag == D_RESIZE) return ed->dhandle == H_E || ed->dhandle == H_W ? BD_CUR_EW : ed->dhandle == H_N || ed->dhandle == H_S ? BD_CUR_NS : BD_CUR_CROSS;
  if (ed->thread_from) return BD_CUR_CROSS;
  if (!ed->drag && over_ruler(ed, x, y)) return over_ruler(ed, x, y) == 1 ? BD_CUR_NS : BD_CUR_EW;
  int line = 0, table;
  if (!ed->drag && !handle_at(ed, x, y) && (line = table_line_at((BdEd *)ed, x, y, &table))) return line > 0 ? BD_CUR_EW : BD_CUR_NS;
  if (ed->tool == BD_T_TEXT) return pick((BdEd *)ed, x, y, 1) ? BD_CUR_TEXT : BD_CUR_CROSS;
  if (ed->tool != BD_T_SELECT && ed->tool != BD_T_DIRECT) return BD_CUR_CROSS;
  int h = handle_at(ed, x, y);
  if (h == H_E || h == H_W) return BD_CUR_EW;
  if (h == H_N || h == H_S) return BD_CUR_NS;
  if (h) return BD_CUR_HAND;
  int g = guide_at(ed, x, y);
  if (!ed->hover_item && g >= 0) return ed->doc->guide[g].vertical ? BD_CUR_EW : BD_CUR_NS;
  return BD_CUR_ARROW;
}
void bd_ed_wheel(BdEd *ed, double dx, double dy, double x, double y, int mods) {
  if (mods & (BD_MOD_CTRL | BD_MOD_ALT)) bd_ed_zoom_at(ed, ed->zoom * pow(1.15, dy), x, y);
  else {
    if (mods & BD_MOD_SHIFT) dx = dy, dy = 0;
    ed->panx += dx * 48;
    ed->pany += dy * 48;
    ed->rev++;
    BdPt w = bd_ed_world(ed, ed->vw / 2.0, ed->vh / 2.0);        /* keep the document within reach */
    double x0 = -ed->doc->w, x1 = ed->doc->w * 2, y1 = ed->nplace ? ed->place[ed->nplace - 1].y + ed->doc->h : 0;
    if (w.x < x0) ed->panx -= (x0 - w.x) * ed->zoom;
    if (w.x > x1) ed->panx += (w.x - x1) * ed->zoom;
    if (w.y < 0) ed->pany += w.y * ed->zoom;
    if (w.y > y1) ed->pany += (w.y - y1) * ed->zoom;
    if (!ed->text_item && !ed->nsel) {
      w = bd_ed_world(ed, ed->vw / 2.0, ed->vh / 2.0);
      const BdPlace *p = place_near(ed, w.x, w.y);
      int i = p ? bd_page_index(ed->doc, p->page) : -1;
      if (i >= 0) ed->cur_page = i;
    }
  }
}

/* ── typing ── */
static int word_step(const BdStory *s, int i, int dir) {
  if (dir > 0) {
    int k = char_class(s->c[i].cp);
    while (i < s->n - 1 && char_class(s->c[i].cp) == k) i++;
    while (i < s->n - 1 && char_class(s->c[i].cp) == 0) i++;
  } else {
    while (i > 0 && char_class(s->c[i - 1].cp) == 0) i--;
    if (i > 0) {
      int k = char_class(s->c[i - 1].cp);
      while (i > 0 && char_class(s->c[i - 1].cp) == k) i--;
    }
  }
  return i;
}
static int line_step(BdEd *ed, const BdLayout *l, int dir) {
  int li = ed->caret < l->ccx ? l->cline[ed->caret] : -1;
  if (li < 0) return ed->caret;
  if (ed->goal < 0) ed->goal = l->cx[ed->caret];
  li += dir;
  if (li < 0) return 0;
  if (li >= l->nl) return bd_ed_story(ed)->n - 1;
  const BdLine *n = &l->l[li];
  int best = n->start;
  for (int i = n->start; i < n->end; i++) if (fabs(l->cx[i] - ed->goal) < fabs(l->cx[best] - ed->goal)) best = i;
  return best;
}
int bd_ed_text_key(BdEd *ed, const char *key, int mods) {
  BdStory *s = bd_ed_story(ed);
  if (!s) return 0;
  const BdItem *cell = bd_item(ed->doc, ed->text_item);
  if (ed->cell_to && (!strcmp(key, "backspace") || !strcmp(key, "delete"))) return bd_cmd(ed, "edit.delete", "") >= 0;
  ed->cell_to = 0;
  if (cell->table && !strcmp(key, "tab") && !(mods & BD_MOD_CTRL)) {      /* the next cell; after the last one a new row */
    BdItem *t = bd_item(ed->doc, cell->table), *n = NULL;
    int id = cell->table, i = cell->row * t->ncol + cell->col, dir = mods & BD_MOD_SHIFT ? -1 : 1, e = t->nrow * t->ncol, nc = t->ncol;
    for (i += dir; i >= 0 && i < e; i += dir) if ((n = bd_cell(ed->doc, id, i / nc, i % nc)) != cell && n && n->row * nc + n->col == i) break;
    if (i < 0) return 1;
    if (i >= e) {
      bd_ed_begin(ed);
      if (!bd_table_insert(ed->doc, id, 1, e / nc, 1)) {
        bd_ed_rollback(ed);
        return 1;
      }
      bd_ed_commit(ed, T("下に行を挿入", "Insert Row Below"), NULL);
      n = bd_cell(ed->doc, id, e / nc, 0);
    }
    enter_cell(ed, n->id, 1);
    show_caret(ed);
    return 1;
  }
  const BdLayout *l = bd_compose(ed->comp, ed->doc, s->id, cell->page);
  int c = ed->caret, a, b, word = mods & BD_MOD_CTRL, keep_goal = 0;
  bd_ed_text_range(ed, &a, &b);
  if (cell->table && a == b && !s->vertical && !(mods & (BD_MOD_SHIFT | BD_MOD_CTRL))) {     /* arrows leave the cell at its ends */
    int li = c < l->ccx ? l->cline[c] : -1, r = cell->row, q = cell->col;
    if (!strcmp(key, "left") && c == 0) q--;
    else if (!strcmp(key, "right") && c == s->n - 1) q += cell->cspan;
    else if (!strcmp(key, "up") && li == 0) r--;
    else if (!strcmp(key, "down") && li == l->nl - 1) r += cell->rspan;
    BdItem *n = r != cell->row || q != cell->col ? bd_cell(ed->doc, cell->table, r, q) : NULL;
    if (n) {
      bd_ed_begin_text(ed, n->id, key[0] == 'r' || key[0] == 'd' ? 0 : bd_story(ed->doc, n->story)->n - 1);
      show_caret(ed);
      return 1;
    }
  }
  const char *k = key;
  if (s->vertical) k = !strcmp(key, "up") ? "left" : !strcmp(key, "down") ? "right" : !strcmp(key, "left") ? "down" : !strcmp(key, "right") ? "up" : key;
  if (!strcmp(k, "left") || !strcmp(k, "right")) {
    int dir = k[0] == 'r' ? 1 : -1;
    if (a != b && !(mods & BD_MOD_SHIFT)) c = dir > 0 ? b : a;
    else c = word ? word_step(s, c, dir) : BD_CLAMP(c + dir, 0, s->n - 1);
  } else if (!strcmp(k, "up") || !strcmp(k, "down")) {
    c = word ? (k[0] == 'u' ? bd_para_start(s, BD_MAX(c - 1, 0)) : BD_MIN(bd_para_end(s, c) + 1, s->n - 1)) : line_step(ed, l, k[0] == 'u' ? -1 : 1);
    keep_goal = !word;
  } else if (!strcmp(k, "home") || !strcmp(k, "end")) {
    int li = c < l->ccx ? l->cline[c] : -1;
    if (word || li < 0) c = k[0] == 'h' ? 0 : s->n - 1;
    else c = k[0] == 'h' ? l->l[li].start : BD_MAX(l->l[li].end - 1, l->l[li].start);
  } else if (!strcmp(k, "backspace") || !strcmp(k, "delete")) {
    if (a == b) {
      if (k[0] == 'b') a = word ? word_step(s, a, -1) : a - 1;
      else b = word ? word_step(s, b, 1) : b + 1;
    }
    a = BD_MAX(a, 0);
    b = BD_MIN(b, s->n - 1);
    if (a >= b) return 1;
    bd_ed_begin(ed);
    s = bd_ed_story(ed);
    int pa = s->c[bd_para_end(s, a)].pa;
    bd_story_delete(s, a, b - a);
    if (a > bd_para_start(s, a)) for (int i = a, e = bd_para_end(s, a); i <= e; i++) s->c[i].pa = pa;   /* joined paragraphs keep the first style */
    ed->caret = ed->anchor = a;
    ed->typing_ca = -1;
    bd_ed_commit(ed, T("削除", "Delete"), "erase");
    show_caret(ed);
    return 1;
  } else if (!strcmp(k, "enter")) {
    char t[8] = {0};
    bd_utf8_encode(mods & BD_MOD_SHIFT ? BD_CH_LINE : '\n', t);
    bd_ed_insert_text(ed, t);
    show_caret(ed);
    return 1;
  } else if (!strcmp(k, "tab")) {
    bd_ed_insert_text(ed, "\t");
    return 1;
  } else return 0;
  ed->caret = c;
  if (!(mods & BD_MOD_SHIFT)) ed->anchor = c;
  if (!keep_goal) ed->goal = -1;
  ed->typing_ca = -1;
  ed->merge[0] = 0;
  ed->rev++;
  show_caret(ed);
  return 1;
}
int bd_ed_caret_view(BdEd *ed, BdRect *r) {
  BdStory *s = bd_ed_story(ed);
  int f;
  BdPt a, b;
  BdMat m;
  if (!s || !bd_caret_line(ed->doc, bd_compose(ed->comp, ed->doc, s->id, bd_item(ed->doc, ed->text_item)->page), ed->caret, &f, &a, &b)) return 0;
  if (!item_view(ed, bd_item(ed->doc, f), &m)) return 0;
  a = bd_mat_pt(m, a.x, a.y);
  b = bd_mat_pt(m, b.x, b.y);
  *r = (BdRect) {
    BD_MIN(a.x, b.x), BD_MIN(a.y, b.y), fabs(b.x - a.x), fabs(b.y - a.y)
  };
  return 1;
}

/* ── painting; overlay coordinates are view pixels times dpr ── */
static uint32_t layer_color(const BdEd *ed, const BdItem *it) {
  BdLayer *l = bd_layer(ed->doc, it->layer);
  return l ? l->color : 0x4f9de8;
}
static void quad(BdCanvas *c, BdMat m, double x, double y, double w, double h, double width, uint32_t rgb, float a) {   /* outline (width > 0) or area */
  BdPath p = {0};
  BdPt q[4] = {bd_mat_pt(m, x, y), bd_mat_pt(m, x + w, y), bd_mat_pt(m, x + w, y + h), bd_mat_pt(m, x, y + h)};
  int straight = fabs(m.b) < 1e-9 && fabs(m.c) < 1e-9;
  for (int i = 0; i < 4; i++) {
    if (straight && width > 0) q[i].x = floor(q[i].x) + 0.5, q[i].y = floor(q[i].y) + 0.5;
    if (i) bd_path_line(&p, q[i].x, q[i].y);
    else bd_path_move(&p, q[i].x, q[i].y);
  }
  bd_path_close(&p);
  BdInk k = bd_ink_hex(rgb, a);
  if (width > 0) bd_stroke(c, &p, width, &k);
  else bd_fill(c, &p, &k);
  bd_path_free(&p);
}
static void vline(BdCanvas *c, double x, double y0, double y1, uint32_t rgb, float a, double w) {
  BdInk k = bd_ink_hex(rgb, a);
  bd_rect(c, floor(x), y0, BD_MAX(1, floor(w)), y1 - y0, &k);
}
static void hline(BdCanvas *c, double y, double x0, double x1, uint32_t rgb, float a, double w) {
  BdInk k = bd_ink_hex(rgb, a);
  bd_rect(c, x0, floor(y), x1 - x0, BD_MAX(1, floor(w)), &k);
}
static void draw_guides(BdEd *ed, BdCanvas *c, const BdPlace *p) {
  const BdDoc *d = ed->doc;
  double s = ed->dpr, z = ed->zoom * s;
  BdPt o = bd_ed_view(ed, p->x, p->y);
  double x = o.x * s, y = o.y * s, w = p->w * z, h = p->h * z;
  BdRect m;
  bd_page_margins(d, p->page, &m);
  if (ed->show_grid && d->grid_step * z > 3)
    for (double g = d->grid_start; g < p->h; g += d->grid_step) hline(c, y + g * z, x, x + w, 0x5aa9e6, 0.45f, s);
  if (!ed->show_guides) return;
  double cw = (m.w - d->gutter * (d->cols - 1)) / d->cols;
  for (int i = 1; i < d->cols; i++)
    for (int e = 0; e < 2; e++) vline(c, x + (m.x + i * (cw + d->gutter) - e * d->gutter) * z, y + m.y * z, y + (m.y + m.h) * z, 0x9a7be0, 0.55f, s);
  quad(c, BD_IDENT, x + m.x * z, y + m.y * z, m.w * z, m.h * z, s, 0xd957c8, 0.6f);
  for (int i = 0; i < d->nguide; i++) {
    if (d->guide[i].page != p->page || (ed->drag == D_GUIDE && ed->moved && i == ed->dguide)) continue;
    if (d->guide[i].vertical) vline(c, x + d->guide[i].pos * z, y, y + h, 0x17b8c8, 0.9f, s);
    else hline(c, y + d->guide[i].pos * z, x, x + w, 0x17b8c8, 0.9f, s);
  }
}
static BdMat dev(const BdEd *ed, BdMat m) {
  return bd_mat_mul((BdMat) {
    ed->dpr, 0, 0, ed->dpr, 0, 0
  }, m);
}
static void knob(BdCanvas *c, BdPt p, double r, uint32_t rgb, uint32_t fill) {
  BdInk k = bd_ink_hex(rgb, 1), f = bd_ink_hex(fill, 1);
  bd_rect(c, p.x - r, p.y - r, 2 * r, 2 * r, &k);
  bd_rect(c, p.x - r + 1, p.y - r + 1, 2 * r - 2, 2 * r - 2, &f);
}
static void disc(BdCanvas *c, BdPt p, double r, uint32_t rgb, uint32_t fill) {
  BdItem e;
  memset(&e, 0, sizeof e);
  e.shape = BD_ELLIPSE;
  for (int i = 0; i < 2; i++) {
    BdPath q = {0};
    e.w = e.h = 2 * (r - i * 1.2);
    bd_item_outline(&e, &q, 0.1);
    bd_path_transform(&q, (BdMat) {
      1, 0, 0, 1, p.x - e.w / 2, p.y - e.h / 2
    });
    BdInk k = bd_ink_hex(i ? fill : rgb, 1);
    bd_fill(c, &q, &k);
    bd_path_free(&q);
  }
}
static void draw_text_cursor(BdEd *ed, BdCanvas *c) {
  BdStory *s = bd_ed_story(ed);
  double k = ed->dpr;
  int a, b;
  if (!s) return;
  if (ed->cell_to) {
    Range q;
    cell_range(ed, &q);
    CELLS(&q, n) {
      BdMat m;
      if (item_view(ed, n, &m)) quad(c, dev(ed, m), 0, 0, n->w, n->h, 0, 0x3d8bff, 0.32f);
    }
    return;
  }
  const BdLayout *l = bd_compose(ed->comp, ed->doc, s->id, bd_item(ed->doc, ed->text_item)->page);
  bd_ed_text_range(ed, &a, &b);
  if (a != b)
    for (int i = 0; i < l->nl; i++) {
      const BdLine *n = &l->l[i];
      if (n->end <= a || n->start >= b) continue;
      BdItem *f = bd_item(ed->doc, n->frame);
      BdMat m;
      if (!f || !item_view(ed, f, &m)) continue;
      int e = BD_MIN(b, n->end), from = BD_MAX(a, n->start);
      double x0 = l->cx[from], x1 = e < n->end ? l->cx[e] : BD_MAX(l->cx[n->end - 1] + 3, x0 + 3);
      if (e == n->end && s->c[n->end - 1].cp != '\n') x1 = BD_MAX(x1, n->x1 < l->cx[n->end - 1] + 40 ? n->x1 : x1);
      BdRect r = bd_line_box(ed->doc, l, n, x0, x1);
      quad(c, dev(ed, m), r.x, r.y, r.w, r.h, 0, 0x3d8bff, 0.32f);
    }
  BdRect r;
  if (!bd_ed_caret_view(ed, &r)) return;
  if (ed->preedit[0]) {
    double px = BD_MAX(BD_MAX(r.h, r.w) * 0.8, 12) * k, w = bd_label_width(ed->preedit, px, 0);
    BdInk bg = bd_ink_hex(0xfffbe6, 1), fg = bd_ink_hex(0x1a1a1a, 1);
    bd_rect(c, r.x * k, r.y * k, w + 4 * k, px * 1.3, &bg);
    bd_label(c, ed->preedit, r.x * k + 2 * k, r.y * k + px, px, 0, &fg);
    bd_rect(c, r.x * k, r.y * k + px * 1.3 - k, w + 4 * k, k, &fg);
  } else if (fmod(ed->now, 1.0) < 0.6 || ed->drag == D_TEXT) {
    BdInk q = bd_ink_hex(0x111111, 1);
    if (r.w > r.h) bd_rect(c, r.x * k, floor(r.y * k), r.w * k, BD_MAX(1.5 * k, 1), &q);
    else bd_rect(c, floor(r.x * k), r.y * k, BD_MAX(1.5 * k, 1), r.h * k, &q);
  }
}
static double tick_step(double pts, double zoom, double min) {      /* smallest 1-2-5 step that is wide enough */
  double s = pts;
  for (int i = 0; s * zoom < min; i++) s *= i % 3 == 1 ? 2.5 : 2;
  while (s / 2 * zoom >= min * 1.2 && s > pts / 100) s /= 2;
  return s;
}
static void draw_rulers(BdEd *ed, BdCanvas *c) {
  static const double unit[BD_U_COUNT] = {72 / 25.4 * 10, 72, 72, 12, 72 / 25.4 / 4 * 20};
  double s = ed->dpr, R = RULER * s, z = ed->zoom, per = unit[ed->unit];
  BdInk bg = bd_ink_hex(0x26282c, 1), ln = bd_ink_hex(0x7d828a, 1), tx = bd_ink_hex(0xaeb3bb, 1), hi = bd_ink_hex(0x4f9de8, 0.8f);
  const BdPlace *p = bd_ed_place_of(ed, target_page(ed));
  if (!p) return;
  bd_rect(c, 0, 0, c->w, R, &bg);
  bd_rect(c, 0, 0, R, c->h, &bg);
  double step = tick_step(per, z, 44);
  BdPt o = bd_ed_view(ed, p->x, p->y);
  for (int v = 0; v < 2; v++) {
    double org = v ? o.y : o.x, end = v ? ed->vh : ed->vw;
    double first = floor((RULER - org) / z / (step / 5));
    for (double i = first; ; i++) {
      double at = org + i * step / 5 * z;
      if (at > end) break;
      if (at < RULER) continue;
      int major = fabs(fmod(i, 5)) < 0.5;
      double l = (major ? 9 : 4) * s;
      if (v) bd_rect(c, R - l, floor(at * s), l, 1, &ln);
      else bd_rect(c, floor(at * s), R - l, 1, l, &ln);
      if (!major) continue;
      char t[32];
      bd_unit_format(i * step / 5, ed->unit, t, sizeof t);
      char *e = t;
      while (*e && !((*e >= 'a' && *e <= 'z') && ed->unit != BD_U_PICA) && *e != 'Q' && *e != ' ') e++;
      if (ed->unit != BD_U_PICA) *e = 0;
      if (v) {
        double y = at * s + 9 * s;
        for (char *q = t; *q; q++, y += 8 * s) {
          char one[2] = {*q, 0};
          bd_label(c, one, 2 * s, y, 8.5 * s, 0, &tx);
        }
      } else bd_label(c, t, at * s + 3 * s, 8.5 * s, 8.5 * s, 0, &tx);
    }
  }
  if (ed->nsel && !ed->text_item) {
    BdRect u = union_box(ed);
    BdPt a = bd_ed_view(ed, u.x, u.y), b = bd_ed_view(ed, u.x + u.w, u.y + u.h);
    if (b.x > RULER) bd_rect(c, BD_MAX(a.x, RULER) * s, R - 2 * s, (b.x - BD_MAX(a.x, RULER)) * s, 2 * s, &hi);
    if (b.y > RULER) bd_rect(c, R - 2 * s, BD_MAX(a.y, RULER) * s, 2 * s, (b.y - BD_MAX(a.y, RULER)) * s, &hi);
  }
  bd_rect(c, 0, 0, R, R, &bg);
  bd_label(c, bd_unit_names[ed->unit], 2 * s, 12 * s, 8.5 * s, 0, &tx);
}
static void draw_path(BdCanvas *c, const BdItem *it, BdMat m, double w, uint32_t rgb) {
  BdPath p = {0};
  BdInk k = bd_ink_hex(rgb, 1);
  bd_item_outline(it, &p, 0.2 / BD_MAX(hypot(m.a, m.b), 1e-6));
  bd_path_transform(&p, m);
  bd_stroke(c, &p, w, &k);
  bd_path_free(&p);
}
static void tip(BdEd *ed, BdCanvas *c, const char *t) {
  double s = ed->dpr, x = (ed->dlast.x + 14) * s, y = (ed->dlast.y + 18) * s, w = bd_label_width(t, 11 * s, 0) + 12 * s;
  BdInk b = bd_ink_hex(0x1b1d21, 0.92f), f = bd_ink_hex(0xf0f2f5, 1);
  x = BD_MIN(x, c->w - w - 2);
  y = BD_MIN(y, c->h - 20 * s);
  bd_rect(c, x, y, w, 19 * s, &b);
  bd_label(c, t, x + 6 * s, y + 13.5 * s, 11 * s, 0, &f);
}
void bd_ed_draw_overlay(BdEd *ed, BdCanvas *c) {
  const BdDoc *d = ed->doc;
  double s = ed->dpr;
  BdMat m;
  if (!ed->preview) {
    for (int i = 0; i < d->nitem; i++) {
      const BdItem *it = &d->item[i];
      BdLayer *l = bd_layer(d, it->layer);
      if (it->hidden || it->table || !l || !l->visible || !item_view(ed, it, &m)) continue;
      int sel = bd_ed_selected(ed, it->id), text = it->content == BD_C_TEXT, empty = it->content == BD_C_IMAGE && !it->image;
      uint32_t col = layer_color(ed, it);
      m = dev(ed, m);
      if (sel || (it->id == ed->hover_item && !ed->drag)) {
        if (it->shape == BD_RECT) quad(c, m, 0, 0, it->w, it->h, (sel ? 1.2 : 1) * s, col, sel ? 1 : 0.7f);
        else draw_path(c, it, m, s, col);
      } else if (ed->show_edges && (text || empty || (it->content == BD_C_NONE && !it->fill && !it->stroke))) quad(c, m, 0, 0, it->w, it->h, s, col, 0.35f);
      if (empty) {
        BdPt q[4] = {bd_mat_pt(m, 0, 0), bd_mat_pt(m, it->w, it->h), bd_mat_pt(m, it->w, 0), bd_mat_pt(m, 0, it->h)};
        BdInk k = bd_ink_hex(col, 0.45f);
        bd_line(c, q[0].x, q[0].y, q[1].x, q[1].y, s, &k);
        bd_line(c, q[2].x, q[2].y, q[3].x, q[3].y, s, &k);
      }
      if (text && !it->next) {
        const BdLayout *t = bd_compose(ed->comp, d, it->story, it->page);
        if (t && t->overset >= 0 && t->overset < bd_story(d, it->story)->n - 1) {
          BdPt q = handle_pos(ed, m, it->w, it->h, H_OUT);
          BdInk k = bd_ink_hex(0xe5484d, 1), w = bd_ink_hex(0xffffff, 1);
          bd_rect(c, q.x - 6 * s, q.y - 6 * s, 12 * s, 12 * s, &k);
          bd_rect(c, q.x - 4 * s, q.y - s / 2, 8 * s, s, &w);
          bd_rect(c, q.x - s / 2, q.y - 4 * s, s, 8 * s, &w);
        }
      }
    }
    /* threads of the selected story */
    for (int i = 0; i < ed->nsel; i++) {
      const BdItem *it = bd_item(d, ed->sel[i]);
      if (!it || it->content != BD_C_TEXT) continue;
      for (int g = bd_story_head(d, it->story), guard = 0; g && guard++ < d->nitem;) {
        const BdItem *a = bd_item(d, g), *b = bd_item(d, a->next);
        BdMat ma, mb;
        if (b && item_view(ed, a, &ma) && item_view(ed, b, &mb)) {
          BdPt p = handle_pos(ed, dev(ed, ma), a->w, a->h, H_OUT), q = handle_pos(ed, dev(ed, mb), b->w, b->h, H_IN);
          BdInk k = bd_ink_hex(layer_color(ed, a), 0.8f);
          bd_line(c, p.x, p.y, q.x, q.y, s, &k);
        }
        g = a->next;
      }
    }
    double w, h;
    BdItem *one = ed->nsel == 1 ? bd_item(d, ed->sel[0]) : NULL;
    if (one && ed->tool == BD_T_DIRECT && one->content == BD_C_IMAGE && one->image && item_view(ed, one, &m)) {
      BdImage *im = bd_image(d, one->image);
      if (im) quad(c, dev(ed, m), one->img_x, one->img_y, im->blob->w * one->img_s, im->blob->h * one->img_s, s, 0xc8762d, 0.9f);
    }
    if (one && one->shape == BD_PATH && (ed->tool == BD_T_DIRECT || ed->pen_item == one->id) && item_view(ed, one, &m)) {
      m = dev(ed, m);
      uint32_t col = layer_color(ed, one);
      BdInk k = bd_ink_hex(col, 1);
      draw_path(c, one, m, s, col);
      for (int i = 0; i < one->npt; i++) {
        BdPt p = bd_mat_pt(m, one->pt[i].p.x, one->pt[i].p.y);
        int on = ed->point >= 0 && ed->point / 3 == i;
        if (on || (ed->pen_item && i == one->npt - 1))
          for (int e = 1; e < 3; e++) {
            BdPt q = e == 1 ? one->pt[i].in : one->pt[i].out;
            if (q.x == one->pt[i].p.x && q.y == one->pt[i].p.y) continue;
            q = bd_mat_pt(m, q.x, q.y);
            bd_line(c, p.x, p.y, q.x, q.y, s, &k);
            disc(c, q, 3.5 * s, col, 0xffffff);
          }
        knob(c, p, 3.5 * s, col, on ? col : 0xffffff);
      }
      if (ed->pen_item && !ed->drag && one->npt) {
        BdPt p = bd_mat_pt(m, one->pt[one->npt - 1].p.x, one->pt[one->npt - 1].p.y);
        BdInk g = bd_ink_hex(col, 0.5f);
        bd_line(c, p.x, p.y, ed->dlast.x * s, ed->dlast.y * s, s, &g);
      }
    } else if ((ed->tool == BD_T_SELECT || ed->tool == BD_T_DIRECT) && ed->drag != D_CREATE && handle_frame(ed, &m, &w, &h)) {
      uint32_t col = one ? layer_color(ed, one) : 0x4f9de8;
      BdMat q = dev(ed, m);
      int line = one && one->shape == BD_LINE;
      if (!one) quad(c, q, 0, 0, w, h, s, col, 0.9f);
      for (int k = H_NW; k <= H_ROT; k++) {
        if (line && k != H_ROT && (hx[k] == .5 || hy[k] == .5 || (one->closed ? k == H_NW || k == H_SE : k == H_NE || k == H_SW))) continue;
        if ((k == H_N || k == H_S) && w * ed->zoom < 24) continue;
        if ((k == H_E || k == H_W) && h * ed->zoom < 24) continue;
        BdPt p = handle_pos(ed, m, w, h, k);
        p.x *= s;
        p.y *= s;
        if (k == H_ROT) disc(c, p, 4.5 * s, col, 0xffffff);
        else knob(c, p, 3.5 * s, col, 0xffffff);
      }
      if (one && one->content == BD_C_TEXT)
        for (int k = H_IN; k <= H_OUT; k++) {
          BdPt p = handle_pos(ed, m, w, h, k);
          const BdLayout *t = bd_compose(ed->comp, d, one->story, one->page);
          if (k == H_OUT && !one->next && t && t->overset >= 0 && t->overset < bd_story(d, one->story)->n - 1) continue;
          knob(c, (BdPt) {
            p.x * s, p.y * s
          }, 5 * s, col, (k == H_IN ? one->prev : one->next) ? col : 0xffffff);
        }
    }
    if (ed->has_snapx) vline(c, (ed->snapx.x * ed->zoom + ed->panx) * s, 0, c->h, 0x2fc46b, 0.9f, s);
    if (ed->has_snapy) hline(c, (ed->snapy.x * ed->zoom + ed->pany) * s, 0, c->w, 0x2fc46b, 0.9f, s);
  }
  if (ed->drag == D_MARQUEE && ed->moved) {
    BdPt a = bd_ed_view(ed, ed->dbox.x, ed->dbox.y);
    BdMat q = {s, 0, 0, s, a.x * s, a.y * s};
    quad(c, q, 0, 0, ed->dbox.w * ed->zoom, ed->dbox.h * ed->zoom, 0, 0x4f9de8, 0.12f);
    quad(c, q, 0, 0, ed->dbox.w * ed->zoom, ed->dbox.h * ed->zoom, s, 0x4f9de8, 1);
  }
  if (ed->text_item) draw_text_cursor(ed, c);
  if (ed->show_rulers && !ed->preview) draw_rulers(ed, c);
  if (ed->drag == D_GUIDE && ed->moved) {
    int vert = ed->dguide >= 0 ? d->guide[ed->dguide].vertical : ed->dguide == -2;
    if (vert) vline(c, ed->dlast.x * s, 0, c->h, 0x17b8c8, 1, s);
    else hline(c, ed->dlast.y * s, 0, c->w, 0x17b8c8, 1, s);
  }
  if (ed->moved && ed->nsel && (ed->drag == D_MOVE || ed->drag == D_RESIZE || ed->drag == D_CREATE || ed->drag == D_ROTATE)) {
    char t[80], a[24], b[24];
    const BdItem *it = bd_item(d, ed->sel[0]);
    if (ed->drag == D_ROTATE) snprintf(t, sizeof t, "%.1f°", ed->dangle);
    else {
      bd_unit_format(ed->drag == D_MOVE ? it->x : it->w, ed->unit, a, sizeof a);
      bd_unit_format(ed->drag == D_MOVE ? it->y : it->h, ed->unit, b, sizeof b);
      snprintf(t, sizeof t, ed->drag == D_MOVE ? "X %s  Y %s" : "%s × %s", a, b);
    }
    tip(ed, c, t);
  }
}
void bd_ed_render(BdEd *ed, BdCanvas *c) {
  double s = ed->dpr, z = ed->zoom * s;
  bd_canvas_init(c, (int)lround(ed->vw * s), (int)lround(ed->vh * s));
  uint32_t bg = ed->preview ? 0xff2a2623 : 0xff3a3634, *px = (uint32_t *)(void *)c->px;       /* 0xAABBGGRR */
  for (size_t i = 0, n = (size_t)c->w * (size_t)c->h; i < n; i++) px[i] = bg;
  for (int i = 0; i < ed->nplace; i++) {
    const BdPlace *p = &ed->place[i];
    if (i && ed->place[i - 1].spread == p->spread) continue;
    int last = i;
    while (last + 1 < ed->nplace && ed->place[last + 1].spread == p->spread) last++;
    BdPt o = bd_ed_view(ed, 0, p->y);
    if ((o.y - 200 * ed->zoom) * s > c->h || (o.y + (p->h + 200) * ed->zoom) * s < 0) continue;
    double x0 = 1e9, x1 = -1e9;
    for (int k = i; k <= last; k++) {
      BdPt q = bd_ed_view(ed, ed->place[k].x, 0);
      x0 = BD_MIN(x0, q.x * s);
      x1 = BD_MAX(x1, q.x * s + p->w * z);
    }
    x0 = round(x0);
    x1 = round(x1);
    double y0 = round(o.y * s), y1 = round(o.y * s + p->h * z);
    BdInk sh = bd_ink(0, 0, 0, 0.28f), paper = bd_ink(1, 1, 1, 1);
    if (!ed->preview) bd_rect(c, x0 + 3 * s, y0 + 3 * s, x1 - x0, y1 - y0, &sh);
    bd_rect(c, x0, y0, x1 - x0, y1 - y0, &paper);
    if (ed->preview) bd_canvas_clip(c, (int)x0, (int)y0, (int)x1, (int)y1);
    for (int k = i; k <= last; k++) {
      const BdPlace *q = &ed->place[k];
      BdPt v = bd_ed_view(ed, q->x, q->y);
      const BdItem **it;
      int n = bd_page_items(ed->doc, q->page, &it);
      for (int e = 0; e < n; e++) bd_render_item(c, ed->comp, ed->doc, it[e], (BdMat) {
        z, 0, 0, z, v.x * s, v.y * s
      }, q->page);
      free(it);
    }
    bd_canvas_clip(c, 0, 0, c->w, c->h);
    if (last > i) vline(c, (ed->panx + ed->doc->w * ed->zoom) * s, y0, y1, 0x000000, ed->preview ? 0.12f : 0.25f, 1);
    if (ed->preview) continue;
    double bl = ed->doc->bleed * z;
    if (ed->show_guides && bl > 0) quad(c, BD_IDENT, x0 - bl, y0 - bl, x1 - x0 + 2 * bl, y1 - y0 + 2 * bl, s, 0xe05252, 0.7f);
    for (int k = i; k <= last; k++) draw_guides(ed, c, &ed->place[k]);
  }
  bd_ed_draw_overlay(ed, c);
}

/* ════════ part 3: interface (luna-ui) ════════ */
static const char ui_html[] =
  "<div id=\"app\">"
  "<div id=\"menubar\"><div id=\"menus\"></div><div id=\"title\"></div><div id=\"mright\"></div></div>"
  "<div id=\"mid\"><div id=\"tools\"></div><div id=\"canvas\"></div>"
  "<div id=\"panel\"><div id=\"tabs\"></div><div id=\"body\"></div></div></div>"
  "<div id=\"status\"></div>"
  "<div id=\"find\" class=\"hide\"></div>"
  "<div id=\"pop\" class=\"hide\"></div>"
  "<div id=\"veil\" class=\"hide\"><div id=\"dlg\"></div></div>"
  "</div>";
static const char ui_css[] =
  "html,body{margin:0px;padding:0px;width:100%;height:100%;overflow:hidden;background:#202226;color:#d6d9de;font-size:12px;}"
  "div,input{box-sizing:border-box;}"
  "#app{color:#d6d9de;position:relative;width:100%;height:100%;display:flex;flex-direction:column;background:#202226;overflow:hidden;}"
  ".hide{display:none !important;}"
  "#menubar{height:32px;flex-shrink:0;display:flex;align-items:center;background:#2b2d32;border-bottom:1px solid #17181b;}"
  "#menus{display:flex;align-items:center;height:32px;flex-shrink:0;}"
  ".brand{padding:0px 10px 0px 12px;font-weight:bold;font-size:13px;color:#ffffff;}"
  ".menu{height:32px;line-height:32px;padding:0px 10px;color:#c9cdd3;white-space:nowrap;cursor:pointer;}"
  ".menu:hover,.menu.on{background:#3d4148;color:#ffffff;}"
  "#title{flex:1;text-align:center;color:#8d939c;height:32px;line-height:32px;overflow:hidden;white-space:nowrap;}"
  "#mright{display:flex;align-items:center;padding-right:8px;gap:4px;flex-shrink:0;}"
  "#mid{flex:1;min-height:0px;display:flex;position:relative;}"
  "#tools{width:42px;flex-shrink:0;background:#2b2d32;border-right:1px solid #17181b;padding:5px 5px;display:flex;flex-direction:column;gap:2px;overflow-y:auto;}"
  ".tool{width:32px;height:30px;flex-shrink:0;border-radius:5px;cursor:pointer;display:flex;align-items:center;justify-content:center;}"
  ".tool:hover{background:#3d4148;}.tool.on{background:#2f6fbd;}"
  ".ic{width:20px;height:20px;background-size:20px 20px;background-repeat:no-repeat;background-position:center;}"
  ".chips{position:relative;width:32px;height:36px;margin-top:6px;flex-shrink:0;}"
  ".chip{position:absolute;width:20px;height:20px;border:2px solid #d6d9de;border-radius:3px;cursor:pointer;}"
  "#canvas{flex:1;min-width:0px;height:100%;background-color:#34363a;background-size:100% 100%;background-repeat:no-repeat;}"
  "#panel{width:284px;flex-shrink:0;background:#2b2d32;border-left:1px solid #17181b;display:flex;flex-direction:column;}"
  "#tabs{height:30px;flex-shrink:0;display:flex;background:#232529;}"
  ".tab{flex:1;height:30px;line-height:30px;text-align:center;color:#8d939c;cursor:pointer;font-size:11px;white-space:nowrap;}"
  ".tab:hover{color:#ffffff;}.tab.on{background:#2b2d32;color:#ffffff;}"
  "#body{flex:1;min-height:0px;overflow-y:auto;padding:0px 0px 20px 0px;}"
  ".sec{border-bottom:1px solid #1d1f22;padding:9px 12px 10px 12px;}"
  ".h{font-weight:bold;color:#aeb4bd;font-size:11px;margin-bottom:7px;}"
  ".r{display:flex;align-items:center;gap:6px;margin-bottom:6px;}"
  ".lb{color:#8d939c;font-size:11px;flex-shrink:0;white-space:nowrap;}"
  ".fw{flex:1;min-width:0px;display:flex;align-items:center;gap:5px;}"
  ".fw .lb{width:46px;overflow:hidden;}"
  "input{flex:1;min-width:0px;width:20px;height:23px;background:#1c1e21;border:1px solid #3e4249;border-radius:4px;color:#e7e9ec;padding:0px 6px;font-size:12px;}"
  "input:focus{border-color:#4f9de8;}"
  ".b{height:23px;line-height:22px;padding:0px 9px;background:#3a3d44;border-radius:4px;text-align:center;cursor:pointer;white-space:nowrap;color:#d6d9de;font-size:11px;}"
  ".b:hover{background:#4a4e57;color:#ffffff;}.b.on{background:#2f6fbd;color:#ffffff;}.b.main{background:#2f6fbd;color:#ffffff;}.b.main:hover{background:#3d85dc;}.b.g{flex:1;padding:0px 2px;overflow:hidden;}"
  ".ib{width:26px;height:24px;flex-shrink:0;border-radius:4px;cursor:pointer;display:flex;align-items:center;justify-content:center;}"
  ".ib:hover{background:#4a4e57;}.ib.on{background:#2f6fbd;}"
  ".ib .ic{width:18px;height:18px;background-size:18px 18px;}"
  ".sel{color:#e7e9ec;flex:1;min-width:0px;height:23px;line-height:22px;background:#1c1e21;border:1px solid #3e4249;border-radius:4px;padding:0px 6px;cursor:pointer;white-space:nowrap;overflow:hidden;}"
  ".sel:hover{border-color:#6a7079;}"
  ".sw{width:34px;height:23px;flex-shrink:0;border:1px solid #6a7079;border-radius:4px;cursor:pointer;}"
  ".none{background:linear-gradient(135deg,#ffffff 46%,#e5484d 47%,#e5484d 53%,#ffffff 54%);}"
  ".note{color:#8d939c;font-size:11px;line-height:17px;}"
  ".row{color:#d6d9de;height:27px;display:flex;align-items:center;gap:6px;padding:0px 6px;border-radius:4px;cursor:pointer;white-space:nowrap;overflow:hidden;}"
  ".row:hover{background:#383b42;}.row.on{background:#31527a;color:#ffffff;}"
  ".nm{flex:1;min-width:0px;overflow:hidden;white-space:nowrap;}"
  ".dot{width:10px;height:10px;border-radius:5px;flex-shrink:0;}"
  ".grid{display:flex;flex-wrap:wrap;gap:8px;}"
  ".pg{width:78px;cursor:pointer;text-align:center;color:#8d939c;font-size:11px;padding:4px 4px 2px 4px;border-radius:5px;}"
  ".pg:hover{background:#383b42;}.pg.on{background:#31527a;color:#ffffff;}"
  ".th{margin:0px auto 3px auto;background-color:#ffffff;background-size:100% 100%;}"
  "#status{height:26px;flex-shrink:0;display:flex;align-items:center;gap:4px;padding:0px 8px;background:#2b2d32;border-top:1px solid #17181b;color:#9aa0a9;font-size:11px;}"
  "#status .b{height:19px;line-height:18px;background:#2b2d32;}#status .b:hover{background:#4a4e57;}#status .b.on{background:#2f6fbd;}"
  "#msg{flex:1;overflow:hidden;white-space:nowrap;padding:0px 8px;}"
  ".bad{color:#ff8a80 !important;}.good{color:#7ccf96;}"
  "#pop{position:absolute;left:0px;top:0px;z-index:40;background:#33363c;border:1px solid #17181b;border-radius:7px;padding:5px;box-shadow:0px 8px 24px rgba(0,0,0,0.5);overflow-y:auto;}"
  ".mi{height:25px;line-height:25px;padding:0px 10px;border-radius:4px;display:flex;align-items:center;cursor:pointer;white-space:nowrap;color:#e2e5e9;}"
  ".mi:hover{background:#2f6fbd;color:#ffffff;}"
  ".mi.off{color:#6f757e;}"
  ".mk{width:16px;flex-shrink:0;color:#8fc1f5;}.key{color:#8d939c;font-size:11px;padding-left:20px;flex-shrink:0;}"
  ".sep{height:1px;background:#4a4e57;margin:4px 6px;}"
  ".pal{display:flex;flex-wrap:wrap;gap:5px;width:226px;padding:4px;}"
  ".pal .sw{width:28px;height:24px;}"
  "#veil{position:absolute;left:0px;top:0px;width:100%;height:100%;z-index:50;background:rgba(0,0,0,0.55);display:flex;align-items:center;justify-content:center;}"
  "#dlg{width:480px;max-width:94%;max-height:92%;background:#2f3237;border:1px solid #17181b;border-radius:10px;padding:16px 18px;box-shadow:0px 16px 48px rgba(0,0,0,0.6);overflow-y:auto;}"
  "#dlg .fw .lb{width:62px;}"
  ".dt{font-size:15px;font-weight:bold;color:#ffffff;margin-bottom:12px;}"
  ".df{display:flex;justify-content:flex-end;gap:8px;margin-top:14px;}.df .b{height:28px;line-height:27px;padding:0px 16px;font-size:12px;}"
  ".list{height:240px;overflow-y:auto;background:#1c1e21;border:1px solid #3e4249;border-radius:5px;padding:4px;margin-bottom:8px;}"
  "#find{position:absolute;left:62px;top:60px;z-index:30;width:430px;background:#33363c;border:1px solid #17181b;border-radius:8px;padding:10px;box-shadow:0px 8px 24px rgba(0,0,0,0.5);}"
  ".keys{display:flex;flex-wrap:wrap;}.kr{width:50%;display:flex;height:21px;overflow:hidden;font-size:11px;white-space:nowrap;}.kk{width:104px;color:#8fc1f5;flex-shrink:0;}"
  ".narrow #panel{position:absolute;right:0px;top:0px;bottom:0px;z-index:20;box-shadow:-8px 0px 24px rgba(0,0,0,0.5);}"
  ".narrow #title{display:none;}.narrow #mright{flex:1;justify-content:flex-end;}.narrow .brand{display:none;}.narrow .menu{padding:0px 4px;font-size:11px;}"
  ".narrow #find{left:4px;width:96%;}.narrow .kr{width:100%;}";

typedef struct {
  const char *name, *d;
  int fill;
} Icon;
static const Icon icons[] = {
  {"select", "M6 3 L18 14 L11.5 14.5 L8 20 Z", 1}, {"direct", "M6 3 L18 14 L11.5 14.5 L8 20 Z", 0}, {"text", "M5 8 V5 H19 V8 M12 5 V19 M9 19 H15", 0}, {"line", "M5 19 L19 5", 0},
  {"pen", "M12 3 L17 13 L14.5 20 H9.5 L7 13 Z M12 3 V12", 0}, {"frame", "M4 5 H20 V19 H4 Z M4 5 L20 19 M20 5 L4 19", 0}, {"rect", "M4 6 H20 V18 H4 Z", 0},
  {"ellipse", "M20 12 C20 16.4 16.4 19 12 19 C7.6 19 4 16.4 4 12 C4 7.6 7.6 5 12 5 C16.4 5 20 7.6 20 12 Z", 0}, {"polygon", "M12 4 L20 10 L17 19 H7 L4 10 Z", 0},
  {"eyedrop", "M12 7 L17 12 L8.5 20.5 H4 V16 Z M13 6 L16 3 L21 8 L18 11 Z", 0}, {"hand", "M7 13 V6 H10 V12 M10 11 V3.5 H13 V11 M13 11 V5 H16 V12 M16 12 V8 H19 V15 L16 21 H10 L4 13.5 L6 12 L8 14", 0},
  {"zoom", "M16 10 C16 13.3 13.3 16 10 16 C6.7 16 4 13.3 4 10 C4 6.7 6.7 4 10 4 C13.3 4 16 6.7 16 10 Z M14.5 14.5 L20 20", 0},
  {"al-left", "M4 4 V20 M7 7 H18 V10 H7 Z M7 14 H14 V17 H7 Z", 0}, {"al-center", "M12 4 V7 M12 10 V14 M12 17 V20 M6 7 H18 V10 H6 Z M8 14 H16 V17 H8 Z", 0}, {"al-right", "M20 4 V20 M6 7 H17 V10 H6 Z M10 14 H17 V17 H10 Z", 0},
  {"al-top", "M4 4 H20 M7 7 V18 H10 V7 Z M14 7 V14 H17 V7 Z", 0}, {"al-middle", "M4 12 H7 M10 12 H14 M17 12 H20 M7 6 V18 H10 V6 Z M14 8 V16 H17 V8 Z", 0}, {"al-bottom", "M4 20 H20 M7 6 V17 H10 V6 Z M14 10 V17 H17 V10 Z", 0},
  {"al-hdist", "M4 4 V20 M20 4 V20 M10 7 H14 V17 H10 Z", 0}, {"al-vdist", "M4 4 H20 M4 20 H20 M7 10 V14 H17 V10 Z", 0},
  {"t0", "M4 6 H20 M4 10 H14 M4 14 H20 M4 18 H12", 0}, {"t1", "M4 6 H20 M7 10 H17 M4 14 H20 M8 18 H16", 0}, {"t2", "M4 6 H20 M10 10 H20 M4 14 H20 M12 18 H20", 0}, {"t3", "M4 6 H20 M4 10 H20 M4 14 H20 M4 18 H12", 0}, {"t4", "M4 6 H20 M4 10 H20 M4 14 H20 M4 18 H20", 0},
  {"eye", "M3 12 C6 6.5 18 6.5 21 12 C18 17.5 6 17.5 3 12 Z M14.5 12 C14.5 15.3 9.5 15.3 9.5 12 C9.5 8.7 14.5 8.7 14.5 12 Z", 0}, {"eyeoff", "M4 12 H20", 0},
  {"lock", "M6 11 H18 V20 H6 Z M8.5 11 V7.5 C8.5 3.5 15.5 3.5 15.5 7.5 V11", 0}, {"unlock", "M6 11 H18 V20 H6 Z M8.5 11 V7.5 C8.5 3.5 15.5 3.5 15.5 6", 0},
  {"table", "M4 5 H20 V19 H4 Z M4 9.5 H20 M4 14.2 H20 M9.5 5 V19 M14.7 5 V19", 0}, {"plus", "M12 5 V19 M5 12 H19", 0}, {"trash", "M5 7 H19 M10 7 V4 H14 V7 M7 7 L8 20 H16 L17 7", 0}, {"up", "M6 14 L12 8 L18 14", 0}, {"down", "M6 10 L12 16 L18 10", 0}, {"dup", "M8 8 H20 V20 H8 Z M16 8 V4 H4 V16 H8", 0},
  {"undo", "M8 5 L4 9 L8 13 M4 9 H14 C21 9 21 18 14 18 H9", 0}, {"redo", "M16 5 L20 9 L16 13 M20 9 H10 C3 9 3 18 10 18 H15", 0}, {"close", "M6 6 L18 18 M18 6 L6 18", 0}, {"panel", "M4 5 H20 V19 H4 Z M14 5 V19", 0},
  {"edit", "M5 19 L6 15 L16 5 L19 8 L9 18 Z", 0}, {"redefine", "M19 8 C15 2 5 5 5 12 C5 19 15 21 19 15 M19 4 V8.5 H14.5", 0}, {"left", "M14 6 L8 12 L14 18", 0}, {"right", "M10 6 L16 12 L10 18", 0}
};
enum { TAB_PROP, TAB_PAGES, TAB_LAYERS, TAB_COLOR, TAB_STYLE };
static struct {
  BdEd *ed;
  BdCanvas cv;
  uint8_t *flip;
  size_t cflip;
  uint32_t drawn;
  double dpr, s;                    /* device pixels per logical, logical per CSS px of this interface */
  int icons_px, tab, narrow, panel, mouse_in, ctx;
  float cx, cy, cw, ch, W, H;       /* canvas and window, logical */
  char q[16][600];
  int nq;
  char fid[24], fcmd[200], fval[512], want[24];     /* want: field to focus once it is there */
  int fkind;
  char pop[24];
  float px, py;
  int pop_dirty;
  char dlg[16], pending[64], dir[1024], fname[300], ftype[12];
  BdDocSetup ns;
  int target;                       /* colours go to: 0 fill, 1 stroke, 2 text, 3 shadow */
  int swatch, stop;
  double click_t;
  float click_x, click_y;
  int clicks;
  uint64_t docsig, thumb[400];
  int thumb_from;
  double idle_t;
  BdProblem pr[64];
  int npr;
  int opt_marks, opt_bleed, opt_x, opt_cmyk;
  char find_s[256], find_r[256];
  struct {
    int64_t id;
    double x, y;
  } touch[2];
  int ntouch;
  double pinch_d, pinch_z;
  int blink, ime;
  char ime_pre[256];
  uint32_t cache[8];
  const char *cache_id[8];
  char script_shot[512];
  int quit, web;
} U;
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
EM_JS(void, bd_js_save, (const char *name, const uint8_t *p, size_t n), {
  const a = document.createElement('a');
a.href = URL.createObjectURL(new Blob([HEAPU8.slice(p, p + n)], {type: 'application/octet-stream'}));
  a.download = UTF8ToString(name);
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(a.href), 60000);
});
EM_JS(void, bd_js_open, (const char *accept), {
  const i = document.createElement('input');
  i.type = 'file';
  i.accept = UTF8ToString(accept);
  i.onchange = () => { if (i.files[0]) Module.bdFile(i.files[0]); };
  i.click();
});
EM_JS(void, bd_js_install, (void), {
  Module.bdFile = async (file) => {
    const d = new Uint8Array(await file.arrayBuffer()), l = lengthBytesUTF8(file.name) + 1, n = _malloc(l), p = _malloc(d.length + 1);
    stringToUTF8(file.name, n, l);
    HEAPU8.set(d, p);
    HEAPU8[p + d.length] = 0;
    _bd_web_file(n, p, d.length);
    _free(n);
  };
  addEventListener('paste', (e) => {                    /* a picture; text is delivered by luna-ui */
    const f = e.clipboardData && e.clipboardData.files[0];
    if (!f) return;
    e.preventDefault();
    e.stopImmediatePropagation();
    Module.bdFile(f);
  }, true);
  addEventListener('dragover', (e) => e.preventDefault());
  addEventListener('drop', async (e) => {
    e.preventDefault();
    for (const f of e.dataTransfer.files) await Module.bdFile(f);
  });
});
#endif

static int stop_hex(const BdStop *s) {
  float c[3];
  if (s->cmyk) bd_cmyk_rgb(s->c, c);
  else memcpy(c, s->c, sizeof c);
  return (int)lround(c[0] * 255) << 16 | (int)lround(c[1] * 255) << 8 | (int)lround(c[2] * 255);
}
static int is_gradient(const BdDoc *d, int id) {
  BdSwatch *s = bd_swatch(d, id);
  return s && s->mode >= BD_SW_LINEAR;
}
static void ui_queue(const char *cmd) {
  if (U.nq < 16) bd_copy(U.q[U.nq++], sizeof U.q[0], cmd);
  luna_app_request_redraw();
}
static void on_ui(LunaElement *e) {
  char t[600];
  int i = (int)(e - luna_element_at(0));
  if (luna_dom_get_attr(i, "data-cmd", t, sizeof t) <= 0) return;
  if (!strncmp(t, "ui.pop", 6) || !strncmp(t, "ui.menu", 7)) {
    float x, y, w, h;
    luna_element_bounds(i, &x, &y, &w, &h);
    U.px = x;
    U.py = y + h;
  }
  ui_queue(t);
}
/* Pixel sizes in the markup are CSS px of a normal screen; hosts whose window is in device pixels get them enlarged. */
static char *scaled(const char *s) {
  BdBuf b = {0};
  if (U.s == 1) return bd_strdup(s);
  while (*s) {
    if ((*s >= '0' && *s <= '9') && (s[-1] == ' ' || s[-1] == ':' || s[-1] == '-' || s[-1] == '(')) {
      const char *e;
      double v = bd_strtod(s, &e);
      if (e[0] == 'p' && e[1] == 'x') {
        bd_buf_num(&b, round(v * U.s * 100) / 100);
        s = e;
        continue;
      }
      bd_buf_put(&b, s, (size_t)(e - s));
      s = e;
      continue;
    }
    bd_buf_put(&b, s++, 1);
  }
  bd_buf_put(&b, "", 1);
  return b.s;
}
static void set_html(const char *id, BdBuf *b) {                    /* replaces the content when it changed */
  uint32_t h = 2166136261u;
  int k = 0;
  for (int i = 0; i < b->n; i++) h = (h ^ (uint8_t)b->s[i]) * 16777619u;
  while (k < 7 && U.cache_id[k] && strcmp(U.cache_id[k], id)) k++;
  if (!U.cache_id[k] || U.cache[k] != h) {
    U.cache_id[k] = id;
    U.cache[k] = h;
    char *t = scaled(b->n ? b->s : "");
    luna_dom_set_inner_html(luna_get_element_by_id(id), t);
    luna_wire_onclick_handlers();
    free(t);
  }
  bd_buf_free(b);
}
static void show(const char *id, int on) {
  int i = luna_get_element_by_id(id);
  if (on) luna_remove_class(i, "hide");
  else luna_add_class(i, "hide");
}
static void esc(BdBuf *b, const char *s) {
  for (; *s; s++) switch (*s) {
    case '<':
      bd_buf_str(b, "&lt;");
      break;
    case '>':
      bd_buf_str(b, "&gt;");
      break;
    case '&':
      bd_buf_str(b, "&amp;");
      break;
    case '"':
      bd_buf_str(b, "&quot;");
      break;
    default:
      bd_buf_put(b, s, 1);
    }
}
static void h_act(BdBuf *b, const char *cls, const char *cmd) {
  bd_buf_fmt(b, "<div class=\"%s\" onclick=\"bd\" data-cmd=\"", cls);
  esc(b, cmd);
  bd_buf_str(b, "\">");
}
static void h_btn(BdBuf *b, const char *cls, int on, const char *cmd, const char *label) {
  char c[48];
  snprintf(c, sizeof c, "b %s%s", cls, on ? " on" : "");
  h_act(b, c, cmd);
  esc(b, label);
  bd_buf_str(b, "</div>");
}
static void h_icon(BdBuf *b, const char *cls, int on, const char *cmd, const char *icon) {
  char c[48];
  snprintf(c, sizeof c, "%s%s", cls, on ? " on" : "");
  h_act(b, c, cmd);
  bd_buf_fmt(b, "<div class=\"ic\" style=\"background-image:url(bd-ic-%s)\"></div></div>", icon);
}
static void h_sec(BdBuf *b, const char *title) {
  bd_buf_str(b, "<div class=\"sec\">");
  if (title) {
    bd_buf_str(b, "<div class=\"h\">");
    esc(b, title);
    bd_buf_str(b, "</div>");
  }
}
#define ROW(b) bd_buf_str(b, "<div class=\"r\">")
#define END(b) bd_buf_str(b, "</div>")
/* kinds: u length, n number, p percent, s text, x text without automatic commit */
static void h_text(BdBuf *b, const char *id, const char *label, const char *cmd, int kind, const char *v) {
  bd_buf_str(b, "<div class=\"fw\">");
  if (label && *label) {
    bd_buf_str(b, "<div class=\"lb\">");
    esc(b, label);
    bd_buf_str(b, "</div>");
  }
  bd_buf_fmt(b, "<input type=\"text\" id=\"f-%s\" data-kind=\"%c\" data-set=\"", id, kind);
  esc(b, cmd);
  bd_buf_str(b, "\" value=\"");
  esc(b, v);
  bd_buf_str(b, "\"></div>");
}
static void h_num(BdBuf *b, const char *id, const char *label, const char *cmd, int kind, double v) {
  char t[48];
  if (kind == 'u') bd_unit_format(v, U.ed->unit, t, sizeof t);
  else {
    BdBuf n = {0};
    bd_buf_num(&n, round(v * (kind == 'p' ? 10000 : 100)) / 100);
    snprintf(t, sizeof t, "%s%s", n.s, kind == 'p' ? "%" : "");
    bd_buf_free(&n);
  }
  h_text(b, id, label, cmd, kind, t);
}
static void h_swatch_css(BdBuf *b, const BdDoc *d, int id) {
  BdSwatch *s = bd_swatch(d, id);
  float c[3];
  if (!s) {
    bd_buf_str(b, "background:#ffffff");
    return;
  }
  if (s->mode >= BD_SW_LINEAR && s->nstop > 1) {
    bd_buf_str(b, "background:linear-gradient(90deg");
    for (int i = 0; i < s->nstop; i++) bd_buf_fmt(b, ",#%06x %d%%", stop_hex(&s->stop[i]), (int)(s->stop[i].pos * 100));
    bd_buf_str(b, ")");
    return;
  }
  bd_swatch_rgb(d, id, 1, c);
  bd_buf_fmt(b, "background:#%02x%02x%02x", (int)lround(c[0] * 255), (int)lround(c[1] * 255), (int)lround(c[2] * 255));
}
static void h_swatch(BdBuf *b, const char *cls, int id, const char *cmd) {
  const BdDoc *d = U.ed->doc;
  bd_buf_fmt(b, "<div class=\"%s%s\" onclick=\"bd\" data-cmd=\"%s\" style=\"", cls, id && bd_swatch(d, id) ? "" : " none", cmd);
  if (id && bd_swatch(d, id)) h_swatch_css(b, d, id);
  bd_buf_str(b, "\"></div>");
}
static const char *sw_name(BdEd *ed, int id) {
  BdSwatch *s = bd_swatch(ed->doc, id);
  return s ? s->name : T("なし", "None");
}
/* Segmented buttons from "label|label|...", sending cmd + index. */
static void h_seg(BdBuf *b, const char *cmd, const char *labels, int cur) {
  char t[96], l[64];
  for (int i = 0; *labels; i++) {
    int n = 0;
    while (*labels && *labels != '|' && n < 63) l[n++] = *labels++;
    l[n] = 0;
    if (*labels) labels++;
    snprintf(t, sizeof t, "%s%d", cmd, i);
    h_btn(b, "g", i == cur, t, l);
  }
}
static void h_label(BdBuf *b, const char *s) {
  bd_buf_str(b, "<div class=\"lb\">");
  esc(b, s);
  bd_buf_str(b, "</div>");
}
static void h_sel(BdBuf *b, const char *cmd, const char *v) {
  h_act(b, "sel", cmd);
  esc(b, v);
  bd_buf_str(b, "</div>");
}

/* ── panels ── */
static void panel_text(BdEd *ed, BdBuf *b) {
  BdCAttr c;
  BdPAttr p;
  char t[160];
  bd_ed_text_attrs(ed, &c, &p);
  h_sec(b, T("文字", "Character"));
  ROW(b);
  h_sel(b, "ui.pop font", c.family);
  END(b);
  ROW(b);
  h_num(b, "size", T("サイズ", "Size"), "text.set size=$", 'n', c.size);
  if (c.leading > 0) h_num(b, "lead", T("行送り", "Leading"), "text.set leading=$", 'n', c.leading);
  else h_text(b, "lead", T("行送り", "Leading"), "text.set leading=$", 'n', T("自動", "Auto"));
  END(b);
  ROW(b);
  h_num(b, "track", T("字間", "Track"), "text.set tracking=$", 'n', c.tracking);
  h_num(b, "shift", T("上下", "Shift"), "text.set shift=$", 'n', c.shift);
  END(b);
  ROW(b);
  h_btn(b, "g", c.bold, "text.toggle k=bold", "B");
  h_btn(b, "g", c.italic, "text.toggle k=italic", "I");
  h_btn(b, "g", c.underline, "text.toggle k=underline", "U");
  h_btn(b, "g", c.strike, "text.toggle k=strike", "S");
  h_btn(b, "g", c.caps, "text.toggle k=caps", "TT");
  h_btn(b, "g", c.liga, "text.toggle k=liga", "ﬁ");
  h_swatch(b, "sw", c.color, "ui.pop color 2");
  END(b);
  int ra, rb;
  if (ruby_range(ed, &ra, &rb)) {
    const BdCAttr *rc = &ed->doc->ca[bd_ed_story(ed)->c[ra].ca];
    ROW(b);
    h_text(b, "ruby", T("ルビ", "Ruby"), "text.ruby s=$", 's', rc->mask & CA_RUBY ? rc->ruby : "");
    END(b);
  }
  END(b);
  h_sec(b, T("段落", "Paragraph"));
  ROW(b);
  for (int i = 0; i < 5; i++) {
    char ic[8];
    snprintf(t, sizeof t, "text.set align=%d", i);
    snprintf(ic, sizeof ic, "t%d", i);
    h_icon(b, "ib", p.align == i, t, ic);
  }
  BdItem *f = sel_text(ed);
  BdStory *s = f ? bd_story(ed->doc, f->story) : NULL;
  h_btn(b, "g", s && s->vertical, "text.vertical", T("縦組み", "Vertical"));
  END(b);
  ROW(b);
  h_num(b, "left", T("左", "Left"), "text.set left=$", 'u', p.left);
  h_num(b, "right", T("右", "Right"), "text.set right=$", 'u', p.right);
  END(b);
  ROW(b);
  h_num(b, "first", T("字下げ", "First"), "text.set first=$", 'u', p.first);
  h_num(b, "drop", T("ドロップ", "Drop cap"), "text.set dropcap=$", 'n', p.dropcap);
  END(b);
  ROW(b);
  h_num(b, "before", T("段落前", "Before"), "text.set before=$", 'u', p.before);
  h_num(b, "after", T("段落後", "After"), "text.set after=$", 'u', p.after);
  END(b);
  ROW(b);
  h_seg(b, "text.set list=", T("なし|・ 箇条書き|1. 番号", "None|Bullets|Numbers"), p.list);
  END(b);
  ROW(b);
  h_btn(b, "g", p.hyphen, "text.toggle k=hyphen", T("ハイフン", "Hyphenate"));
  h_btn(b, "g", p.grid, "text.toggle k=grid", T("グリッド揃え", "To grid"));
  h_btn(b, "g", !p.greedy, "text.toggle k=greedy", T("段落組版", "Composer"));
  END(b);
  ROW(b);
  h_label(b, T("罫線", "Rule"));
  h_seg(b, "text.set rule=", T("なし|上|下", "None|Above|Below"), p.rule);
  if (p.rule) h_num(b, "rulew", "", "text.set rule_w=$", 'n', p.rule_w);
  END(b);
  END(b);
  h_sec(b, T("スタイル", "Styles"));
  BdPStyle *ps = bd_pstyle(ed->doc, p.style);
  BdCStyle *cs = bd_cstyle(ed->doc, c.style);
  ROW(b);
  h_label(b, T("段落", "Para."));
  h_sel(b, "ui.pop pstyle", ps ? ps->name : "-");
  END(b);
  ROW(b);
  h_label(b, T("文字", "Char."));
  h_sel(b, "ui.pop cstyle", cs ? cs->name : T("なし", "None"));
  END(b);
  END(b);
}
static void panel_table(BdEd *ed, BdBuf *b) {
  Range q;
  char t[96];
  if (!cell_range(ed, &q)) return;
  const BdItem *it = bd_item(ed->doc, q.t), *c = bd_cell(ed->doc, q.t, q.r0, q.c0);
  snprintf(t, sizeof t, T("表 (%d 行 × %d 列)", "Table (%d rows × %d columns)"), it->nrow, it->ncol);
  h_sec(b, t);
  ROW(b);
  h_btn(b, "g", 0, "table.row_below", T("＋行", "+ Row"));
  h_btn(b, "g", 0, "table.col_right", T("＋列", "+ Column"));
  if (ed->text_item) {
    h_btn(b, "g", 0, "table.row_delete", T("−行", "- Row"));
    h_btn(b, "g", 0, "table.col_delete", T("−列", "- Column"));
  }
  END(b);
  ROW(b);
  h_btn(b, "g", 0, "table.merge", T("結合", "Merge"));
  h_btn(b, "g", 0, "table.split", T("結合解除", "Unmerge"));
  h_btn(b, "g", 0, "table.even_cols", T("列幅を均等", "Even cols"));
  END(b);
  ROW(b);
  h_num(b, "thead", T("見出し行", "Header"), "table.head n=$", 'n', it->head);
  h_swatch(b, "sw", it->headfill, "ui.pop color 5");
  h_label(b, T("交互", "Alternate"));
  h_swatch(b, "sw", it->alt, "ui.pop color 6");
  END(b);
  ROW(b);
  h_num(b, "tline", T("内側の線", "Inner"), "item.set hline_w=$ vline_w=$", 'n', it->hline_w);
  h_swatch(b, "sw", it->hline, "ui.pop color 7");
  h_num(b, "tout", T("外枠", "Outer"), "item.set stroke_w=$", 'n', it->stroke_w);
  END(b);
  END(b);
  h_sec(b, ed->text_item ? T("セル", "Cells") : T("すべてのセル", "All cells"));
  ROW(b);
  h_label(b, T("塗り", "Fill"));
  h_swatch(b, "sw", c->fill, "ui.pop color 4");
  h_num(b, "ctint", T("濃度", "Tint"), "table.cell fill_tint=$", 'p', c->fill_tint);
  END(b);
  ROW(b);
  h_num(b, "ccw", T("列の幅", "Width"), "table.cell cw=$", 'u', it->tw[q.c0]);
  h_num(b, "crh", T("行の高さ", "Height"), "table.cell rh=$", 'u', it->tw[it->ncol + it->nrow + q.r0]);
  END(b);
  ROW(b);
  h_seg(b, "table.cell valign=", T("上|中央|下", "Top|Centre|Bottom"), c->valign);
  END(b);
  ROW(b);
  h_num(b, "cin", T("余白", "Inset"), "table.cell in_t=$ in_l=$ in_b=$ in_r=$", 'u', c->in_t);
  END(b);
  ROW(b);
  h_label(b, T("罫線", "Borders"));
  h_btn(b, "g", c->bt != 0, "table.border side=top", T("上", "Top"));
  h_btn(b, "g", bd_cell(ed->doc, q.t, q.r1, q.c0)->bb != 0, "table.border side=bottom", T("下", "Bottom"));
  h_btn(b, "g", c->bl != 0, "table.border side=left", T("左", "Left"));
  h_btn(b, "g", bd_cell(ed->doc, q.t, q.r0, q.c1)->br != 0, "table.border side=right", T("右", "Right"));
  h_btn(b, "g", 0, "table.border side=all", T("全", "All"));
  END(b);
  END(b);
}
static void panel_props(BdEd *ed, BdBuf *b) {
  const BdDoc *d = ed->doc;
  BdItem *it = ed->nsel ? bd_item(d, ed->sel[0]) : NULL;
  char t[256], v[48], w[48];
  if (ed->text_item) {
    panel_table(ed, b);
    panel_text(ed, b);
    return;
  }
  if (!it) {
    h_sec(b, T("ドキュメント", "Document"));
    bd_unit_format(d->w, ed->unit, v, sizeof v);
    bd_unit_format(d->h, ed->unit, w, sizeof w);
    bd_buf_str(b, "<div class=\"note\">");
    esc(b, d->title);
    snprintf(t, sizeof t, T("</div><div class=\"note\">%s × %s ・ %d ページ%s", "</div><div class=\"note\">%s × %s, %d page(s)%s"), v, w, d->npage, d->facing ? d->rtl ? T(" ・ 見開き(右開き)", ", facing, right to left") : T(" ・ 見開き", ", facing") : "");
    bd_buf_str(b, t);
    bd_buf_str(b, "</div><div class=\"r\" style=\"margin-top:8px\">");
    h_btn(b, "g", 0, "doc.setup", T("ドキュメント設定…", "Document Setup…"));
    END(b);
    END(b);
    h_sec(b, T("新しい図形の色", "New objects"));
    ROW(b);
    h_label(b, T("塗り", "Fill"));
    h_swatch(b, "sw", ed->def.fill, "ui.pop color 0");
    h_label(b, T("線", "Stroke"));
    h_swatch(b, "sw", ed->def.stroke, "ui.pop color 1");
    h_num(b, "stroke_w", "", "item.set stroke_w=$", 'n', ed->def.stroke_w);
    END(b);
    END(b);
    h_sec(b, T("はじめかた", "Getting started"));
    bd_buf_str(b, "<div class=\"note\">");
    bd_buf_str(b, T("・文字ツール(T)でドラッグするとテキスト枠ができます</div><div class=\"note\">・画像はドロップ、または Ctrl+D で配置</div><div class=\"note\">・枠の右下の□から次の枠へ文章をつなげます</div><div class=\"note\">・右のタブでページ・レイヤー・色・スタイルを編集",
                    "- Drag with the Type tool (T) to make a text frame</div><div class=\"note\">- Drop pictures or press Ctrl+D to place</div><div class=\"note\">- The box at a frame's lower right threads text to the next frame</div><div class=\"note\">- Pages, layers, colours and styles are in the tabs"));
    bd_buf_str(b, "</div>");
    ROW(b);
    h_btn(b, "g", 0, "help.sample", T("サンプル雑誌", "Sample magazine"));
    h_btn(b, "g", 0, "help.sample2", T("縦組みの冊子", "Vertical booklet"));
    END(b);
    END(b);
    return;
  }
  if (ed->nsel > 1) snprintf(t, sizeof t, T("変形 (%d 個を選択)", "Transform (%d objects)"), ed->nsel);
  else bd_copy(t, sizeof t, T("変形", "Transform"));
  h_sec(b, t);
  ROW(b);
  h_num(b, "x", "X", "item.set x=$", 'u', it->x);
  h_num(b, "w", T("幅", "W"), "item.set w=$", 'u', it->w);
  END(b);
  ROW(b);
  h_num(b, "y", "Y", "item.set y=$", 'u', it->y);
  h_num(b, "h", T("高さ", "H"), "item.set h=$", 'u', it->h);
  END(b);
  ROW(b);
  h_num(b, "rot", T("回転", "Rotate"), "item.set rot=$", 'n', it->rot);
  h_btn(b, "g", 0, "item.rotate by=-90", "-90°");
  h_btn(b, "g", 0, "item.rotate by=90", "+90°");
  END(b);
  bd_buf_str(b, "<div class=\"r\" style=\"gap:2px;margin-bottom:0px\">");
  static const char *const al[] = {"left", "center", "right", "top", "middle", "bottom", "hdist", "vdist"};
  for (int i = 0; i < (ed->nsel > 2 ? 8 : 6); i++) {
    snprintf(t, sizeof t, "item.align k=%s", al[i]);
    snprintf(v, sizeof v, "al-%s", al[i]);
    h_icon(b, "ib", 0, t, v);
  }
  END(b);
  END(b);
  h_sec(b, T("外観", "Appearance"));
  ROW(b);
  h_label(b, T("塗り", "Fill"));
  h_swatch(b, "sw", it->fill, "ui.pop color 0");
  h_num(b, "tint", T("濃度", "Tint"), "item.set fill_tint=$", 'p', it->fill_tint);
  END(b);
  if (is_gradient(d, it->fill)) {
    ROW(b);
    h_num(b, "fangle", T("角度", "Angle"), "item.set fill_angle=$", 'n', it->fill_angle);
    END(b);
  }
  ROW(b);
  h_label(b, T("線", "Stroke"));
  h_swatch(b, "sw", it->stroke, "ui.pop color 1");
  h_num(b, "stroke_w", T("線幅", "Weight"), "item.set stroke_w=$", 'n', it->stroke_w);
  END(b);
  if (it->stroke && it->content != BD_C_TABLE) {
    ROW(b);
    h_seg(b, "item.set dash=", T("実線|破線|点線", "Solid|Dashed|Dotted"), it->dash);
    END(b);
  }
  ROW(b);
  h_num(b, "op", T("不透明", "Opacity"), "item.set opacity=$", 'p', it->opacity);
  h_btn(b, "g", it->shadow, it->shadow ? "item.set shadow=0" : "item.set shadow=1", T("ドロップシャドウ", "Drop shadow"));
  END(b);
  if (it->shadow) {
    ROW(b);
    h_num(b, "shx", "X", "item.set sh_x=$", 'u', it->sh_x);
    h_num(b, "shy", "Y", "item.set sh_y=$", 'u', it->sh_y);
    END(b);
    ROW(b);
    h_num(b, "shb", T("ぼかし", "Blur"), "item.set sh_blur=$", 'u', it->sh_blur);
    h_num(b, "sho", T("濃さ", "Opacity"), "item.set sh_opacity=$", 'p', it->sh_opacity);
    END(b);
  }
  if (it->shape == BD_RECT && it->content != BD_C_TABLE) {
    ROW(b);
    h_label(b, T("角", "Corner"));
    h_seg(b, "item.set corner=", T("四角|丸|面取|内丸", "Square|Round|Bevel|Inset"), it->corner);
    END(b);
    if (it->corner) {
      ROW(b);
      h_num(b, "rad", T("角の半径", "Radius"), "item.set radius=$", 'u', it->radius);
      END(b);
    }
  }
  if (it->shape == BD_POLYGON) {
    ROW(b);
    h_num(b, "sides", T("頂点", "Sides"), "item.set sides=$", 'n', it->sides);
    h_num(b, "star", T("星形", "Star"), "item.set star=$", 'p', it->star);
    END(b);
  }
  END(b);
  if (it->content == BD_C_IMAGE) {
    h_sec(b, T("画像", "Picture"));
    BdImage *im = bd_image(d, it->image);
    if (im) {
      bd_buf_str(b, "<div class=\"note\">");
      esc(b, im->name);
      bd_buf_fmt(b, "</div><div class=\"note\">%d × %d px ・ %d ppi</div>", im->blob->w, im->blob->h, (int)(72 / it->img_s));
      bd_buf_str(b, "<div class=\"r\" style=\"margin-top:6px\">");
      h_btn(b, "g", 0, "item.fit mode=0", T("全面", "Fill"));
      h_btn(b, "g", 0, "item.fit mode=1", T("全体", "Fit"));
      h_btn(b, "g", 0, "item.fit mode=2", T("中央", "Centre"));
      h_btn(b, "g", 0, "item.fit mode=3", T("枠を調整", "Frame"));
      END(b);
      ROW(b);
      h_num(b, "imgs", T("倍率", "Scale"), "item.set img_s=$", 'p', it->img_s);
      END(b);
    }
    ROW(b);
    h_btn(b, "g", 0, "file.place", im ? T("画像を差し替え…", "Replace…") : T("画像を選ぶ…", "Choose…"));
    END(b);
    END(b);
  }
  if (it->content == BD_C_TEXT) {
    h_sec(b, T("テキスト枠", "Text frame"));
    ROW(b);
    h_num(b, "cols", T("段数", "Columns"), "item.set cols=$", 'n', it->cols);
    h_num(b, "gut", T("段間", "Gutter"), "item.set gutter=$", 'u', it->gutter);
    END(b);
    ROW(b);
    h_num(b, "int", T("余白 上", "Inset T"), "item.set in_t=$", 'u', it->in_t);
    h_num(b, "inb", T("下", "B"), "item.set in_b=$", 'u', it->in_b);
    END(b);
    ROW(b);
    h_num(b, "inl", T("左", "L"), "item.set in_l=$", 'u', it->in_l);
    h_num(b, "inr", T("右", "R"), "item.set in_r=$", 'u', it->in_r);
    END(b);
    ROW(b);
    h_seg(b, "item.set valign=", T("先頭|中央|末尾", "Top|Centre|Bottom"), it->valign);
    END(b);
    ROW(b);
    h_btn(b, "g", 0, "item.fit_text", T("枠を文章に合わせる", "Fit to text"));
    if (it->next) h_btn(b, "g", 0, "text.unthread", T("連結を解除", "Unthread"));
    else h_btn(b, "g", 0, "text.placeholder", T("サンプル文", "Placeholder"));
    END(b);
    END(b);
  }
  h_sec(b, T("回り込み", "Text wrap"));
  bd_buf_str(b, "<div class=\"r\" style=\"margin-bottom:0px\">");
  h_seg(b, "item.set wrap=", T("なし|枠|上下", "None|Box|Jump"), it->wrap);
  if (it->wrap) h_num(b, "woff", "", "item.set wrap_off=$", 'u', it->wrap_off);
  END(b);
  END(b);
  if (it->content == BD_C_TABLE) panel_table(ed, b);
  if (it->content == BD_C_TEXT || it->content == BD_C_TABLE) panel_text(ed, b);
}
static void panel_pages(BdEd *ed, BdBuf *b) {
  const BdDoc *d = ed->doc;
  char t[96];
  h_sec(b, NULL);
  bd_buf_str(b, "<div class=\"r\" style=\"margin-bottom:8px\">");
  h_icon(b, "ib", 0, "page.add", "plus");
  h_icon(b, "ib", 0, "page.duplicate", "dup");
  h_icon(b, "ib", 0, "page.move by=-1", "up");
  h_icon(b, "ib", 0, "page.move by=1", "down");
  bd_buf_str(b, "<div class=\"nm\"></div>");
  h_icon(b, "ib", 0, "page.delete", "trash");
  END(b);
  bd_buf_str(b, "<div class=\"grid\">");
  double k = BD_MIN(68 / d->w, 92 / d->h);
  int from = d->npage > 400 ? BD_CLAMP(ed->cur_page - 200, 0, d->npage - 400) : 0;
  U.thumb_from = from;
  for (int i = from; i < d->npage && i < from + 400; i++) {
    BdParent *p = bd_parent(d, d->page[i].parent);
    snprintf(t, sizeof t, "page.goto n=%d", i + 1);
    h_act(b, i == ed->cur_page && !ed->parent_edit ? "pg on" : "pg", t);
    bd_buf_fmt(b, "<div class=\"th\" style=\"width:%dpx;height:%dpx;background-image:url(bd-pg-%d)\"></div>%d%s%.1s</div>", (int)(d->w * k), (int)(d->h * k), i - from, d->first_page + i, p ? " ・ " : "", p ? p->name : "");
  }
  END(b);
  END(b);
  h_sec(b, T("親ページ(共通の要素)", "Parent pages"));
  for (int i = 0; i < d->nparent; i++) {
    snprintf(t, sizeof t, "page.parent id=%d", d->parent[i].id);
    h_act(b, d->page[ed->cur_page].parent == d->parent[i].id ? "row on" : "row", t);
    bd_buf_str(b, "<div class=\"nm\">");
    esc(b, d->parent[i].name);
    END(b);
    END(b);
    bd_buf_str(b, "<div class=\"r\" style=\"margin:2px 0px 6px 6px\">");
    snprintf(t, sizeof t, "parent.edit id=%d", ed->parent_edit == d->parent[i].id ? 0 : d->parent[i].id);
    h_btn(b, "", ed->parent_edit == d->parent[i].id, t, ed->parent_edit == d->parent[i].id ? T("編集を終える", "Done") : T("編集", "Edit"));
    snprintf(t, sizeof t, "parent.delete id=%d", d->parent[i].id);
    if (d->nparent > 1) h_btn(b, "", 0, t, T("削除", "Delete"));
    END(b);
  }
  ROW(b);
  h_btn(b, "g", 0, "parent.new", T("新規", "New"));
  h_btn(b, "g", !d->page[ed->cur_page].parent, "page.parent id=0", T("このページは親なし", "No parent"));
  END(b);
  bd_buf_str(b, "<div class=\"note\">");
  bd_buf_str(b, T("名前を押すと現在のページに適用します。", "Click a name to apply it to the current page."));
  END(b);
  END(b);
}
static const char *item_label(BdEd *ed, const BdItem *it, char *t, size_t cap) {
  if (it->name[0]) return it->name;
  if (it->content == BD_C_TEXT) {
    BdStory *s = bd_story(ed->doc, it->story);
    int e = BD_MIN(bd_para_end(s, 0), 18);
    char *u = bd_story_utf8(s, 0, e);
    for (char *q = u; *q; q++) if ((unsigned char)*q < 32) *q = ' ';
    bd_copy(t, cap, *u ? u : T("(空のテキスト)", "(empty text)"));
    free(u);
    return t;
  }
  if (it->content == BD_C_TABLE) {
    snprintf(t, cap, T("表 %d × %d", "Table %d × %d"), it->nrow, it->ncol);
    return t;
  }
  if (it->content == BD_C_IMAGE) {
    BdImage *im = bd_image(ed->doc, it->image);
    return im ? im->name : T("画像枠", "Picture frame");
  }
  static const char *const ja[] = {"長方形", "楕円", "多角形", "線", "パス"}, *const en[] = {"Rectangle", "Ellipse", "Polygon", "Line", "Path"};
  return (ed->lang ? en : ja)[BD_CLAMP(it->shape, 0, 4)];
}
static void panel_layers(BdEd *ed, BdBuf *b) {
  const BdDoc *d = ed->doc;
  char t[128], n[96];
  h_sec(b, NULL);
  bd_buf_str(b, "<div class=\"r\" style=\"margin-bottom:8px\">");
  h_icon(b, "ib", 0, "layer.new", "plus");
  h_icon(b, "ib", 0, "layer.move by=1", "up");
  h_icon(b, "ib", 0, "layer.move by=-1", "down");
  h_btn(b, "g", 0, "layer.take", T("選択をここへ", "Move selection here"));
  h_icon(b, "ib", 0, "layer.delete", "trash");
  END(b);
  for (int i = d->nlayer - 1; i >= 0; i--) {
    const BdLayer *l = &d->layer[i];
    snprintf(t, sizeof t, "layer.select id=%d", l->id);
    h_act(b, ed->cur_layer == l->id ? "row on" : "row", t);
    snprintf(t, sizeof t, "layer.set id=%d visible=t", l->id);
    h_icon(b, "ib", 0, t, l->visible ? "eye" : "eyeoff");
    snprintf(t, sizeof t, "layer.set id=%d locked=t", l->id);
    h_icon(b, "ib", l->locked, t, l->locked ? "lock" : "unlock");
    bd_buf_fmt(b, "<div class=\"dot\" style=\"background:#%06x\"></div><div class=\"nm\">", l->color);
    esc(b, l->name);
    bd_buf_str(b, "</div></div>");
  }
  BdLayer *cur = bd_layer(d, ed->cur_layer);
  if (cur) {
    bd_buf_str(b, "<div class=\"r\" style=\"margin-top:8px\">");
    snprintf(t, sizeof t, "layer.set id=%d name=$", cur->id);
    h_text(b, "lname", T("名前", "Name"), t, 's', cur->name);
    END(b);
  }
  END(b);
  h_sec(b, T("このスプレッドのオブジェクト", "Objects on this spread"));
  const BdPlace *cp = bd_ed_place_of(ed, target_page(ed));
  int shown_items = 0;
  for (int l = d->nlayer - 1; l >= 0; l--)
    for (int i = d->nitem - 1; i >= 0 && shown_items < 80; i--) {
      const BdItem *it = &d->item[i];
      const BdPlace *p = bd_ed_place_of(ed, it->page);
      if (it->layer != d->layer[l].id || it->table || !p || !cp || p->spread != cp->spread) continue;
      shown_items++;
      snprintf(t, sizeof t, "edit.select id=%d", it->id);
      h_act(b, bd_ed_selected(ed, it->id) ? "row on" : "row", t);
      bd_buf_fmt(b, "<div class=\"dot\" style=\"background:#%06x\"></div><div class=\"nm\">", d->layer[l].color);
      esc(b, item_label(ed, it, n, sizeof n));
      if (it->hidden) bd_buf_str(b, T(" (非表示)", " (hidden)"));
      if (it->locked) bd_buf_str(b, T(" (ロック)", " (locked)"));
      bd_buf_str(b, "</div></div>");
    }
  if (!shown_items) {
    bd_buf_str(b, "<div class=\"note\">");
    bd_buf_str(b, T("まだ何もありません", "Nothing here yet"));
    END(b);
  }
  END(b);
}
static const char *const target_name[8] = {"fill", "stroke", "text", "", "cell", "head", "alt", "line"};
static int current_color(BdEd *ed) {
  if (U.target == 2) {
    BdCAttr c;
    BdPAttr p;
    bd_ed_text_attrs(ed, &c, &p);
    return c.color;
  }
  BdItem *it = ed->nsel ? bd_item(ed->doc, ed->sel[0]) : &ed->def;
  if (U.target >= 4) {
    Range q;
    if (!cell_range(ed, &q)) return 0;
    const BdItem *t = bd_item(ed->doc, q.t);
    return U.target == 4 ? bd_cell(ed->doc, q.t, q.r0, q.c0)->fill : U.target == 5 ? t->headfill : U.target == 6 ? t->alt : t->hline;
  }
  return U.target == 1 ? it->stroke : U.target == 3 ? it->sh_color : it->fill;
}
static void color_cmd(int id, char *t, size_t cap) {
  if (U.target == 3) snprintf(t, cap, "item.set sh_color=%d", id);
  else snprintf(t, cap, "color.apply t=%s id=%d", target_name[U.target & 7], id);
}
static void panel_color(BdEd *ed, BdBuf *b) {
  const BdDoc *d = ed->doc;
  char t[200];
  int cur = current_color(ed);
  h_sec(b, T("適用先", "Apply to"));
  bd_buf_str(b, "<div class=\"r\" style=\"margin-bottom:0px\">");
  h_seg(b, "ui.target ", T("塗り|線|文字", "Fill|Stroke|Text"), U.target > 2 ? 0 : U.target);
  END(b);
  END(b);
  h_sec(b, T("スウォッチ", "Swatches"));
  color_cmd(0, t, sizeof t);
  h_act(b, cur ? "row" : "row on", t);
  bd_buf_str(b, "<div class=\"sw none\" style=\"height:18px\"></div><div class=\"nm\">");
  bd_buf_str(b, T("なし", "None"));
  bd_buf_str(b, "</div></div>");
  for (int i = 0; i < d->nswatch; i++) {
    const BdSwatch *s = &d->swatch[i];
    color_cmd(s->id, t, sizeof t);
    h_act(b, cur == s->id ? "row on" : "row", t);
    bd_buf_str(b, "<div class=\"sw\" style=\"height:18px;");
    h_swatch_css(b, d, s->id);
    bd_buf_str(b, "\"></div><div class=\"nm\">");
    esc(b, s->name);
    END(b);
    if (s->id > BD_SW_BLACK) {
      snprintf(t, sizeof t, "ui.swatch %d", s->id);
      h_icon(b, "ib", U.swatch == s->id, t, "edit");
    }
    END(b);
  }
  bd_buf_str(b, "<div class=\"r\" style=\"margin-top:8px\">");
  h_btn(b, "g", 0, "ui.newswatch", T("新規カラー", "New colour"));
  h_btn(b, "g", 0, "swatch.new grad=linear from=1 to=2", T("線形グラデ", "Linear"));
  h_btn(b, "g", 0, "swatch.new grad=radial from=1 to=2", T("円形グラデ", "Radial"));
  END(b);
  END(b);
  BdSwatch *s = bd_swatch(d, U.swatch);
  if (!s || s->id <= BD_SW_BLACK) return;
  h_sec(b, T("スウォッチの編集", "Edit swatch"));
  ROW(b);
  snprintf(t, sizeof t, "swatch.edit id=%d name=$", s->id);
  h_text(b, "swname", T("名前", "Name"), t, 's', s->name);
  END(b);
  const float *c = s->c;
  int cmyk = s->mode == BD_SW_CMYK;
  char at[40] = "";
  if (s->nstop) {
    U.stop = BD_CLAMP(U.stop, 0, s->nstop - 1);
    ROW(b);
    h_label(b, T("分岐点", "Stops"));
    for (int i = 0; i < s->nstop; i++) {
      snprintf(t, sizeof t, "ui.stop %d", i);
      bd_buf_fmt(b, "<div class=\"sw\" onclick=\"bd\" data-cmd=\"%s\" style=\"background:#%06x;%s\"></div>", t, stop_hex(&s->stop[i]), i == U.stop ? "border-color:#4f9de8" : "");
    }
    END(b);
    snprintf(at, sizeof at, " stop=%d", U.stop);
    c = s->stop[U.stop].c;
    cmyk = s->stop[U.stop].cmyk;
    ROW(b);
    snprintf(t, sizeof t, "swatch.edit id=%d%s pos=$", s->id, at);
    h_num(b, "swpos", T("位置 %", "Pos. %"), t, 'n', s->stop[U.stop].pos * 100);
    END(b);
  }
  static const char *const k[4] = {"c", "m", "y", "k"}, *const K[4] = {"C %", "M %", "Y %", "K %"};
  for (int i = 0; i < 4; i += 2) {
    ROW(b);
    for (int j = i; j < i + 2; j++) {
      char id[8];
      snprintf(id, sizeof id, "sw%s", k[j]);
      snprintf(t, sizeof t, "swatch.edit id=%d%s %s=$", s->id, at, k[j]);
      if (cmyk) h_num(b, id, K[j], t, 'n', c[j] * 100);
      else h_text(b, id, K[j], t, 'n', "-");
    }
    END(b);
  }
  float rgb[3];
  if (cmyk) bd_cmyk_rgb(c, rgb);
  else memcpy(rgb, c, sizeof rgb);
  char hex[12];
  snprintf(hex, sizeof hex, "#%02X%02X%02X", (int)lround(rgb[0] * 255), (int)lround(rgb[1] * 255), (int)lround(rgb[2] * 255));
  ROW(b);
  snprintf(t, sizeof t, "swatch.edit id=%d%s hex=$", s->id, at);
  h_text(b, "swhex", "RGB", t, 's', hex);
  snprintf(t, sizeof t, "swatch.delete id=%d", s->id);
  h_icon(b, "ib", 0, t, "trash");
  END(b);
  END(b);
}
static void panel_styles(BdEd *ed, BdBuf *b) {
  const BdDoc *d = ed->doc;
  char t[128];
  BdCAttr c;
  BdPAttr p;
  bd_ed_text_attrs(ed, &c, &p);
  int any = sel_text(ed) != NULL;
  for (int para = 1; para >= 0; para--) {
    h_sec(b, para ? T("段落スタイル", "Paragraph styles") : T("文字スタイル", "Character styles"));
    int cur = para ? p.style : c.style;
    if (!para) {
      h_act(b, any && !cur ? "row on" : "row", "style.apply para=0 id=0");
      bd_buf_fmt(b, "<div class=\"nm\">%s</div></div>", T("なし", "None"));
    }
    for (int i = 0; i < (para ? d->npstyle : d->ncstyle); i++) {
      int id = para ? d->pstyle[i].id : d->cstyle[i].id;
      snprintf(t, sizeof t, "style.apply para=%d id=%d", para, id);
      h_act(b, any && cur == id ? "row on" : "row", t);
      bd_buf_str(b, "<div class=\"nm\">");
      esc(b, para ? d->pstyle[i].name : d->cstyle[i].name);
      END(b);
      if (any && cur == id) {
        snprintf(t, sizeof t, "style.redefine para=%d id=%d", para, id);
        h_icon(b, "ib", 0, t, "redefine");
        if (!para || i) {
          snprintf(t, sizeof t, "style.delete id=%d", id);
          h_icon(b, "ib", 0, t, "trash");
        }
      }
      END(b);
    }
    if (any && cur && (para ? bd_pstyle(d, cur) != NULL : bd_cstyle(d, cur) != NULL)) {
      bd_buf_str(b, "<div class=\"r\" style=\"margin-top:6px\">");
      snprintf(t, sizeof t, "style.rename id=%d name=$", cur);
      h_text(b, para ? "pname" : "cname", T("名前", "Name"), t, 's', para ? bd_pstyle(d, cur)->name : bd_cstyle(d, cur)->name);
      END(b);
    }
    bd_buf_str(b, "<div class=\"r\" style=\"margin-top:6px\">");
    snprintf(t, sizeof t, "style.new para=%d", para);
    h_btn(b, "g", 0, t, T("選択中の書式から新規作成", "New from selection"));
    END(b);
    END(b);
  }
  h_sec(b, NULL);
  bd_buf_str(b, "<div class=\"note\">");
  bd_buf_str(b, T("テキストを選んでスタイル名を押すと適用します。書式を手で直したあと、丸い矢印を押すとスタイル自体が更新され、使っている箇所すべてに反映されます。",
                  "Select text and click a style to apply it. After changing the format by hand, the round arrow updates the style itself and every place that uses it."));
  END(b);
  END(b);
}

/* ── menus and popups ── */
static const char *const menu_ja[] = {"ファイル", "編集", "オブジェクト", "文字", "表", "ページ", "表示", "ヘルプ"}, *const menu_en[] = {"File", "Edit", "Object", "Type", "Table", "Pages", "View", "Help"};
static const char *const menus[] = {
  "file.new|file.open|-|file.save|file.save_as|-|file.place|font.add|-|export.pdf|export.png|export.idml|-|doc.setup|doc.icc|doc.icc_clear|app.quit",
  "edit.undo|edit.redo|-|edit.cut|edit.copy|edit.paste|edit.paste_place|edit.duplicate|edit.delete|-|edit.select_all|edit.deselect|-|edit.find",
  "item.front|item.forward|item.backward|item.back|-|item.group|item.ungroup|item.lock|item.unlock|item.hide|item.show|-|item.rotate|item.to_path|item.fit_text",
  "text.bold|text.italic|text.underline|text.larger|text.smaller|-|text.ruby|text.vertical|text.pagenum|text.colbreak|text.framebreak|-|text.placeholder|text.unthread",
  "table.add|table.from_text|table.to_text|-|table.row_above|table.row_below|table.col_left|table.col_right|table.row_delete|table.col_delete|-|table.merge|table.split|table.even_cols|table.even_rows|table.head",
  "page.add|page.duplicate|page.delete|-|page.prev|page.next|-|parent.new|guides.clear",
  "view.fit|view.fit_spread|view.actual|view.zoom_in|view.zoom_out|-|view.preview|view.guides|view.grid|view.edges|view.rulers|view.snap|-|view.unit|view.lang",
  "help.sample|help.sample2|-|help.keys|help.about"
};
static const char *const ctx_menu = "edit.cut|edit.copy|edit.paste|edit.duplicate|edit.delete|-|item.front|item.forward|item.backward|item.back|-|item.group|item.ungroup|item.lock|-|item.fit_text|text.vertical|text.placeholder";
static const char *const table_menu = "edit.cut|edit.copy|edit.paste|edit.delete|-|table.row_above|table.row_below|table.col_left|table.col_right|table.row_delete|table.col_delete|-|table.merge|table.split|table.even_cols|table.even_rows|table.head|table.to_text";
static int checked(const BdEd *ed, const char *id) {
  return !strcmp(id, "view.preview") ? ed->preview : !strcmp(id, "view.guides") ? ed->show_guides : !strcmp(id, "view.grid") ? ed->show_grid : !strcmp(id, "view.edges") ? ed->show_edges : !strcmp(id, "view.rulers") ? ed->show_rulers : !strcmp(id, "view.snap") ? ed->snap : 0;
}
static int h_menu(BdEd *ed, BdBuf *b, const char *m) {
  int n = 0;
  while (*m) {
    char id[48];
    int k = 0;
    while (*m && *m != '|') id[k++] = *m++;
    id[k] = 0;
    if (*m) m++;
    if (id[0] == '-') {
      bd_buf_str(b, "<div class=\"sep\"></div>");
      n++;
      continue;
    }
    const BdCommand *c = bd_command(id);
    if (!c || (U.web && !strcmp(id, "app.quit"))) continue;
    int off = ((c->flags & BD_CF_SEL) && !ed->nsel) || (!strcmp(id, "edit.undo") && !ed->npos) || (!strcmp(id, "edit.redo") && ed->npos == ed->nundo);
    h_act(b, off ? "mi off" : "mi", id);
    bd_buf_fmt(b, "<div class=\"mk\">%s</div><div class=\"nm\">", checked(ed, id) ? "✓" : "");
    esc(b, T(c->ja, c->en));
    bd_buf_str(b, "</div><div class=\"key\">");
    esc(b, c->key);
    bd_buf_str(b, "</div></div>");
    n++;
  }
  return n;
}
static void h_item(BdBuf *b, int on, const char *cmd, const char *label) {
  h_act(b, "mi", cmd);
  bd_buf_fmt(b, "<div class=\"mk\">%s</div><div class=\"nm\">", on ? "✓" : "");
  esc(b, label);
  bd_buf_str(b, "</div></div>");
}
static void build_pop(BdEd *ed) {
  BdBuf b = {0};
  char t[200];
  int w = 210, rows = 0;
  BdCAttr c;
  BdPAttr p;
  bd_ed_text_attrs(ed, &c, &p);
  if (!strncmp(U.pop, "menu", 4)) rows = h_menu(ed, &b, menus[U.pop[4] - '0']), w = 292;
  else if (!strcmp(U.pop, "ctx")) {
    Range q;
    rows = h_menu(ed, &b, cell_range(ed, &q) ? table_menu : ctx_menu);
    w = 270;
  }
  else if (!strcmp(U.pop, "font"))
    for (int i = 0; i < bd_font_family_count(); i++, rows++) {
      BdArgs a;
      BdBuf q = {0};
      bd_buf_fmt(&q, "text.set family=\"%s\"", bd_font_family(i));
      a.s = q.s;
      h_item(&b, !strcmp(c.family, bd_font_family(i)), a.s, bd_font_family(i));
      bd_buf_free(&q);
    }
  if (!strcmp(U.pop, "font")) {
    h_item(&b, 0, "font.add", T("フォントを追加…", "Add font…"));
    rows++;
    w = 230;
  }
  if (!strcmp(U.pop, "pstyle")) for (int i = 0; i < ed->doc->npstyle; i++, rows++) {
      snprintf(t, sizeof t, "style.apply para=1 id=%d", ed->doc->pstyle[i].id);
      h_item(&b, p.style == ed->doc->pstyle[i].id, t, ed->doc->pstyle[i].name);
    }
  if (!strcmp(U.pop, "cstyle")) {
    h_item(&b, !c.style, "style.apply para=0 id=0", T("なし", "None"));
    for (int i = rows = 0; i < ed->doc->ncstyle; i++, rows++) {
      snprintf(t, sizeof t, "style.apply para=0 id=%d", ed->doc->cstyle[i].id);
      h_item(&b, c.style == ed->doc->cstyle[i].id, t, ed->doc->cstyle[i].name);
    }
    rows++;
  }
  if (!strcmp(U.pop, "zoom")) {
    static const int z[] = {25, 50, 75, 100, 150, 200, 400, 800};
    for (int i = 0; i < 8; i++, rows++) {
      char l[16];
      snprintf(t, sizeof t, "view.zoom pct=%d", z[i]);
      snprintf(l, sizeof l, "%d%%", z[i]);
      h_item(&b, 0, t, l);
    }
    h_item(&b, 0, "view.fit", T("ページ全体", "Fit page"));
    h_item(&b, 0, "view.fit_spread", T("スプレッド全体", "Fit spread"));
    rows += 2;
    w = 160;
  }
  if (!strcmp(U.pop, "unit")) for (int i = 0; i < BD_U_COUNT; i++, rows++) {
      snprintf(t, sizeof t, "view.unit u=%d", i);
      h_item(&b, ed->unit == i, t, bd_unit_names[i]);
      w = 110;
    }
  if (!strcmp(U.pop, "check")) {
    for (int i = 0; i < U.npr; i++, rows++) {
      snprintf(t, sizeof t, "ui.goto %d", U.pr[i].item);
      char l[200];
      if (U.pr[i].page >= 0) snprintf(l, sizeof l, "%d: %s", ed->doc->first_page + U.pr[i].page, U.pr[i].text);
      else bd_copy(l, sizeof l, U.pr[i].text);
      h_item(&b, 0, t, l);
    }
    if (!U.npr) h_item(&b, 0, "ui.close", T("問題は見つかりませんでした", "No problems found")), rows = 1;
    w = 320;
  }
  int extra = 0;
  if (!strcmp(U.pop, "color")) {
    int cur = current_color(ed);
    bd_buf_str(&b, "<div class=\"pal\">");
    color_cmd(0, t, sizeof t);
    h_swatch(&b, "sw", 0, t);
    for (int i = 0; i < ed->doc->nswatch; i++) {
      color_cmd(ed->doc->swatch[i].id, t, sizeof t);
      h_swatch(&b, "sw", ed->doc->swatch[i].id, t);
    }
    bd_buf_str(&b, "</div><div class=\"note\" style=\"padding:2px 6px\">");
    esc(&b, sw_name(ed, cur));
    bd_buf_str(&b, "</div><div class=\"r\" style=\"padding:4px 4px;width:226px\">");
    char hex[12];
    float rgb[3];
    bd_swatch_rgb(ed->doc, cur, 1, rgb);
    snprintf(hex, sizeof hex, "#%02X%02X%02X", (int)lround(rgb[0] * 255), (int)lround(rgb[1] * 255), (int)lround(rgb[2] * 255));
    snprintf(t, sizeof t, "color.apply t=%s hex=$", target_name[U.target & 7]);
    h_text(&b, "pophex", "RGB", t, 's', hex);
    h_btn(&b, "", 0, "ui.tab 3", T("編集", "Edit"));
    bd_buf_str(&b, "</div>");
    w = 238;
    extra = 66 + 29 * (ed->doc->nswatch / 6 + 1);
  }
  set_html("pop", &b);
  int i = luna_get_element_by_id("pop");
  double hgt = BD_MIN(rows * 25 + 14 + extra, U.H / U.s - 12);
  double x = BD_CLAMP(U.px / U.s, 4, BD_MAX(U.W / U.s - w - 4, 4)), y = BD_CLAMP(U.py / U.s, 4, BD_MAX(U.H / U.s - hgt - 4, 4));
  snprintf(t, sizeof t, "left:%dpx;top:%dpx;width:%dpx;max-height:%dpx", (int)(x * U.s), (int)(y * U.s), (int)(w * U.s), (int)((U.H / U.s - 12) * U.s));
  luna_dom_set_attr(i, "style", t);
  luna_dom_restyle(i);
}

/* ── dialogs ── */
static int is_dir(const char *p);
static int list_dir(const char *p, char ***names, int **dirs);
static int by_name(const void *a, const void *b) {
  const char *const *x = a, *const *y = b;
  return strcmp(*x, *y);
}
static int ext_ok(const char *n) {
  const char *e = strrchr(n, '.');
  char l[12];
  if (!e || strlen(e) > 10) return 0;
  int i = 0;
  for (; e[i]; i++) l[i] = (char)(e[i] >= 'A' && e[i] <= 'Z' ? e[i] + 32 : e[i]);
  l[i] = 0;
  if (!strcmp(U.ftype, "place")) return strstr(".png.jpg.jpeg.bmp.gif.tga.psd.txt.md.csv.tsv.ttf.otf.ttc.icc.icm", l) != NULL;
  if (!strcmp(U.ftype, "open") || !strcmp(U.ftype, "save")) return !strcmp(l, ".bdesign") || !strcmp(l, ".json") || (U.ftype[0] == 'o' && !strcmp(l, ".idml"));
  return !strcmp(l + 1, U.ftype);
}
static const char *const presets[] = {
  "A4|210|297", "A5|148|210", "B5|182|257", "A4 横/Landscape|297|210", "A3|297|420", "Letter|215.9|279.4", "はがき/Postcard|100|148", "名刺/Card|91|55", "正方形/Square|210|210", "16:9|338.667|190.5"
};
static void h_check(BdBuf *b, const char *cmd, int on, const char *label) {
  h_btn(b, "g", on, cmd, label);
}
static void build_dialog(BdEd *ed) {
  BdBuf b = {0};
  char t[600];
  bd_buf_str(&b, "<div class=\"dt\">");
  if (!strcmp(U.dlg, "new") || !strcmp(U.dlg, "setup")) {
    int nw = U.dlg[0] == 'n';
    bd_buf_str(&b, nw ? T("新規ドキュメント", "New document") : T("ドキュメント設定", "Document setup"));
    bd_buf_str(&b, "</div><div class=\"grid\" style=\"gap:5px;margin-bottom:10px\">");
    for (size_t i = 0; i < sizeof presets / sizeof *presets; i++) {
      char l[48];
      const char *s = presets[i];
      size_t n = strcspn(s, "|/");
      if (s[n] == '/' && ed->lang) s += n + 1, n = strcspn(s, "|");
      snprintf(l, sizeof l, "%.*s", (int)n, s);
      snprintf(t, sizeof t, "ui.preset %d", (int)i);
      h_btn(&b, "", 0, t, l);
    }
    END(&b);
    ROW(&b);
    h_num(&b, "nw", T("幅", "Width"), "", 'u', U.ns.w);
    h_num(&b, "nh", T("高さ", "Height"), "", 'u', U.ns.h);
    END(&b);
    ROW(&b);
    h_num(&b, "np", T("ページ数", "Pages"), "", 'n', U.ns.pages);
    h_num(&b, "nbl", T("裁ち落とし", "Bleed"), "", 'u', U.ns.bleed);
    END(&b);
    ROW(&b);
    h_num(&b, "nt", T("余白 上", "Top"), "", 'u', U.ns.m_t);
    h_num(&b, "nb", T("余白 下", "Bottom"), "", 'u', U.ns.m_b);
    END(&b);
    ROW(&b);
    h_num(&b, "ni", U.ns.facing ? T("ノド", "Inside") : T("余白 左", "Left"), "", 'u', U.ns.m_in);
    h_num(&b, "no", U.ns.facing ? T("小口", "Outside") : T("余白 右", "Right"), "", 'u', U.ns.m_out);
    END(&b);
    ROW(&b);
    h_num(&b, "nc", T("段数", "Columns"), "", 'n', U.ns.cols);
    h_num(&b, "ng", T("段間", "Gutter"), "", 'u', U.ns.gutter);
    END(&b);
    ROW(&b);
    h_check(&b, "ui.toggle facing", U.ns.facing, T("見開き", "Facing pages"));
    h_check(&b, "ui.toggle rtl", U.ns.rtl, T("右開き(縦組み)", "Right to left"));
    END(&b);
    bd_buf_str(&b, "<div class=\"df\">");
    h_btn(&b, "", 0, "ui.close", T("キャンセル", "Cancel"));
    h_btn(&b, "main", 0, "ui.ok", nw ? T("作成", "Create") : T("適用", "Apply"));
    END(&b);
  } else if (!strcmp(U.dlg, "file")) {
    char **nm = NULL;
    int *isd = NULL, n = list_dir(U.dir, &nm, &isd), sv = strcmp(U.ftype, "open") && strcmp(U.ftype, "place");
    bd_buf_str(&b, !strcmp(U.ftype, "open") ? T("開く", "Open") : !strcmp(U.ftype, "place") ? T("配置するファイル", "Place a file") : !strcmp(U.ftype, "save") ? T("名前を付けて保存", "Save as") : !strcmp(U.ftype, "pdf") ? T("PDF 書き出し", "Export PDF") : !strcmp(U.ftype, "idml") ? T("IDML 書き出し (InDesign CS6 以降)", "Export IDML (InDesign CS6 or later)") : T("PNG 書き出し", "Export PNG"));
    bd_buf_str(&b, "</div>");
    if (U.web) n = 0;
    else {
      ROW(&b);
      h_text(&b, "dir", T("場所", "Folder"), "ui.cd $", 's', U.dir);
      END(&b);
      bd_buf_str(&b, "<div class=\"list\">");
      h_act(&b, "row", "ui.cd ..");
      bd_buf_fmt(&b, "<div class=\"nm\">%s</div></div>", T("↑ 上の階層へ", "↑ Up"));
      for (int pass = 1; pass >= 0; pass--) for (int i = 0, k = 0; i < n && k < 400; i++) {
          if (isd[i] != pass || (!pass && !ext_ok(nm[i]))) continue;
          k++;
          snprintf(t, sizeof t, "%s %s", pass ? "ui.cd" : "ui.pick", nm[i]);
          h_act(&b, "row", t);
          bd_buf_str(&b, "<div class=\"nm\">");
          esc(&b, nm[i]);
          if (pass) bd_buf_str(&b, "/");
          bd_buf_str(&b, "</div></div>");
        }
      END(&b);
    }
    if (sv || !U.web) {
      ROW(&b);
      h_text(&b, "file", T("名前", "Name"), "", 'x', U.fname);
      END(&b);
    }
    if (!strcmp(U.ftype, "pdf")) {
      ROW(&b);
      snprintf(t, sizeof t, "1-%d", ed->doc->npage);
      h_text(&b, "range", T("ページ", "Pages"), "", 'x', t);
      h_check(&b, "ui.toggle marks", U.opt_marks, T("トンボ", "Crop marks"));
      h_check(&b, "ui.toggle bleed", U.opt_bleed, T("裁ち落とし", "Bleed"));
      END(&b);
      ROW(&b);
      h_label(&b, T("規格", "Standard"));
      h_seg(&b, "ui.toggle x", T("通常の PDF|PDF/X-4|PDF/X-1a", "Plain PDF|PDF/X-4|PDF/X-1a"), U.opt_x);
      if (U.opt_x < 2) h_check(&b, "ui.toggle cmyk", U.opt_cmyk, T("RGB→CMYK", "RGB→CMYK"));
      END(&b);
      if (U.opt_x || U.opt_cmyk) {
        const char *pn = bd_profile_name(ed->doc);
        bd_buf_str(&b, "<div class=\"note\">");
        bd_buf_str(&b, T("印刷プロファイル: ", "Printing profile: "));
        esc(&b, pn ? pn : T("汎用 CMYK(内蔵)。入稿先が指定する ICC プロファイルを「ファイル > 印刷プロファイルを読み込む」で読み込んでください", "generic CMYK (built in). Load the ICC profile your printer asks for with File > Load Printing Profile"));
        bd_buf_str(&b, "</div>");
      }
    }
    if (!strcmp(U.ftype, "png")) {
      ROW(&b);
      h_num(&b, "page", T("ページ", "Page"), "", 'n', ed->cur_page + 1);
      h_num(&b, "dpi", "dpi", "", 'n', 150);
      END(&b);
    }
    bd_buf_str(&b, "<div class=\"df\">");
    h_btn(&b, "", 0, "ui.close", T("キャンセル", "Cancel"));
    h_btn(&b, "main", 0, "ui.ok", sv ? T("保存", "Save") : T("開く", "Open"));
    END(&b);
    for (int i = 0; i < n; i++) free(nm[i]);
    free(nm);
    free(isd);
  } else if (!strcmp(U.dlg, "table")) {
    bd_buf_str(&b, T("表を作成", "New table"));
    bd_buf_str(&b, "</div>");
    ROW(&b);
    h_num(&b, "trow", T("行数", "Rows"), "", 'n', 4);
    h_num(&b, "tcol", T("列数", "Columns"), "", 'n', 3);
    h_num(&b, "thd", T("見出し行", "Header"), "", 'n', 1);
    END(&b);
    bd_buf_str(&b, "<div class=\"note\">");
    bd_buf_str(&b, T("Tab で次のセルへ移動し、最後のセルでは行が増えます。セルをまたいでドラッグすると範囲を選択できます。罫線をドラッグすると幅と高さが変わります。CSV / TSV ファイルを配置しても表になります。",
                     "Tab moves to the next cell and adds a row after the last one. Drag across cells to mark a range; drag a line to change widths and heights. CSV and TSV files can be placed as tables, too."));
    bd_buf_str(&b, "</div><div class=\"df\">");
    h_btn(&b, "", 0, "ui.close", T("キャンセル", "Cancel"));
    h_btn(&b, "main", 0, "ui.ok", T("作成", "Create"));
    END(&b);
  } else if (!strcmp(U.dlg, "ask")) {
    bd_buf_str(&b, T("変更を保存しますか?", "Save changes?"));
    bd_buf_str(&b, "</div><div class=\"note\">");
    esc(&b, ed->doc->title);
    bd_buf_str(&b, T(" には保存していない変更があります。", " has changes that are not saved."));
    bd_buf_str(&b, "</div><div class=\"df\">");
    h_btn(&b, "", 0, "ui.close", T("キャンセル", "Cancel"));
    h_btn(&b, "", 0, "ui.discard", T("保存しない", "Don't save"));
    h_btn(&b, "main", 0, "file.save", T("保存", "Save"));
    END(&b);
  } else if (!strcmp(U.dlg, "keys")) {
    bd_buf_str(&b, T("ショートカット一覧", "Keyboard shortcuts"));
    bd_buf_str(&b, "</div><div class=\"keys\">");
    static const char *const tk[] = {"V", "A", "T", "\\", "P", "F", "M", "L", "Y", "I", "H", "Z"}, *const tj[] = {"選択", "ダイレクト選択", "文字", "線", "ペン", "画像枠", "長方形", "楕円", "多角形", "スポイト", "手のひら", "ズーム"}, *const te[] = {"Select", "Direct select", "Type", "Line", "Pen", "Picture frame", "Rectangle", "Ellipse", "Polygon", "Eyedropper", "Hand", "Zoom"};
    for (int i = 0; i < 12; i++) bd_buf_fmt(&b, "<div class=\"kr\"><div class=\"kk\">%s</div><div>%s</div></div>", tk[i], (ed->lang ? te : tj)[i]);
    for (const BdCommand *c = bd_commands; c->id; c++) if (c->key[0]) {
        bd_buf_fmt(&b, "<div class=\"kr\"><div class=\"kk\">%s</div><div>", c->key);
        esc(&b, T(c->ja, c->en));
        bd_buf_str(&b, "</div></div>");
      }
    bd_buf_str(&b, "</div><div class=\"df\">");
    h_btn(&b, "main", 0, "ui.close", T("閉じる", "Close"));
    END(&b);
  } else {
    bd_buf_str(&b, "bDesign " BD_VERSION "</div><div class=\"note\">");
    bd_buf_str(&b, T("C 言語と luna-ui で書かれたページレイアウトアプリです。</div><div class=\"note\">Copyright (c) 2026 Yuichiro Nakada / MPL-2.0</div><div class=\"note\" style=\"height:8px\"></div><div class=\"note\">画面構成と機能の考え方は DesignCraft (storytold/designcraft) を参考にしました(コードは含みません)。</div><div class=\"note\">同梱フォント: Noto Sans/Serif JP、Source Sans 3、Source Serif 4 (SIL OFL 1.1)",
                     "A page layout application written in C with luna-ui.</div><div class=\"note\">Copyright (c) 2026 Yuichiro Nakada / MPL-2.0</div><div class=\"note\" style=\"height:8px\"></div><div class=\"note\">The layout of the interface and its features follow the example of DesignCraft (storytold/designcraft); no code was taken from it.</div><div class=\"note\">Bundled fonts: Noto Sans/Serif JP, Source Sans 3, Source Serif 4 (SIL OFL 1.1)"));
    bd_buf_str(&b, "</div><div class=\"df\">");
    h_btn(&b, "main", 0, "ui.close", T("閉じる", "Close"));
    END(&b);
  }
  set_html("dlg", &b);
}
static const char *field(const char *id) {
  char t[32];
  snprintf(t, sizeof t, "f-%s", id);
  int i = luna_get_element_by_id(t);
  return i >= 0 ? luna_get_value(i) : "";
}
static double field_len(const char *id, double def) {
  double v;
  return bd_unit_parse(field(id), U.ed->unit, &v) ? v : def;
}
static void read_setup(void) {
  BdDocSetup *s = &U.ns;
  const char *e;
  s->w = BD_CLAMP(field_len("nw", s->w), 20, 14400);
  s->h = BD_CLAMP(field_len("nh", s->h), 20, 14400);
  s->bleed = field_len("nbl", s->bleed);
  s->m_t = field_len("nt", s->m_t);
  s->m_b = field_len("nb", s->m_b);
  s->m_in = field_len("ni", s->m_in);
  s->m_out = field_len("no", s->m_out);
  s->gutter = field_len("ng", s->gutter);
  s->pages = BD_CLAMP((int)bd_strtod(field("np"), &e), 1, 2000);
  s->cols = BD_CLAMP((int)bd_strtod(field("nc"), &e), 1, 20);
}
static void open_dialog(const char *name) {
  bd_copy(U.dlg, sizeof U.dlg, name);
  U.pop[0] = 0;
  show("pop", 0);
  U.fid[0] = 0;
  luna_focus_element(-1);
  show("veil", 1);
  build_dialog(U.ed);
}
static void close_dialog(void) {
  U.dlg[0] = 0;
  U.fid[0] = 0;
  luna_focus_element(-1);
  show("veil", 0);
}
static void start_file(BdEd *ed, const char *type, const char *ext) {
  bd_copy(U.ftype, sizeof U.ftype, type);
  if (*ext) {
    char t[300];
    bd_copy(t, sizeof t, ed->path[0] ? base_name(ed->path) : ed->doc->title);
    char *d = ed->path[0] ? strrchr(t, '.') : NULL;
    if (d) *d = 0;
    for (char *q = t; *q; q++) if (strchr("/\\:*?\"<>|", *q)) *q = '-';
    snprintf(U.fname, sizeof U.fname, "%.280s%s", t, ext);
  } else U.fname[0] = 0;
  open_dialog("file");
}
static void find_bar(BdEd *ed) {
  BdBuf b = {0};
  ROW(&b);
  h_text(&b, "find", T("検索", "Find"), "", 'x', U.find_s);
  h_btn(&b, "", 0, "ui.find", T("次へ", "Next"));
  h_icon(&b, "ib", 0, "ui.findclose", "close");
  END(&b);
  bd_buf_str(&b, "<div class=\"r\" style=\"margin-bottom:0px\">");
  h_text(&b, "repl", T("置換", "Change"), "", 'x', U.find_r);
  h_btn(&b, "", 0, "ui.replace 0", T("置換", "Change"));
  h_btn(&b, "", 0, "ui.replace 1", T("すべて置換", "All"));
  END(&b);
  set_html("find", &b);
}
static void focus_field(const char *id) {
  char t[32];
  snprintf(t, sizeof t, "f-%s", id);
  int i = luna_get_element_by_id(t);
  if (i < 0) return;
  luna_focus_element(i);
  luna_input_select_all(i);
}
static void ui_action(BdEd *ed, const char *a) {                     /* what the engine asks the host to show */
  if (!strcmp(a, "file.new") || !strcmp(a, "doc.setup")) {
    const BdDoc *d = ed->doc;
    if (a[0] == 'd') U.ns = (BdDocSetup) {
      .w = d->w, .h = d->h, .m_t = d->m_t, .m_b = d->m_b, .m_in = d->m_in, .m_out = d->m_out, .bleed = d->bleed, .gutter = d->gutter, .cols = d->cols, .pages = d->npage, .facing = d->facing, .rtl = d->rtl
    };
    else U.ns = (BdDocSetup) {
      .w = 595.276, .h = 841.89, .m_t = 42.5197, .m_b = 42.5197, .m_in = 42.5197, .m_out = 42.5197, .bleed = 8.50394, .gutter = 14.1732, .cols = 1, .pages = 1
    };
    open_dialog(a[0] == 'd' ? "setup" : "new");
  } else if (!strcmp(a, "file.open") || !strcmp(a, "file.place")) {
#ifdef __EMSCRIPTEN__
    bd_js_open(a[5] == 'o' ? ".bdesign,.json,.idml" : "image/*,.txt,.md,.csv,.tsv,.ttf,.otf,.ttc,.icc,.icm");
#else
    start_file(ed, a[5] == 'o' ? "open" : "place", "");
#endif
  } else if (!strcmp(a, "file.save_as")) start_file(ed, "save", ".bdesign");
  else if (!strcmp(a, "export.pdf")) start_file(ed, "pdf", ".pdf");
  else if (!strcmp(a, "export.idml")) start_file(ed, "idml", ".idml");
  else if (!strcmp(a, "export.png")) start_file(ed, "png", ".png");
  else if (!strcmp(a, "table.add")) open_dialog("table");
  else if (!strcmp(a, "text.ruby")) {
    U.tab = TAB_PROP;
    U.panel = 1;
    bd_copy(U.want, sizeof U.want, "ruby");
  } else if (!strcmp(a, "help.keys")) open_dialog("keys");
  else if (!strcmp(a, "help.about")) open_dialog("about");
  else if (!strcmp(a, "edit.find")) {
    find_bar(ed);
    show("find", 1);
    focus_field("find");
  } else if (!strcmp(a, "app.quit")) {
    if (ed->dirty) {
      bd_copy(U.pending, sizeof U.pending, "app.quit");
      open_dialog("ask");
    } else U.quit = 1;
  }
}
static void join(char *o, size_t cap, const char *dir, const char *n) {
  size_t l = strlen(dir);
  if (n[0] == '/' || (n[0] && n[1] == ':')) bd_copy(o, cap, n);
  else snprintf(o, cap, "%s%s%s", dir, l && (dir[l - 1] == '/' || dir[l - 1] == '\\') ? "" : "/", n);
}
static void file_ok(BdEd *ed) {
  char p[1400], n[300];
  bd_copy(n, sizeof n, field("file"));
  if (!*n) return;
  bd_copy(U.fname, sizeof U.fname, n);
  if (strcmp(U.ftype, "open") && strcmp(U.ftype, "place")) {
    const char *want = !strcmp(U.ftype, "save") ? "bdesign" : U.ftype, *e = strrchr(n, '.');
    if (!e || strcmp(e + 1, want)) snprintf(U.fname, sizeof U.fname, "%.280s.%s", n, want);
  }
  join(p, sizeof p, U.dir, U.fname);
  if (U.web) bd_copy(p, sizeof p, U.fname);
  BdBuf c = {0};
  const char *ty = U.ftype;
  bd_buf_str(&c, !strcmp(ty, "pdf") ? "export.pdf path=\"" : !strcmp(ty, "png") ? "export.png path=\"" : !strcmp(ty, "idml") ? "export.idml path=\"" : "\"");
  for (const char *q = p; *q; q++) {
    if (*q == '"' || *q == '\\') bd_buf_str(&c, "\\");
    bd_buf_put(&c, q, 1);
  }
  bd_buf_str(&c, "\"");
  int ok = 1;
  const char *e;
  if (!strcmp(ty, "pdf")) {
    int from = (int)bd_strtod(field("range"), &e), to = from;
    while (*e == ' ' || *e == '-' || *e == '~') e++;
    if (*e) to = (int)bd_strtod(e, &e);
    from = BD_CLAMP(from, 1, ed->doc->npage);
    to = BD_CLAMP(to, from, ed->doc->npage);
    bd_buf_fmt(&c, " marks=%d bleed=%d from=%d to=%d x=%d cmyk=%d", U.opt_marks, U.opt_bleed, from, to, U.opt_x == 2 ? 1 : U.opt_x ? 4 : 0, U.opt_cmyk);
    ok = bd_cmd_line(ed, c.s) >= 0;
  } else if (!strcmp(ty, "png")) {
    bd_buf_fmt(&c, " page=%d dpi=%d", (int)bd_strtod(field("page"), &e), (int)bd_strtod(field("dpi"), &e));
    ok = bd_cmd_line(ed, c.s) >= 0;
  } else if (!strcmp(ty, "idml")) ok = bd_cmd_line(ed, c.s) >= 0;
  else if (!strcmp(ty, "save")) ok = bd_ed_save(ed, p);
  else if (!strcmp(ty, "open")) ok = bd_ed_open(ed, p);
  else {
    size_t len;
    uint8_t *d = bd_read_file(p, &len);
    ok = d && bd_ed_drop(ed, p, d, len, NULL);
    if (!d) bd_ed_status(ed, 1, T("%s を読めません", "Cannot read %s"), U.fname);
  }
  bd_buf_free(&c);
  if (ok) {
    close_dialog();
    if (U.pending[0] && !ed->dirty) {
      char t[64];
      bd_copy(t, sizeof t, U.pending);
      U.pending[0] = 0;
      ui_queue(t);
    }
  }
}
static void run(BdEd *ed, const char *c) {
  char t[700];
  if (strncmp(c, "ui.", 3)) {
    int close = U.pop[0] && strncmp(c, "view.unit", 9) != 0;
    if (close || U.pop[0]) {
      U.pop[0] = 0;
      show("pop", 0);
    }
    if (ed->dirty && (!strcmp(c, "file.new") || !strcmp(c, "file.open") || !strncmp(c, "help.sample", 11))) {
      bd_copy(U.pending, sizeof U.pending, c);
      open_dialog("ask");
      return;
    }
    if (!strcmp(U.dlg, "ask")) close_dialog();
    bd_cmd_line(ed, c);
    if (!strncmp(c, "file.save", 9) && U.pending[0] && !ed->dirty) {
      bd_copy(t, sizeof t, U.pending);
      U.pending[0] = 0;
      ui_queue(t);
    }
    return;
  }
  c += 3;
  const char *arg = strchr(c, ' ');
  arg = arg ? arg + 1 : "";
  if (!strncmp(c, "pop", 3) || !strncmp(c, "menu", 4)) {
    char n[24];
    if (c[0] == 'm') snprintf(n, sizeof n, "menu%.1s", arg);
    else {
      snprintf(n, sizeof n, "%.*s", (int)strcspn(arg, " "), arg);
      if (!strcmp(n, "color")) U.target = arg[6] - '0';
    }
    int same = !strcmp(U.pop, n) && strcmp(n, "color");
    bd_copy(U.pop, sizeof U.pop, same ? "" : n);
    show("pop", !same);
    if (!same) build_pop(ed);
  } else if (!strncmp(c, "tab", 3)) {
    U.tab = atoi(arg);
    U.panel = 1;
    U.pop[0] = 0;
    show("pop", 0);
    if (U.tab == TAB_COLOR && current_color(ed) > BD_SW_BLACK) U.swatch = current_color(ed);
  } else if (!strncmp(c, "target", 6)) U.target = atoi(arg);
  else if (!strncmp(c, "swatch", 6)) U.swatch = U.swatch == atoi(arg) ? 0 : atoi(arg), U.stop = 0;
  else if (!strncmp(c, "stop", 4)) U.stop = atoi(arg);
  else if (!strncmp(c, "newswatch", 9)) {
    snprintf(t, sizeof t, "name=\"%s %d\" c=70 m=30 y=20 k=0", T("カラー", "Colour"), ed->doc->nswatch - 1);
    bd_cmd(ed, "swatch.new", t);
    U.swatch = ed->doc->swatch[ed->doc->nswatch - 1].id;
  } else if (!strncmp(c, "panel", 5)) U.panel = !U.panel;
  else if (!strncmp(c, "close", 5)) {
    U.pending[0] = 0;
    if (U.pop[0]) {
      U.pop[0] = 0;
      show("pop", 0);
    } else close_dialog();
  } else if (!strncmp(c, "discard", 7)) {
    ed->dirty = 0;
    close_dialog();
    bd_copy(t, sizeof t, U.pending);
    U.pending[0] = 0;
    ui_queue(t);
  } else if (!strncmp(c, "preset", 6)) {
    const char *s = presets[BD_CLAMP(atoi(arg), 0, 9)], *e;
    read_setup();
    s = strchr(s, '|') + 1;
    U.ns.w = bd_strtod(s, &e) * 72 / 25.4;
    U.ns.h = bd_strtod(e + 1, &e) * 72 / 25.4;
    double m = BD_CLAMP(BD_MIN(U.ns.w, U.ns.h) * 0.0714, 8, 60);
    U.ns.m_t = U.ns.m_b = U.ns.m_in = U.ns.m_out = m;
    build_dialog(ed);
  } else if (!strncmp(c, "toggle", 6)) {
    if (!strcmp(arg, "marks")) U.opt_marks = !U.opt_marks;
    else if (!strcmp(arg, "bleed")) U.opt_bleed = !U.opt_bleed;
    else if (arg[0] == 'x') U.opt_x = arg[1] - '0';
    else if (!strcmp(arg, "cmyk")) U.opt_cmyk = !U.opt_cmyk;
    else {
      read_setup();
      if (!strcmp(arg, "facing")) U.ns.facing = !U.ns.facing;
      else U.ns.rtl = !U.ns.rtl, U.ns.facing |= U.ns.rtl;
    }
    if (!strcmp(U.dlg, "file")) bd_copy(U.fname, sizeof U.fname, field("file"));
    build_dialog(ed);
  } else if (!strncmp(c, "ok", 2)) {
    if (!strcmp(U.dlg, "file")) file_ok(ed);
    else if (!strcmp(U.dlg, "table")) {
      const char *e;
      snprintf(t, sizeof t, "rows=%d cols=%d head=%d", (int)bd_strtod(field("trow"), &e), (int)bd_strtod(field("tcol"), &e), (int)bd_strtod(field("thd"), &e));
      close_dialog();
      bd_cmd(ed, "table.add", t);
    } else {
      read_setup();
      const BdDocSetup *s = &U.ns;
      snprintf(t, sizeof t, "w=%.4f h=%.4f m_t=%.4f m_b=%.4f m_in=%.4f m_out=%.4f bleed=%.4f gutter=%.4f cols=%d pages=%d facing=%d rtl=%d", s->w, s->h, s->m_t, s->m_b, s->m_in, s->m_out, s->bleed, s->gutter, s->cols, s->pages, s->facing, s->rtl);
      int nw = !strcmp(U.dlg, "new");
      close_dialog();
      bd_cmd(ed, nw ? "file.new" : "doc.set", t);
      bd_ed_fit(ed, s->facing);
    }
  } else if (!strncmp(c, "cd", 2)) {
    if (!strcmp(arg, "..")) {
      size_t n = strlen(U.dir);
      while (n > 1 && (U.dir[n - 1] == '/' || U.dir[n - 1] == '\\')) n--;
      while (n > 1 && U.dir[n - 1] != '/' && U.dir[n - 1] != '\\') n--;
      if (n > 1 && !(n == 3 && U.dir[1] == ':')) n--;
      U.dir[n] = 0;
    } else {
      char p[1024];
      size_t n = strlen(arg);
      char a[600];
      bd_copy(a, sizeof a, arg);
      if (n > 1 && a[0] == '"' && a[n - 1] == '"') a[n - 1] = 0, memmove(a, a + 1, n - 1);
      join(p, sizeof p, U.dir, a);
      if (is_dir(p)) bd_copy(U.dir, sizeof U.dir, p);
      else bd_ed_status(ed, 1, T("フォルダーを開けません", "Cannot open this folder"));
    }
    if (strcmp(U.ftype, "open") && strcmp(U.ftype, "place")) bd_copy(U.fname, sizeof U.fname, field("file"));
    build_dialog(ed);
  } else if (!strncmp(c, "pick", 4)) {
    int i = luna_get_element_by_id("f-file");
    luna_set_value(i, arg);
    if (!strcmp(U.ftype, "open") || !strcmp(U.ftype, "place")) file_ok(ed);
  } else if (!strncmp(c, "goto", 4)) {
    BdItem *it = bd_item(ed->doc, atoi(arg));
    U.pop[0] = 0;
    show("pop", 0);
    if (it) {
      int i = bd_page_index(ed->doc, it->page), id = it->id;
      if (i >= 0) bd_ed_goto(ed, i);
      bd_ed_select(ed, id, 0);
    }
  } else if (!strncmp(c, "findclose", 9)) {
    show("find", 0);
    luna_focus_element(-1);
  } else if (!strncmp(c, "find", 4) || !strncmp(c, "replace", 7)) {
    bd_copy(U.find_s, sizeof U.find_s, field("find"));
    bd_copy(U.find_r, sizeof U.find_r, field("repl"));
    BdBuf b = {0};
    bd_buf_str(&b, c[0] == 'f' ? "find.next s=\"" : "find.replace s=\"");
    for (const char *q = U.find_s; *q; q++) bd_buf_fmt(&b, *q == '"' || *q == '\\' ? "\\%c" : "%c", *q);
    bd_buf_str(&b, "\" r=\"");
    for (const char *q = U.find_r; *q; q++) bd_buf_fmt(&b, *q == '"' || *q == '\\' ? "\\%c" : "%c", *q);
    bd_buf_fmt(&b, "\" all=%d", atoi(arg));
    bd_cmd_line(ed, b.s);
    bd_buf_free(&b);
  }
  ed->rev++;
}

/* ── fields: a changed value becomes a command when the field is left ── */
static void commit_field(const char *raw) {
  BdEd *ed = U.ed;
  char v[600], num[40];
  double d;
  const char *e;
  bd_copy(v, sizeof v, raw);
  if (!U.fcmd[0] || !strcmp(v, U.fval)) return;
  BdBuf c = {0}, a = {0};
  if (U.fkind == 'u' || U.fkind == 'n' || U.fkind == 'p') {
    int ok;
    if (U.fkind == 'u') ok = bd_unit_parse(v, ed->unit, &d);
    else {
      d = bd_strtod(v, &e);
      ok = e != v;
      if (!ok && strstr(U.fcmd, "leading")) d = 0, ok = 1;            /* "auto" */
      if (U.fkind == 'p') d /= 100;
    }
    if (!ok) {
      bd_ed_status(ed, 1, T("「%s」は数値として読めません", "\"%s\" is not a number"), v);
      return;
    }
    snprintf(num, sizeof num, "%.10g", d);
    for (char *q = num; *q; q++) if (*q == ',') *q = '.';
    bd_buf_str(&a, num);
  } else {
    bd_buf_str(&a, "\"");
    for (const char *q = v; *q; q++) bd_buf_fmt(&a, *q == '"' || *q == '\\' ? "\\%c" : "%c", *q);
    bd_buf_str(&a, "\"");
  }
  for (const char *q = U.fcmd; *q; q++) if (*q == '$') bd_buf_str(&c, a.s);
    else bd_buf_put(&c, q, 1);
  bd_copy(U.fval, sizeof U.fval, v);
  if (!strncmp(c.s, "ui.", 3)) ui_queue(c.s);
  else bd_cmd_line(ed, c.s);
  bd_buf_free(&c);
  bd_buf_free(&a);
}
static void watch_focus(void) {
  int i = luna_focused_element();
  LunaElement *e = luna_element_at(i);
  char id[24] = "";
  if (i >= 0 && e) luna_dom_get_attr(i, "id", id, sizeof id);
  if (strncmp(id, "f-", 2)) id[0] = 0;
  if (!strcmp(id, U.fid)) return;
  if (U.fid[0]) {
    int o = luna_get_element_by_id(U.fid);
    if (o >= 0) commit_field(luna_get_value(o));
    U.ed->rev++;
  }
  bd_copy(U.fid, sizeof U.fid, id);
  U.fcmd[0] = 0;
  if (!id[0]) return;
  char k[4] = "";
  luna_dom_get_attr(i, "data-set", U.fcmd, sizeof U.fcmd);
  luna_dom_get_attr(i, "data-kind", k, sizeof k);
  U.fkind = k[0];
  bd_copy(U.fval, sizeof U.fval, luna_get_value(i));
  luna_input_select_all(i);
}
static void blur(void) {
  if (luna_focused_element() >= 0) luna_focus_element(-1);
  watch_focus();
}

/* ── input ── */
static int over_canvas(double x, double y) {
  if (U.dlg[0] || x < U.cx || y < U.cy || x >= U.cx + U.cw || y >= U.cy + U.ch) return 0;
  char id[16] = "";
  int i = luna_element_at_point(x, y);
  if (i >= 0) luna_dom_get_attr(i, "id", id, sizeof id);
  return !strcmp(id, "canvas");
}
static int mods_of(int m) {
  return (m & LUNA_MOD_SHIFT ? BD_MOD_SHIFT : 0) | (m & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER) ? BD_MOD_CTRL : 0) | (m & LUNA_MOD_ALT ? BD_MOD_ALT : 0);
}
static int cur_mods;
static void ime_on(void) {                                             /* at once: the next key may already be text */
  if (!U.ed->text_item || U.ime) return;
  U.ime = 1;
  luna_text_input(1, U.click_x, U.click_y, 1, (float)(16 * U.s));
}
static double vx(double x) {
  return (x - U.cx) / U.s;
}
static double vy(double y) {
  return (y - U.cy) / U.s;
}
static int on_button(int button, int action, int mods, double x, double y, void *u) {
  BdEd *ed = U.ed;
  (void)u;
  cur_mods = mods_of(mods);
  if (action == LUNA_RELEASE) {
    if (!ed->drag) return 0;
    bd_ed_up(ed, vx(x), vy(y), cur_mods);
    ime_on();
    luna_app_request_redraw();
    return 1;
  }
  if (U.pop[0]) {
    int i = luna_element_at_point(x, y), pop = luna_get_element_by_id("pop"), in = 0;
    for (int g = 0; i >= 0 && g < 40; g++, i = luna_element_parent(i)) if (i == pop) in = 1;
    if (!in) {
      char was[24];
      bd_copy(was, sizeof was, U.pop);
      blur();
      U.pop[0] = 0;
      show("pop", 0);
      luna_app_request_redraw();
      if (strncmp(was, "menu", 4) || y > U.cy) return 1;
    }
    return 0;
  }
  if (!over_canvas(x, y)) return 0;
  blur();
  if (button == LUNA_MOUSE_BUTTON_RIGHT) {
    bd_ed_down(ed, vx(x), vy(y), 0, 0, 1);
    bd_ed_cancel(ed);
    U.px = (float)x;
    U.py = (float)y;
    bd_copy(U.pop, sizeof U.pop, "ctx");
    show("pop", 1);
    build_pop(ed);
    luna_app_request_redraw();
    return 1;
  }
  double now = luna_platform_time();
  U.clicks = button == 0 && now - U.click_t < 0.4 && fabs(x - U.click_x) + fabs(y - U.click_y) < 6 * U.s ? U.clicks + 1 : 1;
  U.click_t = now;
  U.click_x = (float)x;
  U.click_y = (float)y;
  bd_ed_down(ed, vx(x), vy(y), button == LUNA_MOUSE_BUTTON_MIDDLE ? 1 : 0, cur_mods, U.clicks);
  luna_app_request_redraw();
  return 1;
}
static int on_move(double x, double y, void *u) {
  BdEd *ed = U.ed;
  (void)u;
  uint32_t r = ed->rev;
  if (ed->drag) {
    bd_ed_move(ed, vx(x), vy(y), cur_mods);
    if (ed->rev != r) luna_app_request_redraw();
    return 1;
  }
  int in = !U.pop[0] && over_canvas(x, y), was = U.mouse_in;
  U.mouse_in = in;
  if (!in) {
    if (ed->hover_item) ed->hover_item = 0, ed->rev++;
    return 0;
  }
  bd_ed_move(ed, vx(x), vy(y), cur_mods);
  if (ed->rev != r) luna_app_request_redraw();
  if (!was) return 0;                                                  /* lets the interface drop its hover state */
  if (g_luna_platform.set_cursor) {
    int c = bd_ed_cursor(ed, vx(x), vy(y), cur_mods);
    if (c != U.ctx) g_luna_platform.set_cursor(c);
    U.ctx = c;
  }
  return 1;
}
static int on_wheel_at(double dx, double dy, double x, double y) {
  if (U.pop[0] || !over_canvas(x, y)) return 0;
  bd_ed_wheel(U.ed, dx, dy, vx(x), vy(y), cur_mods);
  luna_app_request_redraw();
  return 1;
}
static int on_wheel(double dx, double dy, void *u) {
  double x, y;
  (void)u;
  luna_get_pointer(&x, &y);
  if (U.mouse_in) x = U.cx + U.ed->dlast.x * U.s, y = U.cy + U.ed->dlast.y * U.s;
  return on_wheel_at(dx, dy, x, y);
}
static int on_touch_ev(const LunaTouchEvent *e, void *u) {
  BdEd *ed = U.ed;
  int k = 0;
  (void)u;
  while (k < U.ntouch && U.touch[k].id != e->id) k++;
  if (e->phase == LUNA_TOUCH_DOWN) {
    if (U.pop[0] || !over_canvas(e->x, e->y)) {
      if (U.pop[0]) {                                                  /* a tap outside closes the popup */
        int i = luna_element_at_point(e->x, e->y), pop = luna_get_element_by_id("pop"), in = 0;
        for (int g = 0; i >= 0 && g < 40; g++, i = luna_element_parent(i)) if (i == pop) in = 1;
        if (!in) {
          U.pop[0] = 0;
          show("pop", 0);
          return 1;
        }
      }
      return 0;
    }
    if (U.ntouch >= 2) return 1;
    U.touch[U.ntouch].id = e->id;
    U.touch[U.ntouch].x = e->x;
    U.touch[U.ntouch++].y = e->y;
    if (U.ntouch == 1) on_button(0, LUNA_PRESS, 0, e->x, e->y, NULL);
    else {
      bd_ed_cancel(ed);
      U.pinch_d = hypot(U.touch[0].x - U.touch[1].x, U.touch[0].y - U.touch[1].y);
      U.pinch_z = ed->zoom;
    }
    return 1;
  }
  if (k == U.ntouch) return 0;
  if (e->phase == LUNA_TOUCH_MOVE) {
    double ox = U.touch[k].x, oy = U.touch[k].y;
    U.touch[k].x = e->x;
    U.touch[k].y = e->y;
    if (U.ntouch == 2) {
      ed->panx += (e->x - ox) / 2 / U.s;
      ed->pany += (e->y - oy) / 2 / U.s;
      double d = hypot(U.touch[0].x - U.touch[1].x, U.touch[0].y - U.touch[1].y);
      if (U.pinch_d > 10) bd_ed_zoom_at(ed, U.pinch_z * d / U.pinch_d, vx((U.touch[0].x + U.touch[1].x) / 2), vy((U.touch[0].y + U.touch[1].y) / 2));
    } else if (ed->drag) bd_ed_move(ed, vx(e->x), vy(e->y), 0);
  } else {
    if (U.ntouch == 1 && ed->drag) bd_ed_up(ed, vx(e->x), vy(e->y), 0);
    memmove(U.touch + k, U.touch + k + 1, (size_t)(U.ntouch - k - 1) * sizeof U.touch[0]);
    U.ntouch--;
  }
  luna_app_request_redraw();
  return 1;
}
static const char *key_name(int k, int sc) {
  static char t[4];
  static const struct {
    int k;
    const char *n;
  } m[] = {
    {LUNA_KEY_LEFT, "Left"}, {LUNA_KEY_RIGHT, "Right"}, {LUNA_KEY_UP, "Up"}, {LUNA_KEY_DOWN, "Down"}, {LUNA_KEY_HOME, "Home"}, {LUNA_KEY_END, "End"}, {LUNA_KEY_PAGE_UP, "PageUp"}, {LUNA_KEY_PAGE_DOWN, "PageDown"},
    {LUNA_KEY_DELETE, "Delete"}, {LUNA_KEY_BACKSPACE, "Backspace"}, {LUNA_KEY_ENTER, "Enter"}, {LUNA_KEY_KP_ENTER, "Enter"}, {LUNA_KEY_TAB, "Tab"}, {LUNA_KEY_ESCAPE, "Escape"}, {LUNA_KEY_SPACE, "Space"}, {LUNA_KEY_F1, "F1"},
    {LUNA_KEY_KP_ADD, "="}, {LUNA_KEY_KP_SUBTRACT, "-"}
  };
#ifdef __EMSCRIPTEN__
  if (sc == 91 || sc == 93 || sc == 224) return "";                    /* the Meta keys share numbers with [ and ] */
#else
  (void)sc;
#endif
  for (size_t i = 0; i < sizeof m / sizeof *m; i++) if (m[i].k == k) return m[i].n;
  if (k > 32 && k < 97) {
    t[0] = (char)k;
    t[1] = 0;
    return t;
  }
  return "";
}
static int step_field(int i, int dir, int big) {                       /* arrow keys change numbers */
  char v[64], u[16];
  const char *e;
  bd_copy(v, sizeof v, luna_get_value(i));
  double d = bd_strtod(v, &e);
  if (e == v) return 0;
  bd_copy(u, sizeof u, e);
  BdBuf b = {0};
  bd_buf_num(&b, round((d + dir * (big ? 10 : 1)) * 1000) / 1000);
  bd_buf_str(&b, u);
  luna_set_value(i, b.s);
  commit_field(b.s);
  bd_buf_free(&b);
  return 1;
}
static void next_field(int dir) {
  int n = luna_element_count(), cur = luna_focused_element();
  char id[24];
  for (int i = cur + dir, g = 0; g < n; i += dir, g++) {
    if (i >= n) i = 0;
    if (i < 0) i = n - 1;
    if (luna_dom_get_attr(i, "id", id, sizeof id) > 0 && !strncmp(id, "f-", 2) && luna_element_visible(i)) {
      luna_focus_element(i);
      return;
    }
  }
}
static int on_key(int key, int sc, int action, int mods, void *u) {
  BdEd *ed = U.ed;
  const char *n = key_name(key, sc);
  int m = mods_of(mods), f = luna_focused_element();
  (void)u;
  if (key == LUNA_KEY_LEFT_SHIFT || key == LUNA_KEY_RIGHT_SHIFT) m = action ? m | BD_MOD_SHIFT : m & ~BD_MOD_SHIFT;
  if (key == LUNA_KEY_LEFT_CONTROL || key == LUNA_KEY_RIGHT_CONTROL) m = action ? m | BD_MOD_CTRL : m & ~BD_MOD_CTRL;
  if (key == LUNA_KEY_LEFT_ALT || key == LUNA_KEY_RIGHT_ALT) m = action ? m | BD_MOD_ALT : m & ~BD_MOD_ALT;
  cur_mods = m;
  luna_app_request_redraw();
  if (action == LUNA_RELEASE) {
    if (key == LUNA_KEY_SPACE && ed->space_pan) ed->space_pan = 0;
    return f < 0;
  }
  if (luna_ime_composing()) return 0;
  watch_focus();
  if (f >= 0 && U.fid[0]) {
    if (!strcmp(n, "Escape")) {
      if (!strcmp(U.fid, "f-find")) show("find", 0);
      luna_set_value(f, U.fval);
      U.fcmd[0] = 0;
      blur();
      if (U.dlg[0]) run(ed, "ui.close");
      return 1;
    }
    if (!strcmp(n, "Enter")) {
      if (!strcmp(U.fid, "f-find")) run(ed, "ui.find");
      else if (U.dlg[0] && strcmp(U.fid, "f-dir")) run(ed, "ui.ok");
      else blur();
      return 1;
    }
    if (!strcmp(n, "Tab")) {
      next_field(m & BD_MOD_SHIFT ? -1 : 1);
      watch_focus();
      return 1;
    }
    if ((!strcmp(n, "Up") || !strcmp(n, "Down")) && U.fkind && strchr("unp", U.fkind)) return step_field(f, n[0] == 'U' ? 1 : -1, m & BD_MOD_SHIFT);
    if (!(m & BD_MOD_CTRL) || !n[0] || !strchr("SPFNOE", n[0])) return 0;
    blur();
  }
  if (U.dlg[0]) {
    if (!strcmp(n, "Escape")) run(ed, "ui.close");
    if (!strcmp(n, "Enter") && (!strcmp(U.dlg, "new") || !strcmp(U.dlg, "setup") || !strcmp(U.dlg, "table") || !strcmp(U.dlg, "file"))) run(ed, "ui.ok");
    return 1;
  }
  if (U.pop[0] && !strcmp(n, "Escape")) {
    U.pop[0] = 0;
    show("pop", 0);
    return 1;
  }
  if (m & BD_MOD_CTRL || (n[0] == 'P' && n[1] == 'a') || !strcmp(n, "F1")) {
    if (ed->text_item && (n[0] == 'L' || n[0] == 'R' || n[0] == 'U' || n[0] == 'D' || n[0] == 'H' || n[0] == 'E' || n[0] == 'B') && n[1]) goto text;
    char k[40];
    snprintf(k, sizeof k, "%s%s%s%s", m & BD_MOD_CTRL ? "Ctrl+" : "", m & BD_MOD_ALT ? "Alt+" : "", m & BD_MOD_SHIFT ? "Shift+" : "", n);
    if (!strcmp(k, "Ctrl+Y")) bd_copy(k, sizeof k, "Ctrl+Shift+Z");
    for (const BdCommand *c = bd_commands; c->id; c++) {
      char w[40];                                                     /* Alt before Shift, as built above */
      if (!c->key[0]) continue;
      snprintf(w, sizeof w, "%s%s%s%s", strstr(c->key, "Ctrl+") ? "Ctrl+" : "", strstr(c->key, "Alt+") ? "Alt+" : "", strstr(c->key, "Shift+") ? "Shift+" : "", strrchr(c->key, '+') && strrchr(c->key, '+')[1] ? strrchr(c->key, '+') + 1 : c->key);
      if (strcmp(w, k)) continue;
      run(ed, c->id);
      return 1;
    }
    return (m & BD_MOD_CTRL) && !U.web;                                 /* the browser keeps its own shortcuts */
  }
text:
  if (ed->text_item) {
    if (!strcmp(n, "Escape")) {
      int id = ed->text_item;
      bd_ed_end_text(ed);
      ed->tool = BD_T_SELECT;
      bd_ed_select(ed, id, 0);
      return 1;
    }
    static const char *const kn[] = {"Left", "Right", "Up", "Down", "Home", "End", "Backspace", "Delete", "Enter", "Tab"}, *const kv[] = {"left", "right", "up", "down", "home", "end", "backspace", "delete", "enter", "tab"};
    for (int i = 0; i < 10; i++) if (!strcmp(n, kn[i])) return bd_ed_text_key(ed, kv[i], m);
#ifdef __EMSCRIPTEN__
    return n[0] && n[1] && key != LUNA_KEY_SPACE;                                                 /* a consumed key would type nothing here */
#endif
    return 1;
  }
  if (!strcmp(n, "Escape")) {
    if (ed->drag) bd_ed_cancel(ed);
    else if (ed->thread_from) ed->thread_from = 0;
    else if (ed->pen_item) pen_finish(ed);
    else if (ed->parent_edit) run(ed, "parent.edit id=0");
    else if (ed->preview) ed->preview = 0;
    else run(ed, "edit.deselect");
    ed->rev++;
    return 1;
  }
  if (!strcmp(n, "Enter") && ed->pen_item) {
    pen_finish(ed);
    return 1;
  }
  if (!strcmp(n, "Delete") || !strcmp(n, "Backspace")) {
    run(ed, "edit.delete");
    return 1;
  }
  if (key == LUNA_KEY_SPACE) {
    ed->space_pan = 1;
    return 1;
  }
  if (!strcmp(n, "Left") || !strcmp(n, "Right") || !strcmp(n, "Up") || !strcmp(n, "Down")) {
    static const double st[BD_U_COUNT] = {72 / 25.4 / 4, 1, 1, 1, 72 / 25.4 / 4};
    double d = st[ed->unit] * (m & BD_MOD_SHIFT ? 10 : 1);
    char t[64];
    snprintf(t, sizeof t, "dx=%.4f dy=%.4f", n[0] == 'L' ? -d : n[0] == 'R' ? d : 0, n[0] == 'U' ? -d : n[0] == 'D' ? d : 0);
    bd_cmd(ed, "item.nudge", t);
    return 1;
  }
  if (action == LUNA_PRESS && n[0] && !n[1]) {
    static const char tk[] = "VAT\\PFMLYIHZ";
    const char *p = strchr(tk, n[0]);
    if (n[0] == 'W') run(ed, "view.preview");
    else if (p) {
      char t[16];
      snprintf(t, sizeof t, "t=%d", (int)(p - tk));
      bd_cmd(ed, "tool.set", t);
      if (ed->tool == BD_T_TEXT && ed->nsel == 1) {
        BdItem *it = bd_item(ed->doc, ed->sel[0]);
        if (it->content == BD_C_TABLE) it = bd_cell(ed->doc, it->id, 0, 0);
        if (it->content == BD_C_TEXT) bd_ed_begin_text(ed, it->id, bd_story(ed->doc, it->story)->n - 1);
      }
      U.ime = 0;
    }
    return 1;
  }
  return 0;
}
static int swallow;                                                    /* the character of the key that chose the Type tool */
static int on_text(unsigned int cp, void *u) {
  (void)u;
  if (luna_focused_element() >= 0 || U.dlg[0]) return 0;
  if (!U.ed->text_item || swallow || cp < 32 || cp == 127) return 1;
  char t[8] = {0};
  bd_utf8_encode(cp, t);
  bd_ed_insert_text(U.ed, t);
  show_caret(U.ed);
  luna_app_request_redraw();
  return 1;
}
static int on_key_hook(int key, int sc, int action, int mods, void *u) {
  int was = U.ed->text_item, r = on_key(key, sc, action, mods, u);
  swallow = !was && U.ed->text_item && action == LUNA_PRESS;
  if (!was) ime_on();
  return r;
}
static void on_drop(int count, const char **paths, void *u) {
  double x, y;
  (void)u;
  luna_get_pointer(&x, &y);
  for (int i = 0; i < count; i++) {
    size_t n;
    uint8_t *d = bd_read_file(paths[i], &n);
    BdPt p = {vx(x), vy(y)};
    if (d) bd_ed_drop(U.ed, paths[i], d, n, over_canvas(x, y) ? &p : NULL);
  }
  luna_app_request_redraw();
}
static int on_close(void *u) {
  (void)u;
  if (!U.ed->dirty || U.quit) return 1;
  if (U.web) return 0;                                                 /* the browser asks */
  ui_queue("app.quit");
  return 0;
}
static void clip_put(const char *s) {
  luna_clipboard_set(s);
}
static char *clip_take(void) {
  char *s = luna_clipboard_get(), *r = s ? bd_strdup(s) : NULL;
  luna_clipboard_free(s);
  return r;
}
#ifdef __EMSCRIPTEN__
static void web_save(BdEd *ed, const char *name, const void *d, size_t n) {
  (void)ed;
  bd_js_save(name, d, n);
}
EMSCRIPTEN_KEEPALIVE void bd_web_file(const char *name, uint8_t *d, size_t n) {
  bd_ed_drop(U.ed, name, d, n, NULL);
}
/* For the browser test: runs a command line and tells about the state. */
EMSCRIPTEN_KEEPALIVE int bd_web_cmd(const char *s) {
  return bd_cmd_line(U.ed, s);
}
EMSCRIPTEN_KEEPALIVE const char *bd_web_state(void) {
  static BdBuf b;
  BdStory *s = bd_ed_story(U.ed);
  char *t = s ? bd_story_utf8(s, 0, s->n) : bd_strdup("");
  b.n = 0;
  bd_buf_fmt(&b, "{\"items\":%d,\"pages\":%d,\"sel\":%d,\"tool\":%d,\"dirty\":%d,\"view\":[%f,%f,%f,%f],\"text\":", U.ed->doc->nitem, U.ed->doc->npage, U.ed->nsel, U.ed->tool, U.ed->dirty, U.cx, U.cy, U.cw, U.ch);
  bd_json_escape(&b, t, strlen(t));
  bd_buf_str(&b, ",\"status\":");
  bd_json_escape(&b, U.ed->status, strlen(U.ed->status));
  bd_buf_str(&b, "}");
  bd_buf_put(&b, "", 1);
  free(t);
  return b.s;
}
#endif

/* ── pictures of the interface ── */
static void upload(const char *key, const BdCanvas *c) {                /* the texture's first row is the bottom one */
  size_t row = (size_t)c->w * 4, n = row * (size_t)c->h;
  if (U.cflip < n) {
    free(U.flip);
    U.flip = bd_alloc(n);
    U.cflip = n;
  }
  for (int y = 0; y < c->h; y++) memcpy(U.flip + (size_t)(c->h - 1 - y) * row, c->px + (size_t)y * row, row);
  luna_update_texture_rgba(key, c->w, c->h, U.flip);
}
static void make_icons(void) {
  double k = U.dpr * U.s;
  int px = (int)ceil(24 * k);
  if (px == U.icons_px) return;
  U.icons_px = px;
  BdCanvas c = {0}, a = {0};
  for (size_t i = 0; i < sizeof icons / sizeof *icons; i++) {
    char key[40];
    BdPath p = {0};
    BdInk w = bd_ink(1, 1, 1, 1);
    bd_canvas_init(&a, px, px);                                         /* white on black: its value is the alpha */
    for (int q = 0; q < px * px; q++) a.px[4 * q] = a.px[4 * q + 1] = a.px[4 * q + 2] = 0, a.px[4 * q + 3] = 255;
    bd_svg_path(&p, icons[i].d, (BdMat) {
      px / 24.0, 0, 0, px / 24.0, 0, 0
    }, 0.1);
    if (icons[i].fill) bd_fill(&a, &p, &w);
    else bd_stroke(&a, &p, 1.6 * px / 24, &w);
    bd_canvas_init(&c, px, px);
    for (int q = 0; q < px * px; q++) c.px[4 * q] = 226, c.px[4 * q + 1] = 229, c.px[4 * q + 2] = 234, c.px[4 * q + 3] = a.px[4 * q];
    snprintf(key, sizeof key, "bd-ic-%s", icons[i].name);
    upload(key, &c);
    bd_path_free(&p);
  }
  bd_canvas_free(&c);
  bd_canvas_free(&a);
}
static int refresh_thumb(BdEd *ed) {                                   /* one stale page picture per call */
  const BdDoc *d = ed->doc;
  for (int i = 0; i < 400 && i + U.thumb_from < d->npage; i++) {
    uint64_t sig = U.docsig * 31 + (uint64_t)d->page[i + U.thumb_from].id;
    if (U.thumb[i] == sig) continue;
    U.thumb[i] = sig;
    double s = BD_MIN(68 / d->w, 92 / d->h) * U.dpr * U.s;
    BdCanvas c = {0};
    char key[24];
    bd_canvas_init(&c, BD_MAX((int)(d->w * s), 1), BD_MAX((int)(d->h * s), 1));
    memset(c.px, 255, (size_t)c.w * (size_t)c.h * 4);
    bd_render_page(&c, ed->comp, d, i + U.thumb_from, (BdMat) {
      s, 0, 0, s, 0, 0
    });
    snprintf(key, sizeof key, "bd-pg-%d", i);
    upload(key, &c);
    bd_canvas_free(&c);
    int e = luna_get_element_by_id("body");
    if (e >= 0) luna_mark_visual_dirty(e);
    return 1;
  }
  return 0;
}
static void build_chrome(BdEd *ed) {
  BdBuf b = {0};
  char t[160];
  if (!U.narrow) bd_buf_str(&b, "<div class=\"brand\">bDesign</div>");
  for (int i = 0; i < 8; i++) {
    int on = !strncmp(U.pop, "menu", 4) && U.pop[4] == '0' + i;
    snprintf(t, sizeof t, "ui.menu %d", i);
    h_act(&b, on ? "menu on" : "menu", t);
    esc(&b, U.narrow && i == 2 && !ed->lang ? "図形" : (ed->lang ? menu_en : menu_ja)[i]);
    END(&b);
  }
  set_html("menus", &b);
  b = (BdBuf) {
    0
  };
  esc(&b, ed->path[0] ? base_name(ed->path) : ed->doc->title);
  if (ed->dirty) bd_buf_str(&b, " *");
  if (ed->parent_edit) {
    bd_buf_str(&b, T("  ―  親ページを編集中: ", "  -  editing parent: "));
    esc(&b, bd_parent(ed->doc, ed->parent_edit)->name);
  }
  set_html("title", &b);
  b = (BdBuf) {
    0
  };
  h_icon(&b, "ib", 0, "edit.undo", "undo");
  h_icon(&b, "ib", 0, "edit.redo", "redo");
  if (!U.narrow) h_btn(&b, "main", 0, "export.pdf", T("PDF 書き出し", "Export PDF"));
  else h_icon(&b, "ib", U.panel, "ui.panel", "panel");
  set_html("mright", &b);
  b = (BdBuf) {
    0
  };
  for (int i = 0; i < BD_T_COUNT; i++) {
    snprintf(t, sizeof t, "tool.set t=%d", i);
    h_icon(&b, "tool", ed->tool == i, t, icons[i].name);
    if (i == BD_T_FRAME) h_icon(&b, "tool", 0, "table.add", "table");
  }
  BdItem *it = ed->nsel ? bd_item(ed->doc, ed->sel[0]) : &ed->def;
  bd_buf_str(&b, "<div class=\"chips\">");
  for (int k = 1; k >= 0; k--) {
    int id = k ? it->stroke : it->fill;
    bd_buf_fmt(&b, "<div class=\"chip%s\" onclick=\"bd\" data-cmd=\"ui.pop color %d\" style=\"left:%dpx;top:%dpx;", id ? "" : " none", k, k ? 11 : 0, k ? 13 : 0);
    if (id) h_swatch_css(&b, ed->doc, id);
    bd_buf_str(&b, "\"></div>");
  }
  END(&b);
  set_html("tools", &b);
  b = (BdBuf) {
    0
  };
  static const char *const tj[] = {"属性", "ページ", "レイヤー", "カラー", "スタイル"}, *const te[] = {"Properties", "Pages", "Layers", "Colour", "Styles"};
  for (int i = 0; i < 5; i++) {
    snprintf(t, sizeof t, "ui.tab %d", i);
    h_act(&b, U.tab == i ? "tab on" : "tab", t);
    bd_buf_str(&b, (ed->lang ? te : tj)[i]);
    END(&b);
  }
  set_html("tabs", &b);
}
static void build_status(BdEd *ed) {
  BdBuf b = {0};
  char t[64];
  h_icon(&b, "ib", 0, "page.prev", "left");
  bd_buf_fmt(&b, "<div>%d / %d</div>", ed->doc->first_page + ed->cur_page, ed->doc->first_page + ed->doc->npage - 1);
  h_icon(&b, "ib", 0, "page.next", "right");
  snprintf(t, sizeof t, "%d%%", (int)lround(ed->zoom * 72 / 96 * 100));
  h_btn(&b, "", 0, "ui.pop zoom", t);
  h_btn(&b, "", 0, "ui.pop unit", bd_unit_names[ed->unit]);
  bd_buf_fmt(&b, "<div id=\"msg\"%s>", ed->status_bad ? " class=\"bad\"" : "");
  if (ed->now - ed->status_time < 6) esc(&b, ed->status);
  END(&b);
  if (U.npr) snprintf(t, sizeof t, T("要確認 %d 件", "%d issue(s)"), U.npr);
  else bd_copy(t, sizeof t, T("エラーなし", "No errors"));
  h_btn(&b, U.npr ? "bad" : "good", 0, "ui.pop check", t);
  h_btn(&b, "", ed->preview, "view.preview", T("プレビュー", "Preview"));
  set_html("status", &b);
}
static void ui_init(void *u) {
  (void)u;
  luna_set_persistent_texture_prefix("bd-");
  luna_register_js_handler("bd", on_ui);
  luna_wire_onclick_handlers();
  luna_set_text_commit_handler(on_text, NULL);
  luna_platform_set_drop_handler(on_drop, NULL);
  luna_platform_set_close_handler(on_close, NULL);
#ifdef __EMSCRIPTEN__
  bd_js_install();
#endif
  U.drawn = U.ed->rev - 1;
}
static void ui_frame(double dt, void *u) {
  static uint32_t panel_rev;
  static double panel_t;
  static float lastw;
  BdEd *ed = U.ed;
  (void)u;
  (void)dt;
  ed->now = luna_platform_time();
  if (U.quit) {
    U.quit = 2;
    luna_app_quit();
    return;
  }
  if (U.script_shot[0]) ed->rev++, luna_app_request_redraw();
  watch_focus();
  for (int i = 0; i < U.nq; i++) {
    char t[600];
    bd_copy(t, sizeof t, U.q[i]);
    if (U.dlg[0] || !strncmp(t, "ui.", 3)) {
      if (strncmp(t, "ui.cd", 5) || t[6]) run(ed, t);
    } else run(ed, t);
    if (!U.dlg[0] && strncmp(t, "ui.find", 7) && strncmp(t, "ui.replace", 10) && strcmp(t, "edit.find")) blur();
  }
  U.nq = 0;
  if (!U.dlg[0] && !U.pop[0] && U.fid[0] == 0 && luna_focused_element() >= 0) luna_focus_element(-1);
  float x, y;
  int app = luna_get_element_by_id("app"), cv = luna_get_element_by_id("canvas");
  luna_element_bounds(app, &x, &y, &U.W, &U.H);
  if (U.W != lastw) {
    lastw = U.W;
    int nar = U.W / U.s < 820;
    if (nar != U.narrow) U.panel = !nar;
    U.narrow = nar;
    if (nar) luna_add_class(app, "narrow");
    else luna_remove_class(app, "narrow");
  }
  cv = luna_get_element_by_id("canvas");
  luna_element_bounds(cv, &U.cx, &U.cy, &U.cw, &U.ch);
  if (U.cw < 2 || U.ch < 2) return;
  static double fz, fx, fy;                                           /* the view as last fitted: follow the window until it is moved */
  int nw = (int)(U.cw / U.s), nh = (int)(U.ch / U.s), refit = !fz || ((nw != ed->vw || nh != ed->vh) && ed->zoom == fz && ed->panx == fx && ed->pany == fy);
  /* Bound the editor's raster buffers on small high-density screens.
     Keep logical coordinates, UI text and export resolution unchanged. */
  double preview_scale = U.dpr * U.s;
#ifdef __EMSCRIPTEN__
  if (BD_MIN(U.W, U.H) < 600) preview_scale = BD_MIN(preview_scale, 1.5);
#endif
  bd_ed_resize(ed, nw, nh, preview_scale);
  if (refit) {
    bd_ed_fit(ed, ed->doc->facing && !U.narrow);
    fz = ed->zoom;
    fx = ed->panx;
    fy = ed->pany;
  }
  make_icons();
  if (ed->text_item && !U.dlg[0] && !U.fid[0]) {
    BdRect r;
    bd_copy(U.ime_pre, sizeof U.ime_pre, luna_ime_preedit());
    if (strcmp(U.ime_pre, ed->preedit)) {
      bd_copy(ed->preedit, sizeof ed->preedit, U.ime_pre);
      ed->rev++;
    }
    if (bd_ed_caret_view(ed, &r)) {
      if (ed->rev != U.drawn) luna_text_input(1, (float)(U.cx + r.x * U.s), (float)(U.cy + r.y * U.s), (float)BD_MAX(r.w * U.s, 1), (float)BD_MAX(r.h * U.s, 1));
    }
    U.ime = 1;
    int bl = fmod(ed->now, 1.0) < 0.6;
    if (bl != U.blink) U.blink = bl, ed->rev++;
  } else if (U.ime) {
    U.ime = 0;
    ed->preedit[0] = 0;
    if (!U.fid[0]) luna_text_input(0, 0, 0, 0, 0);
  }
  uint64_t sig = (uint64_t)(uintptr_t)ed->doc * 31 + (uint64_t)ed->npos * 1000003 + (uint64_t)ed->nundo * 7919 + (uint64_t)(ed->merge_time * 1000);
  if (sig != U.docsig) {
    U.docsig = sig;
    U.idle_t = ed->now;
  }
  if (U.idle_t && ed->now - U.idle_t > 0.4) {
    U.idle_t = 0;
    U.npr = bd_preflight(ed, U.pr, 64);
    ed->rev++;
  }
  if (panel_rev != ed->rev && (!ed->drag || ed->now - panel_t > 0.12)) {
    BdBuf b = {0};
    panel_rev = ed->rev;
    panel_t = ed->now;
    build_chrome(ed);
    build_status(ed);
    int pan = luna_get_element_by_id("panel");
    if (U.panel) luna_remove_class(pan, "hide");
    else luna_add_class(pan, "hide");
    char hs[40] = "";
    static int ph;
    int want = U.narrow ? (int)U.ch : 0;
    if (want) snprintf(hs, sizeof hs, "height:%dpx", want);
    if (ph != want) {
      ph = want;
      luna_dom_set_attr(pan, "style", hs);
      luna_dom_restyle(pan);
    }
    if (U.panel && (!U.fid[0] || U.dlg[0] || luna_get_element_by_id(U.fid) < 0 || !strcmp(U.fid, "f-find") || !strcmp(U.fid, "f-repl"))) {
      static void (*const pn[])(BdEd *, BdBuf *) = {panel_props, panel_pages, panel_layers, panel_color, panel_styles};
      pn[BD_CLAMP(U.tab, 0, 4)](ed, &b);
      set_html("body", &b);
      if (U.want[0]) {
        focus_field(U.want);
        U.want[0] = 0;
      }
    }
    if (U.pop[0] && strcmp(U.fid, "f-pophex")) build_pop(ed);
  }
  if (U.panel && U.tab == TAB_PAGES && !U.idle_t && !ed->drag && refresh_thumb(ed)) luna_app_request_redraw();
  if (ed->status[0] && ed->now - ed->status_time >= 6) ed->status[0] = 0, ed->rev++;
  if (ed->rev != U.drawn) {
    U.drawn = ed->rev;
    bd_ed_render(ed, &U.cv);
    upload("bd-canvas", &U.cv);
    cv = luna_get_element_by_id("canvas");
    static int set;
    if (!set) luna_set_background_image(cv, "bd-canvas");
    set = 1;
    luna_mark_visual_dirty(cv);
    luna_app_request_redraw();
  }
}
static void ui_render(int fw, int fh, void *u) {
  static int n;
  (void)u;
  (void)fh;
  if (U.W > 0) {
    double d = fw / (double)U.W;
    if (fabs(d - U.dpr) > 0.01) U.dpr = d, U.ed->rev++, luna_app_request_redraw();
  }
  if (U.script_shot[0] && ++n > 12) {                                  /* --shot: picture of the window, then quit */
    luna_take_screenshot(U.script_shot);
    U.script_shot[0] = 0;
    U.quit = 1;
    luna_app_request_redraw();
  }
}

/* ════════ part 4: start-up ════════ */
#if defined(_WIN32)
#include <shellapi.h>
static int is_dir(const char *p) {
  wchar_t w[1200];
  MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 1200);
  DWORD a = GetFileAttributesW(w);
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static int list_dir(const char *p, char ***names, int **dirs) {
  wchar_t w[1200];
  char t[1200];
  WIN32_FIND_DATAW f;
  int n = 0, cn = 0, cd = 0;
  snprintf(t, sizeof t, "%s/*", p);
  MultiByteToWideChar(CP_UTF8, 0, t, -1, w, 1200);
  HANDLE h = FindFirstFileW(w, &f);
  if (h == INVALID_HANDLE_VALUE) return 0;
  do {
    if (f.cFileName[0] == L'.') continue;
    WideCharToMultiByte(CP_UTF8, 0, f.cFileName, -1, t, sizeof t, NULL, NULL);
    BD_NEED(*names, cn, n + 1);
    BD_NEED(*dirs, cd, n + 1);
    (*names)[n] = bd_alloc(strlen(t) + 2);
    (*names)[n][0] = f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? 'd' : 'f';
    strcpy((*names)[n++] + 1, t);
  } while (FindNextFileW(h, &f));
  FindClose(h);
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
static int is_dir(const char *p) {
  struct stat s;
  return !stat(p, &s) && S_ISDIR(s.st_mode);
}
static int list_dir(const char *p, char ***names, int **dirs) {
  char t[2048];
  int n = 0, cn = 0, cd = 0;
  DIR *h = opendir(p);
  struct dirent *f;
  if (!h) return 0;
  while ((f = readdir(h))) {
    if (f->d_name[0] == '.') continue;
    snprintf(t, sizeof t, "%s/%s", p, f->d_name);
    BD_NEED(*names, cn, n + 1);
    BD_NEED(*dirs, cd, n + 1);
    (*names)[n] = bd_alloc(strlen(f->d_name) + 2);
    (*names)[n][0] = is_dir(t) ? 'd' : 'f';
    strcpy((*names)[n++] + 1, f->d_name);
  }
  closedir(h);
#endif
  if (n) qsort(*names, (size_t)n, sizeof **names, by_name);
  for (int i = 0; i < n; i++) {
    (*dirs)[i] = (*names)[i][0] == 'd';
    memmove((*names)[i], (*names)[i] + 1, strlen((*names)[i]));
  }
  return n;
}
static uint8_t *host_resource(const char *path, size_t *n) {
  return g_luna_platform.read_resource ? g_luna_platform.read_resource(path, n) : NULL;
}
static void find_resources(void) {
  char p[1200] = "";
#if defined(_WIN32)
  wchar_t w[1200];
  GetModuleFileNameW(NULL, w, 1200);
  WideCharToMultiByte(CP_UTF8, 0, w, -1, p, sizeof p, NULL, NULL);
#elif defined(__APPLE__)
  extern int _NSGetExecutablePath(char *buf, uint32_t *size);
  uint32_t n = sizeof p;
  _NSGetExecutablePath(p, &n);
#elif defined(__linux__) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
  ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
  if (n > 0) p[n] = 0;
#endif
  char *b = (char *)base_name(p);
  if (b > p) {
    char t[1300];
    b[-1] = 0;
    bd_add_resource_dir(p);
#ifdef LUNA_UI_SHARED_CLIENT
    snprintf(t, sizeof t, "%s/bDesign", p); /* bsuite in the source tree */
    bd_add_resource_dir(t);
#endif
    snprintf(t, sizeof t, "%s/../Resources", p);
    bd_add_resource_dir(t);
    snprintf(t, sizeof t, "%s/../share/bdesign", p);
    bd_add_resource_dir(t);
    snprintf(t, sizeof t, "%s/../..", p);                               /* build/linux in the source tree */
    bd_add_resource_dir(t);
  }
  bd_add_resource_dir(".");
}
static void start_dir(void) {
#if defined(__ANDROID__)
  ANativeActivity *a = luna_android_activity();
  bd_copy(U.dir, sizeof U.dir, a && a->externalDataPath ? a->externalDataPath : "/sdcard");
#else
  const char *h = getenv("HOME");
#ifdef _WIN32
  wchar_t *w = _wgetenv(L"USERPROFILE");
  static char t[1024];
  if (w) WideCharToMultiByte(CP_UTF8, 0, w, -1, t, sizeof t, NULL, NULL), h = t;
#endif
  bd_copy(U.dir, sizeof U.dir, h ? h : ".");
#endif
}
static char ui_title[] = "bDesign";
LunaAppConfig luna_app_config(void) {
  LunaAppConfig c;
  size_t nr = 0, nb = 0;
  memset(&c, 0, sizeof c);
  U.s = 1;
  U.dpr = 1;
  U.panel = 1;
  U.opt_marks = 0;
#ifdef __EMSCRIPTEN__
  U.web = 1;
  U.dpr = emscripten_get_device_pixel_ratio();
#endif
#ifdef __ANDROID__
  U.s = BD_CLAMP(luna_platform_scale(), 1, 5);                           /* the window is measured in device pixels there */
#endif
  bd_resource_hook = host_resource;
  if (!U.ed) {
    find_resources();
    bd_fonts_init();
    U.ed = bd_ed_new();
  }
  start_dir();
  uint8_t *r = bd_read_resource("data/NotoSansJP-Regular.ttf", &nr), *b = bd_read_resource("data/NotoSansJP-Bold.ttf", &nb);
  if (r) luna_set_ui_fonts(r, (long)nr, b, (long)nb);
  free(r);
  free(b);
  U.ed->ui = ui_action;
  U.ed->set_clipboard = clip_put;
  U.ed->get_clipboard = clip_take;
#ifdef __EMSCRIPTEN__
  U.ed->save_bytes = web_save;
#endif
  c.title = ui_title;
  c.width = 1280;
  c.height = 820;
  c.resizable = 1;
  c.vsync = 1;
  c.html = ui_html;
  c.css = scaled(ui_css);
  c.on_init = ui_init;
  c.on_frame = ui_frame;
  c.frame_interval = 0.2;
  c.on_render = ui_render;
  c.on_mouse_button = on_button;
  c.on_mouse_move = on_move;
  c.on_scroll = on_wheel;
  c.on_key = on_key_hook;
  c.on_touch = on_touch_ev;
  return c;
}
static int usage(void) {
  puts("bDesign " BD_VERSION " - page layout\n\n"
       "  bdesign [FILE]                    open the editor\n"
       "  bdesign --script FILE|- [DOC]     run commands without a window (one per line, # comment)\n"
       "  bdesign -c 'COMMAND' ... [DOC]    the same, given on the command line\n"
       "  bdesign --pdf OUT.pdf DOC         export; --png OUT.png DOC exports page 1\n"
       "  bdesign --commands                list all commands\n"
       "  bdesign --shot OUT.png [DOC]      picture of the editor window");
  return 0;
}
#ifndef __ANDROID__
int main(int argc, char **argv) {
#ifdef _WIN32                                                          /* file names in any script */
  wchar_t **wv = CommandLineToArgvW(GetCommandLineW(), &argc);
  argv = bd_alloc(sizeof *argv * (size_t)(argc + 1));
  for (int i = 0; i < argc; i++) {
    int n = WideCharToMultiByte(CP_UTF8, 0, wv[i], -1, NULL, 0, NULL, NULL);
    argv[i] = bd_alloc((size_t)n);
    WideCharToMultiByte(CP_UTF8, 0, wv[i], -1, argv[i], n, NULL, NULL);
  }
#endif
  const char *file = NULL, *pdf = NULL, *png = NULL, *script = NULL;
  BdBuf cmds = {0};
  int bad = 0, headless = 0;
  for (int i = 1; i < argc; i++) {
    const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
    if (!strcmp(a, "--help") || !strcmp(a, "-h")) return usage();
    if (!strcmp(a, "--commands")) {
      for (const BdCommand *c = bd_commands; c->id; c++) printf("%-18s %-14s %s / %s\n", c->id, c->key, c->en, c->ja);
      return 0;
    }
    if (a[0] == '-' && a[1] && !v) return usage(), 2;
    if (!strcmp(a, "--script")) script = argv[++i];
    else if (!strcmp(a, "-c")) bd_buf_str(&cmds, argv[++i]), bd_buf_str(&cmds, "\n");
    else if (!strcmp(a, "--pdf")) pdf = argv[++i];
    else if (!strcmp(a, "--png")) png = argv[++i];
    else if (!strcmp(a, "--shot")) bd_copy(U.script_shot, sizeof U.script_shot, argv[++i]);
    else if (a[0] == '-') return usage(), 2;
    else file = a;
  }
  headless = (script || cmds.n || pdf || png) && !U.script_shot[0];
  find_resources();
  int fonts = bd_fonts_init();
  if (!fonts) fprintf(stderr, "bdesign: no fonts found (the data folder belongs next to the program)\n");
  U.ed = bd_ed_new();
  if (file && !bd_ed_open(U.ed, file)) {
    fprintf(stderr, "%s\n", U.ed->status);
    if (headless) return 1;
  }
  if (script) {
    size_t n = 0;
    char *t = NULL;
    if (!strcmp(script, "-")) {
      BdBuf in = {0};
      char k[4096];
      size_t r;
      while ((r = fread(k, 1, sizeof k, stdin)) > 0) bd_buf_put(&in, k, r);
      t = in.s ? in.s : bd_strdup("");
      if (in.s) bd_buf_put(&in, "", 1), t = in.s;
    } else t = (char *)bd_read_file(script, &n);
    if (!t) return fprintf(stderr, "bdesign: cannot read %s\n", script), 1;
    bad += bd_script(U.ed, t, stderr);
    free(t);
  }
  if (cmds.n) bad += bd_script(U.ed, cmds.s, stderr);
  if (pdf || png) {
    BdBuf c = {0};
    bd_buf_fmt(&c, "%s path=\"%s\"", pdf ? "export.pdf" : "export.png", pdf ? pdf : png);
    if (bd_cmd_line(U.ed, c.s) < 0) bad++, fprintf(stderr, "%s\n", U.ed->status);
    bd_buf_free(&c);
  }
  if (headless) {
    bd_ed_free(U.ed);
    return bad ? 1 : 0;
  }
  LunaAppConfig c = luna_app_config();
  return luna_app_run(&c);
}
#endif
