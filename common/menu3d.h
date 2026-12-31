/*
 * bSuite
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * menu3d.h - drawing the menu in g_menu[] of b3D and bCad.  Included once per app, after mi().
 */
static void key_text(const char *k, char *o) {               /* ^ command, ! shift */
  *o = 0;
  for (; *k; k++) {
    if (*k == '^') strcat(o, MAC ? "⌘ " : "Ctrl+");
    else if (*k == '!') strcat(o, "Shift+");
    else {
      size_t n = strlen(o);
      o[n] = *k;
      o[n + 1] = 0;
    }
  }
}
static void menu_open(float x, float y, float w) {
  Buf o = {0};
  int i;
  float h = 10, H, W = luna_window_width - 4;
  char t[96];
  buf_str(&o, "");
  for (i = 0; i < g_nmenu; i++) {
    const MItem *m = &g_menu[i];
    const char *q = m->label;
    char key[60];
    float tw = 66;
    int c;
    if (!*m->label) {
      buf_str(&o, "<div class=\"sep\"></div>");
      h += 9;
      continue;
    }
    key_text(m->key, key);
    while ((c = u8_get(&q))) tw += c < 0x2000 ? 7.f : 12.2f;
    if (luna_window_width >= 760) tw += (float)strlen(key) * 7;
    w = fmaxf(w, tw);
    buf_fmt(&o, "<div class=\"mi%s\" id=\"m-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span><span class=\"ml\">", m->on ? " on" : "", i, m->on ? ic(0xf00c) : m->icon ? ic(m->icon) : "");
    hesc(&o, m->label);
    buf_fmt(&o, "</span><span class=\"mk\">%s</span></div>", key);
    h += 26;
  }
  H = luna_window_height - 8;
  h = fminf(h, H - 8);
  if (y + h > H) y = fmaxf(H - h, 4);
  if (x + w > W) x = fmaxf(W - w, 4);
  html(E_MENU, o.p);
  free(o.p);
  snprintf(t, sizeof t, "left:%.0fpx;top:%.0fpx;width:%.0fpx;height:%.0fpx", x, y, w, h);
  luna_dom_set_attr(g_el[E_MENU], "style", t);
  luna_dom_restyle(g_el[E_MENU]);
  show(E_MENU, 1);
  luna_set_position(g_el[E_MENU], x, y);
  g_menu_on = 1;
  redraw();
}
