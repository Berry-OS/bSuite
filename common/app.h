/*
 * bSuite
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * app.h - what the windows of the apps have in common.  Included once per app, after Box, g_el[], g_seg[] and Buf.
 */
static void redraw(void) {
  luna_platform_request_redraw();
}
static int inside(Box b, double x, double y) {
  return x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h;
}
static Box el_box(int i) {
  Box b = {0};
  if (i >= 0) luna_element_bounds(i, &b.x, &b.y, &b.w, &b.h);
  return b;
}
static void show(int e, int on) {
  if (on) luna_remove_class(g_el[e], "off");
  else luna_add_class(g_el[e], "off");
}
static int by_id(const char *id) {
  return luna_get_element_by_id(id);
}
static void set_cls(const char *id, int on) {
  int e = by_id(id);
  if (e < 0) return;
  if (on) luna_add_class(e, "on");
  else luna_remove_class(e, "on");
}
static const char *val(const char *id) {
  int i = by_id(id);
  const char *v = i >= 0 ? luna_get_value(i) : "";
  return v ? v : "";
}
static void hesc(Buf *o, const char *s) {                    /* as text of HTML */
  for (;; s++) {
    size_t n = strcspn(s, "<&\"");
    buf_add(o, s, n);
    s += n;
    if (!*s) return;
    buf_str(o, *s == '<' ? "&lt;" : *s == '&' ? "&amp;" : "&quot;");
  }
}
static const char *ic(int cp) {                              /* an icon; good for the next seven calls */
  static char t[8][8];
  static int k;
  char *p = t[k = (k + 1) & 7];
  p[u8_put(p, (uint32_t)cp)] = 0;
  return p;
}
static const char *base_name(const char *p) {
  const char *b = p;
  for (; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
  return b;
}
static int same_ext(const char *p, const char *x) {
  const char *e = path_ext(p);
  for (; *e && *x; e++, x++) if ((*e | 32) != (*x | 32)) return 0;
  return !*e && !*x;
}
static int same_text(const char *a, const char *b) {         /* but for the line ends */
  for (;; a++, b++) {
    while (*a == '\r') a++;
    while (*b == '\r') b++;
    if (*a != *b) return 0;
    if (!*a) return 1;
  }
}
static int file_cmp(const void *a, const void *b) {          /* folders, which end with /, first */
  const char *x = a, *y = b;
  int d = (y[strlen(y) - 1] == '/') - (x[strlen(x) - 1] == '/');
  return d ? d : strcmp(x, y);
}

#ifndef __ANDROID__
static int app_main(int argc, char **argv);
static void full_path(const char *p, char *o, size_t cap) {
#ifdef _WIN32
  wchar_t w[1024], f[1024];
  MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 1024);
  if (!GetFullPathNameW(w, 1024, f, NULL) || !WideCharToMultiByte(CP_UTF8, 0, f, -1, o, (int)cap, NULL, NULL)) snprintf(o, cap, "%s", p);
#else
  char d[1024];
  if (*p == '/' || !getcwd(d, sizeof d)) snprintf(o, cap, "%s", p);
  else snprintf(o, cap, "%s/%s", d, p);
#endif
}
static void to_exe_dir(void) {                               /* the icon font lies beside the program */
#ifdef _WIN32
  wchar_t w[1024], *q;
  if (GetModuleFileNameW(NULL, w, 1024) && (q = wcsrchr(w, L'\\'))) {
    *q = 0;
    SetCurrentDirectoryW(w);
  }
#elif defined(__linux__)
  char p[1100], *s;
  ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
  if (n > 0) {
    p[n] = 0;
    if ((s = strrchr(p, '/'))) {
      *s = 0;
      if (chdir(p)) return;
    }
  }
#endif
}
#ifdef _WIN32
int WINAPI WinMain(HINSTANCE a, HINSTANCE b, LPSTR c, int d) {
  int n, i;
  wchar_t **w = CommandLineToArgvW(GetCommandLineW(), &n);
  char **v = xalloc(sizeof *v * (size_t)(n + 1));
  (void)a, (void)b, (void)c, (void)d;
  for (i = 0; i < n; i++) {
    int k = WideCharToMultiByte(CP_UTF8, 0, w[i], -1, NULL, 0, NULL, NULL);
    v[i] = xalloc((size_t)k + 1);
    WideCharToMultiByte(CP_UTF8, 0, w[i], -1, v[i], k, NULL, NULL);
  }
  return app_main(n, v);
}
#else
int main(int argc, char **argv) {
  return app_main(argc, argv);
}
#endif
#endif
