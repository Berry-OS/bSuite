/*
 * bSuite
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * dialog.h - the parts that the dialogs of the apps are made of.  Included once per app, after its enum of dialogs,
 * g_dlg and menu_close().  DLG_OWN_CLOSE: the app closes them itself; DLG_NO_SEG: it has no rows of choices (g_seg[]);
 * DLG_OWN_NUM: its number fields take more than a plain number.
 */
static void dlg_open(int kind, Buf *o, const char *ok, const char *mid, const char *focus);
#ifndef DLG_OWN_CLOSE
static void dlg_close(void) {
  if (g_dlg) {
    g_dlg = DL_NONE;
    show(E_BACK, 0);
    luna_focus_element(-1);
    touch();
  }
}
static void dlg_head(Buf *o, const char *t) {
  menu_close();
  buf_fmt(o, "<div class=\"dt\">%s</div>", t);
}
#endif
static void dlg_in(Buf *o, const char *label, const char *id, const char *val) {
  buf_fmt(o, "<div class=\"fd\"><div class=\"dl\">%s</div><input class=\"di\" type=\"text\" id=\"%s\" value=\"", label, id);
  hesc(o, val);
  buf_str(o, "\"></div>");
}
#ifndef DLG_NO_SEG
static void dlg_seg(Buf *o, int g, int on, const char *const *l, int n) {
  int i;
  g_seg[g] = on;
  buf_str(o, "<div class=\"segs\">");
  for (i = 0; i < n; i++) buf_fmt(o, "<div class=\"seg%s\" id=\"s-%d-%d\" onclick=\"cmd\">%s</div>", i == on ? " on" : "", g, i, l[i]);
  buf_str(o, "</div>");
}
#endif
#ifndef DLG_OWN_NUM
static double num(const char *id, double lo, double hi, double def) {
  char *e;
  const char *s = val(id);
  double v = strtod(s, &e);
  return e == s || !(v == v) ? def : CLAMP(v, lo, hi);
}
#endif
static void info(const char *title, const char *msg) {
  Buf o = {0};
  const char *s, *e;
  dlg_head(&o, title);
  for (s = msg; *s; s = *e ? e + 1 : e) {
    char t[900];
    e = s + strcspn(s, "\n");
    snprintf(t, sizeof t, "%.*s", (int)(e - s), s);
    buf_str(&o, "<div class=\"dm\">");
    hesc(&o, t);
    buf_str(&o, "</div>");
  }
  dlg_open(DL_INFO, &o, "OK", NULL, NULL);
}
