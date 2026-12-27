/*
 * cats_glib.h - the small part of GLib that cats_pdf.h and luna-pdf use, in plain C99.
 *
 * No library is needed (only libc; iconv is used for the legacy CJK code pages).
 * Names and semantics follow GLib so that code written for it compiles unchanged.
 * Everything is static; define CATS_GLIB_IMPLEMENTATION nowhere, it is a single header.
 */
#ifndef CATS_GLIB_H
#define CATS_GLIB_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <errno.h>
#include <iconv.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#if defined(__GNUC__)
#define G_GNUC_PRINTF(a, b) __attribute__((format(printf, a, b)))
#define CATS_G_UNUSED __attribute__((unused))
#else
#define G_GNUC_PRINTF(a, b)
#define CATS_G_UNUSED
#endif

typedef int gboolean;
typedef char gchar;
typedef unsigned char guchar;
typedef int gint;
typedef unsigned int guint;
typedef int8_t gint8;
typedef int16_t gint16;
typedef int32_t gint32;
typedef int64_t gint64;
typedef uint8_t guint8;
typedef uint16_t guint16;
typedef uint32_t guint32;
typedef uint64_t guint64;
typedef size_t gsize;
typedef ptrdiff_t gssize;
typedef double gdouble;
typedef long glong;
typedef void *gpointer;
typedef const void *gconstpointer;
typedef uint32_t gunichar;
typedef uintptr_t GQuark;
typedef void (*GDestroyNotify)(gpointer);
typedef guint (*GHashFunc)(gconstpointer);
typedef gboolean (*GEqualFunc)(gconstpointer, gconstpointer);
typedef int (*GCompareFunc)(gconstpointer, gconstpointer);

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
#ifndef CLAMP
#define CLAMP(x, lo, hi) ((x) < (lo) ? (lo) : (x) > (hi) ? (hi) : (x))
#endif
#define G_N_ELEMENTS(a) (sizeof(a) / sizeof((a)[0]))
#define G_MAXSIZE SIZE_MAX
#define G_GSIZE_FORMAT "zu"
#define G_GINT64_FORMAT PRId64
#define GUINT_TO_POINTER(u) ((gpointer)(uintptr_t)(guint)(u))
#define GPOINTER_TO_UINT(p) ((guint)(uintptr_t)(p))
#define GINT_TO_POINTER(i) ((gpointer)(intptr_t)(i))
#define GPOINTER_TO_INT(p) ((gint)(intptr_t)(p))
#define GSIZE_TO_POINTER(s) ((gpointer)(uintptr_t)(gsize)(s))
#define GPOINTER_TO_SIZE(p) ((gsize)(uintptr_t)(p))

/* ------------------------------------------------------------------ memory */

static inline gpointer g_malloc(gsize n) { gpointer p = malloc(n ? n : 1); if (!p) abort(); return p; }
static inline gpointer g_malloc0(gsize n) { gpointer p = calloc(1, n ? n : 1); if (!p) abort(); return p; }
static inline gpointer g_realloc(gpointer p, gsize n) { p = realloc(p, n ? n : 1); if (!p) abort(); return p; }
static inline gpointer g_try_malloc(gsize n) { return malloc(n ? n : 1); }
static inline gpointer g_try_malloc0(gsize n) { return calloc(1, n ? n : 1); }
static inline gpointer g_try_malloc_n(gsize a, gsize b) { if (b && a > SIZE_MAX / b) return NULL; return malloc(a * b ? a * b : 1); }
static inline void g_free(gpointer p) { free(p); }
static inline gpointer g_memdup2(gconstpointer p, gsize n) { gpointer r = g_malloc(n); if (n) memcpy(r, p, n); return r; }
#define g_new(T, n) ((T *)g_malloc(sizeof(T) * (gsize)(n)))
#define g_new0(T, n) ((T *)g_malloc0(sizeof(T) * (gsize)(n)))

/* ------------------------------------------------------------------ errors */

typedef struct { GQuark domain; gint code; char *message; } GError;

static inline GQuark g_quark_from_static_string(const char *s) { return (GQuark)(uintptr_t)s; }
static inline char *g_strdup(const char *s) { if (!s) return NULL; gsize n = strlen(s) + 1; return (char *)g_memdup2(s, n); }
static inline char *g_strndup(const char *s, gsize n)
{
  if (!s) return NULL;
  gsize l = 0;
  while (l < n && s[l]) l++;
  char *r = (char *)g_malloc(l + 1);
  memcpy(r, s, l);
  r[l] = 0;
  return r;
}
static inline void g_set_error_literal(GError **e, GQuark d, gint code, const char *msg)
{
  if (!e) return;
  GError *x = g_new0(GError, 1);
  x->domain = d; x->code = code; x->message = g_strdup(msg);
  if (*e) { g_free((*e)->message); g_free(*e); }
  *e = x;
}
static inline void g_error_free(GError *e) { if (e) { g_free(e->message); g_free(e); } }
static inline void g_clear_error(GError **e) { if (e && *e) { g_error_free(*e); *e = NULL; } }

/* ------------------------------------------------------------------ strings */

static inline char *g_strdup_vprintf(const char *fmt, va_list ap)
{
  va_list c;
  va_copy(c, ap);
  int n = vsnprintf(NULL, 0, fmt, c);
  va_end(c);
  if (n < 0) return NULL;
  char *r = (char *)g_malloc((gsize)n + 1);
  vsnprintf(r, (gsize)n + 1, fmt, ap);
  return r;
}
static inline char *g_strdup_printf(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
static inline char *g_strdup_printf(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  char *r = g_strdup_vprintf(fmt, ap);
  va_end(ap);
  return r;
}
static inline gsize g_strlcpy(char *d, const char *s, gsize n)
{
  gsize l = strlen(s);
  if (n) { gsize c = l >= n ? n - 1 : l; memcpy(d, s, c); d[c] = 0; }
  return l;
}
static inline gboolean g_ascii_isdigit(int c) { return c >= '0' && c <= '9'; }
static inline gboolean g_ascii_isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static inline gboolean g_ascii_isxdigit(int c) { return g_ascii_isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static inline char *g_ascii_strdown(const char *s, gssize n)
{
  gsize l = n < 0 ? strlen(s) : (gsize)n;
  char *r = g_strndup(s, l);
  for (gsize i = 0; r[i]; i++) if (r[i] >= 'A' && r[i] <= 'Z') r[i] = (char)(r[i] + 32);
  return r;
}
static inline gboolean g_str_has_suffix(const char *s, const char *x)
{
  gsize a = strlen(s), b = strlen(x);
  return b <= a && !memcmp(s + a - b, x, b);
}
static inline char *g_strstrip(char *s)
{
  char *p = s;
  while (*p && isspace((unsigned char)*p)) p++;
  if (p != s) memmove(s, p, strlen(p) + 1);
  gsize l = strlen(s);
  while (l && isspace((unsigned char)s[l - 1])) s[--l] = 0;
  return s;
}
static inline gint64 g_ascii_strtoll(const char *s, char **end, guint base) { return (gint64)strtoll(s, end, (int)base); }
static inline guint64 g_ascii_strtoull(const char *s, char **end, guint base) { return (guint64)strtoull(s, end, (int)base); }
/* strtod without the locale: the decimal point is always '.' */
static inline double g_ascii_strtod(const char *s, char **end)
{
  const char *p = s;
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
  double sign = 1, v = 0;
  if (*p == '-') { sign = -1; p++; } else if (*p == '+') p++;
  const char *d0 = p;
  gboolean any = FALSE;
  while (g_ascii_isdigit(*p)) { v = v * 10 + (*p - '0'); p++; any = TRUE; }
  if (*p == '.') {
    double sc = 0.1;
    p++;
    while (g_ascii_isdigit(*p)) { v += (*p - '0') * sc; sc *= 0.1; p++; any = TRUE; }
  }
  if (!any) { if (end) *end = (char *)s; return 0; }
  (void)d0;
  if ((*p == 'e' || *p == 'E') && (g_ascii_isdigit(p[1]) || ((p[1] == '-' || p[1] == '+') && g_ascii_isdigit(p[2])))) {
    int es = 1, e = 0;
    p++;
    if (*p == '-') { es = -1; p++; } else if (*p == '+') p++;
    while (g_ascii_isdigit(*p)) { if (e < 400) e = e * 10 + (*p - '0'); p++; }
    double m = 1;
    for (int i = 0; i < e; i++) m *= 10;
    v = es > 0 ? v * m : v / m;
  }
  if (end) *end = (char *)p;
  return sign * v;
}
static inline char *g_ascii_formatd(char *buf, gint len, const char *fmt, double d)
{
  snprintf(buf, (gsize)len, fmt, d);
  for (char *p = buf; *p; p++) if (*p == ',') *p = '.';
  return buf;
}

typedef struct { char *str; gsize len, alloc; } GString;
static inline GString *g_string_sized_new(gsize n)
{
  GString *s = g_new0(GString, 1);
  s->alloc = n < 16 ? 16 : n + 1;
  s->str = (char *)g_malloc(s->alloc);
  s->str[0] = 0;
  return s;
}
static inline void g_string__grow(GString *s, gsize more)
{
  if (s->len + more + 1 <= s->alloc) return;
  gsize a = s->alloc;
  while (a < s->len + more + 1) a *= 2;
  s->str = (char *)g_realloc(s->str, a);
  s->alloc = a;
}
static inline GString *g_string_new(const char *init)
{
  GString *s = g_string_sized_new(init ? strlen(init) : 0);
  if (init) { gsize l = strlen(init); memcpy(s->str, init, l + 1); s->len = l; }
  return s;
}
static inline GString *g_string_append_len(GString *s, const char *t, gssize n)
{
  gsize l = n < 0 ? strlen(t) : (gsize)n;
  g_string__grow(s, l);
  memcpy(s->str + s->len, t, l);
  s->len += l;
  s->str[s->len] = 0;
  return s;
}
static inline GString *g_string_append(GString *s, const char *t) { return g_string_append_len(s, t, -1); }
static inline GString *g_string_append_c(GString *s, char c) { return g_string_append_len(s, &c, 1); }
static inline GString *g_string_append_vprintf(GString *s, const char *fmt, va_list ap)
{
  char *t = g_strdup_vprintf(fmt, ap);
  if (t) { g_string_append(s, t); g_free(t); }
  return s;
}
static inline void g_string_append_printf(GString *s, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
static inline void g_string_append_printf(GString *s, const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  g_string_append_vprintf(s, fmt, ap);
  va_end(ap);
}
static inline int g_unichar_to_utf8(gunichar c, char *out)
{
  int n;
  if (c < 0x80) { if (out) out[0] = (char)c; return 1; }
  else if (c < 0x800) n = 2;
  else if (c < 0x10000) n = 3;
  else n = 4;
  if (out) {
    static const guint8 lead[5] = {0, 0, 0xC0, 0xE0, 0xF0};
    for (int i = n - 1; i > 0; i--) { out[i] = (char)(0x80 | (c & 0x3F)); c >>= 6; }
    out[0] = (char)(lead[n] | c);
  }
  return n;
}
static inline GString *g_string_append_unichar(GString *s, gunichar c)
{
  char b[8];
  int n = g_unichar_to_utf8(c, b);
  return g_string_append_len(s, b, n);
}
static inline char *g_string_free(GString *s, gboolean free_seg)
{
  char *r = s->str;
  if (free_seg) { g_free(r); r = NULL; }
  g_free(s);
  return r;
}

/* UTF-8 */
static inline gunichar g_utf8_get_char(const char *p)
{
  const guint8 *s = (const guint8 *)p;
  if (s[0] < 0x80) return s[0];
  if (s[0] < 0xE0) return ((gunichar)(s[0] & 0x1F) << 6) | (s[1] & 0x3F);
  if (s[0] < 0xF0) return ((gunichar)(s[0] & 0x0F) << 12) | ((gunichar)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
  return ((gunichar)(s[0] & 0x07) << 18) | ((gunichar)(s[1] & 0x3F) << 12) | ((gunichar)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
}
static inline int g_utf8__len(guint8 b) { return b < 0x80 ? 1 : b < 0xC0 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4; }
#define g_utf8_next_char(p) ((p) + g_utf8__len((guint8)*(p)))
static inline glong g_utf8_strlen(const char *p, gssize max)
{
  glong n = 0;
  const char *e = max < 0 ? NULL : p + max;
  while (*p && (!e || p < e)) { p = g_utf8_next_char(p); n++; }
  return n;
}
static inline gboolean g_unichar_validate(gunichar c) { return c < 0x110000 && !(c >= 0xD800 && c < 0xE000) && c != 0xFFFE && c != 0xFFFF; }
static inline gboolean g_unichar_isspace(gunichar c)
{
  return c == ' ' || (c >= 9 && c <= 13) || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) ||
         c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}
static inline gunichar g_unichar_tolower(gunichar c)
{
  if (c >= 'A' && c <= 'Z') return c + 32;
  if (c < 0xC0) return c;
  if ((c >= 0xC0 && c <= 0xDE && c != 0xD7)) return c + 32;
  if (c >= 0x391 && c <= 0x3A9) return c + 32;
  if (c >= 0x410 && c <= 0x42F) return c + 32;
  if (c >= 0x400 && c <= 0x40F) return c + 80;
  if (c >= 0xFF21 && c <= 0xFF3A) return c + 32;
  if (c >= 0x100 && c <= 0x17F && !(c >= 0x138 && c <= 0x148 && 0) && c != 0x130 && c != 0x131 && c != 0x138 && c != 0x149 && c != 0x178 && c != 0x17F) {
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return (c & 1) ? c + 1 : c;
    return (c & 1) ? c : c + 1;
  }
  return c;
}
static inline gboolean g_unichar_iswide(gunichar c)
{
  return (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0x303E) || (c >= 0x3041 && c <= 0x33FF) || (c >= 0x3400 && c <= 0x4DBF) ||
         (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xA000 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) ||
         (c >= 0xFE30 && c <= 0xFE6F) || (c >= 0xFF00 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x20000 && c <= 0x3FFFD);
}
static inline gunichar *g_utf8_to_ucs4_fast(const char *s, glong len, glong *items)
{
  if (len < 0) len = (glong)strlen(s);
  gunichar *r = g_new(gunichar, (gsize)len + 1);
  glong n = 0;
  const char *p = s, *e = s + len;
  while (p < e) { r[n++] = g_utf8_get_char(p); p = g_utf8_next_char(p); }
  r[n] = 0;
  if (items) *items = n;
  return r;
}

/* iconv wrapper with GLib's g_convert signature (a failed conversion returns NULL) */
static inline char *g_convert(const char *str, gssize len, const char *to, const char *from, gsize *bytes_read, gsize *bytes_written, GError **err)
{
  (void)err;
  if (len < 0) len = (gssize)strlen(str);
  iconv_t cd = iconv_open(to, from);
  if (cd == (iconv_t)-1) return NULL;
  gsize cap = (gsize)len * 4 + 8, out_left = cap - 4;
  char *out = (char *)g_malloc(cap), *op = out;
  char *ip = (char *)str;
  gsize in_left = (gsize)len;
  gsize r = iconv(cd, &ip, &in_left, &op, &out_left);
  iconv(cd, NULL, NULL, &op, &out_left);
  iconv_close(cd);
  if (r == (gsize)-1 || in_left) { g_free(out); return NULL; }
  if (bytes_read) *bytes_read = (gsize)len;
  if (bytes_written) *bytes_written = (gsize)(op - out);
  memset(op, 0, 4);
  return out;
}

static inline char **g_strsplit(const char *s, const char *delim, gint max)
{
  gsize dl = strlen(delim), n = 1;
  for (const char *p = s; (p = strstr(p, delim)); p += dl) n++;
  if (max > 0 && (gsize)max < n) n = (gsize)max;
  char **v = g_new0(char *, n + 1);
  gsize i = 0;
  const char *p = s;
  while (i + 1 < n) {
    const char *q = strstr(p, delim);
    if (!q) break;
    v[i++] = g_strndup(p, (gsize)(q - p));
    p = q + dl;
  }
  v[i++] = g_strdup(p);
  return v;
}
static inline void g_strfreev(char **v) { if (!v) return; for (char **p = v; *p; p++) g_free(*p); g_free(v); }
static inline guint g_strv_length(char **v) { guint n = 0; while (v && v[n]) n++; return n; }

/* ------------------------------------------------------------------ files */

static inline gboolean g_file_get_contents(const char *path, char **contents, gsize *length, GError **err)
{
  (void)err;
  FILE *f = fopen(path, "rb");
  if (!f) return FALSE;
  gsize cap = 65536, n = 0;
  char *b = (char *)g_malloc(cap + 1);
  for (;;) {
    gsize r = fread(b + n, 1, cap - n, f);
    n += r;
    if (n < cap) break;
    cap *= 2;
    b = (char *)g_realloc(b, cap + 1);
  }
  fclose(f);
  b[n] = 0;
  *contents = b;
  if (length) *length = n;
  return TRUE;
}
/* writes a temporary file next to the target and renames it over, like GLib */
static inline gboolean g_file_set_contents(const char *path, const char *data, gssize len, GError **err)
{
  (void)err;
  if (len < 0) len = (gssize)strlen(data);
  char *tmp = g_strdup_printf("%s.XXXXXX", path);
  int fd = mkstemp(tmp);
  if (fd < 0) { g_free(tmp); return FALSE; }
  gsize off = 0;
  gboolean ok = TRUE;
  while (off < (gsize)len) {
    ssize_t w = write(fd, data + off, (gsize)len - off);
    if (w <= 0) { ok = FALSE; break; }
    off += (gsize)w;
  }
  struct stat st;
  if (ok && stat(path, &st) == 0) fchmod(fd, st.st_mode & 07777);
  else if (ok) fchmod(fd, 0644);
  if (close(fd) != 0) ok = FALSE;
  if (ok && rename(tmp, path) != 0) ok = FALSE;
  if (!ok) unlink(tmp);
  g_free(tmp);
  return ok;
}
static inline char *g_path_get_dirname(const char *p)
{
  const char *s = strrchr(p, '/');
  if (!s) return g_strdup(".");
  if (s == p) return g_strdup("/");
  return g_strndup(p, (gsize)(s - p));
}
static inline const char *g_get_home_dir(void)
{
  const char *h = getenv("HOME");
  return h && *h ? h : "/";
}
static inline char *g_get_current_dir(void)
{
  char b[PATH_MAX];
  return g_strdup(getcwd(b, sizeof b) ? b : "/");
}

/* ------------------------------------------------------------------ arrays */

typedef struct { char *data; guint len; gsize esz; gboolean zero_term, clear; gsize alloc; } GArray;
static inline GArray *g_array_new(gboolean zero_term, gboolean clear, guint esz)
{
  GArray *a = g_new0(GArray, 1);
  a->esz = esz; a->zero_term = zero_term; a->clear = clear;
  a->alloc = 8;
  a->data = (char *)g_malloc0(a->alloc * esz + (zero_term ? esz : 0));
  return a;
}
static inline void g_array__reserve(GArray *a, gsize n)
{
  if (n <= a->alloc) return;
  gsize c = a->alloc;
  while (c < n) c *= 2;
  a->data = (char *)g_realloc(a->data, c * a->esz + (a->zero_term ? a->esz : 0));
  a->alloc = c;
}
static inline GArray *g_array_set_size(GArray *a, guint n)
{
  if (n > a->len) {
    g_array__reserve(a, n);
    if (a->clear) memset(a->data + (gsize)a->len * a->esz, 0, (gsize)(n - a->len) * a->esz);
  }
  a->len = n;
  if (a->zero_term) memset(a->data + (gsize)n * a->esz, 0, a->esz);
  return a;
}
static inline GArray *g_array_append_vals(GArray *a, gconstpointer d, guint n)
{
  g_array__reserve(a, (gsize)a->len + n);
  memcpy(a->data + (gsize)a->len * a->esz, d, (gsize)n * a->esz);
  a->len += n;
  if (a->zero_term) memset(a->data + (gsize)a->len * a->esz, 0, a->esz);
  return a;
}
#define g_array_append_val(a, v) g_array_append_vals((a), &(v), 1)
#define g_array_index(a, T, i) (((T *)(void *)(a)->data)[(i)])
static inline char *g_array_free(GArray *a, gboolean free_seg)
{
  char *r = a->data;
  if (free_seg) { g_free(r); r = NULL; }
  g_free(a);
  return r;
}
static inline void g_array_sort(GArray *a, GCompareFunc cmp) { if (a->len > 1) qsort(a->data, a->len, a->esz, cmp); }

typedef struct { gpointer *pdata; guint len; gsize alloc; GDestroyNotify free_func; } GPtrArray;
static inline GPtrArray *g_ptr_array_new_with_free_func(GDestroyNotify f)
{
  GPtrArray *a = g_new0(GPtrArray, 1);
  a->alloc = 8;
  a->pdata = (gpointer *)g_malloc0(a->alloc * sizeof(gpointer));
  a->free_func = f;
  return a;
}
static inline GPtrArray *g_ptr_array_new(void) { return g_ptr_array_new_with_free_func(NULL); }
static inline void g_ptr_array__reserve(GPtrArray *a, gsize n)
{
  if (n <= a->alloc) return;
  gsize c = a->alloc;
  while (c < n) c *= 2;
  a->pdata = (gpointer *)g_realloc(a->pdata, c * sizeof(gpointer));
  a->alloc = c;
}
static inline void g_ptr_array_add(GPtrArray *a, gpointer p) { g_ptr_array__reserve(a, (gsize)a->len + 1); a->pdata[a->len++] = p; }
static inline void g_ptr_array_set_size(GPtrArray *a, gint n)
{
  guint un = (guint)n;
  if (un < a->len && a->free_func) for (guint i = un; i < a->len; i++) a->free_func(a->pdata[i]);
  if (un > a->len) { g_ptr_array__reserve(a, un); for (guint i = a->len; i < un; i++) a->pdata[i] = NULL; }
  a->len = un;
}
static inline gpointer g_ptr_array_remove_index(GPtrArray *a, guint i)
{
  gpointer p = a->pdata[i];
  memmove(a->pdata + i, a->pdata + i + 1, (a->len - i - 1) * sizeof(gpointer));
  a->len--;
  if (a->free_func) a->free_func(p);
  return p;
}
static inline void g_ptr_array_insert(GPtrArray *a, gint idx, gpointer p)
{
  g_ptr_array__reserve(a, (gsize)a->len + 1);
  guint i = idx < 0 || (guint)idx > a->len ? a->len : (guint)idx;
  memmove(a->pdata + i + 1, a->pdata + i, (a->len - i) * sizeof(gpointer));
  a->pdata[i] = p;
  a->len++;
}
#define g_ptr_array_index(a, i) ((a)->pdata[(i)])
static inline gpointer *g_ptr_array_free(GPtrArray *a, gboolean free_seg)
{
  gpointer *r = a->pdata;
  if (a->free_func) for (guint i = 0; i < a->len; i++) a->free_func(a->pdata[i]);
  if (free_seg) { g_free(r); r = NULL; }
  g_free(a);
  return r;
}

typedef struct { guint8 *data; guint len; gsize alloc; } GByteArray;
static inline GByteArray *g_byte_array_sized_new(guint n)
{
  GByteArray *a = g_new0(GByteArray, 1);
  a->alloc = n < 16 ? 16 : n;
  a->data = (guint8 *)g_malloc(a->alloc);
  return a;
}
static inline GByteArray *g_byte_array_new(void) { return g_byte_array_sized_new(16); }
static inline void g_byte_array__reserve(GByteArray *a, gsize n)
{
  if (n <= a->alloc) return;
  gsize c = a->alloc;
  while (c < n) c *= 2;
  a->data = (guint8 *)g_realloc(a->data, c);
  a->alloc = c;
}
static inline GByteArray *g_byte_array_append(GByteArray *a, const guint8 *d, guint n)
{
  g_byte_array__reserve(a, (gsize)a->len + n);
  if (n) memcpy(a->data + a->len, d, n);
  a->len += n;
  return a;
}
static inline GByteArray *g_byte_array_set_size(GByteArray *a, guint n)
{
  g_byte_array__reserve(a, n);
  if (n > a->len) memset(a->data + a->len, 0, n - a->len);
  a->len = n;
  return a;
}
static inline guint8 *g_byte_array_free(GByteArray *a, gboolean free_seg)
{
  guint8 *r = a->data;
  if (free_seg) { g_free(r); r = NULL; }
  g_free(a);
  return r;
}

/* ------------------------------------------------------------------ hash table */

typedef struct { gpointer key, val; guint hash; gint8 state; } GHashSlot; /* 0 empty, 1 used, 2 deleted */
typedef struct {
  GHashSlot *s;
  gsize cap, used, live;
  GHashFunc hf;
  GEqualFunc ef;
  GDestroyNotify kd, vd;
} GHashTable;
typedef struct { GHashTable *t; gsize i; } GHashTableIter;

static inline guint g_direct_hash(gconstpointer p) { guint64 x = (uintptr_t)p; x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33; return (guint)x; }
static inline gboolean g_direct_equal(gconstpointer a, gconstpointer b) { return a == b; }
static inline guint g_str_hash(gconstpointer p)
{
  const guint8 *s = (const guint8 *)p;
  guint h = 5381;
  while (*s) h = h * 33 + *s++;
  return h;
}
static inline gboolean g_str_equal(gconstpointer a, gconstpointer b) { return !strcmp((const char *)a, (const char *)b); }

static inline GHashTable *g_hash_table_new_full(GHashFunc hf, GEqualFunc ef, GDestroyNotify kd, GDestroyNotify vd)
{
  GHashTable *t = g_new0(GHashTable, 1);
  t->hf = hf ? hf : g_direct_hash;
  t->ef = ef ? ef : g_direct_equal;
  t->kd = kd; t->vd = vd;
  t->cap = 16;
  t->s = g_new0(GHashSlot, t->cap);
  return t;
}
static inline GHashTable *g_hash_table_new(GHashFunc hf, GEqualFunc ef) { return g_hash_table_new_full(hf, ef, NULL, NULL); }
static inline GHashSlot *g_hash_table__find(GHashTable *t, gconstpointer k, guint h)
{
  gsize m = t->cap - 1, i = h & m;
  for (;;) {
    GHashSlot *s = &t->s[i];
    if (s->state == 0) return NULL;
    if (s->state == 1 && s->hash == h && t->ef(s->key, k)) return s;
    i = (i + 1) & m;
  }
}
static inline gpointer g_hash_table_lookup(GHashTable *t, gconstpointer k)
{
  GHashSlot *s = g_hash_table__find(t, k, t->hf(k));
  return s ? s->val : NULL;
}
static inline gboolean g_hash_table_contains(GHashTable *t, gconstpointer k) { return g_hash_table__find(t, k, t->hf(k)) != NULL; }
static inline guint g_hash_table_size(GHashTable *t) { return (guint)t->live; }
static inline void g_hash_table__rehash(GHashTable *t, gsize ncap)
{
  GHashSlot *old = t->s;
  gsize oc = t->cap;
  t->s = g_new0(GHashSlot, ncap);
  t->cap = ncap;
  t->used = t->live;
  for (gsize i = 0; i < oc; i++) {
    if (old[i].state != 1) continue;
    gsize m = ncap - 1, j = old[i].hash & m;
    while (t->s[j].state) j = (j + 1) & m;
    t->s[j] = old[i];
  }
  g_free(old);
}
static inline gboolean g_hash_table_insert(GHashTable *t, gpointer k, gpointer v)
{
  guint h = t->hf(k);
  GHashSlot *e = g_hash_table__find(t, k, h);
  if (e) {
    if (t->kd && e->key != k) t->kd(e->key);
    if (t->vd && e->val != v) t->vd(e->val);
    e->key = k; e->val = v;
    return FALSE;
  }
  if ((t->used + 1) * 4 > t->cap * 3) g_hash_table__rehash(t, t->live * 2 >= t->cap ? t->cap * 2 : t->cap);
  gsize m = t->cap - 1, i = h & m;
  while (t->s[i].state == 1) i = (i + 1) & m;
  if (t->s[i].state == 0) t->used++;
  t->s[i].key = k; t->s[i].val = v; t->s[i].hash = h; t->s[i].state = 1;
  t->live++;
  return TRUE;
}
static inline gboolean g_hash_table_add(GHashTable *t, gpointer k) { return g_hash_table_insert(t, k, k); }
static inline gboolean g_hash_table_remove(GHashTable *t, gconstpointer k)
{
  GHashSlot *s = g_hash_table__find(t, k, t->hf(k));
  if (!s) return FALSE;
  if (t->kd) t->kd(s->key);
  if (t->vd) t->vd(s->val);
  s->state = 2;
  t->live--;
  return TRUE;
}
static inline void g_hash_table_destroy(GHashTable *t)
{
  if (!t) return;
  for (gsize i = 0; i < t->cap; i++) {
    if (t->s[i].state != 1) continue;
    if (t->kd) t->kd(t->s[i].key);
    if (t->vd) t->vd(t->s[i].val);
  }
  g_free(t->s);
  g_free(t);
}
static inline void g_hash_table_iter_init(GHashTableIter *it, GHashTable *t) { it->t = t; it->i = 0; }
static inline gboolean g_hash_table_iter_next(GHashTableIter *it, gpointer *k, gpointer *v)
{
  while (it->i < it->t->cap) {
    GHashSlot *s = &it->t->s[it->i++];
    if (s->state != 1) continue;
    if (k) *k = s->key;
    if (v) *v = s->val;
    return TRUE;
  }
  return FALSE;
}

/* ------------------------------------------------------------------ zlib (inflate / deflate) */

/* Table-driven inflate: 10-bit lookup for the common codes, canonical decoding for the rest. */
#define CATS_HFAST 10
typedef struct { guint16 fast[1 << CATS_HFAST]; guint16 cnt[16], sym[320]; } CatsHuff; /* fast: len << 12 | sym (sym < 4096), 0 = long code */
typedef struct { const guint8 *in; gsize n, pos; guint64 bits; int nbits; guint8 *o; gsize olen, ocap; GByteArray *out; gboolean err; } CatsInfl;

static inline void cats_infl__refill(CatsInfl *s)
{
  while (s->nbits <= 56) {
    if (s->pos < s->n) s->bits |= (guint64)s->in[s->pos++] << s->nbits;
    else if (s->nbits <= 0 || s->pos >= s->n + 8) { /* past the end: zeros, flagged when consumed */ s->pos++; }
    else s->pos++;
    s->nbits += 8;
  }
}
static inline guint cats_infl__bits(CatsInfl *s, int n)
{
  if (s->nbits < n) cats_infl__refill(s);
  guint v = (guint)(s->bits & (((guint64)1 << n) - 1));
  s->bits >>= n;
  s->nbits -= n;
  if (s->pos > s->n + 8) s->err = TRUE;
  return v;
}
static inline void cats_huff__build(CatsHuff *h, const guint8 *len, int n)
{
  memset(h->cnt, 0, sizeof h->cnt);
  memset(h->fast, 0, sizeof h->fast);
  for (int i = 0; i < n; i++) h->cnt[len[i]]++;
  h->cnt[0] = 0;
  guint16 offs[16];
  offs[1] = 0;
  for (int i = 1; i < 15; i++) offs[i + 1] = (guint16)(offs[i] + h->cnt[i]);
  for (int i = 0; i < n; i++) if (len[i]) h->sym[offs[len[i]]++] = (guint16)i;
  /* canonical codes -> fast table (codes are read LSB first, so index by the reversed code) */
  guint code = 0;
  int k = 0;
  for (int l = 1; l <= CATS_HFAST; l++) {
    for (int c = 0; c < h->cnt[l]; c++, k++, code++) {
      guint r = 0;
      for (int b = 0; b < l; b++) r |= ((code >> b) & 1u) << (l - 1 - b);
      for (guint x = r; x < (1u << CATS_HFAST); x += 1u << l) h->fast[x] = (guint16)(l << 12 | h->sym[k]);
    }
    code <<= 1;
  }
}
static inline int cats_infl__decode(CatsInfl *s, const CatsHuff *h)
{
  if (s->nbits < 16) cats_infl__refill(s);
  guint e = h->fast[s->bits & ((1u << CATS_HFAST) - 1)];
  if (e) {
    int l = (int)(e >> 12);
    s->bits >>= l; s->nbits -= l;
    return (int)(e & 0xFFF);
  }
  /* long code: canonical walk, one bit at a time */
  int code = 0, first = 0, index = 0;
  guint64 b = s->bits;
  for (int len = 1; len <= 15; len++) {
    code |= (int)(b & 1);
    b >>= 1;
    int c = h->cnt[len];
    if (code - c < first) { s->bits >>= len; s->nbits -= len; return h->sym[index + (code - first)]; }
    index += c; first += c; first <<= 1; code <<= 1;
  }
  s->err = TRUE;
  return -1;
}
static const guint16 cats_infl__lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const guint8 cats_infl__lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const guint16 cats_infl__dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const guint8 cats_infl__dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static inline gboolean cats_infl__room(CatsInfl *s, gsize more)
{
  if (s->olen + more <= s->ocap) return TRUE;
  gsize c = s->ocap ? s->ocap : 4096;
  while (c < s->olen + more) c *= 2;
  if (c > (gsize)0x7fffffff) return FALSE;
  s->o = (guint8 *)g_realloc(s->o, c);
  s->ocap = c;
  return TRUE;
}
static inline void cats_infl__codes(CatsInfl *s, const CatsHuff *lh, const CatsHuff *dh)
{
  for (;;) {
    int sym = cats_infl__decode(s, lh);
    if (sym < 0 || s->err || s->pos > s->n + 16) { s->err = TRUE; return; }
    if (sym < 256) {
      if (s->olen == s->ocap && !cats_infl__room(s, 1)) { s->err = TRUE; return; }
      s->o[s->olen++] = (guint8)sym;
    } else if (sym == 256) return;
    else {
      sym -= 257;
      if (sym >= 29) { s->err = TRUE; return; }
      guint len = cats_infl__lbase[sym] + cats_infl__bits(s, cats_infl__lext[sym]);
      int ds = cats_infl__decode(s, dh);
      if (ds < 0 || ds >= 30) { s->err = TRUE; return; }
      guint dist = cats_infl__dbase[ds] + cats_infl__bits(s, cats_infl__dext[ds]);
      if (s->err || dist > s->olen) { s->err = TRUE; return; }
      if (!cats_infl__room(s, len)) { s->err = TRUE; return; }
      guint8 *d = s->o + s->olen;
      const guint8 *src = d - dist;
      if (dist >= len) memcpy(d, src, len);
      else if (dist == 1) memset(d, *src, len);
      else for (guint i = 0; i < len; i++) d[i] = src[i];
      s->olen += len;
    }
  }
}
/* Decodes a raw deflate stream; on error returns what was decoded. */
static inline GByteArray *cats_inflate_raw(const guint8 *in, gsize n, gsize limit, gboolean *ok)
{
  CatsInfl s;
  memset(&s, 0, sizeof s);
  s.in = in; s.n = n;
  s.ocap = n * 4 + 1024;
  s.o = (guint8 *)g_malloc(s.ocap);
  int last;
  do {
    last = (int)cats_infl__bits(&s, 1);
    guint type = cats_infl__bits(&s, 2);
    if (s.err) break;
    if (type == 0) {
      /* stored: drop to a byte boundary, return the unread whole bytes of the bit buffer */
      int drop = s.nbits & 7;
      s.bits >>= drop; s.nbits -= drop;
      while (s.nbits >= 8) { s.pos--; s.nbits -= 8; }
      s.bits = 0; s.nbits = 0;
      if (s.pos + 4 > s.n) { s.err = TRUE; break; }
      guint len = in[s.pos] | (guint)in[s.pos + 1] << 8;
      s.pos += 4;
      if (s.pos + len > s.n) { len = (guint)(s.n - s.pos); s.err = TRUE; }
      if (!cats_infl__room(&s, len)) { s.err = TRUE; break; }
      memcpy(s.o + s.olen, in + s.pos, len);
      s.olen += len; s.pos += len;
    } else if (type == 1) {
      static CatsHuff fl, fd;
      static int init;
      if (!init) {
        guint8 l[288];
        for (int i = 0; i < 144; i++) l[i] = 8;
        for (int i = 144; i < 256; i++) l[i] = 9;
        for (int i = 256; i < 280; i++) l[i] = 7;
        for (int i = 280; i < 288; i++) l[i] = 8;
        cats_huff__build(&fl, l, 288);
        for (int i = 0; i < 30; i++) l[i] = 5;
        cats_huff__build(&fd, l, 30);
        init = 1;
      }
      cats_infl__codes(&s, &fl, &fd);
    } else if (type == 2) {
      static const guint8 order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
      guint nlen = cats_infl__bits(&s, 5) + 257, ndist = cats_infl__bits(&s, 5) + 1, ncode = cats_infl__bits(&s, 4) + 4;
      guint8 lens[320];
      CatsHuff lh, dh, ch;
      if (nlen > 286 || ndist > 30) { s.err = TRUE; break; }
      memset(lens, 0, sizeof lens);
      for (guint i = 0; i < ncode; i++) lens[order[i]] = (guint8)cats_infl__bits(&s, 3);
      cats_huff__build(&ch, lens, 19);
      guint idx = 0;
      memset(lens, 0, sizeof lens);
      while (idx < nlen + ndist && !s.err) {
        int sym = cats_infl__decode(&s, &ch);
        if (sym < 0) { s.err = TRUE; break; }
        if (sym < 16) lens[idx++] = (guint8)sym;
        else {
          int rep, v = 0;
          if (sym == 16) { if (!idx) { s.err = TRUE; break; } v = lens[idx - 1]; rep = 3 + (int)cats_infl__bits(&s, 2); }
          else if (sym == 17) rep = 3 + (int)cats_infl__bits(&s, 3);
          else rep = 11 + (int)cats_infl__bits(&s, 7);
          if (idx + (guint)rep > nlen + ndist) { s.err = TRUE; break; }
          while (rep--) lens[idx++] = (guint8)v;
        }
      }
      if (s.err) break;
      cats_huff__build(&lh, lens, (int)nlen);
      cats_huff__build(&dh, lens + nlen, (int)ndist);
      cats_infl__codes(&s, &lh, &dh);
    } else s.err = TRUE;
    if (limit && s.olen > limit) break;
  } while (!last && !s.err);
  if (ok) *ok = !s.err;
  GByteArray *r = g_byte_array_new();
  g_free(r->data);
  r->data = s.o; r->len = (guint)s.olen; r->alloc = s.ocap;
  return r;
}

static inline guint32 cats_adler32(const guint8 *p, gsize n)
{
  guint32 a = 1, b = 0;
  while (n) {
    gsize k = n < 5552 ? n : 5552;
    n -= k;
    while (k--) { a += *p++; b += a; }
    a %= 65521; b %= 65521;
  }
  return b << 16 | a;
}

typedef struct { guint8 *buf; gsize len, cap; guint32 acc; int nacc; } CatsDefl;
static inline void cats_defl__put(CatsDefl *d, guint32 v, int n)
{
  d->acc |= v << d->nacc;
  d->nacc += n;
  while (d->nacc >= 8) {
    if (d->len == d->cap) { d->cap *= 2; d->buf = (guint8 *)g_realloc(d->buf, d->cap); }
    d->buf[d->len++] = (guint8)d->acc;
    d->acc >>= 8;
    d->nacc -= 8;
  }
}
static inline guint32 cats_defl__rev(guint32 v, int n) { guint32 r = 0; for (int i = 0; i < n; i++) { r = r << 1 | (v & 1); v >>= 1; } return r; }
static inline void cats_defl__lit(CatsDefl *d, int sym)
{
  if (sym < 144) cats_defl__put(d, cats_defl__rev((guint32)(0x30 + sym), 8), 8);
  else if (sym < 256) cats_defl__put(d, cats_defl__rev((guint32)(0x190 + sym - 144), 9), 9);
  else if (sym < 280) cats_defl__put(d, cats_defl__rev((guint32)(sym - 256), 7), 7);
  else cats_defl__put(d, cats_defl__rev((guint32)(0xC0 + sym - 280), 8), 8);
}
/* zlib stream, fixed Huffman codes with greedy LZ77 (hash chains) */
static inline guint8 *cats_zlib_compress(const guint8 *in, gsize n, gsize *outlen)
{
  CatsDefl d = {(guint8 *)g_malloc(n / 2 + 64), 0, n / 2 + 64, 0, 0};
  d.cap = n / 2 + 64;
  cats_defl__put(&d, 0x78, 8);
  cats_defl__put(&d, 0x9C, 8);
  cats_defl__put(&d, 1, 1);
  cats_defl__put(&d, 1, 2);
  enum { HB = 15, HS = 1 << HB, MAXCH = 32 };
  int32_t *head = (int32_t *)g_malloc(sizeof(int32_t) * HS);
  int32_t *prev = (int32_t *)g_malloc(sizeof(int32_t) * (n ? n : 1));
  for (int i = 0; i < HS; i++) head[i] = -1;
  gsize i = 0;
  while (i < n) {
    guint bl = 0, bd = 0;
    if (i + 3 <= n) {
      guint32 h = ((guint32)in[i] << 10 ^ (guint32)in[i + 1] << 5 ^ in[i + 2]) & (HS - 1);
      int32_t c = head[h];
      int ch = 0;
      while (c >= 0 && i - (gsize)c <= 32768 && ch++ < MAXCH) {
        guint l = 0;
        while (i + l < n && l < 258 && in[(gsize)c + l] == in[i + l]) l++;
        if (l > bl) { bl = l; bd = (guint)(i - (gsize)c); if (l == 258) break; }
        c = prev[c];
      }
    }
    gsize adv = 1;
    if (bl >= 3) {
      int ls = 28;
      while (cats_infl__lbase[ls] > bl) ls--;
      cats_defl__lit(&d, 257 + ls);
      if (cats_infl__lext[ls]) cats_defl__put(&d, bl - cats_infl__lbase[ls], cats_infl__lext[ls]);
      int ds = 29;
      while (cats_infl__dbase[ds] > bd) ds--;
      cats_defl__put(&d, cats_defl__rev((guint32)ds, 5), 5);
      if (cats_infl__dext[ds]) cats_defl__put(&d, bd - cats_infl__dbase[ds], cats_infl__dext[ds]);
      adv = bl;
    } else cats_defl__lit(&d, in[i]);
    for (gsize k = 0; k < adv; k++, i++) {
      if (i + 3 > n) continue;
      guint32 h = ((guint32)in[i] << 10 ^ (guint32)in[i + 1] << 5 ^ in[i + 2]) & (HS - 1);
      prev[i] = head[h];
      head[h] = (int32_t)i;
    }
  }
  cats_defl__lit(&d, 256);
  if (d.nacc) cats_defl__put(&d, 0, 8 - d.nacc);
  guint32 ad = cats_adler32(in, n);
  for (int k = 3; k >= 0; k--) cats_defl__put(&d, (ad >> (k * 8)) & 255, 8);
  g_free(head);
  g_free(prev);
  *outlen = d.len;
  return d.buf;
}

/* ---- extras for cats_svg.h ---- */
#ifndef G_PI
#define G_PI 3.14159265358979323846
#define G_PI_2 1.57079632679489661923
#endif
#define GUINT32_FROM_BE(x) __builtin_bswap32((guint32)(x))
#define GUINT32_FROM_LE(x) ((guint32)(x))
static inline gboolean g_ascii_isspace(int c) { return c == ' ' || (c >= 9 && c <= 13); }
static inline gboolean g_ascii_isalnum(int c) { return g_ascii_isdigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static inline gboolean g_ascii_islower(int c) { return c >= 'a' && c <= 'z'; }
static inline int g_ascii_toupper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }
static inline int g_ascii_xdigit_value(int c)
{
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
static inline int g_ascii_strcasecmp(const char *a, const char *b)
{
  for (; *a && *b; a++, b++) {
    int x = *a, y = *b;
    if (x >= 'A' && x <= 'Z') x += 32;
    if (y >= 'A' && y <= 'Z') y += 32;
    if (x != y) return x - y;
  }
  return (unsigned char)*a - (unsigned char)*b;
}
static inline gboolean g_str_has_prefix(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }
static inline int g_strcmp0(const char *a, const char *b) { if (a == b) return 0; if (!a) return -1; if (!b) return 1; return strcmp(a, b); }
static inline char *g_strstr_len(const char *h, gssize len, const char *n)
{
  gsize nl = strlen(n), hl = len < 0 ? strlen(h) : (gsize)len;
  if (!nl) return (char *)h;
  for (gsize i = 0; i + nl <= hl; i++) if (!memcmp(h + i, n, nl)) return (char *)h + i;
  return NULL;
}
#define g_try_new(T, n) ((T *)g_try_malloc_n((gsize)(n), sizeof(T)))
static inline char **g_strsplit_set(const char *s, const char *delims, gint max)
{
  GPtrArray *a = g_ptr_array_new();
  const char *start = s;
  for (const char *p = s;; p++) {
    if (!*p || (strchr(delims, *p) && (max <= 0 || (gint)a->len < max - 1))) {
      g_ptr_array_add(a, g_strndup(start, (gsize)(p - start)));
      if (!*p) break;
      start = p + 1;
    }
  }
  g_ptr_array_add(a, NULL);
  return (char **)g_ptr_array_free(a, FALSE);
}
static inline void g_ptr_array_sort(GPtrArray *a, GCompareFunc cmp)
{
  qsort(a->pdata, a->len, sizeof(gpointer), (int (*)(const void *, const void *))cmp);
}
static inline guint8 *g_base64_decode(const char *text, gsize *out_len)
{
  gsize n = strlen(text);
  guint8 *out = (guint8 *)g_malloc(n / 4 * 3 + 4);
  gsize o = 0;
  guint acc = 0;
  int bits = 0;
  for (gsize i = 0; i < n; i++) {
    int c = (unsigned char)text[i], v;
    if (c >= 'A' && c <= 'Z') v = c - 'A';
    else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
    else if (c >= '0' && c <= '9') v = c - '0' + 52;
    else if (c == '+' || c == '-') v = 62;
    else if (c == '/' || c == '_') v = 63;
    else if (c == '=') break;
    else continue;
    acc = acc << 6 | (guint)v;
    bits += 6;
    if (bits >= 8) { bits -= 8; out[o++] = (guint8)(acc >> bits); acc &= (1u << bits) - 1; }
  }
  *out_len = o;
  return out;
}

/* gzip (RFC 1952): returns the payload or NULL; limit caps the output size */
static inline GByteArray *cats_gunzip(const guint8 *d, gsize n, gsize limit, gboolean *toolarge)
{
  if (toolarge) *toolarge = FALSE;
  if (n < 18 || d[0] != 0x1f || d[1] != 0x8b || d[2] != 8) return NULL;
  guint flg = d[3];
  gsize p = 10;
  if (flg & 4) { if (p + 2 > n) return NULL; p += 2 + (d[p] | (gsize)d[p + 1] << 8); }
  if (flg & 8) { while (p < n && d[p]) p++; p++; }
  if (flg & 16) { while (p < n && d[p]) p++; p++; }
  if (flg & 2) p += 2;
  if (p + 8 > n) return NULL;
  gboolean ok = FALSE;
  GByteArray *o = cats_inflate_raw(d + p, n - 8 - p, limit, &ok);
  if (!ok || (limit && o->len > limit)) {
    if (toolarge && ok) *toolarge = TRUE;
    g_byte_array_free(o, TRUE);
    return NULL;
  }
  return o;
}

/* g_autoptr & friends (GCC/Clang cleanup attribute) */
#define G_DEFINE_AUTOPTR_CLEANUP_FUNC(T, fn) \
  static inline void cats__autoptr_##T(T **p) { if (*p) fn(*p); }
#define g_autoptr(T) T *__attribute__((cleanup(cats__autoptr_##T)))
#define g_autofree __attribute__((cleanup(cats__autofree)))
static inline void cats__autofree(void *p) { void *q = *(void **)p; free(q); }
#define g_auto(T) T __attribute__((cleanup(cats__auto_##T)))
typedef char **GStrv;
static inline void cats__auto_GStrv(GStrv *p) { g_strfreev(*p); }
static inline void cats__gstring_free(GString *s) { g_string_free(s, TRUE); }
static inline void cats__garray_free(GArray *s) { g_array_free(s, TRUE); }
static inline void cats__gbytearray_free(GByteArray *s) { g_byte_array_free(s, TRUE); }
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GString, cats__gstring_free)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GArray, cats__garray_free)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GByteArray, cats__gbytearray_free)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GHashTable, g_hash_table_destroy)


#endif /* CATS_GLIB_H */
