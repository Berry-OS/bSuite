/*
 * bSuite
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * font3d.h - the fonts of the system for the texts of b3D and bCad.  Included once per app.
 */
static unsigned char *disk_font(int k, size_t *n) {          /* fonts of the system, where the host has none to lend: Latin first, then Japanese */
  static const char *const p[] = {
#ifdef _WIN32
    "C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/arial.ttf", "C:/Windows/Fonts/YuGothM.ttc", "C:/Windows/Fonts/meiryo.ttc", "C:/Windows/Fonts/msgothic.ttc"
#elif defined(__APPLE__)
    "/System/Library/Fonts/Supplemental/Arial.ttf", "/System/Library/Fonts/Helvetica.ttc", "/System/Library/Fonts/ヒラギノ角ゴシック W3.ttc"
#else
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf", "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", "/usr/share/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc", "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc"
#endif
  };
  static int at;
#if defined(__linux__) && !defined(__ANDROID__)
  if (k < 2) {
    char t[1024] = "";
    FILE *f = popen(k ? "fc-match -f '%{file}' sans:lang=ja 2>/dev/null" : "fc-match -f '%{file}' sans 2>/dev/null", "r");
    unsigned char *d = NULL;
    if (f) {
      if (!fgets(t, sizeof t, f)) *t = 0;
      pclose(f);
    }
    if (*t && (d = file_map(t, n))) return d;
  }
#endif
  if (k <= 0) at = 0;
  while (at < COUNT(p)) {
    unsigned char *d = file_map(p[at++], n);
    if (d) return d;
  }
  return NULL;
}
static unsigned char *ui_font(int k, size_t *n) {
  static const int r[] = { LUNA_FONT_REGULAR, LUNA_FONT_CJK, LUNA_FONT_SYMBOLS };
  if (!g_luna_platform.load_font) return disk_font(k, n);
  if (k >= COUNT(r)) return NULL;
  return g_luna_platform.load_font(r[k], n);
}
static void ui_font_free(unsigned char *d, size_t n) {
  if (!g_luna_platform.load_font) file_unmap(d, n);
  else free(d);
}
