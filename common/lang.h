/* The languages of an app: English in the source, the others in its lang.csv (see ../luna-ui/README.md, "Languages").
 * Include it behind luna-ui.h, or define LANG_ALONE for a program without a window: it then reads the table itself. */
#ifndef BSUITE_LANG_H
#define BSUITE_LANG_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef LANG_ALONE
#ifdef LUNA_UI_LANG
#include LUNA_UI_LANG
static int lang_col_ = -1;
static void luna_lang_set(const char *tag) {
  const char *e = getenv("LUNA_LANG");
  if (e && *e) tag = e;
  if (!tag || !*tag) tag = getenv("LC_ALL");
  if (!tag || !*tag) tag = getenv("LC_MESSAGES");
  if (!tag || !*tag) tag = getenv("LANG");
  lang_col_ = 0;
  for (int c = 0; tag && c < LUNA_LANG_COLS; c++) if (!strncmp(tag, luna_lang_names[c], strlen(luna_lang_names[c]))) lang_col_ = c;
}
static const char *luna_lang(void) {
  if (lang_col_ < 0) luna_lang_set(NULL);
  return luna_lang_names[lang_col_];
}
static const char *luna_tr(const char *s) {
  luna_lang();
  for (int i = 0; lang_col_ && i < LUNA_LANG_ROWS; i++) if (!strcmp(luna_lang_cells[i][0], s)) return luna_lang_cells[i][lang_col_] ? luna_lang_cells[i][lang_col_] : s;
  return s;
}
#else
static void luna_lang_set(const char *tag) {
  (void)tag;
}
static const char *luna_lang(void) {
  return "en";
}
static const char *luna_tr(const char *s) {
  return s;
}
#endif
#elif defined(_WIN32)
#include <windows.h>
#endif

static int lang_is_ja(void) {
  return !strncmp(luna_lang(), "ja", 2);
}
/* luna_tr() for parts of a sentence, too: the spaces and line breaks around the text stay, except next to a Japanese comma or full stop. */
static const char *lang_tr(const char *s) {
  static _Thread_local char ring[8][512];
  static _Thread_local int at;
  size_t a = strspn(s, " \n"), n = strlen(s), b = n;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\n')) b--;
  if (b == a) return s;
  if (b - a == n || n >= sizeof ring[0]) return luna_tr(s);
  char k[512];
  snprintf(k, sizeof k, "%.*s", (int)(b - a), s + a);
  const char *t = luna_tr(k);
  if (t == k) return s;
  if (!strcmp(t, "、") || !strcmp(t, "。")) return t;
  char *o = ring[at = (at + 1) & 7];
  snprintf(o, sizeof ring[0], "%.*s%s%s", (int)a, s, t, s + b);
  return o;
}
/* Before the first text is made, which may be before luna-ui has started: asks the system where it is not in LANG. */
static void lang_start(const char *tag) {
#ifndef LANG_ALONE
  char t[64] = "";
#if defined(__APPLE__) && defined(__OBJC__)
  if (!tag) snprintf(t, sizeof t, "%s", [NSLocale preferredLanguages].firstObject.UTF8String ?: "");
#elif defined(_WIN32)
  if (!tag) snprintf(t, sizeof t, "%s", PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_JAPANESE ? "ja" : "en");
#endif
  const char *e = getenv("LUNA_LANG");
  if (!tag && *t && !(e && *e)) tag = t;
#endif
  luna_lang_set(tag);
}
#endif
