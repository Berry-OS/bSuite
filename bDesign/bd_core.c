/*
 * bDesign
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * bd_core.c - bDesign engine: documents, fonts, text composition, tables, ICC colour, rendering, PDF (PDF/X), PNG and IDML.
 * No user interface in here.
 */
#include "bd.h"
#include <time.h>
#include <stdarg.h>
#ifdef _WIN32
#include <windows.h>
#elif !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#define BD_MAP 1
#endif
#include "../common/image.h"
#include "../common/stb.h"

void *bd_alloc(size_t n) {
  void *p = calloc(1, n ? n : 1);
  if (!p) {
    fprintf(stderr, "bdesign: out of memory\n");
    abort();
  }
  return p;
}
void *bd_grow_(void *p, int *cap, int need, size_t elem) {
  if (need <= *cap && p) return p;
  int c = *cap ? *cap : 8;
  while (c < need) c += c / 2 + 8;
  char *q = realloc(p, (size_t)c * elem);
  if (!q) {
    fprintf(stderr, "bdesign: out of memory\n");
    abort();
  }
  memset(q + (size_t)*cap * elem, 0, (size_t)(c - *cap) * elem);
  *cap = c;
  return q;
}
char *bd_strdup(const char *s) {
  size_t n = strlen(s ? s : "") + 1;
  char *p = bd_alloc(n);
  if (s) memcpy(p, s, n);
  return p;
}
void bd_copy(char *dst, size_t cap, const char *src) {
  size_t n = src ? strlen(src) : 0;
  if (n >= cap) {
    n = cap - 1;
    while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--;
  }
  memset(dst, 0, cap);
  if (n) memcpy(dst, src, n);
}
int bd_utf8_decode(const char **pp) {
  const unsigned char *p = (const unsigned char *)*pp;
  if (!*p) return 0;
  int c = *p, n = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
  if (n < 0) {
    *pp += 1;
    return 0xFFFD;
  }
  int cp = n == 0 ? c : c & (0x3F >> n);
  for (int i = 1; i <= n; i++) {
    if ((p[i] & 0xC0) != 0x80) {
      *pp += i;
      return 0xFFFD;
    }
    cp = cp << 6 | (p[i] & 0x3F);
  }
  *pp += n + 1;
  static const int least[4] = {0, 0x80, 0x800, 0x10000};
  if (cp < least[n] || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) return 0xFFFD;
  return cp ? cp : 0xFFFD;
}
int bd_utf8_encode(uint32_t c, char *o) {
  if (c < 0x80) {
    o[0] = (char)c;
    return 1;
  }
  if (c < 0x800) {
    o[0] = (char)(0xC0 | c >> 6);
    o[1] = (char)(0x80 | (c & 63));
    return 2;
  }
  if (c < 0x10000) {
    o[0] = (char)(0xE0 | c >> 12);
    o[1] = (char)(0x80 | (c >> 6 & 63));
    o[2] = (char)(0x80 | (c & 63));
    return 3;
  }
  o[0] = (char)(0xF0 | c >> 18);
  o[1] = (char)(0x80 | (c >> 12 & 63));
  o[2] = (char)(0x80 | (c >> 6 & 63));
  o[3] = (char)(0x80 | (c & 63));
  return 4;
}

void bd_buf_put(BdBuf *b, const void *d, size_t n) {
  if ((size_t)b->n + n + 1 > 0x7ffffff0u) {
    fprintf(stderr, "bdesign: buffer too large\n");
    abort();
  }
  BD_NEED(b->s, b->cap, b->n + (int)n + 1);
  if (n) memcpy(b->s + b->n, d, n);
  b->n += (int)n;
  b->s[b->n] = 0;
}
void bd_buf_str(BdBuf *b, const char *s) {
  bd_buf_put(b, s, strlen(s));
}
void bd_buf_fmt(BdBuf *b, const char *fmt, ...) {
  char tmp[1024];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
  va_end(ap);
  if (n < 0) return;
  if (n < (int)sizeof tmp) {
    bd_buf_put(b, tmp, (size_t)n);
    return;
  }
  char *big = bd_alloc((size_t)n + 1);
  va_start(ap, fmt);
  vsnprintf(big, (size_t)n + 1, fmt, ap);
  va_end(ap);
  bd_buf_put(b, big, (size_t)n);
  free(big);
}
void bd_buf_num(BdBuf *b, double v) {
  if (!(v > -1e15 && v < 1e15)) v = 0;
  char t[48];
  int n = 0;
  int64_t q = (int64_t)llround(fabs(v) * 1e5);
  if (v < 0 && q) t[n++] = '-';
  n += snprintf(t + n, sizeof t - (size_t)n, "%lld", (long long)(q / 100000));
  int f = (int)(q % 100000);
  if (f) {
    n += snprintf(t + n, sizeof t - (size_t)n, ".%05d", f);
    while (t[n - 1] == '0') n--;
  }
  bd_buf_put(b, t, (size_t)n);
}
void bd_buf_free(BdBuf *b) {
  free(b->s);
  memset(b, 0, sizeof *b);
}

double bd_strtod(const char *s, const char **end) {
  const char *p = s;
  while (*p == ' ') p++;
  int neg = 0, any = 0;
  if (*p == '-' || *p == '+') neg = *p++ == '-';
  double v = 0, f = 1;
  while (*p >= '0' && *p <= '9') {
    v = v * 10 + (*p++ - '0');
    any = 1;
  }
  if (*p == '.') {
    p++;
    while (*p >= '0' && *p <= '9') {
      f /= 10;
      v += f * (*p++ - '0');
      any = 1;
    }
  }
  if (any && (*p == 'e' || *p == 'E')) {
    const char *q = p + 1;
    int en = 0, e = 0;
    if (*q == '-' || *q == '+') en = *q++ == '-';
    if (*q >= '0' && *q <= '9') {
      while (*q >= '0' && *q <= '9') {
        if (e < 400) e = e * 10 + (*q - '0');
        q++;
      }
      v *= pow(10, en ? -e : e);
      p = q;
    }
  }
  if (end) *end = any ? p : s;
  return neg ? -v : v;
}

/* ── JSON ── */
typedef struct {
  const char *p, *e;
  int depth;
} JP;
static void js_ws(JP *j) {
  while (j->p < j->e && (*j->p == ' ' || *j->p == '\n' || *j->p == '\r' || *j->p == '\t')) j->p++;
}
static int js_hex(JP *j, uint32_t *v) {
  if (j->e - j->p < 4) return 0;
  *v = 0;
  for (int i = 0; i < 4; i++) {
    int c = *j->p++;
    int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    if (d < 0) return 0;
    *v = *v << 4 | (uint32_t)d;
  }
  return 1;
}
static char *js_str(JP *j, size_t *len) {
  const char *q = ++j->p;
  while (q < j->e && *q != '"') {
    if (*q == '\\') q++;
    q++;
  }
  if (q >= j->e) return NULL;
  char *o = bd_alloc((size_t)(q - j->p) + 1), *w = o;
  while (*j->p != '"') {
    if (*j->p != '\\') {
      *w++ = *j->p++;
      continue;
    }
    j->p++;
    char c = *j->p++;
    switch (c) {
    case 'n':
      *w++ = '\n';
      break;
    case 't':
      *w++ = '\t';
      break;
    case 'r':
      *w++ = '\r';
      break;
    case 'b':
      *w++ = '\b';
      break;
    case 'f':
      *w++ = '\f';
      break;
    case 'u': {
      uint32_t v, v2;
      if (!js_hex(j, &v)) {
        free(o);
        return NULL;
      }
      if (v >= 0xD800 && v < 0xDC00 && j->e - j->p >= 6 && j->p[0] == '\\' && j->p[1] == 'u') {
        j->p += 2;
        if (!js_hex(j, &v2)) {
          free(o);
          return NULL;
        }
        v = 0x10000 + ((v - 0xD800) << 10) + ((v2 - 0xDC00) & 0x3FF);
      }
      if (v == 0 || (v >= 0xD800 && v < 0xE000)) v = 0xFFFD;
      w += bd_utf8_encode(v, w);
      break;
    }
    default:
      *w++ = c;
    }
  }
  j->p++;
  *w = 0;
  *len = (size_t)(w - o);
  return o;
}
static BdJson *js_value(JP *j) {
  js_ws(j);
  if (j->p >= j->e || j->depth > 64) return NULL;
  BdJson *v = bd_alloc(sizeof *v);
  char c = *j->p;
  if (c == '{' || c == '[') {
    char close = c == '{' ? '}' : ']';
    v->type = c == '{' ? BD_J_OBJ : BD_J_ARR;
    j->p++;
    j->depth++;
    BdJson **tail = &v->child;
    js_ws(j);
    if (j->p < j->e && *j->p == close) {
      j->p++;
      j->depth--;
      return v;
    }
    for (;;) {
      char *key = NULL;
      size_t kl;
      js_ws(j);
      if (c == '{') {
        if (j->p >= j->e || *j->p != '"' || !(key = js_str(j, &kl))) goto bad;
        js_ws(j);
        if (j->p >= j->e || *j->p != ':') {
          free(key);
          goto bad;
        }
        j->p++;
      }
      BdJson *k = js_value(j);
      if (!k) {
        free(key);
        goto bad;
      }
      k->key = key;
      *tail = k;
      tail = &k->next;
      js_ws(j);
      if (j->p >= j->e) goto bad;
      if (*j->p == ',') {
        j->p++;
        continue;
      }
      if (*j->p == close) {
        j->p++;
        j->depth--;
        return v;
      }
      goto bad;
    }
  }
  if (c == '"') {
    v->type = BD_J_STR;
    if (!(v->str = js_str(j, &v->len))) goto bad;
    return v;
  }
  if (j->e - j->p >= 4 && !memcmp(j->p, "true", 4)) {
    v->type = BD_J_BOOL;
    v->num = 1;
    j->p += 4;
    return v;
  }
  if (j->e - j->p >= 5 && !memcmp(j->p, "false", 5)) {
    v->type = BD_J_BOOL;
    j->p += 5;
    return v;
  }
  if (j->e - j->p >= 4 && !memcmp(j->p, "null", 4)) {
    j->p += 4;
    return v;
  }
  {
    const char *e;
    v->type = BD_J_NUM;
    v->num = bd_strtod(j->p, &e);
    if (e == j->p) goto bad;
    j->p = e;
    return v;
  }
bad:
  bd_json_free(v);
  return NULL;
}
BdJson *bd_json_parse(const char *s, size_t n) {
  char *copy = bd_alloc(n + 1);            /* a NUL lets number parsing stop */
  memcpy(copy, s, n);
  JP j = {copy, copy + n, 0};
  BdJson *v = js_value(&j);
  js_ws(&j);
  if (v && j.p != j.e) {
    bd_json_free(v);
    v = NULL;
  }
  free(copy);
  return v;
}
void bd_json_free(BdJson *j) {
  while (j) {
    BdJson *n = j->next;
    bd_json_free(j->child);
    free(j->key);
    free(j->str);
    free(j);
    j = n;
  }
}
const BdJson *bd_json_get(const BdJson *j, const char *key) {
  if (!j || j->type != BD_J_OBJ) return NULL;
  for (const BdJson *c = j->child; c; c = c->next) if (!strcmp(c->key, key)) return c;
  return NULL;
}
double bd_json_num(const BdJson *j, const char *key, double def) {
  const BdJson *v = bd_json_get(j, key);
  return v && (v->type == BD_J_NUM || v->type == BD_J_BOOL) ? v->num : def;
}
const char *bd_json_str(const BdJson *j, const char *key, const char *def) {
  const BdJson *v = bd_json_get(j, key);
  return v && v->type == BD_J_STR ? v->str : def;
}
void bd_json_escape(BdBuf *b, const char *s, size_t n) {
  bd_buf_put(b, "\"", 1);
  for (size_t i = 0, from = 0; i <= n; i++) {
    unsigned char c = i < n ? (unsigned char)s[i] : 0;
    if (i < n && c >= 0x20 && c != '"' && c != '\\') continue;
    bd_buf_put(b, s + from, i - from);
    from = i + 1;
    if (i == n) break;
    if (c == '\n') bd_buf_str(b, "\\n");
    else if (c == '"' || c == '\\') {
      char t[2] = {'\\', (char)c};
      bd_buf_put(b, t, 2);
    }
    else bd_buf_fmt(b, "\\u%04x", c);
  }
  bd_buf_put(b, "\"", 1);
}
static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
void bd_base64_put(BdBuf *b, const uint8_t *d, size_t n) {
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < n ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
    char o[4] = {b64[v >> 18], b64[v >> 12 & 63], i + 1 < n ? b64[v >> 6 & 63] : '=', i + 2 < n ? b64[v & 63] : '='};
    bd_buf_put(b, o, 4);
  }
}
uint8_t *bd_base64_get(const char *s, size_t n, size_t *out) {
  static int8_t t[256];
  static int ready;
  if (!ready) {
    memset(t, -1, sizeof t);
    for (int i = 0; i < 64; i++) t[(uint8_t)b64[i]] = (int8_t)i;
    ready = 1;
  }
  uint8_t *o = bd_alloc(n / 4 * 3 + 4);
  size_t k = 0;
  uint32_t v = 0;
  int bits = 0;
  for (size_t i = 0; i < n; i++) {
    int d = t[(uint8_t)s[i]];
    if (d < 0) continue;
    v = v << 6 | (uint32_t)d;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      o[k++] = (uint8_t)(v >> bits);
    }
  }
  *out = k;
  return o;
}

/* ── units ── */
const char *const bd_unit_names[BD_U_COUNT] = {"mm", "pt", "in", "p", "Q"};
static const double unit_pt[BD_U_COUNT] = {72 / 25.4, 1, 72, 12, 72 / 101.6};
int bd_unit_parse(const char *s, int unit, double *pt) {
  double sum = 0;
  int any = 0, sign = 1;
  while (*s) {
    while (*s == ' ') s++;
    if (!*s) break;
    if (any && (*s == '+' || *s == '-')) {
      sign = *s++ == '-' ? -1 : 1;
    }
    const char *e;
    double v = bd_strtod(s, &e);
    if (e == s) return 0;
    s = e;
    while (*s == ' ') s++;
    double k = unit_pt[unit];
    if (s[0] == 'm' && s[1] == 'm') {
      k = unit_pt[BD_U_MM];
      s += 2;
    }
    else if (s[0] == 'c' && s[1] == 'm') {
      k = 720 / 25.4;
      s += 2;
    }
    else if (s[0] == 'p' && s[1] == 't') {
      k = 1;
      s += 2;
    }
    else if (s[0] == 'i' && s[1] == 'n') {
      k = 72;
      s += 2;
    }
    else if (s[0] == '"') {
      k = 72;
      s++;
    }
    else if (s[0] == 'Q' || s[0] == 'q' || s[0] == 'H') {
      k = unit_pt[BD_U_Q];
      s++;
    }
    else if (s[0] == 'p') {
      k = 12;
      s++;
      double r = bd_strtod(s, &e);
      if (e != s && *s != '+' && *s != '-') {
        v += (v < 0 ? -r : r) / 12;
        s = e;
      }
    }
    sum += sign * v * k;
    any = 1;
    sign = 1;
    while (*s == ' ') s++;
    if (*s && *s != '+' && *s != '-') return 0;
  }
  if (!any || !(fabs(sum) < 1e6)) return 0;
  *pt = sum;
  return 1;
}
void bd_unit_format(double pt, int unit, char *out, size_t cap) {
  if (fabs(pt) < 5e-4) pt = 0;
  if (unit == BD_U_PICA) {
    double a = fabs(pt);
    int p = (int)(a / 12 + 1e-6);
    double r = a - p * 12;
    if (r < 0) r = 0;
    BdBuf b = {0};
    bd_buf_num(&b, round(r * 1000) / 1000);
    snprintf(out, cap, "%s%dp%s", pt < 0 ? "-" : "", p, b.s);
    bd_buf_free(&b);
    return;
  }
  double k = unit == BD_U_IN ? 10000 : 1000;
  BdBuf b = {0};
  bd_buf_num(&b, round(pt / unit_pt[unit] * k) / k);
  snprintf(out, cap, "%s %s", b.s, bd_unit_names[unit]);
  bd_buf_free(&b);
}

/* ── files ── */
#ifdef _WIN32
static wchar_t *wide(const char *s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
  wchar_t *w = bd_alloc((size_t)(n > 0 ? n : 1) * sizeof *w);
  MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
  return w;
}
FILE *bd_fopen(const char *path, const char *mode) {
  wchar_t *p = wide(path), *m = wide(mode);
  FILE *f = _wfopen(p, m);
  free(p);
  free(m);
  return f;
}
static int replace_file(const char *from, const char *to) {
  wchar_t *a = wide(from), *b = wide(to);
  int ok = MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
  if (!ok) DeleteFileW(a);
  free(a);
  free(b);
  return ok;
}
#else
FILE *bd_fopen(const char *path, const char *mode) {
  return fopen(path, mode);
}
static int replace_file(const char *from, const char *to) {
  if (rename(from, to) == 0) return 1;
  remove(from);
  return 0;
}
#endif
uint8_t *bd_read_file(const char *path, size_t *n) {
  FILE *f = bd_fopen(path, "rb");
  *n = 0;
  if (!f) return NULL;
  uint8_t *d = NULL;
  size_t cap = 0, len = 0;
  long size;
  /* The size of a plain file is known: one block of just that size, not doublings and copies of up to twice it. */
  if (!fseek(f, 0, SEEK_END) && (size = ftell(f)) >= 0 && size < 0x7FFFFFF0L && !fseek(f, 0, SEEK_SET)) {
    if (!(d = malloc((size_t)size + 1))) {
      fclose(f);
      return NULL;
    }
    int c;
    cap = (size_t)size;
    len = fread(d, 1, cap, f);
    if (len < cap || (c = fgetc(f)) == EOF) goto done;
    ungetc(c, f);                                                        /* it grew meanwhile: read on */
  } else clearerr(f);
  for (;;) {
    if (cap - len < 65536) {
      cap = cap ? cap * 2 : 1 << 17;
      uint8_t *q = realloc(d, cap + 1);
      if (!q) {
        free(d);
        fclose(f);
        return NULL;
      }
      d = q;
    }
    size_t k = fread(d + len, 1, cap - len, f);
    if (!k) break;
    len += k;
  }
done:;
  int bad = ferror(f);
  fclose(f);
  if (bad) {
    free(d);
    return NULL;
  }
  d[len] = 0;
  *n = len;
  return d;
}
int bd_write_file(const char *path, const void *data, size_t n) {
  size_t l = strlen(path);
  char *tmp = bd_alloc(l + 8);
  snprintf(tmp, l + 8, "%s.tmp~", path);
  FILE *f = bd_fopen(tmp, "wb");
  int ok = f && fwrite(data, 1, n, f) == n;
  if (f && fclose(f) != 0) ok = 0;
  if (ok) ok = replace_file(tmp, path);
  else if (f) remove(tmp);
  free(tmp);
  return ok;
}
uint8_t *(*bd_resource_hook)(const char *, size_t *);
static char res_dir[6][1024];
static int nres;
void bd_add_resource_dir(const char *dir) {
  if (nres < 6 && dir && *dir) bd_copy(res_dir[nres++], sizeof res_dir[0], dir);
}
uint8_t *bd_read_resource(const char *path, size_t *n) {
  char t[1200];
  for (int i = 0; i < nres; i++) {
    if (snprintf(t, sizeof t, "%s/%s", res_dir[i], path) >= (int)sizeof t) continue;
    uint8_t *d = bd_read_file(t, n);
    if (d) return d;
  }
  if (bd_resource_hook) {
    uint8_t *d = bd_resource_hook(path, n);
    if (d) return d;
  }
  return bd_read_file(path, n);
}
/* Fonts are only read, and only the pages with the glyphs in use are needed: mapped, they are the system's cache. */
#ifdef BD_MAP
static uint8_t *map_file(const char *path, size_t *n) {
  struct stat st;
  void *p = MAP_FAILED;
  int h = open(path, O_RDONLY | O_CLOEXEC);
  if (h < 0) return NULL;
  if (!fstat(h, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && (unsigned long long)st.st_size < 0x7FFFFFF0ull)
    p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, h, 0);
  close(h);
  if (p == MAP_FAILED) return NULL;
  *n = (size_t)st.st_size;
  return p;
}
#endif
uint8_t *bd_map_resource(const char *path, size_t *n, int *mapped) {
  *mapped = 0;
  *n = 0;
#ifdef BD_MAP
  char t[1200];
  for (int i = 0; i < nres; i++) {
    if (snprintf(t, sizeof t, "%s/%s", res_dir[i], path) >= (int)sizeof t) continue;
    uint8_t *d = map_file(t, n);
    if (d) {
      *mapped = 1;
      return d;
    }
  }
#endif
  return bd_read_resource(path, n);
}
void bd_unmap_resource(uint8_t *p, size_t n, int mapped) {
#ifdef BD_MAP
  if (mapped) {
    if (p) munmap(p, n);
    return;
  }
#endif
  (void)n;
  (void)mapped;
  free(p);
}

/* ── matrices and outlines ── */
BdMat bd_mat_mul(BdMat m, BdMat n) {
  return (BdMat) {
    m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b, m.a * n.c + m.c * n.d, m.b * n.c + m.d * n.d,
        m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f
  };
}
BdMat bd_mat_inv(BdMat m) {
  double d = m.a * m.d - m.b * m.c;
  if (fabs(d) < 1e-14) return BD_IDENT;
  return (BdMat) {
    m.d / d, -m.b / d, -m.c / d, m.a / d, (m.c * m.f - m.d * m.e) / d, (m.b * m.e - m.a * m.f) / d
  };
}
BdPt bd_mat_pt(BdMat m, double x, double y) {
  return (BdPt) {
    m.a * x + m.c * y + m.e, m.b * x + m.d * y + m.f
  };
}

void bd_path_reset(BdPath *p) {
  p->n = p->ns = 0;
}
void bd_path_free(BdPath *p) {
  free(p->p);
  free(p->start);
  free(p->closed);
  memset(p, 0, sizeof *p);
}
void bd_path_move(BdPath *p, double x, double y) {
  BD_NEED(p->start, p->cs, p->ns + 1);
  BD_NEED(p->closed, p->cc, p->ns + 1);
  p->start[p->ns] = p->n;
  p->closed[p->ns++] = 0;
  BD_NEED(p->p, p->cap, p->n + 1);
  p->p[p->n++] = (BdPt) {
    x, y
  };
}
void bd_path_line(BdPath *p, double x, double y) {
  if (!p->ns) {
    bd_path_move(p, x, y);
    return;
  }
  BD_NEED(p->p, p->cap, p->n + 1);
  p->p[p->n++] = (BdPt) {
    x, y
  };
}
void bd_path_cubic(BdPath *p, BdPt b, BdPt c, BdPt d, double tol) {
  if (!p->n) bd_path_move(p, b.x, b.y);
  BdPt a = p->p[p->n - 1];
  double ux = a.x - 2 * b.x + c.x, uy = a.y - 2 * b.y + c.y, vx = b.x - 2 * c.x + d.x, vy = b.y - 2 * c.y + d.y;
  double dev = sqrt(BD_MAX(ux * ux + uy * uy, vx * vx + vy * vy));
  int n = (int)ceil(sqrt(dev * 0.75 / BD_MAX(tol, 1e-6)));
  n = BD_CLAMP(n, 1, 200);
  for (int i = 1; i <= n; i++) {
    double t = (double)i / n, s = 1 - t, k0 = s * s * s, k1 = 3 * s * s * t, k2 = 3 * s * t * t, k3 = t * t * t;
    bd_path_line(p, k0 * a.x + k1 * b.x + k2 * c.x + k3 * d.x, k0 * a.y + k1 * b.y + k2 * c.y + k3 * d.y);
  }
}
void bd_path_close(BdPath *p) {
  if (p->ns) p->closed[p->ns - 1] = 1;
}
void bd_path_transform(BdPath *p, BdMat m) {
  for (int i = 0; i < p->n; i++) p->p[i] = bd_mat_pt(m, p->p[i].x, p->p[i].y);
}

/* ════════ document model and file format ════════ */

#define OFF(T, f) (int)offsetof(T, f), (int)sizeof(((T *)0)->f)
/* The position in a table is the bit in `mask`; append only. */
const BdField bd_cattr_fields[] = {
  {"family", BD_F_STR, OFF(BdCAttr, family), 0, 0}, {"bold", BD_F_INT, OFF(BdCAttr, bold), 0, 0},
  {"italic", BD_F_INT, OFF(BdCAttr, italic), 0, 0}, {"size", BD_F_FLOAT, OFF(BdCAttr, size), 0, 2},
  {"leading", BD_F_FLOAT, OFF(BdCAttr, leading), 0, 2}, {"tracking", BD_F_FLOAT, OFF(BdCAttr, tracking), 0, 0},
  {"shift", BD_F_FLOAT, OFF(BdCAttr, shift), 0, 2}, {"color", BD_F_SWATCH, OFF(BdCAttr, color), 0, 0},
  {"tint", BD_F_FLOAT, OFF(BdCAttr, tint), 0, 0}, {"underline", BD_F_INT, OFF(BdCAttr, underline), 0, 0},
  {"strike", BD_F_INT, OFF(BdCAttr, strike), 0, 0}, {"caps", BD_F_INT, OFF(BdCAttr, caps), 0, 0},
  {"ruby", BD_F_STR, OFF(BdCAttr, ruby), 0, 0}, {"liga", BD_F_INT, OFF(BdCAttr, liga), 0, 0}, {0}
};
const BdField bd_pattr_fields[] = {
  {"align", BD_F_INT, OFF(BdPAttr, align), 0, 0}, {"left", BD_F_FLOAT, OFF(BdPAttr, left), 0, 1},
  {"right", BD_F_FLOAT, OFF(BdPAttr, right), 0, 1}, {"first", BD_F_FLOAT, OFF(BdPAttr, first), 0, 1},
  {"before", BD_F_FLOAT, OFF(BdPAttr, before), 0, 1}, {"after", BD_F_FLOAT, OFF(BdPAttr, after), 0, 1},
  {"hyphen", BD_F_INT, OFF(BdPAttr, hyphen), 0, 0}, {"dropcap", BD_F_INT, OFF(BdPAttr, dropcap), 0, 0},
  {"list", BD_F_INT, OFF(BdPAttr, list), 0, 0}, {"grid", BD_F_INT, OFF(BdPAttr, grid), 0, 0},
  {"greedy", BD_F_INT, OFF(BdPAttr, greedy), 0, 0}, {"rule", BD_F_INT, OFF(BdPAttr, rule), 0, 0},
  {"rule_w", BD_F_FLOAT, OFF(BdPAttr, rule_w), 0, 2}, {"rule_color", BD_F_SWATCH, OFF(BdPAttr, rule_color), 0, 0},
  {"tab", BD_F_FLOAT, OFF(BdPAttr, tab), 0, 1}, {0}
};
#define IT(n, t, d, u) {#n, t, OFF(BdItem, n), d, u}
const BdField bd_item_fields[] = {
  IT(id, BD_F_INT, 0, 0), IT(page, BD_F_INT, 0, 0), IT(layer, BD_F_INT, 0, 0), IT(group, BD_F_INT, 0, 0),
  IT(shape, BD_F_INT, 0, 0), IT(content, BD_F_INT, 0, 0), IT(x, BD_F_DOUBLE, 0, 1), IT(y, BD_F_DOUBLE, 0, 1),
  IT(w, BD_F_DOUBLE, 0, 1), IT(h, BD_F_DOUBLE, 0, 1), IT(rot, BD_F_DOUBLE, 0, 0), IT(fill, BD_F_SWATCH, 0, 0),
  IT(fill_tint, BD_F_FLOAT, 1, 0), IT(fill_angle, BD_F_FLOAT, 0, 0), IT(stroke, BD_F_SWATCH, 0, 0),
  IT(stroke_tint, BD_F_FLOAT, 1, 0), IT(stroke_w, BD_F_FLOAT, 1, 2), IT(dash, BD_F_INT, 0, 0),
  IT(opacity, BD_F_FLOAT, 1, 0), IT(corner, BD_F_INT, 0, 0), IT(radius, BD_F_FLOAT, 12, 1),
  IT(shadow, BD_F_INT, 0, 0), IT(sh_x, BD_F_FLOAT, 4, 1), IT(sh_y, BD_F_FLOAT, 4, 1),
  IT(sh_blur, BD_F_FLOAT, 6, 1), IT(sh_opacity, BD_F_FLOAT, 0.5, 0), IT(sh_color, BD_F_SWATCH, 2, 0),
  IT(sides, BD_F_INT, 6, 0), IT(star, BD_F_FLOAT, 0, 0), IT(closed, BD_F_INT, 0, 0), IT(story, BD_F_INT, 0, 0),
  IT(next, BD_F_INT, 0, 0), IT(prev, BD_F_INT, 0, 0), IT(cols, BD_F_INT, 1, 0), IT(gutter, BD_F_FLOAT, 12, 1),
  IT(in_t, BD_F_FLOAT, 0, 1), IT(in_l, BD_F_FLOAT, 0, 1), IT(in_b, BD_F_FLOAT, 0, 1), IT(in_r, BD_F_FLOAT, 0, 1),
  IT(valign, BD_F_INT, 0, 0), IT(image, BD_F_INT, 0, 0), IT(img_x, BD_F_DOUBLE, 0, 1), IT(img_y, BD_F_DOUBLE, 0, 1),
  IT(img_s, BD_F_DOUBLE, 1, 0), IT(wrap, BD_F_INT, 0, 0), IT(wrap_off, BD_F_FLOAT, 0, 1),
  IT(locked, BD_F_INT, 0, 0), IT(hidden, BD_F_INT, 0, 0), IT(name, BD_F_STR, 0, 0),
  IT(table, BD_F_INT, 0, 0), IT(row, BD_F_INT, 0, 0), IT(col, BD_F_INT, 0, 0), IT(rspan, BD_F_INT, 1, 0), IT(cspan, BD_F_INT, 1, 0),
  IT(bt, BD_F_FLOAT, -1, 2), IT(bl, BD_F_FLOAT, -1, 2), IT(bb, BD_F_FLOAT, -1, 2), IT(br, BD_F_FLOAT, -1, 2),
  IT(nrow, BD_F_INT, 0, 0), IT(ncol, BD_F_INT, 0, 0), IT(head, BD_F_INT, 0, 0), IT(hline, BD_F_SWATCH, BD_SW_BLACK, 0), IT(vline, BD_F_SWATCH, BD_SW_BLACK, 0),
  IT(hline_w, BD_F_FLOAT, 0.5, 2), IT(vline_w, BD_F_FLOAT, 0.5, 2), IT(headfill, BD_F_SWATCH, 0, 0), IT(alt, BD_F_SWATCH, 0, 0),
  IT(headtint, BD_F_FLOAT, 1, 0), IT(alttint, BD_F_FLOAT, 1, 0), {0}
};
#undef IT

const BdField *bd_field_find(const BdField *t, const char *name, int *index) {
  for (int i = 0; t[i].name; i++) if (!strcmp(t[i].name, name)) {
      if (index) *index = i;
      return &t[i];
    }
  return NULL;
}
double bd_field_num(const BdField *f, const void *o) {
  const char *p = (const char *)o + f->off;
  if (f->type == BD_F_FLOAT) return *(const float *)p;
  if (f->type == BD_F_DOUBLE) return *(const double *)p;
  if (f->type == BD_F_STR) return 0;
  return *(const int *)p;
}
int bd_field_set(const BdField *f, void *o, double v, const char *s) {
  char *p = (char *)o + f->off;
  if (f->type == BD_F_STR) {
    char t[128];
    bd_copy(t, sizeof t, s ? s : "");
    char u[128];
    memset(u, 0, sizeof u);
    bd_copy(u, (size_t)f->size, t);
    if (!memcmp(p, u, (size_t)f->size)) return 0;
    memcpy(p, u, (size_t)f->size);
    return 1;
  }
  if (!(fabs(v) < 1e9)) return 0;
  if (f->type == BD_F_FLOAT) {
    float n = (float)v;
    if (*(float *)p == n) return 0;
    *(float *)p = n;
    return 1;
  }
  if (f->type == BD_F_DOUBLE) {
    if (*(double *)p == v) return 0;
    *(double *)p = v;
    return 1;
  }
  {
    int n = (int)lround(v);
    if (*(int *)p == n) return 0;
    *(int *)p = n;
  }
  return 1;
}

/* ── lookups ── */
#define FIND(arr, n, ident) do { for (int i_ = 0; i_ < (n); i_++) if ((arr)[i_].id == (ident)) return &(arr)[i_]; return NULL; } while (0)
BdItem *bd_item(const BdDoc *d, int id) {
  if (!id) return NULL;
  FIND(d->item, d->nitem, id);
}
int bd_item_index(const BdDoc *d, int id) {
  for (int i = 0; i < d->nitem; i++) if (d->item[i].id == id) return i;
  return -1;
}
BdStory *bd_story(const BdDoc *d, int id) {
  if (!id) return NULL;
  FIND(d->story, d->nstory, id);
}
BdSwatch *bd_swatch(const BdDoc *d, int id) {
  if (!id) return NULL;
  FIND(d->swatch, d->nswatch, id);
}
BdPStyle *bd_pstyle(const BdDoc *d, int id) {
  if (!id) return NULL;
  FIND(d->pstyle, d->npstyle, id);
}
BdCStyle *bd_cstyle(const BdDoc *d, int id) {
  if (!id) return NULL;
  FIND(d->cstyle, d->ncstyle, id);
}
BdLayer *bd_layer(const BdDoc *d, int id) {
  FIND(d->layer, d->nlayer, id);
}
BdParent *bd_parent(const BdDoc *d, int id) {
  if (!id) return NULL;
  FIND(d->parent, d->nparent, id);
}
BdImage *bd_image(const BdDoc *d, int id) {
  if (!id) return NULL;
  FIND(d->image, d->nimage, id);
}
int bd_page_index(const BdDoc *d, int page) {
  for (int i = 0; i < d->npage; i++) if (d->page[i].id == page) return i;
  return -1;
}
BdParent *bd_parent_of_page(const BdDoc *d, int page, int *side) {
  for (int i = 0; i < d->nparent; i++)
    for (int k = 0; k < d->parent[i].npage; k++)
      if (d->parent[i].page[k] == page) {
        if (side) *side = k;
        return &d->parent[i];
      }
  return NULL;
}

/* ── attributes ── */
static void apply(const BdField *t, void *dst, const void *src, uint32_t mask) {
  for (int i = 0; t[i].name; i++)
    if (mask >> i & 1) memcpy((char *)dst + t[i].off, (const char *)src + t[i].off, (size_t)t[i].size);
}
void bd_pattr_resolve(const BdDoc *d, int pa, BdPAttr *out) {
  memset(out, 0, sizeof *out);
  out->hyphen = 1;
  out->tab = 36;
  out->rule_w = 1;
  out->rule_color = BD_SW_BLACK;
  const BdPAttr *p = pa >= 0 && pa < d->npa ? &d->pa[pa] : NULL;
  if (!p) return;
  out->style = p->style;
  const BdPStyle *chain[16];
  int n = 0;
  for (BdPStyle *s = bd_pstyle(d, p->style); s && n < 16; s = bd_pstyle(d, s->based)) chain[n++] = s;
  while (n--) apply(bd_pattr_fields, out, &chain[n]->pa, chain[n]->pa.mask);
  apply(bd_pattr_fields, out, p, p->mask);
}
void bd_cattr_resolve(const BdDoc *d, int ca, int pa, BdCAttr *out) {
  memset(out, 0, sizeof *out);
  bd_copy(out->family, sizeof out->family, "Source Serif 4");
  out->size = 10;
  out->color = BD_SW_BLACK;
  out->tint = 1;
  out->liga = 1;
  const BdPAttr *p = pa >= 0 && pa < d->npa ? &d->pa[pa] : NULL;
  const BdPStyle *chain[16];
  int n = 0;
  if (p) for (BdPStyle *s = bd_pstyle(d, p->style); s && n < 16; s = bd_pstyle(d, s->based)) chain[n++] = s;
  while (n--) apply(bd_cattr_fields, out, &chain[n]->ca, chain[n]->ca.mask);
  const BdCAttr *c = ca >= 0 && ca < d->nca ? &d->ca[ca] : NULL;
  if (!c) return;
  BdCStyle *cs = bd_cstyle(d, c->style);
  if (cs) apply(bd_cattr_fields, out, &cs->ca, cs->ca.mask);
  out->style = c->style;
  apply(bd_cattr_fields, out, c, c->mask);
}
/* Unmasked fields are cleared so that equal attributes are equal bytes. */
static void canon(const BdField *t, void *o, uint32_t mask) {
  for (int i = 0; t[i].name; i++) if (!(mask >> i & 1)) memset((char *)o + t[i].off, 0, (size_t)t[i].size);
}
int bd_ca_intern(BdDoc *d, const BdCAttr *a) {
  BdCAttr k;
  memset(&k, 0, sizeof k);
  k.mask = a->mask;
  k.style = a->style;
  apply(bd_cattr_fields, &k, a, a->mask);
  for (int i = 0; i < d->nca; i++) if (!memcmp(&d->ca[i], &k, sizeof k)) return i;
  BD_NEED(d->ca, d->cca, d->nca + 1);
  d->ca[d->nca] = k;
  return d->nca++;
}
int bd_pa_intern(BdDoc *d, const BdPAttr *a) {
  BdPAttr k;
  memset(&k, 0, sizeof k);
  k.mask = a->mask;
  k.style = a->style;
  apply(bd_pattr_fields, &k, a, a->mask);
  for (int i = 0; i < d->npa; i++) if (!memcmp(&d->pa[i], &k, sizeof k)) return i;
  BD_NEED(d->pa, d->cpa, d->npa + 1);
  d->pa[d->npa] = k;
  return d->npa++;
}

/* ── stories ── */
void bd_story_insert(BdStory *s, int at, const BdChar *c, int n) {
  if (n <= 0) return;
  at = BD_CLAMP(at, 0, s->n);
  BD_NEED(s->c, s->cap, s->n + n);
  memmove(s->c + at + n, s->c + at, (size_t)(s->n - at) * sizeof *c);
  memcpy(s->c + at, c, (size_t)n * sizeof *c);
  s->n += n;
  s->rev++;
}
void bd_story_delete(BdStory *s, int at, int n) {
  if (at < 0) {
    n += at;
    at = 0;
  }
  n = BD_MIN(n, s->n - 1 - at);            /* the last newline stays */
  if (n <= 0) return;
  memmove(s->c + at, s->c + at + n, (size_t)(s->n - at - n) * sizeof *s->c);
  s->n -= n;
  s->rev++;
}
void bd_story_insert_utf8(BdStory *s, int at, const char *u, int ca, int pa, int *count) {
  BdChar *v = NULL;
  int n = 0, cap = 0, cp;
  while ((cp = bd_utf8_decode(&u))) {
    if (cp == '\r') {
      if (*u == '\n') continue;
      cp = '\n';
    }
    if ((cp < 32 && cp != '\n' && cp != '\t') || cp == 0xFEFF) continue;
    BD_NEED(v, cap, n + 1);
    v[n++] = (BdChar) {
      (uint32_t)cp, ca, pa
    };
  }
  bd_story_insert(s, at, v, n);
  if (count) *count = n;
  free(v);
}
char *bd_story_utf8(const BdStory *s, int a, int b) {
  BdBuf o = {0};
  char t[4];
  for (int i = BD_MAX(a, 0); i < b && i < s->n; i++) bd_buf_put(&o, t, (size_t)bd_utf8_encode(s->c[i].cp, t));
  if (!o.s) return bd_strdup("");
  return o.s;
}
int bd_para_start(const BdStory *s, int at) {
  while (at > 0 && s->c[at - 1].cp != '\n') at--;
  return at;
}
int bd_para_end(const BdStory *s, int at) {
  while (at < s->n - 1 && s->c[at].cp != '\n') at++;
  return at;
}
BdStory *bd_story_add(BdDoc *d) {
  BD_NEED(d->story, d->cstory, d->nstory + 1);
  BdStory *s = &d->story[d->nstory++];
  memset(s, 0, sizeof *s);
  s->id = d->next_id++;
  BdCAttr ca;
  memset(&ca, 0, sizeof ca);
  BdPAttr pa;
  memset(&pa, 0, sizeof pa);
  pa.style = d->npstyle ? d->pstyle[0].id : 0;
  BdChar nl = {'\n', bd_ca_intern(d, &ca), bd_pa_intern(d, &pa)};
  bd_story_insert(s, 0, &nl, 1);
  return s;
}
int bd_story_head(const BdDoc *d, int story) {
  for (int i = 0; i < d->nitem; i++)
    if (d->item[i].content == BD_C_TEXT && d->item[i].story == story && !d->item[i].prev) return d->item[i].id;
  return 0;
}

/* ── swatches ── */
static float clamp01(double v) {
  return (float)BD_CLAMP(v, 0.0, 1.0);
}
BdSwatch *bd_swatch_add(BdDoc *d, const char *name, int mode, const float *c) {
  BD_NEED(d->swatch, d->cswatch, d->nswatch + 1);
  BdSwatch *s = &d->swatch[d->nswatch++];
  memset(s, 0, sizeof *s);
  s->id = d->next_id++;
  s->mode = mode;
  if (c) for (int i = 0; i < (mode == BD_SW_CMYK ? 4 : 3); i++) s->c[i] = clamp01(c[i]);
  if (name && *name) bd_copy(s->name, sizeof s->name, name);
  else if (mode == BD_SW_CMYK) snprintf(s->name, sizeof s->name, "C=%d M=%d Y=%d K=%d", (int)lroundf(s->c[0] * 100), (int)lroundf(s->c[1] * 100), (int)lroundf(s->c[2] * 100), (int)lroundf(s->c[3] * 100));
  else snprintf(s->name, sizeof s->name, "R=%d G=%d B=%d", (int)lroundf(s->c[0] * 255), (int)lroundf(s->c[1] * 255), (int)lroundf(s->c[2] * 255));
  return s;
}
int bd_swatch_for(BdDoc *d, int mode, const float *c) {
  for (int i = 0; i < d->nswatch; i++) {
    BdSwatch *s = &d->swatch[i];
    if (s->mode != mode || s->id == BD_SW_PAPER) continue;
    int k = 0, n = mode == BD_SW_CMYK ? 4 : 3;
    while (k < n && fabsf(s->c[k] - c[k]) < 0.002f) k++;
    if (k == n) return s->id;
  }
  return bd_swatch_add(d, NULL, mode, c)->id;
}
/* Without a profile: interpolates between the colours of the sixteen solid overprints of offset printing. */
static void generic_rgb(const float c[4], float rgb[3]) {
  static const uint8_t p[16][3] = {
    {255, 255, 255}, {0, 160, 224}, {228, 0, 127}, {34, 40, 126}, {255, 240, 0}, {0, 150, 70}, {228, 8, 22}, {52, 46, 42},
    {35, 31, 32}, {0, 20, 32}, {34, 0, 14}, {8, 2, 18}, {33, 28, 0}, {0, 20, 8}, {32, 0, 2}, {0, 0, 0}
  };
  double r[3] = {0, 0, 0};
  for (int i = 0; i < 16; i++) {
    double w = 1;
    for (int k = 0; k < 4; k++) w *= i >> k & 1 ? c[k] : 1 - c[k];
    for (int k = 0; k < 3; k++) r[k] += w * p[i][k];
  }
  for (int k = 0; k < 3; k++) rgb[k] = (float)(r[k] / 255);
}
void bd_swatch_rgb(const BdDoc *d, int id, double tint, float rgb[3]) {
  BdSwatch *s = bd_swatch(d, id);
  rgb[0] = rgb[1] = rgb[2] = 0;
  if (!s) return;
  if (s->mode == BD_SW_CMYK) {
    float c[4];
    int inks = d->icc != NULL;                                           /* with a profile the inks get lighter, as in print */
    for (int i = 0; i < 4; i++) c[i] = (float)(s->c[i] * (inks ? tint : 1));
    bd_cmyk_rgb(c, rgb);
    if (inks) return;
  }
  else if (s->mode == BD_SW_RGB) memcpy(rgb, s->c, 3 * sizeof(float));
  else if (s->nstop) {
    if (s->stop[0].cmyk) bd_cmyk_rgb(s->stop[0].c, rgb);
    else memcpy(rgb, s->stop[0].c, 3 * sizeof(float));
  }
  for (int i = 0; i < 3; i++) rgb[i] = clamp01(1 - (1 - rgb[i]) * tint);
}
BdPStyle *bd_pstyle_add(BdDoc *d, const char *name, int based) {
  BD_NEED(d->pstyle, d->cpstyle, d->npstyle + 1);
  BdPStyle *s = &d->pstyle[d->npstyle++];
  memset(s, 0, sizeof *s);
  s->id = d->next_id++;
  s->based = based;
  bd_copy(s->name, sizeof s->name, name);
  return s;
}

/* ── pages ── */
static BdParent *parent_add(BdDoc *d, const char *name) {
  BD_NEED(d->parent, d->cparent, d->nparent + 1);
  BdParent *p = &d->parent[d->nparent++];
  memset(p, 0, sizeof *p);
  p->id = d->next_id++;
  p->npage = d->facing ? 2 : 1;
  p->page[0] = d->next_id++;
  p->page[1] = d->next_id++;
  bd_copy(p->name, sizeof p->name, name);
  return p;
}
void bd_page_insert(BdDoc *d, int at, int parent) {
  BD_NEED(d->page, d->cpage, d->npage + 1);
  at = BD_CLAMP(at, 0, d->npage);
  memmove(d->page + at + 1, d->page + at, (size_t)(d->npage - at) * sizeof *d->page);
  d->page[at] = (BdPage) {
    d->next_id++, parent
  };
  d->npage++;
}
void bd_page_remove(BdDoc *d, int at) {
  if (at < 0 || at >= d->npage || d->npage < 2) return;
  int id = d->page[at].id;
  for (int i = d->nitem - 1; i >= 0; i--) if (d->item[i].page == id) bd_item_remove(d, d->item[i].id);
  for (int i = d->nguide - 1; i >= 0; i--)
    if (d->guide[i].page == id) d->guide[i] = d->guide[--d->nguide];
  memmove(d->page + at, d->page + at + 1, (size_t)(d->npage - at - 1) * sizeof *d->page);
  d->npage--;
}
/* Odd pages sit right in books bound left, left in books bound right. */
int bd_page_side(const BdDoc *d, int index) {
  if (!d->facing) return 1;
  int odd = (d->first_page + index) & 1;
  return d->rtl ? !odd : odd;
}
void bd_page_margins(const BdDoc *d, int page, BdRect *r) {
  int side = 1, idx = bd_page_index(d, page);
  if (idx >= 0) side = bd_page_side(d, idx);
  else {
    BdParent *p = bd_parent_of_page(d, page, &side);
    if (p && p->npage == 1) side = 1;
  }
  double l = d->facing && side == 0 ? d->m_out : d->m_in, rr = d->facing && side == 0 ? d->m_in : d->m_out;
  *r = (BdRect) {
    l, d->m_t, BD_MAX(d->w - l - rr, 1), BD_MAX(d->h - d->m_t - d->m_b, 1)
  };
}
int bd_group_root(const BdDoc *d, int g) {
  for (int guard = 0; g && guard < 64; guard++) {
    int up = 0;
    for (int i = 0; i < d->ngroup; i++) if (d->group[i].id == g) up = d->group[i].parent;
    if (!up) return g;
    g = up;
  }
  return g;
}

/* ── items ── */
static void item_defaults(BdItem *it) {
  memset(it, 0, sizeof *it);
  for (int i = 0; bd_item_fields[i].name; i++) if (bd_item_fields[i].type != BD_F_STR) bd_field_set(&bd_item_fields[i], it, bd_item_fields[i].def, NULL);
}
BdItem *bd_item_add(BdDoc *d, int page, int layer, int shape, double x, double y, double w, double h) {
  BD_NEED(d->item, d->citem, d->nitem + 1);
  BdItem *it = &d->item[d->nitem++];
  item_defaults(it);
  it->id = d->next_id++;
  it->page = page;
  it->shape = shape;
  it->layer = layer ? layer : d->layer[d->nlayer - 1].id;
  it->x = x;
  it->y = y;
  it->w = w;
  it->h = h;
  it->closed = shape != BD_LINE;
  return it;
}
void bd_item_unthread(BdDoc *d, BdItem *it) {
  BdItem *p = bd_item(d, it->prev), *n = bd_item(d, it->next);
  if (p) p->next = it->next;
  if (n) n->prev = it->prev;
  it->next = it->prev = 0;
}
void bd_item_remove(BdDoc *d, int id) {
  int i = bd_item_index(d, id);
  if (i < 0) return;
  if (d->item[i].content == BD_C_TABLE) {
    for (int k = d->nitem - 1; k >= 0; k--) if (d->item[k].table == id) bd_item_remove(d, d->item[k].id);
    i = bd_item_index(d, id);
  }
  BdItem *it = &d->item[i];
  int story = it->content == BD_C_TEXT ? it->story : 0;
  bd_item_unthread(d, it);
  free(it->pt);
  free(it->tw);
  memmove(d->item + i, d->item + i + 1, (size_t)(d->nitem - i - 1) * sizeof *it);
  memset(&d->item[--d->nitem], 0, sizeof *it);
  if (story && !bd_story_head(d, story))
    for (int k = 0; k < d->nstory; k++) if (d->story[k].id == story) {
        free(d->story[k].c);
        memmove(d->story + k, d->story + k + 1, (size_t)(d->nstory - k - 1) * sizeof *d->story);
        memset(&d->story[--d->nstory], 0, sizeof *d->story);
        break;
      }
}
void bd_item_matrix(const BdItem *it, BdMat *m) {
  if (it->rot == 0) {
    *m = (BdMat) {
      1, 0, 0, 1, it->x, it->y
    };
    return;
  }
  double a = it->rot * BD_PI / 180, c = cos(a), s = sin(a), hx = it->w / 2, hy = it->h / 2;
  *m = (BdMat) {
    c, s, -s, c, it->x + hx - c * hx + s * hy, it->y + hy - s * hx - c * hy
  };
}
void bd_item_bounds(const BdItem *it, BdRect *r) {
  BdMat m;
  bd_item_matrix(it, &m);
  double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
  for (int i = 0; i < 4; i++) {
    BdPt p = bd_mat_pt(m, i & 1 ? it->w : 0, i & 2 ? it->h : 0);
    x0 = BD_MIN(x0, p.x);
    x1 = BD_MAX(x1, p.x);
    y0 = BD_MIN(y0, p.y);
    y1 = BD_MAX(y1, p.y);
  }
  *r = (BdRect) {
    x0, y0, x1 - x0, y1 - y0
  };
}
void bd_item_outline(const BdItem *it, BdPath *p, double tol) {
  double w = it->w, h = it->h, K = 0.5522847498;
  bd_path_reset(p);
  switch (it->shape) {
  case BD_LINE:
    bd_path_move(p, it->closed ? w : 0, 0);
    bd_path_line(p, it->closed ? 0 : w, h);
    return;  /* closed: runs up */
  case BD_ELLIPSE: {
    double a = w / 2, b = h / 2;
    bd_path_move(p, w, b);
    bd_path_cubic(p, (BdPt) {
      w, b + b * K
    }, (BdPt) {
      a + a * K, h
    }, (BdPt) {
      a, h
    }, tol);
    bd_path_cubic(p, (BdPt) {
      a - a * K, h
    }, (BdPt) {
      0, b + b * K
    }, (BdPt) {
      0, b
    }, tol);
    bd_path_cubic(p, (BdPt) {
      0, b - b * K
    }, (BdPt) {
      a - a * K, 0
    }, (BdPt) {
      a, 0
    }, tol);
    bd_path_cubic(p, (BdPt) {
      a + a * K, 0
    }, (BdPt) {
      w, b - b * K
    }, (BdPt) {
      w, b
    }, tol);
    bd_path_close(p);
    return;
  }
  case BD_POLYGON: {
    int n = BD_CLAMP(it->sides, 3, 100), star = it->star > 0.001f, k = star ? 2 * n : n;
    for (int i = 0; i < k; i++) {
      double a = -BD_PI / 2 + 2 * BD_PI * i / k, r = star && (i & 1) ? 1 - BD_CLAMP(it->star, 0, 0.99) : 1;
      double x = w / 2 * (1 + r * cos(a)), y = h / 2 * (1 + r * sin(a));
      if (i) bd_path_line(p, x, y);
      else bd_path_move(p, x, y);
    }
    bd_path_close(p);
    return;
  }
  case BD_PATH:
    for (int i = 0; i < it->npt; i++) {
      if (!i) bd_path_move(p, it->pt[0].p.x, it->pt[0].p.y);
      else bd_path_cubic(p, it->pt[i - 1].out, it->pt[i].in, it->pt[i].p, tol);
    }
    if (it->closed && it->npt > 1) {
      bd_path_cubic(p, it->pt[it->npt - 1].out, it->pt[0].in, it->pt[0].p, tol);
      bd_path_close(p);
    }
    return;
  }
  double r = it->corner ? BD_MIN(BD_MAX(it->radius, 0), BD_MIN(w, h) / 2) : 0;
  if (r <= 0) {
    bd_path_move(p, 0, 0);
    bd_path_line(p, w, 0);
    bd_path_line(p, w, h);
    bd_path_line(p, 0, h);
  } else {
    const double cx[4] = {w, w, 0, 0}, cy[4] = {0, h, h, 0};         /* corners clockwise from top right */
    const double ix[4] = {-1, 0, 1, 0}, iy[4] = {0, -1, 0, 1};      /* where the edge comes from */
    for (int i = 0; i < 4; i++) {
      int o = (i + 1) & 3;                                         /* leaving direction = next's incoming, reversed */
      BdPt a = {cx[i] + ix[i] * r, cy[i] + iy[i] * r}, b = {cx[i] - ix[o] * r, cy[i] - iy[o] * r};
      if (i) bd_path_line(p, a.x, a.y);
      else bd_path_move(p, a.x, a.y);
      if (it->corner == BD_CORNER_ROUND) bd_path_cubic(p, (BdPt) {
        a.x + (cx[i] - a.x) * K, a.y + (cy[i] - a.y) * K
      }, (BdPt) {
        b.x + (cx[i] - b.x) * K, b.y + (cy[i] - b.y) * K
      }, b, tol);
      else if (it->corner == BD_CORNER_INSET) {
        BdPt q = {a.x + b.x - cx[i], a.y + b.y - cy[i]};
        bd_path_cubic(p, (BdPt) {
          a.x + (q.x - a.x) * K, a.y + (q.y - a.y) * K
        }, (BdPt) {
          b.x + (q.x - b.x) * K, b.y + (q.y - b.y) * K
        }, b, tol);
      } else bd_path_line(p, b.x, b.y);
    }
  }
  bd_path_close(p);
}
void bd_item_fit_path(BdItem *it) {
  if (it->shape != BD_PATH || !it->npt) return;
  BdPath p = {0};
  bd_item_outline(it, &p, 0.05);
  double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
  for (int i = 0; i < p.n; i++) {
    x0 = BD_MIN(x0, p.p[i].x);
    x1 = BD_MAX(x1, p.p[i].x);
    y0 = BD_MIN(y0, p.p[i].y);
    y1 = BD_MAX(y1, p.p[i].y);
  }
  bd_path_free(&p);
  BdMat m;
  bd_item_matrix(it, &m);
  BdPt c = bd_mat_pt(m, (x0 + x1) / 2, (y0 + y1) / 2);
  for (int i = 0; i < it->npt; i++) {
    BdAnchor *a = &it->pt[i];
    a->p.x -= x0;
    a->p.y -= y0;
    a->in.x -= x0;
    a->in.y -= y0;
    a->out.x -= x0;
    a->out.y -= y0;
  }
  it->w = x1 - x0;
  it->h = y1 - y0;
  it->x = c.x - it->w / 2;
  it->y = c.y - it->h / 2;
}
void bd_item_resize(BdItem *it, double x, double y, double w, double h) {
  if (it->shape == BD_PATH) {
    double sx = it->w > 1e-6 ? w / it->w : 1, sy = it->h > 1e-6 ? h / it->h : 1;
    for (int i = 0; i < it->npt; i++) {
      BdAnchor *a = &it->pt[i];
      a->p.x *= sx;
      a->in.x *= sx;
      a->out.x *= sx;
      a->p.y *= sy;
      a->in.y *= sy;
      a->out.y *= sy;
    }
    if (it->w <= 1e-6) w = it->w;
    if (it->h <= 1e-6) h = it->h;
  }
  it->x = x;
  it->y = y;
  it->w = w;
  it->h = h;
}
void bd_image_fit(const BdDoc *d, BdItem *it, int mode) {
  BdImage *im = bd_image(d, it->image);
  if (!im || !bd_blob_decode(im->blob)) return;
  double iw = im->blob->w, ih = im->blob->h;
  if (mode == 3) {
    double cx = it->x + it->w / 2, cy = it->y + it->h / 2;
    bd_item_resize(it, cx - iw * it->img_s / 2, cy - ih * it->img_s / 2, iw * it->img_s, ih * it->img_s);
    it->img_x = it->img_y = 0;
    return;
  }
  if (mode == 0) it->img_s = BD_MAX(it->w / iw, it->h / ih);
  if (mode == 1) it->img_s = BD_MIN(it->w / iw, it->h / ih);
  if (!(it->img_s > 1e-6)) it->img_s = 1;
  it->img_x = (it->w - iw * it->img_s) / 2;
  it->img_y = (it->h - ih * it->img_s) / 2;
}
static void blob_unref(BdBlob *b) {                                     /* also profiles, which have no pixels */
  if (!b || --b->refs > 0) return;
  for (int i = 0; i < b->nmip; i++) free(b->mip[i].px);
  free(b->bytes);
  free(b);
}
int bd_image_add(BdDoc *d, const char *name, const uint8_t *bytes, size_t n) {
  for (int i = 0; i < d->nimage; i++)
    if (d->image[i].blob->len == n && !memcmp(d->image[i].blob->bytes, bytes, n)) return d->image[i].id;
  BdBlob *b = bd_alloc(sizeof *b);
  b->refs = 1;
  b->len = n;
  b->bytes = bd_alloc(n + 1);
  memcpy(b->bytes, bytes, n);
  if (!bd_blob_decode(b)) {
    blob_unref(b);
    return 0;
  }
  BD_NEED(d->image, d->cimage, d->nimage + 1);
  BdImage *im = &d->image[d->nimage++];
  im->id = d->next_id++;
  im->blob = b;
  bd_copy(im->name, sizeof im->name, name);
  return im->id;
}

/* ── documents ── */
BdDoc *bd_doc_new(const BdDocSetup *s) {
  BdDoc *d = bd_alloc(sizeof *d);
  bd_copy(d->title, sizeof d->title, "Untitled");
  d->w = BD_CLAMP(s->w, 20, 14400);
  d->h = BD_CLAMP(s->h, 20, 14400);
  d->m_t = s->m_t;
  d->m_b = s->m_b;
  d->m_in = s->m_in;
  d->m_out = s->m_out;
  d->bleed = s->bleed;
  d->cols = BD_CLAMP(s->cols, 1, 20);
  d->gutter = s->gutter;
  d->facing = s->facing;
  d->rtl = s->rtl;
  d->first_page = 1;
  d->grid_start = d->m_t;
  d->grid_step = 14;
  d->next_id = 10;
  static const float paper[4] = {1, 1, 1, 0}, black[4] = {0, 0, 0, 1};
  bd_swatch_add(d, "[Paper]", BD_SW_RGB, paper)->id = BD_SW_PAPER;
  bd_swatch_add(d, "[Black]", BD_SW_CMYK, black)->id = BD_SW_BLACK;
  static const float cm[][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, .9f, .85f, 0}, {.75f, .05f, 1, 0}, {1, .9f, .1f, 0}, {.15f, .6f, 0, 0}};
  for (int i = 0; i < 7; i++) bd_swatch_add(d, NULL, BD_SW_CMYK, cm[i]);
  BD_NEED(d->layer, d->clayer, 1);
  d->layer[0] = (BdLayer) {
    d->next_id++, 1, 0, 0x4f9de8, "Layer 1"
  };
  d->nlayer = 1;
  bd_pstyle_add(d, "[Basic Paragraph]", 0);
  BdPAttr p0;
  memset(&p0, 0, sizeof p0);
  p0.style = d->pstyle[0].id;
  bd_pa_intern(d, &p0);
  BdCAttr c0;
  memset(&c0, 0, sizeof c0);
  bd_ca_intern(d, &c0);
  int pid = parent_add(d, "A-Parent")->id;
  int n = BD_CLAMP(s->pages, 1, 2000);
  for (int i = 0; i < n; i++) bd_page_insert(d, i, pid);
  return d;
}
void bd_doc_free(BdDoc *d) {
  if (!d) return;
  for (int i = 0; i < d->nitem; i++) {
    free(d->item[i].pt);
    free(d->item[i].tw);
  }
  for (int i = 0; i < d->nstory; i++) free(d->story[i].c);
  for (int i = 0; i < d->nimage; i++) blob_unref(d->image[i].blob);
  blob_unref(d->icc);
  free(d->page);
  free(d->parent);
  free(d->layer);
  free(d->group);
  free(d->item);
  free(d->story);
  free(d->swatch);
  free(d->pstyle);
  free(d->cstyle);
  free(d->image);
  free(d->guide);
  free(d->ca);
  free(d->pa);
  free(d);
}
static void *copy_of(const void *p, int n, size_t e) {
  void *q = bd_alloc((size_t)(n ? n : 1) * e);
  if (n) memcpy(q, p, (size_t)n * e);
  return q;
}
#define DUP(a, n, c) (o->a = copy_of(d->a, d->n, sizeof *d->a), o->c = BD_MAX(d->n, 1))
BdDoc *bd_doc_clone(const BdDoc *d) {
  BdDoc *o = bd_alloc(sizeof *o);
  *o = *d;
  DUP(page, npage, cpage);
  DUP(parent, nparent, cparent);
  DUP(layer, nlayer, clayer);
  DUP(group, ngroup, cgroup);
  DUP(item, nitem, citem);
  DUP(story, nstory, cstory);
  DUP(swatch, nswatch, cswatch);
  DUP(pstyle, npstyle, cpstyle);
  DUP(cstyle, ncstyle, ccstyle);
  DUP(image, nimage, cimage);
  DUP(guide, nguide, cguide);
  DUP(ca, nca, cca);
  DUP(pa, npa, cpa);
  for (int i = 0; i < o->nitem; i++) {
    BdItem *it = &o->item[i];
    it->pt = it->npt ? copy_of(it->pt, it->npt, sizeof(BdAnchor)) : NULL;
    it->tw = it->tw ? copy_of(it->tw, it->ncol + 2 * it->nrow, sizeof(float)) : NULL;
  }
  for (int i = 0; i < o->nstory; i++) {
    o->story[i].c = copy_of(d->story[i].c, d->story[i].n, sizeof(BdChar));
    o->story[i].cap = BD_MAX(d->story[i].n, 1);
  }
  for (int i = 0; i < o->nimage; i++) o->image[i].blob->refs++;
  if (o->icc) o->icc->refs++;
  return o;
}
size_t bd_doc_size(const BdDoc *d) {          /* what a snapshot costs; pictures are shared */
  size_t n = sizeof *d + (size_t)d->nitem * sizeof(BdItem) + (size_t)d->npage * sizeof(BdPage) + (size_t)d->nswatch * sizeof(BdSwatch) +
             (size_t)d->nca * sizeof(BdCAttr) + (size_t)d->npa * sizeof(BdPAttr) + (size_t)d->npstyle * sizeof(BdPStyle);
  for (int i = 0; i < d->nstory; i++) n += (size_t)d->story[i].n * sizeof(BdChar);
  for (int i = 0; i < d->nitem; i++) n += (size_t)d->item[i].npt * sizeof(BdAnchor);
  return n;
}

/* ── file format: one JSON object, pictures embedded as base64 ── */
static void put_fields(BdBuf *b, const BdField *t, const void *o, uint32_t mask, int use_mask) {
  int first = 1;
  for (int i = 0; t[i].name; i++) {
    const BdField *f = &t[i];
    const char *s = (const char *)o + f->off;
    if (use_mask ? !(mask >> i & 1) : f->type == BD_F_STR ? !*s : fabs(bd_field_num(f, o) - f->def) < 5e-6) continue;
    bd_buf_fmt(b, "%s\"%s\":", first ? "" : ",", f->name);
    first = 0;
    if (f->type == BD_F_STR) bd_json_escape(b, s, strlen(s));
    else bd_buf_num(b, bd_field_num(f, o));
  }
}
static void key_num(BdBuf *b, const char *k, double v) {
  bd_buf_fmt(b, "\"%s\":", k);
  bd_buf_num(b, v);
}
static void key_str(BdBuf *b, const char *k, const char *s) {
  bd_buf_fmt(b, "\"%s\":", k);
  bd_json_escape(b, s, strlen(s));
}
static void put_ca(BdBuf *b, const BdCAttr *a) {
  bd_buf_str(b, "{");
  put_fields(b, bd_cattr_fields, a, a->mask, 1);
  if (a->style) {
    if (a->mask) bd_buf_str(b, ",");
    key_num(b, "cstyle", a->style);
  }
  bd_buf_str(b, "}");
}
static void put_pa(BdBuf *b, const BdPAttr *a) {
  bd_buf_str(b, "{");
  put_fields(b, bd_pattr_fields, a, a->mask, 1);
  if (a->style) {
    if (a->mask) bd_buf_str(b, ",");
    key_num(b, "pstyle", a->style);
  }
  bd_buf_str(b, "}");
}
#define SEP(i) if (i) bd_buf_str(b, ",\n ")
void bd_doc_save(const BdDoc *d, BdBuf *b) {
  bd_buf_str(b, "{\"format\":\"bdesign\",\"version\":1,");
  key_str(b, "title", d->title);
  const struct {
    const char *k;
    double v;
  } nums[] = {
    {"w", d->w}, {"h", d->h}, {"m_t", d->m_t}, {"m_b", d->m_b}, {"m_in", d->m_in}, {"m_out", d->m_out}, {"bleed", d->bleed},
    {"cols", d->cols}, {"gutter", d->gutter}, {"facing", d->facing}, {"rtl", d->rtl}, {"first_page", d->first_page},
    {"grid_start", d->grid_start}, {"grid_step", d->grid_step}, {"next_id", d->next_id}
  };
  for (size_t i = 0; i < sizeof nums / sizeof *nums; i++) {
    bd_buf_str(b, ",");
    key_num(b, nums[i].k, nums[i].v);
  }
  bd_buf_str(b, ",\n\"pages\":[");
  for (int i = 0; i < d->npage; i++) bd_buf_fmt(b, "%s[%d,%d]", i ? "," : "", d->page[i].id, d->page[i].parent);
  bd_buf_str(b, "],\n\"parents\":[");
  for (int i = 0; i < d->nparent; i++) {
    BdParent *p = &d->parent[i];
    SEP(i);
    bd_buf_fmt(b, "{\"id\":%d,\"n\":%d,\"l\":%d,\"r\":%d,", p->id, p->npage, p->page[0], p->page[1]);
    key_str(b, "name", p->name);
    bd_buf_str(b, "}");
  }
  bd_buf_str(b, "],\n\"layers\":[");
  for (int i = 0; i < d->nlayer; i++) {
    BdLayer *l = &d->layer[i];
    SEP(i);
    bd_buf_fmt(b, "{\"id\":%d,\"visible\":%d,\"locked\":%d,\"color\":%u,", l->id, l->visible, l->locked, l->color);
    key_str(b, "name", l->name);
    bd_buf_str(b, "}");
  }
  bd_buf_str(b, "],\n\"groups\":[");
  for (int i = 0; i < d->ngroup; i++) bd_buf_fmt(b, "%s[%d,%d]", i ? "," : "", d->group[i].id, d->group[i].parent);
  bd_buf_str(b, "],\n\"guides\":[");
  for (int i = 0; i < d->nguide; i++) {
    bd_buf_fmt(b, "%s[%d,%d,", i ? "," : "", d->guide[i].page, d->guide[i].vertical);
    bd_buf_num(b, d->guide[i].pos);
    bd_buf_str(b, "]");
  }
  bd_buf_str(b, "],\n\"swatches\":[");
  for (int i = 0; i < d->nswatch; i++) {
    BdSwatch *s = &d->swatch[i];
    SEP(i);
    bd_buf_fmt(b, "{\"id\":%d,\"mode\":%d,", s->id, s->mode);
    key_str(b, "name", s->name);
    bd_buf_str(b, ",\"c\":[");
    for (int k = 0; k < 4; k++) {
      if (k) bd_buf_str(b, ",");
      bd_buf_num(b, s->c[k]);
    }
    bd_buf_str(b, "]");
    if (s->nstop) {
      bd_buf_str(b, ",\"stops\":[");
      for (int k = 0; k < s->nstop; k++) {
        bd_buf_fmt(b, "%s[%d", k ? "," : "", s->stop[k].cmyk);
        bd_buf_str(b, ",");
        bd_buf_num(b, s->stop[k].pos);
        for (int j = 0; j < 4; j++) {
          bd_buf_str(b, ",");
          bd_buf_num(b, s->stop[k].c[j]);
        }
        bd_buf_str(b, "]");
      }
      bd_buf_str(b, "]");
    }
    bd_buf_str(b, "}");
  }
  bd_buf_str(b, "],\n\"pstyles\":[");
  for (int i = 0; i < d->npstyle; i++) {
    BdPStyle *s = &d->pstyle[i];
    SEP(i);
    bd_buf_fmt(b, "{\"id\":%d,\"based\":%d,", s->id, s->based);
    key_str(b, "name", s->name);
    bd_buf_str(b, ",\"pa\":");
    put_pa(b, &s->pa);
    bd_buf_str(b, ",\"ca\":");
    put_ca(b, &s->ca);
    bd_buf_str(b, "}");
  }
  bd_buf_str(b, "],\n\"cstyles\":[");
  for (int i = 0; i < d->ncstyle; i++) {
    BdCStyle *s = &d->cstyle[i];
    SEP(i);
    bd_buf_fmt(b, "{\"id\":%d,", s->id);
    key_str(b, "name", s->name);
    bd_buf_str(b, ",\"ca\":");
    put_ca(b, &s->ca);
    bd_buf_str(b, "}");
  }
  bd_buf_str(b, "],\n\"stories\":[");
  for (int i = 0; i < d->nstory; i++) {
    BdStory *s = &d->story[i];
    SEP(i);
    bd_buf_fmt(b, "{\"id\":%d,\"vertical\":%d,\"runs\":[", s->id, s->vertical);
    for (int a = 0, e; a < s->n; a = e) {
      for (e = a + 1; e < s->n && s->c[e].ca == s->c[a].ca && s->c[e].pa == s->c[a].pa; e++) {}
      char *t = bd_story_utf8(s, a, e);
      if (a) bd_buf_str(b, ",");
      bd_buf_str(b, "{\"t\":");
      bd_json_escape(b, t, strlen(t));
      bd_buf_str(b, ",\"c\":");
      put_ca(b, &d->ca[s->c[a].ca]);
      bd_buf_str(b, ",\"p\":");
      put_pa(b, &d->pa[s->c[a].pa]);
      bd_buf_str(b, "}");
      free(t);
    }
    bd_buf_str(b, "]}");
  }
  bd_buf_str(b, "],\n\"items\":[");
  for (int i = 0; i < d->nitem; i++) {
    BdItem *it = &d->item[i];
    SEP(i);
    bd_buf_str(b, "{");
    put_fields(b, bd_item_fields, it, 0, 0);
    if (it->npt) {
      bd_buf_str(b, ",\"pt\":[");
      for (int k = 0; k < it->npt; k++) {
        const double *v = &it->pt[k].p.x;
        for (int j = 0; j < 6; j++) {
          if (k || j) bd_buf_str(b, ",");
          bd_buf_num(b, v[j]);
        }
      }
      bd_buf_str(b, "]");
    }
    if (it->tw) {
      bd_buf_str(b, ",\"tw\":[");
      for (int k = 0; k < it->ncol + 2 * it->nrow; k++) {
        if (k) bd_buf_str(b, ",");
        bd_buf_num(b, it->tw[k]);
      }
      bd_buf_str(b, "]");
    }
    bd_buf_str(b, "}");
  }
  bd_buf_str(b, "],\n\"images\":[");
  int first = 1;
  for (int i = 0; i < d->nimage; i++) {
    int used = 0;
    for (int k = 0; k < d->nitem && !used; k++) used = d->item[k].content == BD_C_IMAGE && d->item[k].image == d->image[i].id;
    if (!used) continue;
    if (!first) bd_buf_str(b, ",\n ");
    first = 0;
    bd_buf_fmt(b, "{\"id\":%d,", d->image[i].id);
    key_str(b, "name", d->image[i].name);
    bd_buf_str(b, ",\"data\":\"");
    bd_base64_put(b, d->image[i].blob->bytes, d->image[i].blob->len);
    bd_buf_str(b, "\"}");
  }
  bd_buf_str(b, "]");
  if (d->icc) {
    bd_buf_str(b, ",\n\"icc\":\"");
    bd_base64_put(b, d->icc->bytes, d->icc->len);
    bd_buf_str(b, "\"");
  }
  bd_buf_str(b, "}\n");
}

static int table_repair(BdDoc *d, int table);
static uint32_t get_fields(const BdField *t, void *o, const BdJson *j) {
  uint32_t mask = 0;
  for (int i = 0; t[i].name; i++) {
    const BdJson *v = bd_json_get(j, t[i].name);
    if (!v) continue;
    if (t[i].type == BD_F_STR ? v->type != BD_J_STR : v->type != BD_J_NUM) continue;
    bd_field_set(&t[i], o, v->num, v->str);
    if (i < 32) mask |= 1u << i;
  }
  return mask;
}
static void get_ca(const BdJson *j, BdCAttr *a) {
  memset(a, 0, sizeof *a);
  a->mask = get_fields(bd_cattr_fields, a, j);
  a->style = (int)bd_json_num(j, "cstyle", 0);
}
static void get_pa(const BdJson *j, BdPAttr *a) {
  memset(a, 0, sizeof *a);
  a->mask = get_fields(bd_pattr_fields, a, j);
  a->style = (int)bd_json_num(j, "pstyle", 0);
}
static double at(const BdJson *arr, int i) {
  const BdJson *c = arr ? arr->child : NULL;
  while (c && i--) c = c->next;
  return c && c->type == BD_J_NUM ? c->num : 0;
}
#define EACH(v, key) for (const BdJson *a_ = bd_json_get(j, key), *v = a_ && a_->type == BD_J_ARR ? a_->child : NULL; v; v = v->next)
#define ID(v) (int)bd_json_num(v, "id", 0)

BdDoc *bd_doc_load(const char *s, size_t n, char *err, size_t cap) {
  BdJson *j = bd_json_parse(s, n);
  if (!j) {
    snprintf(err, cap, "not a bDesign file (malformed JSON)");
    return NULL;
  }
  if (strcmp(bd_json_str(j, "format", ""), "bdesign")) {
    snprintf(err, cap, "not a bDesign file");
    bd_json_free(j);
    return NULL;
  }
  if (bd_json_num(j, "version", 0) > 1) {
    snprintf(err, cap, "made by a newer bDesign");
    bd_json_free(j);
    return NULL;
  }
  BdDoc *d = bd_alloc(sizeof *d);
#define NUM(k, def, lo, hi) d->k = BD_CLAMP(bd_json_num(j, #k, def), lo, hi)
  bd_copy(d->title, sizeof d->title, bd_json_str(j, "title", "Untitled"));
  NUM(w, 595, 20, 14400);
  NUM(h, 842, 20, 14400);
  NUM(m_t, 36, 0, 5000);
  NUM(m_b, 36, 0, 5000);
  NUM(m_in, 36, 0, 5000);
  NUM(m_out, 36, 0, 5000);
  NUM(bleed, 0, 0, 500);
  NUM(cols, 1, 1, 20);
  NUM(gutter, 12, 0, 2000);
  NUM(facing, 0, 0, 1);
  NUM(rtl, 0, 0, 1);
  NUM(first_page, 1, 1, 99999);
  NUM(grid_start, 36, 0, 14400);
  NUM(grid_step, 14, 1, 1000);
  NUM(next_id, 10, 10, 2000000000);
#undef NUM
  EACH(v, "pages") {
    BD_NEED(d->page, d->cpage, d->npage + 1);
    d->page[d->npage++] = (BdPage) {
      (int)at(v, 0), (int)at(v, 1)
    };
  }
  EACH(v, "parents") {
    BD_NEED(d->parent, d->cparent, d->nparent + 1);
    BdParent *p = &d->parent[d->nparent++];
    p->id = ID(v);
    p->npage = BD_CLAMP((int)bd_json_num(v, "n", 1), 1, 2);
    p->page[0] = (int)bd_json_num(v, "l", 0);
    p->page[1] = (int)bd_json_num(v, "r", 0);
    bd_copy(p->name, sizeof p->name, bd_json_str(v, "name", "Parent"));
  }
  EACH(v, "layers") {
    BD_NEED(d->layer, d->clayer, d->nlayer + 1);
    BdLayer *l = &d->layer[d->nlayer++];
    l->id = ID(v);
    l->visible = bd_json_num(v, "visible", 1) != 0;
    l->locked = bd_json_num(v, "locked", 0) != 0;
    l->color = (uint32_t)BD_CLAMP(bd_json_num(v, "color", 0x4f9de8), 0, 0xffffff);
    bd_copy(l->name, sizeof l->name, bd_json_str(v, "name", "Layer"));
  }
  EACH(v, "groups") {
    BD_NEED(d->group, d->cgroup, d->ngroup + 1);
    d->group[d->ngroup++] = (BdGroup) {
      (int)at(v, 0), (int)at(v, 1)
    };
  }
  EACH(v, "guides") {
    BD_NEED(d->guide, d->cguide, d->nguide + 1);
    d->guide[d->nguide++] = (BdGuide) {
      (int)at(v, 0), at(v, 1) != 0, at(v, 2)
    };
  }
  EACH(v, "swatches") {
    BD_NEED(d->swatch, d->cswatch, d->nswatch + 1);
    BdSwatch *w = &d->swatch[d->nswatch++];
    w->id = ID(v);
    w->mode = BD_CLAMP((int)bd_json_num(v, "mode", 0), 0, 3);
    bd_copy(w->name, sizeof w->name, bd_json_str(v, "name", ""));
    for (int k = 0; k < 4; k++) w->c[k] = clamp01(at(bd_json_get(v, "c"), k));
    const BdJson *st = bd_json_get(v, "stops");
    for (const BdJson *q = st ? st->child : NULL; q && w->nstop < 6; q = q->next) {
      BdStop *o = &w->stop[w->nstop++];
      o->cmyk = at(q, 0) != 0;
      o->pos = clamp01(at(q, 1));
      for (int k = 0; k < 4; k++) o->c[k] = clamp01(at(q, 2 + k));
    }
  }
  EACH(v, "pstyles") {
    BdPStyle *p = bd_pstyle_add(d, bd_json_str(v, "name", "Style"), (int)bd_json_num(v, "based", 0));
    p->id = ID(v);
    get_pa(bd_json_get(v, "pa"), &p->pa);
    get_ca(bd_json_get(v, "ca"), &p->ca);
    p->pa.style = p->ca.style = 0;
  }
  EACH(v, "cstyles") {
    BD_NEED(d->cstyle, d->ccstyle, d->ncstyle + 1);
    BdCStyle *c = &d->cstyle[d->ncstyle++];
    c->id = ID(v);
    bd_copy(c->name, sizeof c->name, bd_json_str(v, "name", "Style"));
    get_ca(bd_json_get(v, "ca"), &c->ca);
    c->ca.style = 0;
  }
  EACH(v, "stories") {
    BD_NEED(d->story, d->cstory, d->nstory + 1);
    BdStory *t = &d->story[d->nstory++];
    t->id = ID(v);
    t->vertical = bd_json_num(v, "vertical", 0) != 0;
    const BdJson *runs = bd_json_get(v, "runs");
    for (const BdJson *r = runs ? runs->child : NULL; r; r = r->next) {
      BdCAttr ca;
      BdPAttr pa;
      get_ca(bd_json_get(r, "c"), &ca);
      get_pa(bd_json_get(r, "p"), &pa);
      bd_story_insert_utf8(t, t->n, bd_json_str(r, "t", ""), bd_ca_intern(d, &ca), bd_pa_intern(d, &pa), NULL);
    }
  }
  EACH(v, "items") {
    BD_NEED(d->item, d->citem, d->nitem + 1);
    BdItem *it = &d->item[d->nitem++];
    item_defaults(it);
    get_fields(bd_item_fields, it, v);
    const BdJson *pt = bd_json_get(v, "pt");
    int k = 0, pc = 0;
    for (const BdJson *q = pt ? pt->child : NULL; q; q = q->next, k++) {
      BD_NEED(it->pt, pc, k / 6 + 1);
      (&it->pt[k / 6].p.x)[k % 6] = q->type == BD_J_NUM && fabs(q->num) < 1e6 ? q->num : 0;
    }
    it->npt = k / 6;
    if (!it->npt) {
      free(it->pt);
      it->pt = NULL;
    }
    if (it->content == BD_C_TABLE) {
      it->nrow = BD_CLAMP(it->nrow, 1, BD_ROWS_MAX);
      it->ncol = BD_CLAMP(it->ncol, 1, BD_COLS_MAX);
      it->nrow = BD_MIN(it->nrow, BD_CELLS_MAX / it->ncol);
      it->tw = bd_alloc((size_t)(it->ncol + 2 * it->nrow) * sizeof(float));
      const BdJson *tw = bd_json_get(v, "tw");
      int i = 0;
      for (const BdJson *q = tw ? tw->child : NULL; q && i < it->ncol + 2 * it->nrow; q = q->next) it->tw[i++] = q->type == BD_J_NUM ? (float)BD_CLAMP(q->num, 0, 14400) : 0;
      it->th = it->h;
    }
  }
  EACH(v, "images") {
    const BdJson *data = bd_json_get(v, "data");
    if (!data || data->type != BD_J_STR) continue;
    BD_NEED(d->image, d->cimage, d->nimage + 1);
    BdImage *im = &d->image[d->nimage++];
    im->id = ID(v);
    bd_copy(im->name, sizeof im->name, bd_json_str(v, "name", ""));
    im->blob = bd_alloc(sizeof *im->blob);
    im->blob->refs = 1;
    im->blob->bytes = bd_base64_get(data->str, data->len, &im->blob->len);
  }
  const BdJson *icc = bd_json_get(j, "icc");
  if (icc && icc->type == BD_J_STR) {
    size_t il;
    uint8_t *p = bd_base64_get(icc->str, icc->len, &il);
    if (p) bd_doc_profile(d, p, il);
    free(p);
  }
  d->next_id = BD_CLAMP((int)bd_json_num(j, "next_id", 10), 10, 2000000000);   /* building the lists counted it up */
  bd_json_free(j);
  bd_doc_check(d);
  return d;
}

int bd_doc_check(BdDoc *d) {
  int fixed = 0, top = d->next_id;
#define FIX(cond, act) if (cond) { act; fixed++; }
#define TOP(arr, n) for (int i = 0; i < d->n; i++) top = BD_MAX(top, d->arr[i].id + 1)
  TOP(page, npage);
  TOP(parent, nparent);
  TOP(layer, nlayer);
  TOP(group, ngroup);
  TOP(item, nitem);
  TOP(story, nstory);
  TOP(swatch, nswatch);
  TOP(pstyle, npstyle);
  TOP(cstyle, ncstyle);
  TOP(image, nimage);
  for (int i = 0; i < d->nparent; i++) top = BD_MAX(top, BD_MAX(d->parent[i].page[0], d->parent[i].page[1]) + 1);
  d->next_id = top;
  static const float paper[4] = {1, 1, 1, 0}, black[4] = {0, 0, 0, 1};
  FIX(!bd_swatch(d, BD_SW_PAPER), bd_swatch_add(d, "[Paper]", BD_SW_RGB, paper)->id = BD_SW_PAPER);
  FIX(!bd_swatch(d, BD_SW_BLACK), bd_swatch_add(d, "[Black]", BD_SW_CMYK, black)->id = BD_SW_BLACK);
  if (!d->nlayer) {
    BD_NEED(d->layer, d->clayer, 1);
    d->layer[0] = (BdLayer) {
      d->next_id++, 1, 0, 0x4f9de8, "Layer 1"
    };
    d->nlayer = 1;
    fixed++;
  }
  FIX(!d->npstyle, bd_pstyle_add(d, "[Basic Paragraph]", 0));
  FIX(!d->nparent, parent_add(d, "A-Parent"));
  FIX(!d->npage, bd_page_insert(d, 0, d->parent[0].id));
  for (int i = 0; i < d->nparent; i++) FIX(d->facing && d->parent[i].npage == 1, d->parent[i].npage = 2);
  for (int i = 0; i < d->npage; i++) FIX(d->page[i].parent && !bd_parent(d, d->page[i].parent), d->page[i].parent = 0);
  for (int i = 0; i < d->ngroup; i++) {        /* a cycle would never reach a root */
    int g = d->group[i].id, steps = 0;
    while (g && steps++ <= d->ngroup) {
      int up = 0;
      for (int k = 0; k < d->ngroup; k++) if (d->group[k].id == g) up = d->group[k].parent;
      g = up;
    }
    FIX(steps > d->ngroup + 1, d->group[i].parent = 0);
  }
  for (int i = 0; i < d->nstory; i++) {
    BdStory *s = &d->story[i];
    if (!s->n || s->c[s->n - 1].cp != '\n') {
      BdCAttr ca;
      memset(&ca, 0, sizeof ca);
      BdPAttr pa;
      memset(&pa, 0, sizeof pa);
      pa.style = d->pstyle[0].id;
      BdChar nl = {'\n', s->n ? s->c[s->n - 1].ca : bd_ca_intern(d, &ca), s->n ? s->c[s->n - 1].pa : bd_pa_intern(d, &pa)};
      bd_story_insert(s, s->n, &nl, 1);
      fixed++;
    }
  }
  for (int i = d->nitem - 1; i >= 0; i--) {
    BdItem *it = &d->item[i];
    if (bd_page_index(d, it->page) < 0 && !bd_parent_of_page(d, it->page, NULL)) {
      fixed++;
      it->page = d->page[0].id;
    }
    FIX(!bd_layer(d, it->layer), it->layer = d->layer[0].id);
    FIX(it->shape < 0 || it->shape > BD_PATH, it->shape = BD_RECT);
    FIX(it->shape == BD_PATH && !it->npt, it->shape = BD_RECT);
    FIX(!(it->w >= 0 && it->w < 1e6), it->w = 1);
    FIX(!(it->h >= 0 && it->h < 1e6), it->h = 1);
    FIX(!(fabs(it->x) < 1e6), it->x = 0);
    FIX(!(fabs(it->y) < 1e6), it->y = 0);
    FIX(!(it->img_s > 0 && it->img_s < 1e5), it->img_s = 1);
    it->cols = BD_CLAMP(it->cols, 1, 40);
    it->sides = BD_CLAMP(it->sides, 3, 100);
    it->opacity = clamp01(it->opacity);
    it->fill_tint = clamp01(it->fill_tint);
    it->stroke_tint = clamp01(it->stroke_tint);
    it->stroke_w = (float)BD_CLAMP(it->stroke_w, 0, 1000);
    it->sh_blur = (float)BD_CLAMP(it->sh_blur, 0, 300);
    it->sh_opacity = clamp01(it->sh_opacity);
    FIX(it->fill && !bd_swatch(d, it->fill), it->fill = 0);
    FIX(it->stroke && !bd_swatch(d, it->stroke), it->stroke = 0);
    FIX(it->sh_color && !bd_swatch(d, it->sh_color), it->sh_color = BD_SW_BLACK);
    if (it->content == BD_C_TEXT && !bd_story(d, it->story)) {
      int sid = bd_story_add(d)->id;
      it = &d->item[i];
      it->story = sid;
      it->next = it->prev = 0;
      fixed++;
    }
    if (it->content != BD_C_TEXT) it->next = it->prev = it->story = 0;
    BdItem *nx = bd_item(d, it->next), *pv = bd_item(d, it->prev);
    FIX(it->next && (!nx || nx->prev != it->id || nx->story != it->story), it->next = 0);
    FIX(it->prev && (!pv || pv->next != it->id || pv->story != it->story), it->prev = 0);
    if (it->group) {
      int ok = 0;
      for (int k = 0; k < d->ngroup; k++) ok |= d->group[k].id == it->group;
      FIX(!ok, it->group = 0);
    }
  }
  for (int i = d->nitem - 1; i >= 0; i--) {
    BdItem *it = &d->item[i];
    if (it->content == BD_C_TABLE) {
      if (!it->tw) {                             /* a hand-made file */
        it->content = BD_C_NONE;
        fixed++;
        continue;
      }
      fixed += table_repair(d, it->id);
      i = BD_MIN(i, d->nitem);
    } else if (it->table) {
      BdItem *t = bd_item(d, it->table);
      if (it->content != BD_C_TEXT || !t || t->content != BD_C_TABLE) {
        bd_item_remove(d, it->id);
        fixed++;
      }
    }
  }
  for (int i = 0; i < d->nitem; i++) {         /* a thread that is a ring has no head */
    BdItem *it = &d->item[i];
    int guard = 0;
    if (it->content != BD_C_TEXT) continue;
    for (BdItem *p = it; p && p->prev; p = bd_item(d, p->prev)) if (guard++ > d->nitem) {
        bd_item_unthread(d, it);
        fixed++;
        break;
      }
  }
  for (int i = 0; i < d->npstyle; i++) {
    int steps = 0;
    for (BdPStyle *s = &d->pstyle[i]; s; s = bd_pstyle(d, s->based)) if (steps++ > d->npstyle) {
        d->pstyle[i].based = 0;
        fixed++;
        break;
      }
    canon(bd_pattr_fields, &d->pstyle[i].pa, d->pstyle[i].pa.mask);
    canon(bd_cattr_fields, &d->pstyle[i].ca, d->pstyle[i].ca.mask);
  }
  for (int i = 0; i < d->ncstyle; i++) canon(bd_cattr_fields, &d->cstyle[i].ca, d->cstyle[i].ca.mask);
  return fixed;
}

/* ════════ fonts ════════ */
struct BdFont {
  stbtt_fontinfo f;
  uint8_t *data;
  size_t len;
  char family[32], ps[64];
  int bold, italic, serif;
  double em, cap;
  uint32_t vert, liga;                 /* GSUB features; 0 none */
};
static BdFont *fonts;
static int nfont, cfont;
static uint32_t r16(const uint8_t *p) {
  return (uint32_t)p[0] << 8 | p[1];
}
static uint32_t r32(const uint8_t *p) {
  return r16(p) << 16 | r16(p + 2);
}
static const uint8_t *tab(const BdFont *f, const char *tag, uint32_t *len) {
  const uint8_t *d = f->data + f->f.fontstart;
  int n = (int)r16(d + 4);
  for (int i = 0; i < n; i++) {
    const uint8_t *e = d + 12 + 16 * i;
    if (memcmp(e, tag, 4)) continue;
    uint32_t off = r32(e + 8), l = r32(e + 12);
    if (off > f->len || l > f->len - off) return NULL;
    if (len) *len = l;
    return f->data + off;
  }
  return NULL;
}
static int font_name(const BdFont *f, int id, char *out, size_t cap) {
  int n;
  const char *s = stbtt_GetFontNameString(&f->f, &n, 3, 1, 0x409, id);
  if (!s) return 0;
  char t[256];
  int k = 0;
  for (int i = 0; i + 1 < n && k < 250; i += 2) k += bd_utf8_encode(r16((const uint8_t *)s + i), t + k);
  t[k] = 0;
  bd_copy(out, cap, t);
  return k > 0;
}
/* The caller owns the data until this succeeds. */
static BdFont *font_open(uint8_t *data, size_t n) {
  if (n < 100) return NULL;
  BdFont t;
  memset(&t, 0, sizeof t);
  int off = stbtt_GetFontOffsetForIndex(data, 0);
  if (off < 0 || (size_t)off + 12 > n || (size_t)off + 12 + 16 * r16(data + off + 4) > n) return NULL;
  for (uint32_t i = 0; i < r16(data + off + 4); i++) {         /* stb trusts the directory */
    const uint8_t *e = data + off + 12 + 16 * i;
    if (r32(e + 8) > n || r32(e + 12) > n - r32(e + 8)) return NULL;
  }
  if (!stbtt_InitFont(&t.f, data, off)) return NULL;
  t.data = data;
  t.len = n;
  uint32_t l;
  const uint8_t *h = tab(&t, "head", &l), *os = tab(&t, "OS/2", &l);
  if (!h) return NULL;
  t.em = r16(h + 18) ? r16(h + 18) : 1000;
  t.cap = os && l >= 90 && r16(os) >= 2 ? (int16_t)r16(os + 88) / t.em : 0.7;
  if (t.cap < 0.3 || t.cap > 1) t.cap = 0.7;
  if (os && l > 33) {
    t.bold = r16(os + 4) >= 600;
    t.serif = os[32] == 2 && os[33] >= 2 && os[33] <= 10;
  }
  t.italic = r16(h + 44) >> 1 & 1;
  if (!font_name(&t, 16, t.family, sizeof t.family) && !font_name(&t, 1, t.family, sizeof t.family)) bd_copy(t.family, sizeof t.family, "Font");
  if (!font_name(&t, 6, t.ps, sizeof t.ps)) bd_copy(t.ps, sizeof t.ps, "Font");
  const uint8_t *g = tab(&t, "GSUB", &l);
  if (g && l > 10) {
    uint32_t fl = r16(g + 6);
    for (uint32_t i = 0; fl + 2 <= l && i < r16(g + fl) && fl + 8 + 6 * i <= l; i++)
      if (!t.vert && !memcmp(g + fl + 2 + 6 * i, "vert", 4)) t.vert = fl + r16(g + fl + 6 + 6 * i);
      else if (!t.liga && !memcmp(g + fl + 2 + 6 * i, "liga", 4)) t.liga = fl + r16(g + fl + 6 + 6 * i);
  }
  BD_NEED(fonts, cfont, nfont + 1);
  fonts[nfont] = t;
  return &fonts[nfont++];
}
int bd_font_add_memory(uint8_t *data, size_t n, char *family, size_t cap) {
  BdFont *f = font_open(data, n);
  if (!f) {
    free(data);
    return 0;
  }
  if (family) bd_copy(family, cap, f->family);
  return 1;
}
int bd_font_add_file(const char *path, char *family, size_t cap) {
  size_t n;
  uint8_t *d = bd_read_file(path, &n);
  return d ? bd_font_add_memory(d, n, family, cap) : 0;
}
static void hyphen_load(const char *s, size_t n);
int bd_fonts_init(void) {
  static const struct {
    const char *file, *family;
    int bold, italic, serif;
  } b[] = {
    {"SourceSerif4-Regular", "Source Serif 4", 0, 0, 1}, {"SourceSerif4-Bold", "Source Serif 4", 1, 0, 1},
    {"SourceSerif4-It", "Source Serif 4", 0, 1, 1}, {"SourceSerif4-BoldIt", "Source Serif 4", 1, 1, 1},
    {"SourceSans3-Regular", "Source Sans 3", 0, 0, 0}, {"SourceSans3-Bold", "Source Sans 3", 1, 0, 0}, {"SourceSans3-It", "Source Sans 3", 0, 1, 0},
    {"NotoSerifJP-Regular", "Noto Serif JP", 0, 0, 1}, {"NotoSerifJP-Bold", "Noto Serif JP", 1, 0, 1},
    {"NotoSansJP-Regular", "Noto Sans JP", 0, 0, 0}, {"NotoSansJP-Bold", "Noto Sans JP", 1, 0, 0}
  };
  if (nfont) return nfont;
  size_t n;
  uint8_t *d;
  for (size_t i = 0; i < sizeof b / sizeof *b; i++) {
    char p[96];
    int mapped;
    snprintf(p, sizeof p, "data/%s.ttf", b[i].file);
    if (!(d = bd_map_resource(p, &n, &mapped))) continue;
    BdFont *f = font_open(d, n);
    if (!f) {
      bd_unmap_resource(d, n, mapped);
      continue;
    }
    bd_copy(f->family, sizeof f->family, b[i].family);
    bd_copy(f->ps, sizeof f->ps, b[i].file);
    f->bold = b[i].bold;
    f->italic = b[i].italic;
    f->serif = b[i].serif;
  }
  if ((d = bd_read_resource("data/en-us.pat", &n))) {
    hyphen_load((char *)d, n);
    free(d);
  }
  return nfont;
}
int bd_font_family_count(void) {
  int k = 0;
  while (bd_font_family(k)) k++;
  return k;
}
const char *bd_font_family(int want) {
  for (int i = 0, k = 0; i < nfont; i++) {
    int seen = 0;
    for (int j = 0; j < i && !seen; j++) seen = !strcmp(fonts[j].family, fonts[i].family);
    if (!seen && k++ == want) return fonts[i].family;
  }
  return NULL;
}
int bd_font_find(const char *family, int bold, int italic) {
  int best = 0, score = -1;
  for (int i = 0; i < nfont; i++) {
    int s = (strcmp(fonts[i].family, family) ? 0 : 8) + (fonts[i].italic == !!italic ? 2 : 0) + (fonts[i].bold == !!bold ? 1 : 0);
    if (s > score) {
      score = s;
      best = i;
    }
  }
  if (score < 8) {                                                       /* not installed: a face of the same kind */
    static const char *const sf[] = {"Mincho", "明朝", "Ryumin", "リュウミン", "Serif", "Times", "Minion", "Garamond", "Georgia", "Caslon", "Baskerville", "Bodoni", "Palatino", "Didot", "Century", "Song", "Cambria", "宋", "秀英明"};
    static const char *const jp[] = {"Mincho", "明朝", "Ryumin", "リュウミン", "Gothic", "ゴシック", "Kozuka", "小塚", "Hiragino", "ヒラギノ", "Shin Go", "新ゴ", "Meiryo", "メイリオ", "Osaka", "Pr6", "Pro N", " JP", "游", "Yu ", "MS "};
    int serif = 0, ja = 0;
    for (size_t i = 0; i < sizeof sf / sizeof *sf; i++) serif |= strstr(family, sf[i]) != NULL;
    if (strstr(family, "Sans")) serif = 0;
    for (size_t i = 0; i < sizeof jp / sizeof *jp; i++) ja |= strstr(family, jp[i]) != NULL;
    score = -1;
    for (int i = 0; i < nfont; i++) {
      int s = (!!fonts[i].serif == serif ? 8 : 0) + ((strstr(fonts[i].family, "JP") != NULL) == ja ? 4 : 0) + (fonts[i].italic == !!italic ? 2 : 0) + (fonts[i].bold == !!bold ? 1 : 0);
      if (s > score) {
        score = s;
        best = i;
      }
    }
  }
  return best;
}
int bd_font_has(const char *family) {
  for (int i = 0; i < nfont; i++) if (!strcmp(fonts[i].family, family)) return 1;
  return 0;
}
int bd_font_for(int face, uint32_t cp, int bold, int *gid) {
  *gid = 0;
  if (face < 0 || face >= nfont) return 0;
  if ((*gid = stbtt_FindGlyphIndex(&fonts[face].f, (int)cp))) return face;
  int best = face, score = -1;
  for (int i = 0; i < nfont; i++) {
    int s = (fonts[i].serif == fonts[face].serif ? 2 : 0) + (fonts[i].bold == !!bold ? 1 : 0), g;
    if (s > score && (g = stbtt_FindGlyphIndex(&fonts[i].f, (int)cp))) {
      score = s;
      best = i;
      *gid = g;
    }
  }
  return best;
}
double bd_font_adv(int face, int gid) {
  if (face < 0 || face >= nfont) return 0.5;
  int a, l;
  stbtt_GetGlyphHMetrics(&fonts[face].f, gid, &a, &l);
  return a / fonts[face].em;
}
double bd_font_kern(int face, int a, int b) {
  return face < 0 || face >= nfont ? 0 : stbtt_GetGlyphKernAdvance(&fonts[face].f, a, b) / fonts[face].em;
}
double bd_font_cap(int face) {
  return face < 0 || face >= nfont ? 0.7 : fonts[face].cap;
}
#define AT(o) ((uint64_t)(o) + 2 <= len ? r16(g + (o)) : 0)
/* Position of a glyph in a coverage table, -1 when it is not covered. */
static int coverage(const uint8_t *g, uint32_t len, uint32_t cov, uint32_t gid) {
  uint32_t n = AT(cov + 2);
  if (AT(cov) == 1) {
    for (uint32_t k = 0; k < n; k++) if (AT(cov + 4 + 2 * k) == gid) return (int)k;
  }
  else for (uint32_t k = 0; k < n; k++) {
      uint32_t a = AT(cov + 4 + 6 * k), b = AT(cov + 6 + 6 * k);
      if (gid >= a && gid <= b) return (int)(AT(cov + 8 + 6 * k) + gid - a);
    }
  return -1;
}
int bd_font_liga(int face, const int *gid, int n, int *lig) {
  if (face < 0 || face >= nfont || !fonts[face].liga || n < 2) return 0;
  uint32_t len;
  const uint8_t *g = tab(&fonts[face], "GSUB", &len);
  uint32_t ft = fonts[face].liga, nl = AT(ft + 2), ll = AT(8);
  for (uint32_t i = 0; i < nl; i++) {
    uint32_t lk = ll + AT(ll + 2 + 2 * AT(ft + 4 + 2 * i)), type = AT(lk), ns = AT(lk + 4);
    for (uint32_t s = 0; s < ns; s++) {
      uint32_t st = lk + AT(lk + 6 + 2 * s), ty = type;
      if (ty == 7) {
        ty = AT(st + 2);
        st += AT(st + 4) << 16 | AT(st + 6);
      }
      if (ty != 4) continue;
      int ix = coverage(g, len, st + AT(st + 2), (uint32_t)gid[0]);
      if (ix < 0 || (uint32_t)ix >= AT(st + 4)) continue;
      uint32_t set = st + AT(st + 6 + 2 * ix);
      for (uint32_t k = 0; k < AT(set); k++) {            /* the font lists longer ones first */
        uint32_t l = set + AT(set + 2 + 2 * k), nc = AT(l + 2), q = 1;
        if (nc < 2 || nc > (uint32_t)n || nc > 8) continue;
        while (q < nc && AT(l + 2 + 2 * q) == (uint32_t)gid[q]) q++;
        if (q < nc) continue;
        *lig = (int)AT(l);
        return (int)nc;
      }
    }
  }
  return 0;
}
int bd_font_vert(int face, int gid) {
  if (face < 0 || face >= nfont || !fonts[face].vert) return gid;
  uint32_t len;
  const uint8_t *g = tab(&fonts[face], "GSUB", &len);
  uint32_t ft = fonts[face].vert, nl = AT(ft + 2), ll = AT(8);
  for (uint32_t i = 0; i < nl; i++) {
    uint32_t lk = ll + AT(ll + 2 + 2 * AT(ft + 4 + 2 * i)), type = AT(lk), ns = AT(lk + 4);
    for (uint32_t s = 0; s < ns; s++) {
      uint32_t st = lk + AT(lk + 6 + 2 * s), ty = type;
      if (ty == 7) {
        ty = AT(st + 2);
        st += AT(st + 4) << 16 | AT(st + 6);
      }
      if (ty != 1) continue;
      int idx = coverage(g, len, st + AT(st + 2), (uint32_t)gid);
      if (idx < 0) continue;
      return AT(st) == 1 ? (int)((uint32_t)gid + AT(st + 4)) & 0xffff : (uint32_t)idx < AT(st + 4) ? (int)AT(st + 6 + 2 * idx) : gid;
    }
  }
  return gid;
}
#undef AT
void bd_font_outline(int face, int gid, BdPath *p, BdMat m, double tol) {
  if (face < 0 || face >= nfont) return;
  stbtt_vertex *v;
  int n = stbtt_GetGlyphShape(&fonts[face].f, gid, &v);
  double k = 1 / fonts[face].em;
  int open = 0;
#define P(X, Y) bd_mat_pt(m, (X) * k, (Y) * k)
  for (int i = 0; i < n; i++) {
    BdPt e = P(v[i].x, v[i].y);
    if (v[i].type == STBTT_vmove) {
      if (open) bd_path_close(p);
      bd_path_move(p, e.x, e.y);
      open = 1;
    }
    else if (v[i].type == STBTT_vline) bd_path_line(p, e.x, e.y);
    else if (v[i].type == STBTT_vcurve) {
      BdPt a = p->p[p->n - 1], q = P(v[i].cx, v[i].cy);
      bd_path_cubic(p, (BdPt) {
        a.x + (q.x - a.x) * 2 / 3, a.y + (q.y - a.y) * 2 / 3
      }, (BdPt) {
        e.x + (q.x - e.x) * 2 / 3, e.y + (q.y - e.y) * 2 / 3
      }, e, tol);
    } else bd_path_cubic(p, P(v[i].cx, v[i].cy), P(v[i].cx1, v[i].cy1), e, tol);
  }
#undef P
  if (open) bd_path_close(p);
  stbtt_FreeShape(&fonts[face].f, v);
}
void bd_font_info(int face, BdFontInfo *o) {
  BdFont *f = &fonts[face];
  memset(o, 0, sizeof *o);
  int a, d, g, x0, y0, x1, y1;
  stbtt_GetFontVMetrics(&f->f, &a, &d, &g);
  stbtt_GetFontBoundingBox(&f->f, &x0, &y0, &x1, &y1);
  bd_copy(o->name, sizeof o->name, f->ps);
  o->glyphs = f->f.numGlyphs;
  o->cff = !tab(f, "glyf", NULL);
  o->asc = a / f->em;
  o->desc = d / f->em;
  o->bbox[0] = x0 / f->em;
  o->bbox[1] = y0 / f->em;
  o->bbox[2] = x1 / f->em;
  o->bbox[3] = y1 / f->em;
  o->italic = f->italic ? -12 : 0;
}
static void w16(BdBuf *b, uint32_t v) {
  uint8_t t[2] = {(uint8_t)(v >> 8), (uint8_t)v};
  bd_buf_put(b, t, 2);
}
static void w32(BdBuf *b, uint32_t v) {
  w16(b, v >> 16);
  w16(b, v & 0xffff);
}
/* Keeps the glyph numbers and empties every glyph that is not used. */
uint8_t *bd_font_subset(int face, const uint8_t *used, size_t *out) {
  BdFont *f = &fonts[face];
  uint32_t lg, ll, lh;
  const uint8_t *glyf = tab(f, "glyf", &lg), *loca = tab(f, "loca", &ll), *head = tab(f, "head", &lh);
  if (!glyf || !loca || !head || lh < 54) return NULL;
  int n = f->f.numGlyphs, lng = r16(head + 50) != 0;
  if (ll < (uint32_t)(n + 1) * (lng ? 4u : 2u)) return NULL;
  uint8_t *keep = bd_alloc((size_t)n + 1);
  memcpy(keep, used, (size_t)n);
  keep[0] = 1;
#define LOCA(i) (lng ? r32(loca + 4 * (i)) : 2 * r16(loca + 2 * (i)))
  for (int pass = 0, again = 1; again && pass < 8; pass++) {        /* parts of composite glyphs */
    again = 0;
    for (int g = 0; g < n; g++) {
      uint32_t a = LOCA(g), b = LOCA(g + 1);
      if (!keep[g] || b <= a + 10 || b > lg || (int16_t)r16(glyf + a) >= 0) continue;
      for (uint32_t p = a + 10; p + 4 <= b;) {
        uint32_t fl = r16(glyf + p), c = r16(glyf + p + 2);
        if (c < (uint32_t)n && !keep[c]) {
          keep[c] = 1;
          again = 1;
        }
        p += 4 + (fl & 1 ? 4 : 2) + (fl & 8 ? 2 : fl & 0x40 ? 4 : fl & 0x80 ? 8 : 0);
        if (!(fl & 0x20)) break;
      }
    }
  }
  BdBuf ng = {0}, nl = {0};
  for (int g = 0; g < n; g++) {
    w32(&nl, (uint32_t)ng.n);
    uint32_t a = LOCA(g), b = LOCA(g + 1);
    if (keep[g] && b > a && b <= lg) {
      bd_buf_put(&ng, glyf + a, b - a);
      while (ng.n & 3) bd_buf_put(&ng, "", 1);
    }
  }
  w32(&nl, (uint32_t)ng.n);
#undef LOCA
  static const char *const tags[] = {"cvt ", "fpgm", "glyf", "head", "hhea", "hmtx", "loca", "maxp", "prep"};
  struct {
    const uint8_t *d;
    uint32_t n;
  } t[9];
  int nt = 0;
  uint8_t *hd = bd_alloc(lh);
  memcpy(hd, head, lh);
  memset(hd + 8, 0, 4);
  hd[50] = 0;
  hd[51] = 1;
  for (int i = 0; i < 9; i++) {
    t[i].d = tab(f, tags[i], &t[i].n);
    if (i == 2) {
      t[i].d = (uint8_t *)ng.s;
      t[i].n = (uint32_t)ng.n;
      if (!ng.s) t[i].d = hd;
    }
    if (i == 3) t[i].d = hd;
    if (i == 6) {
      t[i].d = (uint8_t *)nl.s;
      t[i].n = (uint32_t)nl.n;
    }
    if (t[i].d) nt++;
  }
  BdBuf o = {0};
  uint32_t off = 12 + 16 * (uint32_t)nt;
  w32(&o, 0x10000);
  w16(&o, (uint32_t)nt);
  int e = 0;
  while (2 << e <= nt) e++;
  w16(&o, 16u << e);
  w16(&o, (uint32_t)e);
  w16(&o, (uint32_t)nt * 16 - (16u << e));
  for (int i = 0; i < 9; i++) {
    if (!t[i].d) continue;
    uint32_t sum = 0;
    for (uint32_t k = 0; k < t[i].n; k++) sum += (uint32_t)t[i].d[k] << (24 - 8 * (k & 3));
    bd_buf_put(&o, tags[i], 4);
    w32(&o, sum);
    w32(&o, off);
    w32(&o, t[i].n);
    off += (t[i].n + 3) & ~3u;
  }
  for (int i = 0; i < 9; i++) if (t[i].d) {
      bd_buf_put(&o, t[i].d, t[i].n);
      while (o.n & 3) bd_buf_put(&o, "", 1);
    }
  free(keep);
  free(hd);
  bd_buf_free(&ng);
  bd_buf_free(&nl);
  *out = (size_t)o.n;
  return (uint8_t *)o.s;
}


/* ════════ colour management ════════ */
/* Reads ICC profiles of versions 2 and 4 (matrix/curves, lut8, lut16, lutAToB, lutBToA)
 * and converts through CIE Lab, relative colorimetric with black point compensation. */
typedef struct {
  int nin, nout;
  int grid[4];
  float *in, *clut, *out;              /* 256-step curves around the table; NULL = identity */
  float *mid, m[12];                   /* lutAToB / lutBToA: curves and matrix between table and PCS */
  int has_m, a2b, xyz;
  double lk, lb, ls;                   /* L = v * lk; a, b = v * ls - lb */
} Lut;
struct BdIcc {
  int n;                               /* colour channels */
  char name[96];
  int output;
  Lut a2b, b2a;                        /* used when there are tables */
  float trc[3][1024], mat[9], inv[9];  /* RGB by matrix */
  int is_mat, gray;
  double bp[3];                        /* darkest colour, XYZ */
};
static double lab_f(double t) {
  return t > 216.0 / 24389 ? cbrt(t) : (t * 24389 / 27 + 16) / 116;
}
static double lab_g(double f) {
  return f > 6.0 / 29 ? f * f * f : (116 * f - 16) * 27 / 24389;
}
static const double d50[3] = {0.9642, 1, 0.8249};
static void xyz_lab(const double x[3], double lab[3]) {
  double f[3];
  for (int i = 0; i < 3; i++) f[i] = lab_f(x[i] / d50[i]);
  lab[0] = 116 * f[1] - 16;
  lab[1] = 500 * (f[0] - f[1]);
  lab[2] = 200 * (f[1] - f[2]);
}
static void lab_xyz(const double lab[3], double x[3]) {
  double y = (lab[0] + 16) / 116;
  x[0] = d50[0] * lab_g(y + lab[1] / 500);
  x[1] = d50[1] * lab_g(y);
  x[2] = d50[2] * lab_g(y - lab[2] / 200);
}
static double srgb_lin(double c) {
  return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}
static double srgb_gam(double c) {
  return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - 0.055;
}
static const double srgb_m[9] = {0.4360747, 0.3850649, 0.1430804, 0.2225045, 0.7168786, 0.0606169, 0.0139322, 0.0971045, 0.7141733};
static const double srgb_i[9] = {3.1338561, -1.6168667, -0.4906146, -0.9787684, 1.9161415, 0.0334540, 0.0719453, -0.2289914, 1.4052427};
static void mul3(const double m[9], const double v[3], double o[3]) {
  for (int i = 0; i < 3; i++) o[i] = m[3 * i] * v[0] + m[3 * i + 1] * v[1] + m[3 * i + 2] * v[2];
}
static void srgb_xyz(const float c[3], double x[3]) {
  double v[3];
  for (int i = 0; i < 3; i++) v[i] = srgb_lin(c[i]);
  mul3(srgb_m, v, x);
}
static void xyz_srgb(const double x[3], float c[3]) {
  double v[3];
  mul3(srgb_i, x, v);
  for (int i = 0; i < 3; i++) c[i] = clamp01(srgb_gam(BD_CLAMP(v[i], 0, 1)));
}
/* One curve of a profile sampled at `n` places; bytes used, 0 when it cannot be read. */
static uint32_t icc_curve(const uint8_t *d, uint32_t len, float *o, int n) {
  if (len < 12) return 0;
  uint32_t t = r32(d);
  if (t == 0x63757276) {                                                /* curv */
    uint32_t c = r32(d + 8);
    if (c > (len - 12) / 2) return 0;
    for (int i = 0; i < n; i++) {
      double x = (double)i / (n - 1);
      if (c == 1) x = pow(x, r16(d + 12) / 256.0);
      else if (c > 1) {
        double p = x * (c - 1);
        uint32_t k = BD_MIN((uint32_t)p, c - 2);
        x = (r16(d + 12 + 2 * k) * (k + 1 - p) + r16(d + 14 + 2 * k) * (p - k)) / 65535;
      }
      o[i] = (float)x;
    }
    return (12 + 2 * c + 3) & ~3u;
  }
  if (t == 0x70617261) {                                                /* para */
    static const int cnt[5] = {1, 3, 4, 5, 7};
    uint32_t f = r16(d + 8);
    double p[7] = {1, 1, 0, 0, 0, 0, 0};
    if (f > 4 || len < 12 + 4 * (uint32_t)cnt[f]) return 0;
    for (int i = 0; i < cnt[f]; i++) p[i] = (int32_t)r32(d + 12 + 4 * i) / 65536.0;
    if (f == 1) p[4] = p[1] != 0 ? -p[2] / p[1] : 0;
    if (f == 2) p[4] = p[1] != 0 ? -p[2] / p[1] : 0, p[5] = p[6] = p[3], p[3] = 0;
    for (int i = 0; i < n; i++) {
      double x = (double)i / (n - 1), y = f == 0 || x >= p[4] ? pow(BD_MAX(p[1] * x + p[2], 0), p[0]) + p[5] : p[3] * x + p[6];
      o[i] = clamp01((float)y);
    }
    return 12 + 4 * (uint32_t)cnt[f];
  }
  return 0;
}
static float *icc_curves(const uint8_t *d, uint32_t len, uint32_t off, int n) {
  float *v = bd_alloc((size_t)n * 256 * sizeof(float));
  for (int i = 0; i < n; i++) {
    uint32_t k = off < len ? icc_curve(d + off, len - off, v + 256 * i, 256) : 0;
    if (!k) {
      free(v);
      return NULL;
    }
    off += k;
  }
  return v;
}
static void lut_free(Lut *l) {
  free(l->in);
  free(l->clut);
  free(l->out);
  free(l->mid);
  memset(l, 0, sizeof *l);
}
static int lut_read(Lut *l, const uint8_t *d, uint32_t len, int xyz, int a2b) {
  memset(l, 0, sizeof *l);
  if (len < 32) return 0;
  uint32_t t = r32(d);
  int ni = d[8], no = d[9];
  l->nin = ni;
  l->nout = no;
  l->a2b = a2b;
  l->xyz = xyz;
  if (ni < 1 || ni > 4 || no < 1 || no > 4 || (a2b ? no : ni) != 3) return 0;
  l->lk = 100;
  l->lb = 128;
  l->ls = 255;
  if (t == 0x6D667431 || t == 0x6D667432) {                              /* mft1, mft2 */
    int w = t == 0x6D667431 ? 1 : 2, g = d[10];
    uint32_t p = w == 1 ? 48 : 52, ie = w == 1 ? 256 : len < 52 ? 0 : r16(d + 48), oe = w == 1 ? 256 : len < 52 ? 0 : r16(d + 50);
    size_t cells = 1;
    if (g < 2 || ie < 2 || oe < 2 || ie > 4096 || oe > 4096) return 0;
    for (int i = 0; i < ni; i++) cells *= (size_t)g, l->grid[i] = g;
    if (p + (uint64_t)w * (ie * (uint32_t)ni + cells * (size_t)no + oe * (uint32_t)no) > len) return 0;
    if (w == 2) l->lk = 100 * 65535.0 / 65280, l->ls = 65535.0 / 256;
#define V(i) (w == 1 ? d[p + (i)] / 255.0f : (float)r16(d + p + 2 * (size_t)(i)) / 65535)
    for (int pass = 0; pass < 2; pass++) {
      int n = pass ? no : ni, e = (int)(pass ? oe : ie);
      float *v = bd_alloc((size_t)n * 256 * sizeof(float));
      for (int k = 0; k < n; k++) for (int i = 0; i < 256; i++) {
          double x = i / 255.0 * (e - 1);
          int q = BD_MIN((int)x, e - 2);
          v[256 * k + i] = (float)(V(k * e + q) * (q + 1 - x) + V(k * e + q + 1) * (x - q));
        }
      p += (uint32_t)(n * e * w);
      if (pass) {
        l->out = v;
        break;
      }
      l->in = v;
      l->clut = bd_alloc(cells * (size_t)no * sizeof(float));
      for (size_t i = 0; i < cells * (size_t)no; i++) l->clut[i] = V(i);
      p += (uint32_t)(cells * (size_t)no * (size_t)w);
    }
#undef V
    return 1;
  }
  if (t != 0x6D414220 && t != 0x6D424120) return 0;                      /* mAB, mBA */
  uint32_t ob = r32(d + 12), om = r32(d + 16), omc = r32(d + 20), oc = r32(d + 24), oa = r32(d + 28);
  float *b = ob ? icc_curves(d, len, ob, 3) : NULL, *a = oa ? icc_curves(d, len, oa, a2b ? ni : no) : NULL;
  *(a2b ? &l->out : &l->in) = b;
  *(a2b ? &l->in : &l->out) = a;
  l->mid = omc ? icc_curves(d, len, omc, 3) : NULL;
  if (om) {
    if (om > len || len - om < 48) goto bad;
    for (int i = 0; i < 12; i++) l->m[i] = (float)((int32_t)r32(d + om + 4 * (uint32_t)i) / 65536.0);
    l->has_m = 1;
  }
  if (!oc) {
    if (ni != no) goto bad;
    return 1;
  }
  if (oc > len || len - oc < 20) goto bad;
  size_t cells = 1;
  int w = d[oc + 16];
  for (int i = 0; i < ni; i++) {
    l->grid[i] = d[oc + (uint32_t)i];
    if (l->grid[i] < 2 || cells > 4000000) goto bad;
    cells *= (size_t)l->grid[i];
  }
  if ((w != 1 && w != 2) || (uint64_t)cells * (uint64_t)no * (uint64_t)w > len - oc - 20) goto bad;
  l->clut = bd_alloc(cells * (size_t)no * sizeof(float));
  for (size_t i = 0; i < cells * (size_t)no; i++) l->clut[i] = w == 1 ? d[oc + 20 + i] / 255.0f : (float)r16(d + oc + 20 + 2 * i) / 65535;
  return 1;
bad:
  lut_free(l);
  return 0;
}
static float curve_at(const float *c, float x) {
  x = clamp01(x) * 255;
  int i = BD_MIN((int)x, 254);
  return c[i] + (c[i + 1] - c[i]) * (x - (float)i);
}
/* Multilinear interpolation; the first channel varies slowest. */
static void clut_at(const float *t, const int *grid, int ni, int no, const float *x, float *o) {
  size_t base = 0, step[4], s = (size_t)no;
  float f[4];
  for (int i = ni - 1; i >= 0; i--) {
    step[i] = s;
    s *= (size_t)grid[i];
  }
  for (int i = 0; i < ni; i++) {
    float v = clamp01(x[i]) * (float)(grid[i] - 1);
    int k = BD_MIN((int)v, grid[i] - 2);
    f[i] = v - (float)k;
    base += (size_t)k * step[i];
  }
  float r[4] = {0, 0, 0, 0};
  for (int c = 0; c < 1 << ni; c++) {
    float w = 1;
    size_t p = base;
    for (int i = 0; i < ni; i++) if (c >> i & 1) w *= f[i], p += step[i];
      else w *= 1 - f[i];
    if (w > 0) for (int i = 0; i < no; i++) r[i] += w * t[p + (size_t)i];
  }
  memcpy(o, r, (size_t)no * sizeof *o);
}
static void lut_mid(const Lut *l, float v[3]) {
  if (l->a2b && l->mid) for (int i = 0; i < 3; i++) v[i] = curve_at(l->mid + 256 * i, v[i]);
  if (l->has_m) {
    float o[3];
    for (int i = 0; i < 3; i++) o[i] = l->m[3 * i] * v[0] + l->m[3 * i + 1] * v[1] + l->m[3 * i + 2] * v[2] + l->m[9 + i];
    memcpy(v, o, sizeof o);
  }
  if (!l->a2b && l->mid) for (int i = 0; i < 3; i++) v[i] = curve_at(l->mid + 256 * i, v[i]);
}
static void lut_run(const Lut *l, const float *x, float *o) {
  float v[4] = {0, 0, 0, 0};
  for (int i = 0; i < l->nin; i++) v[i] = l->in ? curve_at(l->in + 256 * i, x[i]) : x[i];
  if (!l->a2b) lut_mid(l, v);
  if (l->clut) clut_at(l->clut, l->grid, l->nin, l->nout, v, v);
  if (l->a2b) lut_mid(l, v);
  for (int i = 0; i < l->nout; i++) o[i] = l->out ? curve_at(l->out + 256 * i, v[i]) : v[i];
}
static void icc_xyz(const BdIcc *p, const float *c, double x[3]) {      /* colour to PCS */
  if (p->is_mat) {
    double v[3], m[9];
    for (int i = 0; i < 3; i++) {
      float t = clamp01(c[p->gray ? 0 : i]) * 1023;
      int k = BD_MIN((int)t, 1022);
      const float *u = p->trc[p->gray ? 0 : i];
      v[i] = u[k] + (u[k + 1] - u[k]) * (t - (float)k);
    }
    if (p->gray) {
      for (int i = 0; i < 3; i++) x[i] = d50[i] * v[0];
      return;
    }
    for (int i = 0; i < 9; i++) m[i] = p->mat[i];
    mul3(m, v, x);
    return;
  }
  float o[4];
  lut_run(&p->a2b, c, o);
  if (p->a2b.xyz) for (int i = 0; i < 3; i++) x[i] = o[i] * 65535.0 / 32768;
  else {
    double lab[3] = {BD_MIN(o[0] * p->a2b.lk, 100), o[1] * p->a2b.ls - p->a2b.lb, o[2] * p->a2b.ls - p->a2b.lb};
    lab_xyz(lab, x);
  }
}
static void icc_from_xyz(const BdIcc *p, const double x[3], float *c) {
  if (p->is_mat) {
    double v[3], m[9];
    for (int i = 0; i < 9; i++) m[i] = p->inv[i];
    if (p->gray) v[0] = x[1];
    else mul3(m, x, v);
    for (int i = 0; i < (p->gray ? 1 : 3); i++) {                        /* the curve backwards */
      const float *u = p->trc[i];
      int a = 0, b = 1023;
      while (b - a > 1) {
        int k = (a + b) / 2;
        if (u[k] <= v[i]) a = k;
        else b = k;
      }
      double d = u[b] - u[a];
      c[i] = clamp01((float)((a + (d > 0 ? BD_CLAMP((v[i] - u[a]) / d, 0, 1) : 0)) / 1023));
    }
    return;
  }
  float v[3];
  if (p->b2a.xyz) for (int i = 0; i < 3; i++) v[i] = (float)(x[i] * 32768 / 65535);
  else {
    double lab[3];
    xyz_lab(x, lab);
    v[0] = (float)(lab[0] / p->b2a.lk);
    v[1] = (float)((lab[1] + p->b2a.lb) / p->b2a.ls);
    v[2] = (float)((lab[2] + p->b2a.lb) / p->b2a.ls);
  }
  lut_run(&p->b2a, v, c);
}
static const uint8_t *icc_tag(const uint8_t *d, size_t n, const char *sig, uint32_t *len) {
  uint32_t c = r32(d + 128);
  for (uint32_t i = 0; i < c && 132 + 12 * (size_t)(i + 1) <= n; i++) {
    const uint8_t *e = d + 132 + 12 * i;
    if (memcmp(e, sig, 4)) continue;
    uint32_t o = r32(e + 4), l = r32(e + 8);
    if (o > n || l > n - o || l < 8) return NULL;
    *len = l;
    return d + o;
  }
  return NULL;
}
void bd_icc_free(BdIcc *p) {
  if (!p) return;
  lut_free(&p->a2b);
  lut_free(&p->b2a);
  free(p);
}
BdIcc *bd_icc_open(const uint8_t *d, size_t n) {
  if (!d || n < 160 || n > 0x7fffffff || memcmp(d + 36, "acsp", 4)) return NULL;
  uint32_t sp = r32(d + 16), pcs = r32(d + 20), l, k;
  BdIcc *p = bd_alloc(sizeof *p);
  p->n = sp == 0x434D594B ? 4 : sp == 0x52474220 ? 3 : sp == 0x47524159 ? 1 : 0;       /* CMYK, RGB, GRAY */
  p->output = !memcmp(d + 12, "prtr", 4);
  const uint8_t *t, *x = icc_tag(d, n, "desc", &l);
  if (x && l > 28 && !memcmp(x, "mluc", 4)) {
    uint32_t c = r32(x + 8), best = 16, z = 0;
    for (uint32_t i = 0; i < c && 28 + 12 * i <= l; i++) if (!memcmp(x + 16 + 12 * i, "enUS", 4)) best = 16 + 12 * i;
    uint32_t sl = r32(x + best + 4), so = r32(x + best + 8);
    for (uint32_t i = 0; so <= l && i + 2 <= sl && so + i + 2 <= l && z < sizeof p->name - 5; i += 2) if (r16(x + so + i)) z += (uint32_t)bd_utf8_encode(r16(x + so + i), p->name + z);
  } else if (x && l > 12) {
    uint32_t z = 0;
    for (uint32_t i = 12; i < l && x[i] && z < sizeof p->name - 1; i++) if (x[i] >= 32 && x[i] < 127) p->name[z++] = (char)x[i];
  }
  if (!p->name[0]) bd_copy(p->name, sizeof p->name, "ICC profile");
  int xyz = pcs == 0x58595A20;
  if (!p->n || (!xyz && pcs != 0x4C616220)) goto bad;
  static const char *const as[] = {"A2B1", "A2B0", "A2B2"}, *const bs[] = {"B2A1", "B2A0", "B2A2"};
  int got = 0;
  for (int i = 0; i < 3 && !(got & 1); i++) if ((t = icc_tag(d, n, as[i], &l)) && lut_read(&p->a2b, t, l, xyz, 1)) {
      if (p->a2b.nin == p->n) got |= 1;
      else lut_free(&p->a2b);
    }
  for (int i = 0; i < 3 && !(got & 2); i++) if ((t = icc_tag(d, n, bs[i], &l)) && lut_read(&p->b2a, t, l, xyz, 0)) {
      if (p->b2a.nout == p->n) got |= 2;
      else lut_free(&p->b2a);
    }
  if (got != 3) {                                                        /* curves and a matrix */
    static const char *const cs[] = {"rTRC", "gTRC", "bTRC"}, *const ms[] = {"rXYZ", "gXYZ", "bXYZ"};
    if (p->n == 4) goto bad;
    p->is_mat = 1;
    p->gray = p->n == 1;
    for (int i = 0; i < (p->gray ? 1 : 3); i++) {
      if (!(t = icc_tag(d, n, p->gray ? "kTRC" : cs[i], &l)) || !icc_curve(t, l, p->trc[i], 1024)) goto bad;
      if (p->gray) break;
      if (!(t = icc_tag(d, n, ms[i], &k)) || k < 20) goto bad;
      for (int q = 0; q < 3; q++) p->mat[3 * q + i] = (float)((int32_t)r32(t + 8 + 4 * q) / 65536.0);
    }
    if (!p->gray) {
      const float *m = p->mat;
      double dt = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
      if (fabs(dt) < 1e-9) goto bad;
      for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) {
          int a = (c + 1) % 3, b = (c + 2) % 3, e = (r + 1) % 3, f = (r + 2) % 3;
          p->inv[3 * r + c] = (float)((m[3 * a + e] * m[3 * b + f] - m[3 * a + f] * m[3 * b + e]) / dt);
        }
    }
  }
  if (p->n == 4) {                                                       /* black as the perceptual table prints it */
    static const double black[3] = {0, 0, 0};
    float c[4];
    double a[3];
    Lut rel = p->b2a, per;
    if (!(t = icc_tag(d, n, "B2A0", &l)) || !lut_read(&per, t, l, xyz, 0)) memset(&per, 0, sizeof per);
    if (per.nout == 4) p->b2a = per;
    icc_from_xyz(p, black, c);
    p->b2a = rel;
    lut_free(&per);
    icc_xyz(p, c, a);
    double y = BD_CLAMP(a[1], 0, 0.18);
    for (int i = 0; i < 3; i++) p->bp[i] = d50[i] * y;
  }
  return p;
bad:
  bd_icc_free(p);
  return NULL;
}
int bd_icc_channels(const BdIcc *p) {
  return p->n;
}
const char *bd_icc_name(const BdIcc *p) {
  return p->name;
}
static void bpc(double x[3], const double from[3], const double to[3]) {
  for (int i = 0; i < 3; i++) {
    double a = (d50[i] - to[i]) / (d50[i] - from[i]);
    x[i] = BD_MAX(d50[i] + (x[i] - d50[i]) * a, 0);
  }
}
void bd_icc_to_rgb(const BdIcc *p, const float *c, float rgb[3]) {
  static const double zero[3] = {0, 0, 0};
  double x[3];
  icc_xyz(p, c, x);
  bpc(x, p->bp, zero);
  xyz_srgb(x, rgb);
}
void bd_icc_from_rgb(const BdIcc *p, const float rgb[3], float *c) {
  static const double zero[3] = {0, 0, 0};
  double x[3];
  srgb_xyz(rgb, x);
  bpc(x, zero, p->bp);
  icc_from_xyz(p, x, c);
}
/* ── profiles made here ── */
static void icc_text(BdBuf *b, const char *s) {                          /* a 'desc' of version 2 */
  static const uint8_t z[78] = {0};
  uint32_t n = (uint32_t)strlen(s) + 1;
  bd_buf_put(b, "desc\0\0\0\0", 8);
  w32(b, n);
  bd_buf_put(b, s, n);
  bd_buf_put(b, z, 78);
}
static void icc_s15(BdBuf *b, const double v[3]) {
  bd_buf_put(b, "XYZ \0\0\0\0", 8);
  for (int i = 0; i < 3; i++) w32(b, (uint32_t)(int32_t)lround(v[i] * 65536));
}
typedef struct {
  char sig[5];
  int from;                            /* >= 0: the same data as an earlier tag */
  BdBuf b;
} IccTag;
static uint8_t *icc_build(const char *cls, const char *space, const char *pcs, IccTag *t, int n, size_t *len) {
  BdBuf o = {0};
  static const uint8_t z[44] = {0};
  uint32_t off = 132 + 12 * (uint32_t)n, at[24];
  for (int i = 0; i < n; i++) {
    while (t[i].b.n & 3) bd_buf_put(&t[i].b, z, 1);
    if (t[i].from >= 0) at[i] = at[t[i].from];
    else at[i] = off, off += (uint32_t)t[i].b.n;
  }
  w32(&o, off);
  w32(&o, 0);
  w32(&o, 0x02400000);
  bd_buf_put(&o, cls, 4);
  bd_buf_put(&o, space, 4);
  bd_buf_put(&o, pcs, 4);
  static const uint16_t date[6] = {2026, 1, 1, 0, 0, 0};
  for (int i = 0; i < 6; i++) w16(&o, date[i]);
  bd_buf_put(&o, "acsp", 4);
  bd_buf_put(&o, z, 24);
  w32(&o, 1);                                                            /* relative colorimetric */
  for (int i = 0; i < 3; i++) w32(&o, (uint32_t)lround(d50[i] * 65536));
  bd_buf_put(&o, z, 44);
  bd_buf_put(&o, z, 4);
  o.n = 128;
  w32(&o, (uint32_t)n);
  for (int i = 0; i < n; i++) {
    bd_buf_put(&o, t[i].sig, 4);
    w32(&o, at[i]);
    w32(&o, (uint32_t)t[t[i].from >= 0 ? t[i].from : i].b.n);
  }
  for (int i = 0; i < n; i++) if (t[i].from < 0) bd_buf_put(&o, t[i].b.s, (size_t)t[i].b.n);
  for (int i = 0; i < n; i++) bd_buf_free(&t[i].b);
  *len = (size_t)o.n;
  return (uint8_t *)o.s;
}
static void icc_common(IccTag *t, const char *name) {
  memset(t, 0, 24 * sizeof *t);
  for (int i = 0; i < 24; i++) t[i].from = -1;
  memcpy(t[0].sig, "desc", 4);
  icc_text(&t[0].b, name);
  memcpy(t[1].sig, "cprt", 4);
  bd_buf_put(&t[1].b, "text\0\0\0\0No copyright, use freely", 33);
  memcpy(t[2].sig, "wtpt", 4);
  icc_s15(&t[2].b, d50);
}
static uint8_t *icc_srgb(size_t *n) {
  IccTag t[24];
  icc_common(t, "sRGB (bDesign)");
  static const char *const c[] = {"rXYZ", "gXYZ", "bXYZ", "rTRC", "gTRC", "bTRC"};
  for (int i = 0; i < 6; i++) {
    IccTag *q = &t[3 + i];
    memcpy(q->sig, c[i], 4);
    if (i < 3) icc_s15(&q->b, (const double[3]) {
      srgb_m[i], srgb_m[3 + i], srgb_m[6 + i]
    });
    else if (i > 3) q->from = 6;
    else {
      bd_buf_put(&q->b, "curv\0\0\0\0", 8);
      w32(&q->b, 1024);
      for (int k = 0; k < 1024; k++) w16(&q->b, (uint32_t)lround(srgb_lin(k / 1023.0) * 65535));
    }
  }
  return icc_build("mntr", "RGB ", "XYZ ", t, 9, n);
}
static void generic_rgb(const float c[4], float rgb[3]);
static void generic_lab(const double c[4], double lab[3]) {
  float f[4], rgb[3];
  double x[3];
  for (int i = 0; i < 4; i++) f[i] = clamp01((float)c[i]);
  generic_rgb(f, rgb);
  srgb_xyz(rgb, x);
  xyz_lab(x, lab);
}
/* Ink amounts for a Lab colour: black from the lightness, then C, M, Y by Gauss-Newton. */
static void generic_solve(const double want[3], double c[4]) {
  double chroma = hypot(want[1], want[2]), best = 1e18, k0 = pow(BD_CLAMP((78 - want[0]) / 78, 0, 1), 1.6) * BD_CLAMP(1 - chroma / 90, 0, 1);
  double start = BD_CLAMP(1 - want[0] / 100, 0, 1);
  for (int tr = 0; tr < 5 && best > 1; tr++) {
    double v[4] = {start, start, start, BD_MIN(k0 + tr * 0.2, 1)}, lab[3], l2[3], e = 1e18;
    if (want[0] < 1) v[3] = 1;
    for (int it = 0; it < 14; it++) {
      double J[3][3], r[3];
      generic_lab(v, lab);
      e = 0;
      for (int i = 0; i < 3; i++) r[i] = want[i] - lab[i], e += r[i] * r[i];
      if (e < best) {
        best = e;
        memcpy(c, v, sizeof v);
      }
      if (e < 0.01) break;
      for (int k = 0; k < 3; k++) {
        double h = v[k] > 0.5 ? -0.02 : 0.02, s = v[k];
        v[k] += h;
        generic_lab(v, l2);
        v[k] = s;
        for (int i = 0; i < 3; i++) J[i][k] = (l2[i] - lab[i]) / h;
      }
      double A[3][4] = {{0}};
      for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++) for (int q = 0; q < 3; q++) A[i][k] += J[q][i] * J[q][k];
        A[i][i] += 20;
        for (int q = 0; q < 3; q++) A[i][3] += J[q][i] * r[q];
      }
      for (int i = 0; i < 3; i++) for (int k = i + 1; k < 3; k++) {
          double f = A[k][i] / A[i][i];
          for (int q = i; q < 4; q++) A[k][q] -= f * A[i][q];
        }
      double s2 = A[2][3] / A[2][2], s1 = (A[1][3] - A[1][2] * s2) / A[1][1], s0 = (A[0][3] - A[0][2] * s2 - A[0][1] * s1) / A[0][0];
      v[0] = BD_CLAMP(v[0] + s0, 0, 1);
      v[1] = BD_CLAMP(v[1] + s1, 0, 1);
      v[2] = BD_CLAMP(v[2] + s2, 0, 1);
    }
  }
}
/* The colours this program shows for CMYK without a profile, as a printer profile: an
 * export that needs one always has one.  It describes no real press. */
static const BdBlob *generic_cmyk(void) {
  static BdBlob b;
  if (b.len) return &b;
  IccTag t[24];
  icc_common(t, "bDesign Generic CMYK");
  static const char *const s[] = {"A2B0", "A2B1", "A2B2", "B2A0", "B2A1", "B2A2", "gamt"};
  for (int i = 0; i < 7; i++) {
    IccTag *q = &t[3 + i];
    int a2b = i < 3, g = a2b ? 9 : 17, ni = i == 6 || !a2b ? 3 : 4, no = i == 6 ? 1 : a2b ? 3 : 4, cells = 1;
    memcpy(q->sig, s[i], 4);
    if (i == 1 || i == 2) q->from = 3;
    if (i == 4 || i == 5) q->from = 6;
    if (q->from >= 0) continue;
    if (i == 6) g = 2;
    bd_buf_put(&q->b, "mft2\0\0\0\0", 8);
    uint8_t h[4] = {(uint8_t)ni, (uint8_t)no, (uint8_t)g, 0};
    bd_buf_put(&q->b, h, 4);
    for (int k = 0; k < 9; k++) w32(&q->b, k % 4 ? 0 : 65536);
    w16(&q->b, 2);
    w16(&q->b, 2);
    for (int k = 0; k < ni; k++) w16(&q->b, 0), w16(&q->b, 65535);
    for (int k = 0; k < ni; k++) cells *= g;
    for (int k = 0; k < cells; k++) {
      double v[4], o[4] = {0, 0, 0, 0};
      for (int j = ni - 1, r = k; j >= 0; j--, r /= g) v[j] = (double)(r % g) / (g - 1);
      if (i == 6) w16(&q->b, 0);
      else if (a2b) {
        generic_lab(v, o);
        w16(&q->b, (uint32_t)BD_CLAMP(lround(o[0] * 652.8), 0, 65535));
        for (int j = 1; j < 3; j++) w16(&q->b, (uint32_t)BD_CLAMP(lround((o[j] + 128) * 256), 0, 65535));
      } else {
        double lab[3] = {BD_MIN(v[0] * 65535 / 652.8, 100), v[1] * 65535 / 256 - 128, v[2] * 65535 / 256 - 128};
        generic_solve(lab, o);
        for (int j = 0; j < 4; j++) w16(&q->b, (uint32_t)lround(o[j] * 65535));
      }
    }
    for (int k = 0; k < no; k++) w16(&q->b, 0), w16(&q->b, 65535);
  }
  b.bytes = icc_build("prtr", "CMYK", "Lab ", t, 10, &b.len);
  b.refs = 1;
  return &b;
}
/* ── the profile of the document in use ── */
static BdIcc *proof;
static BdBlob *proof_blob;
void bd_proof(const BdDoc *d) {
  BdBlob *b = d ? d->icc : NULL;
  if (b == proof_blob) return;
  bd_icc_free(proof);
  blob_unref(proof_blob);
  proof_blob = b;
  proof = NULL;
  for (int i = 0; d && i < d->nimage; i++) {                             /* show CMYK pictures again */
    BdBlob *m = d->image[i].blob;
    if (m->cmyk) for (; m->nmip; m->nmip--) free(m->mip[m->nmip - 1].px);
  }
  if (!b) return;
  b->refs++;
  proof = bd_icc_open(b->bytes, b->len);
}
const char *bd_profile_name(const BdDoc *d) {
  bd_proof(d);
  return proof ? proof->name : NULL;
}
int bd_doc_profile(BdDoc *d, const uint8_t *data, size_t n) {            /* 0: not a printer's CMYK profile; data NULL removes it */
  if (data) {
    BdIcc *p = bd_icc_open(data, n);
    int ok = p && p->n == 4 && !p->is_mat;
    bd_icc_free(p);
    if (!ok) return 0;
  }
  blob_unref(d->icc);
  d->icc = NULL;
  if (!data) return 1;
  d->icc = bd_alloc(sizeof *d->icc);
  d->icc->refs = 1;
  d->icc->len = n;
  d->icc->bytes = bd_alloc(n);
  memcpy(d->icc->bytes, data, n);
  return 1;
}
void bd_cmyk_rgb(const float c[4], float rgb[3]) {
  if (proof) bd_icc_to_rgb(proof, c, rgb);
  else generic_rgb(c, rgb);
}
/* sRGB pixels to CMYK (or an embedded RGB to sRGB) through a table of 33 steps. */
static float *cube_make(const BdIcc *p, int to_cmyk) {
  int no = to_cmyk ? 4 : 3;
  float *t = bd_alloc((size_t)(33 * 33 * 33 * no) * sizeof *t);
  for (int i = 0; i < 33 * 33 * 33; i++) {
    float v[3] = {(float)(i / 1089) / 32, (float)(i / 33 % 33) / 32, (float)(i % 33) / 32};
    if (to_cmyk) bd_icc_from_rgb(p, v, t + i * no);
    else bd_icc_to_rgb(p, v, t + i * no);
  }
  return t;
}
static const int cube_grid[3] = {33, 33, 33};
/* What a picture file says about its colours: channels of a JPEG, Adobe's inverted CMYK, an embedded profile (malloc'd). */
static int picture_info(const BdBlob *b, int *inverted, uint8_t **icc, size_t *len) {
  const uint8_t *d = b->bytes, *e = d + b->len;
  int comps = 0;
  BdBuf o = {0};
  *inverted = 0;
  if (b->len > 8 && d[0] == 0xFF && d[1] == 0xD8) {
    for (const uint8_t *p = d + 2; p + 4 <= e && p[0] == 0xFF;) {
      if (p[1] == 0xFF) {
        p++;
        continue;
      }
      uint32_t l = r16(p + 2);
      const uint8_t *q = p + 4;
      if (p[1] == 0xDA || l < 2 || p + 2 + l > e) break;
      if (p[1] >= 0xC0 && p[1] <= 0xCF && p[1] != 0xC4 && p[1] != 0xC8 && p[1] != 0xCC && l >= 8) comps = q[5];
      if (p[1] == 0xEE && l >= 14 && !memcmp(q, "Adobe", 5)) *inverted = 1;
      if (p[1] == 0xE2 && l > 16 && !memcmp(q, "ICC_PROFILE", 12)) bd_buf_put(&o, q + 14, l - 16);
      p += 2 + l;
    }
  } else if (b->len > 8 && !memcmp(d, "\x89PNG", 4)) {
    for (const uint8_t *p = d + 8; p + 12 <= e;) {
      uint32_t l = r32(p);
      if (l > (size_t)(e - p) - 12 || !memcmp(p + 4, "IDAT", 4)) break;
      if (!memcmp(p + 4, "iCCP", 4)) {
        uint32_t k = 0;
        int n = 0;
        while (k < l && p[8 + k]) k++;
        char *z = k + 2 < l ? stbi_zlib_decode_malloc((const char *)p + 8 + k + 2, (int)(l - k - 2), &n) : NULL;
        if (z) bd_buf_put(&o, z, (size_t)n);
        free(z);
      }
      p += 12 + l;
    }
  }
  *icc = (uint8_t *)o.s;
  *len = (size_t)o.n;
  return comps;
}

/* ════════ raster ════════ */
void bd_canvas_init(BdCanvas *c, int w, int h) {
  w = BD_MAX(w, 1);
  h = BD_MAX(h, 1);
  if (c->w != w || c->h != h || !c->px) {
    free(c->px);
    c->px = bd_alloc((size_t)w * (size_t)h * 4);
  }
  c->w = w;
  c->h = h;
  c->cx0 = c->cy0 = 0;
  c->cx1 = w;
  c->cy1 = h;
}
void bd_canvas_free(BdCanvas *c) {
  free(c->px);
  memset(c, 0, sizeof *c);
}
void bd_canvas_clip(BdCanvas *c, int x0, int y0, int x1, int y1) {
  c->cx0 = BD_CLAMP(x0, 0, c->w);
  c->cy0 = BD_CLAMP(y0, 0, c->h);
  c->cx1 = BD_CLAMP(x1, c->cx0, c->w);
  c->cy1 = BD_CLAMP(y1, c->cy0, c->h);
}
BdInk bd_ink(float r, float g, float b, float a) {
  BdInk k;
  memset(&k, 0, offsetof(BdInk, lut));
  k.r = r;
  k.g = g;
  k.b = b;
  k.a = a;
  k.mip = NULL;
  return k;
}
BdInk bd_ink_hex(uint32_t c, float a) {
  return bd_ink((float)(c >> 16 & 255) / 255, (float)(c >> 8 & 255) / 255, (float)(c & 255) / 255, a);
}

static inline void blend(uint8_t *d, int r, int g, int b, float a) {
  if (a <= 0.002f) return;
  if (d[3] == 255) {
    int k = (int)(a * 256 + 0.5f);
    d[0] = (uint8_t)(d[0] + ((((r - d[0]) * k) + 128) >> 8));
    d[1] = (uint8_t)(d[1] + ((((g - d[1]) * k) + 128) >> 8));
    d[2] = (uint8_t)(d[2] + ((((b - d[2]) * k) + 128) >> 8));
    return;
  }
  float da = d[3] / 255.0f, oa = a + da * (1 - a);
  d[0] = (uint8_t)((r * a + d[0] * da * (1 - a)) / oa + 0.5f);
  d[1] = (uint8_t)((g * a + d[1] * da * (1 - a)) / oa + 0.5f);
  d[2] = (uint8_t)((b * a + d[2] * da * (1 - a)) / oa + 0.5f);
  d[3] = (uint8_t)(oa * 255 + 0.5f);
}
/* Colour of an ink at a pixel; returns its alpha 0..1 (without ink->a). */
static inline float ink_at(const BdInk *k, double x, double y, int *r, int *g, int *b) {
  double u = k->inv.a * x + k->inv.c * y + k->inv.e, v = k->inv.b * x + k->inv.d * y + k->inv.f;
  if (k->kind < 3) {
    double t = k->kind == 1 ? u : sqrt(u * u + v * v);
    uint32_t c = k->lut[t <= 0 ? 0 : t >= 1 ? 255 : (int)(t * 255 + 0.5)];
    *r = (int)(c >> 16 & 255);
    *g = (int)(c >> 8 & 255);
    *b = (int)(c & 255);
    return 1;
  }
  const BdMip *m = k->mip;
  u -= 0.5;
  v -= 0.5;
  if (u < -0.5 - 1e-6 || v < -0.5 - 1e-6 || u > m->w - 0.5 + 1e-6 || v > m->h - 0.5 + 1e-6) return 0;
  u = BD_CLAMP(u, 0, m->w - 1);
  v = BD_CLAMP(v, 0, m->h - 1);
  int x0 = (int)u, y0 = (int)v, x1 = BD_MIN(x0 + 1, m->w - 1), y1 = BD_MIN(y0 + 1, m->h - 1);
  int fx = (int)((u - x0) * 256), fy = (int)((v - y0) * 256);
  const uint8_t *p00 = m->px + 4 * ((size_t)y0 * (size_t)m->w + (size_t)x0), *p10 = m->px + 4 * ((size_t)y0 * (size_t)m->w + (size_t)x1);
  const uint8_t *p01 = m->px + 4 * ((size_t)y1 * (size_t)m->w + (size_t)x0), *p11 = m->px + 4 * ((size_t)y1 * (size_t)m->w + (size_t)x1);
  int o[4];
  for (int i = 0; i < 4; i++) o[i] = ((p00[i] * (256 - fx) + p10[i] * fx) * (256 - fy) + (p01[i] * (256 - fx) + p11[i] * fx) * fy) >> 16;
  *r = o[0];
  *g = o[1];
  *b = o[2];
  return (float)o[3] / 255;
}

/* Signed-area accumulation: every edge adds its coverage, a running sum per row gives the
 * winding-weighted area.  Outlines of one orientation that overlap clamp to 1. */
typedef struct {
  int x, y, w, h;
  float *a;
  int *lo, *hi;
} Acc;
static float *acc_buf;
static size_t acc_cap;
static int *acc_row;
static int acc_rows;
static int acc_begin(Acc *A, int x0, int y0, int x1, int y1) {
  A->x = x0;
  A->y = y0;
  A->w = x1 - x0;
  A->h = y1 - y0;
  if (A->w <= 0 || A->h <= 0) return 0;
  size_t n = (size_t)(A->w + 2) * (size_t)A->h;
  if (n > acc_cap) {
    free(acc_buf);
    acc_buf = bd_alloc(n * sizeof(float));
    acc_cap = n;
  }  /* kept zeroed */
  if (A->h * 2 > acc_rows) {
    free(acc_row);
    acc_rows = A->h * 2;
    acc_row = bd_alloc((size_t)acc_rows * sizeof(int));
  }
  A->a = acc_buf;
  A->lo = acc_row;
  A->hi = acc_row + A->h;
  for (int i = 0; i < A->h; i++) {
    A->lo[i] = A->w;
    A->hi[i] = -1;
  }
  return 1;
}
static void acc_line(Acc *A, double ax, double ay, double bx, double by) {
  ax -= A->x;
  bx -= A->x;
  ay -= A->y;
  by -= A->y;
  if (ay == by) return;
  double dir = 1;
  if (ay > by) {
    double t = ax;
    ax = bx;
    bx = t;
    t = ay;
    ay = by;
    by = t;
    dir = -1;
  }
  if (by <= 0 || ay >= A->h) return;
  double k = (bx - ax) / (by - ay), x = ax;
  if (ay < 0) {
    x -= ay * k;
    ay = 0;
  }
  if (by > A->h) by = A->h;
  for (int y = (int)ay; y < A->h && y < by; y++) {
    float *row = A->a + (size_t)y * (size_t)(A->w + 2);
    double dy = BD_MIN(y + 1, by) - BD_MAX(y, ay);
    if (dy <= 0) continue;
    double xn = x + k * dy, d = dy * dir, x0 = BD_MIN(x, xn), x1 = BD_MAX(x, xn);
    x = xn;
    x0 = BD_CLAMP(x0, 0, A->w);
    x1 = BD_CLAMP(x1, 0, A->w);
    int i0 = (int)x0, i1 = (int)ceil(x1);
    if (i0 < A->lo[y]) A->lo[y] = i0;
    if (i1 <= i0 + 1) {
      double mid = 0.5 * (x0 + x1) - i0;
      row[i0] += (float)(d - d * mid);
      row[i0 + 1] += (float)(d * mid);
      if (i0 + 1 > A->hi[y]) A->hi[y] = i0 + 1;
    } else {
      double s = 1 / (x1 - x0), f0 = x0 - i0, a0 = 0.5 * s * (1 - f0) * (1 - f0), f1 = x1 - i1 + 1, am = 0.5 * s * f1 * f1;
      row[i0] += (float)(d * a0);
      if (i1 == i0 + 2) row[i0 + 1] += (float)(d * (1 - a0 - am));
      else {
        double a1 = s * (1.5 - f0);
        row[i0 + 1] += (float)(d * (a1 - a0));
        for (int i = i0 + 2; i < i1 - 1; i++) row[i] += (float)(d * s);
        double a2 = a1 + (i1 - i0 - 3) * s;
        row[i1 - 1] += (float)(d * (1 - a2 - am));
      }
      row[i1] += (float)(d * am);
      if (i1 > A->hi[y]) A->hi[y] = i1;
    }
  }
}
static void acc_path(Acc *A, const BdPath *p) {
  for (int s = 0; s < p->ns; s++) {
    int a = p->start[s], b = s + 1 < p->ns ? p->start[s + 1] : p->n;
    for (int i = a; i < b; i++) {
      int j = i + 1 < b ? i + 1 : a;
      acc_line(A, p->p[i].x, p->p[i].y, p->p[j].x, p->p[j].y);
    }
  }
}
static void acc_paint(Acc *A, BdCanvas *c, const BdInk *k) {
  int r = (int)(k->r * 255 + 0.5f), g = (int)(k->g * 255 + 0.5f), b = (int)(k->b * 255 + 0.5f);
  for (int y = 0; y < A->h; y++) {
    if (A->hi[y] < 0) continue;
    float *row = A->a + (size_t)y * (size_t)(A->w + 2), sum = 0;
    uint8_t *d = c->px + 4 * ((size_t)(A->y + y) * (size_t)c->w + (size_t)(A->x + A->lo[y]));
    int end = BD_MIN(A->hi[y] + 1, A->w);
    for (int x = A->lo[y]; x < end; x++, d += 4) {
      sum += row[x];
      float v = fabsf(sum);
      if (v > 1) v = 1;
      if (v < 0.002f) continue;
      if (!k->kind) blend(d, r, g, b, v * k->a);
      else {
        int R = 0, G = 0, B = 0;
        float al = ink_at(k, A->x + x + 0.5, A->y + y + 0.5, &R, &G, &B);
        blend(d, R, G, B, al * v * k->a);
      }
    }
    memset(row + A->lo[y], 0, (size_t)(A->hi[y] - A->lo[y] + 1) * sizeof(float));
  }
}
static int path_box(const BdPath *p, double grow, const BdCanvas *c, int o[4]) {
  if (!p->n) return 0;
  double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
  for (int i = 0; i < p->n; i++) {
    x0 = BD_MIN(x0, p->p[i].x);
    x1 = BD_MAX(x1, p->p[i].x);
    y0 = BD_MIN(y0, p->p[i].y);
    y1 = BD_MAX(y1, p->p[i].y);
  }
  if (!(x1 - x0 < 1e9 && y1 - y0 < 1e9)) return 0;
  o[0] = (int)BD_MAX(floor(x0 - grow), c->cx0);
  o[1] = (int)BD_MAX(floor(y0 - grow), c->cy0);
  o[2] = (int)BD_MIN(ceil(x1 + grow), c->cx1);
  o[3] = (int)BD_MIN(ceil(y1 + grow), c->cy1);
  return o[2] > o[0] && o[3] > o[1];
}
void bd_fill(BdCanvas *c, const BdPath *p, const BdInk *k) {
  int o[4];
  Acc A;
  if (!path_box(p, 0, c, o) || !acc_begin(&A, o[0], o[1], o[2], o[3])) return;
  acc_path(&A, p);
  acc_paint(&A, c, k);
}
static void acc_poly(Acc *A, const BdPt *q, int n) {
  double s = 0;
  for (int i = 0; i < n; i++) s += q[i].x * q[(i + 1) % n].y - q[(i + 1) % n].x * q[i].y;
  for (int i = 0; i < n; i++) {
    BdPt a = q[i], b = q[(i + 1) % n];
    if (s >= 0) acc_line(A, a.x, a.y, b.x, b.y);
    else acc_line(A, b.x, b.y, a.x, a.y);
  }
}
static void acc_stroke(Acc *A, const BdPath *p, double hw) {
  for (int s = 0; s < p->ns; s++) {
    int a = p->start[s], b = s + 1 < p->ns ? p->start[s + 1] : p->n, closed = p->closed[s];
    BdPt prev = {0, 0}, first = {0, 0}, P0 = {0, 0};
    int have = 0;
    int n = b - a, segs = closed ? n : n - 1;
    for (int i = 0; i <= segs; i++) {
      BdPt q = p->p[a + i % n], r = p->p[a + (i + 1) % n];
      BdPt nn = first;
      if (i < segs) {
        double dx = r.x - q.x, dy = r.y - q.y, l = sqrt(dx * dx + dy * dy);
        if (l < 1e-9) continue;
        nn = (BdPt) {
          -dy / l * hw, dx / l * hw
        };
        BdPt quad[4] = {{q.x + nn.x, q.y + nn.y}, {r.x + nn.x, r.y + nn.y}, {r.x - nn.x, r.y - nn.y}, {q.x - nn.x, q.y - nn.y}};
        acc_poly(A, quad, 4);
      } else if (!closed || !have) break;
      else q = P0;
      if (have) {
        double cr = prev.x * nn.y - prev.y * nn.x, dt = prev.x * nn.x + prev.y * nn.y, sg = cr > 0 ? -1 : 1, den = hw * hw + dt;
        if (fabs(cr) > 1e-9 * hw * hw) {
          BdPt t[4] = {q, {q.x + sg * prev.x, q.y + sg * prev.y}, {0, 0}, {q.x + sg * nn.x, q.y + sg * nn.y}};
          if (den > hw * hw * 0.125) {                    /* mitre limit 4 */
            double m = sg * hw * hw / den;
            t[2] = (BdPt) {
              q.x + (prev.x + nn.x) * m, q.y + (prev.y + nn.y) * m
            };
            acc_poly(A, t, 4);
          } else {
            t[2] = t[3];
            acc_poly(A, t, 3);
          }
        }
      } else {
        first = nn;
        P0 = q;
      }
      prev = nn;
      have = 1;
    }
  }
}
void bd_stroke(BdCanvas *c, const BdPath *p, double w, const BdInk *ink) {
  int o[4];
  Acc A;
  BdInk k = *ink;
  if (w <= 0) return;
  if (w < 1) {
    k.a *= (float)BD_MAX(w, 0.25);  /* hairlines fade instead of vanishing */
    w = 1;
  }
  if (!path_box(p, w * 2 + 1, c, o) || !acc_begin(&A, o[0], o[1], o[2], o[3])) return;
  acc_stroke(&A, p, w / 2);
  acc_paint(&A, c, &k);
}
void bd_dash(const BdPath *in, BdPath *out, double on, double off) {
  bd_path_reset(out);
  if (on + off < 1e-6) return;
  for (int s = 0; s < in->ns; s++) {
    int a = in->start[s], b = s + 1 < in->ns ? in->start[s + 1] : in->n, n = b - a, segs = in->closed[s] ? n : n - 1;
    double left = on;
    int pen = 1;
    if (n) bd_path_move(out, in->p[a].x, in->p[a].y);
    for (int i = 0; i < segs; i++) {
      BdPt q = in->p[a + i], r = in->p[a + (i + 1) % n];
      double l = hypot(r.x - q.x, r.y - q.y), at = 0;
      if (l / (on + off) > 20000) return;
      while (l - at > left) {
        at += left;
        BdPt m = {q.x + (r.x - q.x) * at / l, q.y + (r.y - q.y) * at / l};
        if (pen) bd_path_line(out, m.x, m.y);
        else bd_path_move(out, m.x, m.y);
        pen = !pen;
        left = pen ? on : off;
      }
      left -= l - at;
      if (pen) bd_path_line(out, r.x, r.y);
    }
  }
}
void bd_rect(BdCanvas *c, double x, double y, double w, double h, const BdInk *k) {
  BdPt q[4] = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
  int st = 0;
  uint8_t cl = 1;
  BdPath p = {q, 4, 4, &st, 1, 1, &cl, 1};
  bd_fill(c, &p, k);
}
void bd_line(BdCanvas *c, double x0, double y0, double x1, double y1, double w, const BdInk *k) {
  BdPt q[2] = {{x0, y0}, {x1, y1}};
  int st = 0;
  uint8_t cl = 0;
  BdPath p = {q, 2, 2, &st, 1, 1, &cl, 1};
  bd_stroke(c, &p, w, k);
}

void bd_mask_init(BdMask *m, int x, int y, int w, int h) {
  m->x = x;
  m->y = y;
  m->w = BD_MAX(w, 1);
  m->h = BD_MAX(h, 1);
  m->v = bd_alloc((size_t)m->w * (size_t)m->h * sizeof(float));
}
void bd_mask_free(BdMask *m) {
  free(m->v);
  memset(m, 0, sizeof *m);
}
void bd_mask_add(BdMask *m, const BdPath *p) {
  BdCanvas c = {0};
  c.cx0 = m->x;
  c.cy0 = m->y;
  c.cx1 = m->x + m->w;
  c.cy1 = m->y + m->h;
  int o[4];
  Acc A;
  if (!path_box(p, 0, &c, o) || !acc_begin(&A, o[0], o[1], o[2], o[3])) return;
  acc_path(&A, p);
  for (int y = 0; y < A.h; y++) {
    if (A.hi[y] < 0) continue;
    float *row = A.a + (size_t)y * (size_t)(A.w + 2), sum = 0, *d = m->v + (size_t)(A.y + y - m->y) * (size_t)m->w + (A.x - m->x);
    for (int x = A.lo[y]; x < BD_MIN(A.hi[y] + 1, A.w); x++) {
      sum += row[x];
      float v = BD_MIN(fabsf(sum), 1);
      d[x] += v * (1 - d[x]);
    }
    memset(row + A.lo[y], 0, (size_t)(A.hi[y] - A.lo[y] + 1) * sizeof(float));
  }
}
static void box_blur(const float *s, float *d, int w, int h, int r) {     /* writes the transpose */
  float k = 1.0f / (float)(2 * r + 1);
  for (int y = 0; y < h; y++) {
    const float *p = s + (size_t)y * (size_t)w;
    float sum = 0;
    for (int x = 0; x < r && x < w; x++) sum += p[x];
    for (int x = 0; x < w; x++) {
      if (x + r < w) sum += p[x + r];
      if (x - r - 1 >= 0) sum -= p[x - r - 1];
      d[(size_t)x * (size_t)h + (size_t)y] = BD_MAX(sum * k, 0);
    }
  }
}
void bd_mask_blur(BdMask *m, double sigma) {
  int r = (int)lround(sigma * 0.94);
  if (r < 1) return;
  float *t = bd_alloc((size_t)m->w * (size_t)m->h * sizeof(float));
  for (int i = 0; i < 3; i++) {
    box_blur(m->v, t, m->w, m->h, r);
    box_blur(t, m->v, m->h, m->w, r);
  }
  free(t);
}
void bd_mask_paint(BdCanvas *c, const BdMask *m, int dx, int dy, const BdInk *k) {
  int r = (int)(k->r * 255 + 0.5f), g = (int)(k->g * 255 + 0.5f), b = (int)(k->b * 255 + 0.5f);
  for (int y = 0; y < m->h; y++) {
    int Y = m->y + y + dy;
    if (Y < c->cy0 || Y >= c->cy1) continue;
    for (int x = BD_MAX(0, c->cx0 - m->x - dx); x < m->w && m->x + x + dx < c->cx1; x++)
      blend(c->px + 4 * ((size_t)Y * (size_t)c->w + (size_t)(m->x + x + dx)), r, g, b, m->v[(size_t)y * (size_t)m->w + (size_t)x] * k->a);
  }
}

typedef struct {
  uint64_t key;
  int x, y, w, h;
  uint8_t *v;
} GlyphBmp;
static GlyphBmp *gcache;
static int gcap, gcount;
static size_t gbytes;
static uint64_t mix(uint64_t h) {
  h ^= h >> 31;
  h *= 0x9E3779B97F4A7C15ull;
  return h ^ h >> 29;
}
static BdMat glyph_mat(double x, double y, double px, int rot) {
  return rot ? (BdMat) {
    0, px, px, 0, x, y
} : (BdMat) {
    px, 0, 0, -px, x, y
  };
}
void bd_glyph(BdCanvas *c, int face, int gid, double x, double y, double px, int rot, const BdInk *k) {
  if (px < 0.4 || x + 4 * px < c->cx0 || x - 4 * px > c->cx1 || y + 4 * px < c->cy0 || y - 4 * px > c->cy1) return;
  static BdPath p;
  if (px > 120 || k->kind) {
    bd_path_reset(&p);
    bd_font_outline(face, gid, &p, glyph_mat(x, y, px, rot), 0.1);
    bd_fill(c, &p, k);
    return;
  }
  double along = rot ? y : x, across = rot ? x : y;
  double fl = floor(along + 0.125);
  int sub = BD_CLAMP((int)((along - fl) * 4 + 0.5), 0, 3), ia = (int)fl, ic = (int)floor(across + 0.5);
  uint64_t key = ((uint64_t)(unsigned)face << 52) | ((uint64_t)(unsigned)gid << 32) | ((uint64_t)(unsigned)(px * 64 + 0.5) << 8) | (uint64_t)(rot ? 4 : 0) | (uint64_t)sub | 128;
  if (gcount * 2 >= gcap || gbytes > (size_t)48 << 20) {
    GlyphBmp *old = gcache;
    int oc = gcap, drop = gbytes > (size_t)48 << 20;
    if (!drop) gcap = gcap ? gcap * 2 : 4096;
    gcache = bd_alloc((size_t)gcap * sizeof *gcache);
    gcount = 0;
    if (drop) gbytes = 0;
    for (int i = 0; i < oc; i++) {
      if (!old[i].key) continue;
      if (drop) {
        free(old[i].v);
        continue;
      }
      uint64_t h = mix(old[i].key);
      while (gcache[h & (uint64_t)(gcap - 1)].key) h++;
      gcache[h & (uint64_t)(gcap - 1)] = old[i];
      gcount++;
    }
    free(old);
  }
  uint64_t h = mix(key);
  GlyphBmp *g;
  while ((g = &gcache[h & (uint64_t)(gcap - 1)])->key && g->key != key) h++;
  if (!g->key) {
    double off = sub / 4.0;
    bd_path_reset(&p);
    bd_font_outline(face, gid, &p, glyph_mat(rot ? 0 : off, rot ? off : 0, px, rot), 0.06);
    g->key = key;
    gcount++;
    BdCanvas big = {0};
    big.cx0 = big.cy0 = -100000;
    big.cx1 = big.cy1 = 100000;
    int o[4];
    Acc A;
    if (path_box(&p, 0, &big, o) && acc_begin(&A, o[0], o[1], o[2], o[3])) {
      acc_path(&A, &p);
      g->x = o[0];
      g->y = o[1];
      g->w = A.w;
      g->h = A.h;
      g->v = bd_alloc((size_t)A.w * (size_t)A.h);
      gbytes += (size_t)A.w * (size_t)A.h;
      for (int yy = 0; yy < A.h; yy++) {
        if (A.hi[yy] < 0) continue;
        float *row = A.a + (size_t)yy * (size_t)(A.w + 2), sum = 0;
        for (int xx = A.lo[yy]; xx < BD_MIN(A.hi[yy] + 1, A.w); xx++) {
          sum += row[xx];
          g->v[yy * A.w + xx] = (uint8_t)(BD_MIN(fabsf(sum), 1) * 255 + 0.5f);
        }
        memset(row + A.lo[yy], 0, (size_t)(A.hi[yy] - A.lo[yy] + 1) * sizeof(float));
      }
    }
  }
  if (!g->v) return;
  int X = (rot ? ic : ia) + g->x, Y = (rot ? ia : ic) + g->y, r = (int)(k->r * 255 + 0.5f), gg = (int)(k->g * 255 + 0.5f), b = (int)(k->b * 255 + 0.5f);
  for (int yy = BD_MAX(0, c->cy0 - Y); yy < g->h && Y + yy < c->cy1; yy++) {
    const uint8_t *s = g->v + yy * g->w;
    for (int xx = BD_MAX(0, c->cx0 - X); xx < g->w && X + xx < c->cx1; xx++)
      if (s[xx]) blend(c->px + 4 * ((size_t)(Y + yy) * (size_t)c->w + (size_t)(X + xx)), r, gg, b, (float)s[xx] / 255 * k->a);
  }
}
static double label(BdCanvas *c, const char *s, double x, double y, double px, int bold, const BdInk *k) {
  int face = bd_font_find("Source Sans 3", bold, 0), cp, gid;
  double x0 = x;
  while ((cp = bd_utf8_decode(&s))) {
    int f = bd_font_for(face, (uint32_t)cp, bold, &gid);
    if (c) bd_glyph(c, f, gid, x, y, px, 0, k);
    x += bd_font_adv(f, gid) * px;
  }
  return x - x0;
}
double bd_label(BdCanvas *c, const char *s, double x, double y, double px, int bold, const BdInk *k) {
  return label(c, s, x, y, px, bold, k);
}
double bd_label_width(const char *s, double px, int bold) {
  return label(NULL, s, 0, 0, px, bold, NULL);
}

/* The subset of SVG path data the icons use: M L H V C Q A(circular) Z, both cases. */
void bd_svg_path(BdPath *p, const char *d, BdMat m, double tol) {
  double x = 0, y = 0, sx = 0, sy = 0, v[7];
  char cmd = 0;
#define T(X, Y) bd_mat_pt(m, X, Y)
  while (*d) {
    while (*d == ' ' || *d == ',') d++;
    if (!*d) break;
    if ((*d >= 'a' && *d <= 'z') || (*d >= 'A' && *d <= 'Z')) cmd = *d++;
    int up = cmd & ~32, rel = cmd & 32, n = up == 'Z' ? 0 : up == 'H' || up == 'V' ? 1 : up == 'C' ? 6 : up == 'Q' ? 4 : up == 'A' ? 7 : 2;
    for (int i = 0; i < n; i++) {
      const char *e;
      while (*d == ' ' || *d == ',') d++;
      v[i] = bd_strtod(d, &e);
      if (e == d) return;
      d = e;
    }
    double ox = rel ? x : 0, oy = rel ? y : 0;
    BdPt q;
    switch (up) {
    case 'M':
      x = sx = ox + v[0];
      y = sy = oy + v[1];
      q = T(x, y);
      bd_path_move(p, q.x, q.y);
      cmd = rel ? 'l' : 'L';
      break;
    case 'L':
      x = ox + v[0];
      y = oy + v[1];
      q = T(x, y);
      bd_path_line(p, q.x, q.y);
      break;
    case 'H':
      x = ox + v[0];
      q = T(x, y);
      bd_path_line(p, q.x, q.y);
      break;
    case 'V':
      y = oy + v[0];
      q = T(x, y);
      bd_path_line(p, q.x, q.y);
      break;
    case 'C':
      bd_path_cubic(p, T(ox + v[0], oy + v[1]), T(ox + v[2], oy + v[3]), T(ox + v[4], oy + v[5]), tol);
      x = ox + v[4];
      y = oy + v[5];
      break;
    case 'Q': {
      double cx = ox + v[0], cy = oy + v[1], ex = ox + v[2], ey = oy + v[3];
      bd_path_cubic(p, T(x + (cx - x) * 2 / 3, y + (cy - y) * 2 / 3), T(ex + (cx - ex) * 2 / 3, ey + (cy - ey) * 2 / 3), T(ex, ey), tol);
      x = ex;
      y = ey;
      break;
    }
    case 'A': {
      double ex = ox + v[5], ey = oy + v[6], r = v[0], dx = ex - x, dy = ey - y, dd = hypot(dx, dy);
      if (dd < 1e-9) break;
      r = BD_MAX(r, dd / 2);
      double h = sqrt(BD_MAX(r * r - dd * dd / 4, 0)) * ((v[3] != 0) == (v[4] != 0) ? -1 : 1), cx = (x + ex) / 2 - dy / dd * h * -1 * -1, cy = (y + ey) / 2 + dx / dd * h;
      double a0 = atan2(y - cy, x - cx), a1 = atan2(ey - cy, ex - cx);
      if (v[4] != 0 && a1 < a0) a1 += 2 * BD_PI;
      if (v[4] == 0 && a1 > a0) a1 -= 2 * BD_PI;
      for (int i = 1; i <= 16; i++) {
        double a = a0 + (a1 - a0) * i / 16;
        q = T(cx + r * cos(a), cy + r * sin(a));
        bd_path_line(p, q.x, q.y);
      }
      x = ex;
      y = ey;
      break;
    }
    case 'Z':
      bd_path_close(p);
      x = sx;
      y = sy;
      break;
    default:
      return;
    }
  }
#undef T
}

/* ── pictures ── */
/* A CMYK JPEG as RGB.  The decoder only offers a rough conversion, but hands out the first
 * component untouched when asked for gray: reading the file four times with another one
 * first gives the real ink values. */
static uint8_t *cmyk_jpeg(const BdBlob *b, int inverted, int *w, int *h) {
  uint8_t *f = bd_alloc(b->len), *ch[4] = {0}, *o = NULL;
  size_t sof = 0;
  int ycck = 0, ok = 1, n;
  memcpy(f, b->bytes, b->len);
  for (size_t p = 2; p + 4 < b->len && f[p] == 0xFF;) {
    if (f[p + 1] == 0xFF) {
      p++;
      continue;
    }
    uint32_t l = r16(f + p + 2);
    if (f[p + 1] == 0xDA || l < 2 || p + 2 + l > b->len) break;
    if (f[p + 1] >= 0xC0 && f[p + 1] <= 0xC2 && l >= 20) sof = p + 10;
    if (f[p + 1] == 0xEE && l >= 14 && !memcmp(f + p + 4, "Adobe", 5)) ycck = f[p + 15] == 2, f[p + 15] = 1;
    p += 2 + l;
  }
  for (int k = 0; k < 4 && sof && ok; k++) {
    uint8_t t[3];
    if (k) {
      memcpy(t, f + sof, 3);
      memcpy(f + sof, f + sof + 3 * k, 3);
      memcpy(f + sof + 3 * k, t, 3);
    }
    ok = (ch[k] = stbi_load_from_memory(f, (int)b->len, w, h, &n, 1)) != NULL;
    if (k) {
      memcpy(t, f + sof, 3);
      memcpy(f + sof, f + sof + 3 * k, 3);
      memcpy(f + sof + 3 * k, t, 3);
    }
  }
  if (sof && ok) {
    enum { G = 17 };
    static const int grid[4] = {G, G, G, G};
    float *t = bd_alloc(G * G * G * G * 3 * sizeof *t), v[4];
    for (int i = 0; i < G * G * G * G; i++) {
      for (int k = 3, r = i; k >= 0; k--, r /= G) v[k] = (float)(r % G) / (G - 1);
      bd_cmyk_rgb(v, t + 3 * i);
    }
    size_t cnt = (size_t) * w * (size_t) * h;
    o = bd_alloc(cnt * 4);
    for (size_t i = 0; i < cnt; i++) {
      double c[4];
      for (int k = 0; k < 4; k++) c[k] = ch[k][i];
      if (ycck) {
        double y = c[0], cb = c[1] - 128, cr = c[2] - 128;
        c[0] = y + 1.402 * cr;
        c[1] = y - 0.344136 * cb - 0.714136 * cr;
        c[2] = y + 1.772 * cb;
      }
      for (int k = 0; k < 4; k++) v[k] = clamp01(inverted ? 1 - c[k] / 255 : c[k] / 255);
      clut_at(t, grid, 4, 3, v, v);
      for (int k = 0; k < 3; k++) o[4 * i + (size_t)k] = (uint8_t)(v[k] * 255 + 0.5f);
      o[4 * i + 3] = 255;
    }
    free(t);
  }
  for (int k = 0; k < 4; k++) stbi_image_free(ch[k]);
  free(f);
  return o;
}
int bd_blob_decode(BdBlob *b) {
  if (b->nmip) return 1;
  if (b->failed || !b->bytes || b->len > 0x7fffffff) return 0;
  int w, h, n;
  if (!stbi_info_from_memory(b->bytes, (int)b->len, &w, &h, &n) || (int64_t)w * h > 200000000) {
    b->failed = 1;
    return 0;
  }
  int inv;
  size_t il;
  uint8_t *ic, *px = NULL;
  b->cmyk = picture_info(b, &inv, &ic, &il) == 4;
  if (b->cmyk) px = cmyk_jpeg(b, inv, &w, &h);
  if (!px) px = stbi_load_from_memory(b->bytes, (int)b->len, &w, &h, &n, 4);
  if (!px) {
    free(ic);
    b->failed = 1;
    return 0;
  }
  b->w = w;
  b->h = h;
  b->mip[0] = (BdMip) {
    w, h, px
  };
  b->nmip = 1;
  b->alpha = 0;
  for (int64_t i = 0; i < (int64_t)w * h && !b->alpha; i++) b->alpha = px[4 * i + 3] != 255;
  BdIcc *p = bd_icc_open(ic, il);
  free(ic);
  if (p && p->n == 3) {                                                  /* pictures are kept as sRGB */
    float *t = cube_make(p, 0), v[3];
    for (int64_t i = 0; i < (int64_t)w * h; i++) {
      for (int k = 0; k < 3; k++) v[k] = px[4 * i + k] / 255.0f;
      clut_at(t, cube_grid, 3, 3, v, v);
      for (int k = 0; k < 3; k++) px[4 * i + k] = (uint8_t)(v[k] * 255 + 0.5f);
    }
    free(t);
  }
  bd_icc_free(p);
  return 1;
}
const BdMip *bd_blob_mip(BdBlob *b, double per) {
  if (!bd_blob_decode(b)) return NULL;
  int want = 0;
  while (per >= 2 && want < 11) {
    per /= 2;
    want++;
  }
  while (b->nmip <= want) {
    BdMip *s = &b->mip[b->nmip - 1];
    if (s->w < 2 || s->h < 2) break;
    BdMip d = {s->w / 2, s->h / 2, bd_alloc((size_t)(s->w / 2) * (size_t)(s->h / 2) * 4)};
    for (int y = 0; y < d.h; y++) for (int x = 0; x < d.w; x++) {
        const uint8_t *p = s->px + 4 * ((size_t)(2 * y) * (size_t)s->w + (size_t)(2 * x)), *q = p + 4 * (size_t)s->w;
        for (int i = 0; i < 4; i++) d.px[4 * ((size_t)y * (size_t)d.w + (size_t)x) + (size_t)i] = (uint8_t)((p[i] + p[i + 4] + q[i] + q[i + 4] + 2) / 4);
      }
    b->mip[b->nmip++] = d;
  }
  return &b->mip[BD_MIN(want, b->nmip - 1)];
}

/* ════════ text engine ════════ */
/* Liang hyphenation: patterns "a1bc" become letters + digits in a hash table. */
typedef struct {
  char s[28];
  uint8_t v[28];
} Pat;
static Pat *pats;
static int pat_cap;
static uint32_t hash_str(const char *s, int n) {
  uint32_t h = 2166136261u;
  for (int i = 0; i < n; i++) h = (h ^ (uint8_t)s[i]) * 16777619u;
  return h ^ h >> 15;
}
static Pat *pat_find(const char *s, int n) {
  uint32_t h = hash_str(s, n);
  for (;; h++) {
    Pat *p = &pats[h & (uint32_t)(pat_cap - 1)];
    if (!p->s[0] || (!memcmp(p->s, s, (size_t)n) && !p->s[n])) return p;
  }
}
static void hyphen_load(const char *s, size_t n) {
  const char *e = s + n;
  int words = 0;
  for (const char *p = s; p < e; p++) words += *p == ' ' || *p == '\n';
  pat_cap = 1024;
  while (pat_cap < words * 2) pat_cap *= 2;
  free(pats);
  pats = bd_alloc((size_t)pat_cap * sizeof *pats);
  while (s < e) {
    while (s < e && (*s == ' ' || *s == '\n' || *s == '\r')) s++;
    if (s < e && *s == '%') {
      while (s < e && *s != '\n') s++;
      continue;
    }
    char t[28];
    uint8_t v[28] = {0};
    int k = 0;
    for (; s < e && *s > ' '; s++) if (*s >= '0' && *s <= '9') v[k] = (uint8_t)(*s - '0');
      else if (k < 26) t[k++] = *s;
    if (!k) continue;
    Pat *p = pat_find(t, k);
    memcpy(p->s, t, (size_t)k);
    p->s[k] = 0;
    memcpy(p->v, v, sizeof v);
  }
}
int bd_hyphenate(const uint32_t *w, int n, uint8_t *brk) {
  memset(brk, 0, (size_t)n);
  if (!pats || n < 5 || n > 60) return 0;
  char t[64];
  uint8_t v[66] = {0};
  t[0] = '.';
  for (int i = 0; i < n; i++) {
    uint32_t c = w[i] == 0x2019 ? '\'' : w[i];
    if (c >= 'A' && c <= 'Z') c += 32;
    if (!((c >= 'a' && c <= 'z') || c == '\'')) return 0;
    t[i + 1] = (char)c;
  }
  t[n + 1] = '.';
  for (int i = 0; i < n + 2; i++)
    for (int l = 1; l <= 26 && i + l <= n + 2; l++) {
      Pat *p = pat_find(t + i, l);
      if (p->s[0]) for (int k = 0; k <= l; k++) v[i + k] = BD_MAX(v[i + k], p->v[k]);
    }
  int any = 0;
  for (int i = 2; i <= n - 3; i++) if (v[i + 1] & 1) {
      brk[i] = 1;
      any = 1;
    }
  return any;
}
static int in_set(const char *u, uint32_t cp) {
  int c;
  while ((c = bd_utf8_decode(&u))) if ((uint32_t)c == cp) return 1;
  return 0;
}
int bd_is_cjk(uint32_t c) {
  return (c >= 0x2E80 && c < 0xA000) || (c >= 0xF900 && c < 0xFB00) || (c >= 0xFF00 && c < 0xFFE7) || (c >= 0x20000 && c < 0x40000) ||
         (c >= 0xAC00 && c < 0xD7A4) || (c >= 0x2460 && c < 0x2500) || (c >= 0x25A0 && c < 0x2670) || c == 0x203B;
}
static int is_open(uint32_t c) {
  return bd_is_cjk(c) && in_set("（「『【〔〈《｛［〖〘", c);
}
static int is_close(uint32_t c) {
  return bd_is_cjk(c) && in_set("、。，．）」』】〕〉》｝］〗〙", c);
}
static int no_start(uint32_t c) {
  return is_close(c) || in_set("・：；？！ヽヾゝゞ々ー゛゜ぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮヵヶ,.:;?!)]}”’…‥%", c);
}
static int no_end(uint32_t c) {
  return is_open(c) || in_set("([{“‘¥$￥＄", c);
}

typedef struct {
  int id, page;
  double w, h, l, t, r, b, cw, gut;
  int cols;
  BdRect *ob;
  int nob, cob;
  int jump;
  double left;
} Fr;
typedef struct {
  int ok, fi, col, first;
  double base, x0, x1, cx0, cx1;
} Slot;
typedef struct {
  int fi, col, fresh, ns, is;
  double base, sx[16][2];
} St;    /* position in the frames */
typedef struct {
  int face, gid;
  float size, adv, st, sh, tail, head, lead, asc, desc, shift;
  int color;
  float tint;
  uint8_t space, cjk, ul, so, rot;
  uint8_t lig;                         /* characters in this ligature */
  uint8_t cont;                        /* inside a ligature or a group with one ruby: no break before */
  int rn, ro, rl;                      /* ruby starts here: characters it covers, part of the attribute's text */
  float pre;                           /* space before the glyph, inside its advance */
  uint32_t lit;
  char num[12];
} Sh;
typedef struct {
  const BdDoc *d;
  const BdStory *s;
  int page;
  BdLayout *o;
  Fr *f;
  int nf, cf;
  St st;
  int done;
  struct {
    int ca, pa;
    BdCAttr a;
  } *ac;
  int nac, cac;
  double *W, *Y, *Z;
  int cW, cY, cZ;
  Sh *sh;
  int csh;
  int number;
} Cx;

static int slot_next(Cx *c, double lead, double asc, double desc, double minw, int grid, Slot *o) {
  St *s = &c->st;
  memset(o, 0, sizeof *o);
  for (;;) {
    if (s->is < s->ns) {
      Fr *f = &c->f[s->fi];
      double cx = f->l + s->col * (f->cw + f->gut);
      o->ok = 1;
      o->fi = s->fi;
      o->col = s->col;
      o->base = s->base;
      o->x0 = s->sx[s->is][0];
      o->x1 = s->sx[s->is][1];
      o->cx0 = cx;
      o->cx1 = cx + f->cw;
      o->first = s->is == 0;
      s->is++;
      return 1;
    }
    if (s->fi >= c->nf) return 0;
    Fr *f = &c->f[s->fi];
    double b = s->fresh ? f->t + asc : s->base + lead;
    for (int guard = 0;; guard++) {
      if (grid && c->d->grid_step > 0.5) {
        BdItem *it = bd_item(c->d, f->id);
        double off = c->s->vertical ? 0 : it->y, st = c->d->grid_step;
        b = ceil((b + off - c->d->grid_start) / st - 1e-6) * st + c->d->grid_start - off;
      }
      if (b + desc > f->h - f->b + 0.02 || guard > 2000) {
        s->col++;
        s->fresh = 1;
        if (s->col >= f->cols) {
          s->col = 0;
          s->fi++;
        }
        break;
      }
      double cx = f->l + s->col * (f->cw + f->gut), seg[17][2];
      int n = 1;
      double y0 = b - asc, y1 = b + desc, skip = 1e18;
      seg[0][0] = cx;
      seg[0][1] = cx + f->cw;
      for (int i = 0; i < f->nob; i++) {
        BdRect r = f->ob[i];
        if (r.y + r.h <= y0 + 0.01 || r.y >= y1 - 0.01 || r.x + r.w <= cx || r.x >= cx + f->cw) continue;
        skip = BD_MIN(skip, r.y + r.h);
        for (int k = 0; k < n; k++) {
          double a = seg[k][0], e = seg[k][1];
          if (r.x >= e || r.x + r.w <= a) continue;
          if (r.x > a && r.x + r.w < e && n < 16) {
            memmove(seg + k + 2, seg + k + 1, (size_t)(n - k - 1) * sizeof *seg);
            seg[k][1] = r.x;
            seg[k + 1][0] = r.x + r.w;
            seg[k + 1][1] = e;
            n++;
            k++;
          }
          else if (r.x <= a) seg[k][0] = r.x + r.w;
          else seg[k][1] = r.x;
        }
      }
      s->ns = 0;
      for (int k = 0; k < n; k++) if (seg[k][1] - seg[k][0] >= (skip < 1e17 ? minw : 0.5)) {
          s->sx[s->ns][0] = seg[k][0];
          s->sx[s->ns][1] = seg[k][1];
          s->ns++;
        }
      if (s->ns) {
        s->is = 0;
        s->base = b;
        s->fresh = 0;
        break;
      }
      if (skip > 1e17) {
        s->ns = s->is = 0;  /* no width at all */
        s->fresh = 1;
        s->col = 0;
        s->fi++;
        break;
      }
      b = BD_MAX(skip + asc, b + 0.5);
    }
  }
}
static const BdCAttr *attr(Cx *c, int ca, int pa) {
  for (int i = c->nac - 1; i >= 0; i--) if (c->ac[i].ca == ca && c->ac[i].pa == pa) return &c->ac[i].a;
  BD_NEED(c->ac, c->cac, c->nac + 1);
  c->ac[c->nac].ca = ca;
  c->ac[c->nac].pa = pa;
  bd_cattr_resolve(c->d, ca, pa, &c->ac[c->nac].a);
  return &c->ac[c->nac++].a;
}
static uint32_t upper(uint32_t c) {
  return (c >= 'a' && c <= 'z') || (c >= 0xE0 && c < 0xFF && c != 0xF7) ? c - 32 : c;
}

static void add_glyph(Cx *c, const Sh *h, int gid, double u, double v, int ci, int fi) {
  BdLayout *o = c->o;
  BD_NEED(o->g, o->cg, o->ng + 1);
  BdGlyph *g = &o->g[o->ng++];
  *g = (BdGlyph) {
    h->face, gid, h->size, (float)u, (float)(v - h->shift), 0, h->color, h->tint, ci, BD_MAX(h->lig, 1), h->lit
  };
  if (!c->s->vertical) return;
  double cx = c->f[fi].h - v + h->shift;                /* logical block h = physical width */
  if (h->rot) {
    g->rot = 1;
    g->x = (float)(cx - 0.36 * h->size);
    g->y = (float)u;
  }
  else {
    g->x = (float)(cx - bd_font_adv(h->face, gid) * h->size / 2);
    g->y = (float)(u + 0.88 * h->size);
  }
}
static void add_deco(Cx *c, int fi, double u, double v, double w, double h, int color, float tint) {
  BdLayout *o = c->o;
  BD_NEED(o->d, o->cd, o->nd + 1);
  if (c->s->vertical) o->d[o->nd++] = (BdDeco) {
    c->f[fi].id, (float)(c->f[fi].h - v - h), (float)u, (float)h, (float)w, color, tint
  };
  else o->d[o->nd++] = (BdDeco) {
    c->f[fi].id, (float)u, (float)v, (float)w, (float)h, color, tint
  };
}
/* Width of a ruby text in its own size (half of the base). */
static double ruby_width(const Cx *c, const char *t, int len, int face, double size, int *count, int *cjk) {
  double w = 0;
  const char *e = t + len;
  int cp, g;
  *count = 0;
  *cjk = 1;
  while (t < e && (cp = bd_utf8_decode(&t))) {
    int f = bd_font_for(face, (uint32_t)cp, 0, &g), k = bd_is_cjk((uint32_t)cp);
    w += k && c->s->vertical ? size : bd_font_adv(f, g) * size;
    *cjk &= k;
    ++*count;
  }
  return w;
}
static int kana(uint32_t c) {
  return c >= 0x3041 && c <= 0x30FF;
}
static void shape_ruby(Cx *c, int a, int n) {
  const BdChar *t = c->s->c + a;
  for (int i = 0, e; i < n; i = e) {
    e = i + 1;
    const BdCAttr *k = attr(c, t[i].ca, t[i].pa);
    if (!k->ruby[0] || c->sh[i].gid < 0) continue;
    while (e < n && t[e].ca == t[i].ca && c->sh[e].gid != -1) e++;
    int parts = 1, len = (int)strlen(k->ruby);
    for (const char *q = k->ruby; *q; q++) parts += *q == ' ';
    int mono = parts > 1 && parts == e - i, at = 0;
    for (int s = i; s < e; s += mono ? 1 : e - i) {
      int m = mono ? 1 : e - i, l = mono ? (int)strcspn(k->ruby + at, " ") : len, rc, rcjk, all = 1;
      Sh *h = &c->sh[s], *z = &c->sh[s + m - 1];
      double bw = 0, rw = ruby_width(c, k->ruby + at, l, h->face, h->size / 2, &rc, &rcjk);
      h->rn = m;
      h->ro = at;
      h->rl = l;
      at += l + 1;
      for (int q = 0; q < m; q++) {
        bw += h[q].adv;
        all &= h[q].cjk;
        h[q].cont |= q > 0;
        h[q].asc = (float)BD_MAX(h[q].asc, h[q].size * (c->s->vertical ? 1 : 1.38) + h[q].shift);
      }
      /* the reading may stand over a neighbouring kana by half of its own size */
      double over = s > 0 && s + m < n && kana(t[s - 1].cp) && kana(t[s + m].cp) && !attr(c, t[s - 1].ca, t[s - 1].pa)->ruby[0] && !attr(c, t[s + m].ca, t[s + m].pa)->ruby[0] ? h->size / 2 : 0;
      double extra = rw - bw - over;
      if (extra <= 0) continue;
      if (all) for (int q = 0; q < m; q++) {
          h[q].pre = (float)(extra / m / 2);
          h[q].adv += (float)(extra / m);
        }
      else {
        h->pre = (float)(extra / 2);
        h->adv += (float)(extra / 2);
        z->adv += (float)(extra / 2);
      }
    }
  }
}
/* Shapes [a, b) into c->sh (indexed from a) and the prefix sums.  drop: the first character stays alone. */
static void shape(Cx *c, int a, int b, int drop) {
  const BdStory *s = c->s;
  int n = b - a;
  BD_NEED(c->sh, c->csh, n + 1);
  BD_NEED(c->W, c->cW, n + 1);
  BD_NEED(c->Y, c->cY, n + 1);
  BD_NEED(c->Z, c->cZ, n + 1);
  int pface = -1;
  const BdCAttr *pa = NULL;
  for (int i = 0; i < n; i++) {
    const BdChar *q = &s->c[a + i];
    Sh *h = &c->sh[i];
    memset(h, 0, sizeof *h);
    const BdCAttr *t = attr(c, q->ca, q->pa);
    uint32_t cp = q->cp;
    if (t != pa) {
      pface = bd_font_find(t->family, t->bold, t->italic);
      pa = t;
    }
    h->size = t->size;
    h->color = t->color;
    h->tint = t->tint;
    h->shift = t->shift;
    h->ul = (uint8_t)t->underline;
    h->so = (uint8_t)t->strike;
    h->lead = t->leading > 0 ? t->leading : t->size * 1.2f;
    if (t->caps && upper(cp) != cp) h->lit = cp = upper(cp);
    h->cjk = (uint8_t)bd_is_cjk(cp);
    h->space = cp == ' ' || cp == '\t';
    h->face = pface;
    if (cp == BD_CH_PAGENUM) {
      int ix = bd_page_index(c->d, c->page);
      BdParent *pr = ix < 0 ? bd_parent_of_page(c->d, c->page, NULL) : NULL;
      if (ix >= 0) snprintf(h->num, sizeof h->num, "%d", c->d->first_page + ix);
      else snprintf(h->num, sizeof h->num, "%c", pr ? pr->name[0] : '#');
      double w = 0;
      for (char *k = h->num; *k; k++) {
        int g;
        int f = bd_font_for(pface, (uint8_t)*k, t->bold, &g);
        w += bd_font_adv(f, g) * h->size;
      }
      h->adv = (float)w;
      h->rot = (uint8_t)s->vertical;
    } else if (cp == '\n' || cp == BD_CH_LINE || cp == BD_CH_SHY || cp == BD_CH_COLBREAK || cp == BD_CH_FRAMEBREAK) h->gid = -1;
    else {
      h->face = bd_font_for(pface, cp == '\t' ? ' ' : cp, t->bold, &h->gid);
      h->adv = (float)(bd_font_adv(h->face, h->gid) * h->size) + t->tracking * h->size / 1000;
      if (s->vertical) {
        int vg = bd_font_vert(h->face, h->gid);
        h->rot = !h->cjk || (vg == h->gid && in_set("（）「」『』【】〔〕〈〉《》｛｝［］ー～…‥―－＝｜", cp));
        if (!h->rot) {
          h->gid = vg;
          h->adv = h->size * (1 + t->tracking / 1000);
        }
      }
    }
    double as = s->vertical ? 0.5 : h->cjk ? 0.88 : 0.76;
    h->asc = (float)(h->size * as + BD_MAX(h->shift, 0));
    h->desc = (float)(h->size * (s->vertical ? 0.5 : 0.2));
    if (h->space) {
      h->st = h->adv * 0.6f;
      h->sh = h->adv * 0.22f;
    }
  }
  for (int i = drop; i < n - 1; i++) {
    Sh *h = &c->sh[i];
    int g[8], m = 0, lg;
    if (h->cjk || h->space || h->gid <= 0 || h->num[0] || !fonts[h->face].liga) continue;
    const BdCAttr *t = attr(c, s->c[a + i].ca, s->c[a + i].pa);
    if (!t->liga || t->tracking != 0 || t->ruby[0]) continue;
    while (m < 8 && i + m < n && h[m].gid > 0 && !h[m].cjk && !h[m].space && !h[m].num[0] && h[m].face == h->face && s->c[a + i + m].ca == s->c[a + i].ca && s->c[a + i + m].pa == s->c[a + i].pa) {
      g[m] = h[m].gid;
      m++;
    }
    if (!(m = bd_font_liga(h->face, g, m, &lg))) continue;
    float w = (float)(bd_font_adv(h->face, lg) * h->size / m);          /* the caret can stand between the letters */
    for (int q = 0; q < m; q++) {
      h[q].adv = w;
      h[q].gid = q ? -2 : lg;
      h[q].cont = q > 0;
      h[q].lit = 0;
    }
    h->lig = (uint8_t)m;
    i += m - 1;
  }
  for (int i = 0; i < n; i++) {
    Sh *h = &c->sh[i];
    uint32_t cp = h->lit ? h->lit : s->c[a + i].cp;
    if (i) {
      Sh *p = &c->sh[i - 1];
      uint32_t pc = s->c[a + i - 1].cp;
      if (p->face == h->face && p->size == h->size && !p->cjk && !h->cjk && !p->space && p->gid > 0 && h->gid > 0) p->adv += (float)(bd_font_kern(h->face, p->gid, h->gid) * h->size);
      if (p->cjk && (is_close(pc) || is_open(pc)) && ((is_close(pc) && (is_close(cp) || is_open(cp))) || (is_open(pc) && is_open(cp))) && p->adv > 0.9f * p->size) p->adv -= p->size / 2;
      else if (p->cjk != h->cjk && !p->space && !h->space && p->gid != -1 && h->gid != -1) {
        uint32_t la = p->cjk ? cp : pc, ck = p->cjk ? pc : cp;
        if (((la >= '0' && la <= '9') || (la >= 'A' && la <= 'z') || la >= 0xC0) && ck >= 0x3040 && !no_start(ck) && !no_end(ck)) {
          p->adv += p->size / 4;
          p->tail = p->size / 4;
          p->sh = p->size / 8;
        }
      }
      if (p->cjk || h->cjk) p->st += p->size * 0.08f;
    }
    if (h->cjk && is_close(cp) && h->adv > 0.9f * h->size) h->tail = h->size / 2;
    if (h->cjk && is_open(cp) && h->adv > 0.9f * h->size) h->head = h->size / 2;
  }
  shape_ruby(c, a, n);
}
static void sums(Cx *c, int n) {
  c->W[0] = c->Y[0] = c->Z[0] = 0;
  for (int i = 0; i < n; i++) {
    c->W[i + 1] = c->W[i] + c->sh[i].adv;
    c->Y[i + 1] = c->Y[i] + c->sh[i].st;
    c->Z[i + 1] = c->Z[i] + c->sh[i].sh;
  }
}
typedef struct {
  int pos, hy;
  double pen;
} Brk;
typedef struct {
  int brk, line, prev;
  double dem;
  int hy;
} Node;

static double hyphen_w(const Sh *h) {
  int g, f = bd_font_for(h->face, '-', 0, &g);
  return bd_font_adv(f, g) * h->size;
}
/* Line metrics between breaks: start after leading spaces, natural width without the trailing part. */
static int line_from(const Cx *c, int pos, int first, int n) {
  if (!first) while (pos < n && c->sh[pos].space && c->sh[pos].gid >= 0) pos++;
  return pos;
}
static int line_to(const Cx *c, int ls, int pos) {
  while (pos > ls && c->sh[pos - 1].space) pos--;
  return pos;
}
static double natural(const Cx *c, int ls, int le, int hy) {
  if (le <= ls) return 0;
  return c->W[le] - c->W[ls] - c->sh[le - 1].tail - c->sh[ls].head + (hy ? hyphen_w(&c->sh[le - 1]) : 0);
}

typedef struct {
  const BdPAttr *pa;
  int a, n;
  int drop;
  double dropw;
  double lead, asc, desc;
  int last_seg, first_seg;
  double hang;
  int has_tab, mixed;
} Para;

static void bounds(const Para *p, const Slot *s, int k, double *x0, double *x1) {
  *x0 = s->x0;
  *x1 = s->x1;
  if (s->x0 <= s->cx0 + 0.01) *x0 += p->pa->left + p->hang + (k == 0 && p->first_seg ? p->pa->first : 0) + (k < p->drop ? p->dropw : 0);
  if (s->x1 >= s->cx1 - 0.01) *x1 -= p->pa->right;
}
static void set_char(Cx *c, int ci, double x, int line) {
  c->o->cx[ci] = (float)x;
  c->o->cline[ci] = line;
}

/* The reading over (or right of) the characters from u0 to u1. */
static void emit_ruby(Cx *c, const Sh *h, int ci, double u0, double u1, double base, int fi) {
  char t[64];
  const char *q = t;
  int cp, g, n, cjk;
  memcpy(t, attr(c, c->s->c[ci].ca, c->s->c[ci].pa)->ruby + h->ro, (size_t)h->rl);
  t[h->rl] = 0;
  Sh r = *h;
  r.size = h->size / 2;
  r.lig = 0;
  double w = ruby_width(c, t, h->rl, h->face, r.size, &n, &cjk), gap = cjk && n && w < u1 - u0 ? (u1 - u0 - w) / n : 0, u = gap > 0 ? u0 + gap / 2 : (u0 + u1 - w) / 2;
  double v = c->s->vertical ? base - h->size / 2 - r.size / 2 : base - h->size * 0.88 - r.size * 0.12;
  while ((cp = bd_utf8_decode(&q))) {
    int f = bd_font_for(h->face, (uint32_t)cp, 0, &g), k = bd_is_cjk((uint32_t)cp);
    double a = k && c->s->vertical ? r.size : bd_font_adv(f, g) * r.size;
    r.face = f;
    r.lit = (uint32_t)cp;
    r.rot = (uint8_t)(c->s->vertical && !k);
    if (c->s->vertical && k) {
      int vg = bd_font_vert(f, g);
      if (vg == g && cp == 0x30FC) r.rot = 1;
      g = vg;
    }
    add_glyph(c, &r, g, u, v, ci, fi);
    u += a + gap;
  }
}
static void emit(Cx *c, const Para *p, const Slot *sl, int k, int from, int pos, int next, int hy, int last) {
  const BdPAttr *pa = p->pa;
  BdLayout *o = c->o;
  double x0, x1;
  bounds(p, sl, k, &x0, &x1);
  int le = line_to(c, from, pos);
  double nat = natural(c, from, le, hy), avail = x1 - x0, rs = 0, rz = 0;
  int just = pa->align == BD_JUSTIFY_ALL || (pa->align == BD_JUSTIFY && !last);
  if (p->has_tab) just = 0;
  if (just && le > from + 1) {
    double Y = c->Y[le - 1] - c->Y[from], Z = c->Z[le - 1] - c->Z[from];
    if (nat <= avail && Y > 0) rs = (avail - nat) / Y;
    else if (nat > avail && Z > 0) rz = BD_MAX((avail - nat) / Z, -1.25);
    if (last && rs > 12) rs = 0;
  }
  double x = x0;
  if (!rs && !just) {
    if (pa->align == BD_CENTER) x += (avail - nat) / 2;
    if (pa->align == BD_RIGHT) x += avail - nat;
  }
  BD_NEED(o->l, o->cl, o->nl + 1);
  int li = o->nl++;
  BdLine *L = &o->l[li];
  memset(L, 0, sizeof *L);
  L->frame = c->f[sl->fi].id;
  L->start = p->a + from;
  L->end = p->a + next;
  L->col = sl->col;
  L->base = (float)sl->base;
  L->x0 = (float)x0;
  L->x1 = (float)x1;
  L->g0 = o->ng;
  double asc = 0, desc = 0, ulx = 0, rux = 0;
  int ul = -1, so = -1, ru = -1;
  double sox = 0;
  for (int i = from; i <= le; i++) {
    const Sh *h = &c->sh[i < le ? i : le > from ? le - 1 : from];
    int u = i < le && h->ul, t = i < le && h->so;
    if (u && ul < 0) {
      ul = i;
      ulx = x;
    }
    if (!u && ul >= 0) {
      const Sh *q = &c->sh[ul];
      add_deco(c, sl->fi, ulx, sl->base + (c->s->vertical ? -q->size * 0.6 : q->size * 0.12), x - ulx, q->size * 0.05, q->color, q->tint);
      ul = -1;
    }
    if (t && so < 0) {
      so = i;
      sox = x;
    }
    if (!t && so >= 0) {
      const Sh *q = &c->sh[so];
      add_deco(c, sl->fi, sox, sl->base - (c->s->vertical ? 0 : q->size * 0.27), x - sox, q->size * 0.05, q->color, q->tint);
      so = -1;
    }
    if (i == le) break;
    asc = BD_MAX(asc, h->asc);
    desc = BD_MAX(desc, h->desc);
    if (i == from) x -= h->head;
    set_char(c, p->a + i, x, li);
    if (h->num[0]) {
      double q = x;
      for (const char *z = h->num; *z; z++) {
        int g;
        Sh t2 = *h;
        t2.face = bd_font_for(h->face, (uint8_t)*z, 0, &g);
        t2.lit = (uint8_t)*z;
        add_glyph(c, &t2, g, q, sl->base, p->a + i, sl->fi);
        q += bd_font_adv(t2.face, g) * h->size;
      }
    } else if (h->gid >= 0 && c->s->c[p->a + i].cp != '\t') add_glyph(c, h, h->gid, x + h->pre, sl->base, p->a + i, sl->fi);
    if (h->rn) {
      ru = i;
      rux = x;
    }
    if (ru >= 0 && (i + 1 == le || i + 1 == ru + c->sh[ru].rn)) {
      emit_ruby(c, &c->sh[ru], p->a + ru, rux, x + h->adv, sl->base, sl->fi);
      ru = -1;
    }
    if (c->s->c[p->a + i].cp == '\t') {
      double t0 = pa->tab > 1 ? pa->tab : 36, rel = x - sl->x0;
      x = sl->x0 + (floor(rel / t0 + 1e-4) + 1) * t0;
    }
    else x += h->adv + (i < le - 1 ? h->st * rs + h->sh * rz : 0);
  }
  if (hy && le > from) {
    const Sh *h = &c->sh[le - 1];
    int g;
    Sh t = *h;
    t.face = bd_font_for(h->face, '-', 0, &g);
    t.lit = '-';
    t.lig = 0;
    add_glyph(c, &t, g, x, sl->base, p->a + le - 1, sl->fi);
  }
  if (le <= from) {
    asc = c->sh[from < p->n ? from : p->n].asc;
    desc = c->sh[from < p->n ? from : p->n].desc;
  }
  for (int i = le; i < next; i++) {
    set_char(c, p->a + i, x, li);
    if (i < pos) x += c->sh[i].adv;
  }
  L = &o->l[li];
  L->xe = (float)x;
  L->asc = (float)asc;
  L->desc = (float)desc;
  L->g1 = o->ng;
}
static Slot *slots;
static int cslots;
static St *states;
static int cstates;
static Slot *slot_at(Cx *c, const Para *p, int k, int *have) {
  while (*have <= k) {
    BD_NEED(slots, cslots, *have + 1);
    BD_NEED(states, cstates, *have + 1);
    Slot *s = &slots[*have];
    if (!slot_next(c, p->lead, p->asc, p->desc, BD_MAX(24, p->lead), p->pa->grid, s)) {
      if (*have) {
        *s = slots[*have - 1];
        s->ok = 0;
      }
      else {
        memset(s, 0, sizeof *s);
        s->x1 = s->cx1 = c->nf ? c->f[c->nf - 1].cw : 100;
      }
    }
    states[(*have)++] = c->st;
  }
  return &slots[k];
}
/* One run of text without forced breaks.  0 when the frames are full. */
static int compose_run(Cx *c, Para *p) {
  int n = p->n, have = 0, nb = 0, cb = 0;
  Brk *B = NULL;
  double x0, x1;
  const BdChar *t = c->s->c + p->a;
  sums(c, n);
  Slot s0 = *slot_at(c, p, 0, &have);
  bounds(p, &s0, 0, &x0, &x1);
  double narrow = BD_MAX(x1 - x0, 4);
#define ADD(P, H, E) do { BD_NEED(B, cb, nb + 1); B[nb++] = (Brk){P, H, E}; } while (0)
  ADD(0, 0, 0);
  int last = 0;
  for (int i = 0; i < n;) {
    if (c->sh[i].space) {
      if (i && !c->sh[i - 1].space) ADD(i, 0, 0);
      i++;
      last = i;
      continue;
    }
    if (c->sh[i].cjk) {
      if (i > last && !c->sh[i].cont && !c->sh[i - 1].space && !no_start(t[i].cp) && !no_end(t[i - 1].cp)) ADD(i, 0, 0);
      i++;
      continue;
    }
    int e = i;
    while (e < n && !c->sh[e].space && !c->sh[e].cjk) e++;
    if (i > last && c->sh[i - 1].cjk && !no_end(t[i - 1].cp) && !no_start(t[i].cp)) ADD(i, 0, 0);
    int wide = c->W[e] - c->W[i] > narrow;
    uint32_t w[64];
    uint8_t hb[64];
    int ws = i;
    for (int k = i; k <= e; k++) {
      uint32_t cp = k < e ? t[k].cp : 0;
      int letter = (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || cp == 0x2019 || cp == '\'';
      if (letter) continue;
      if (p->pa->hyphen && k - ws >= 5 && k - ws < 60) {
        for (int q = ws; q < k; q++) w[q - ws] = t[q].cp;
        if (bd_hyphenate(w, k - ws, hb)) for (int q = 1; q < k - ws; q++) if (hb[q] && !c->sh[ws + q].cont) ADD(ws + q, 1, 50);
      }
      if (k < e && k > i && (cp == '-' || cp == 0x2013 || cp == 0x2014 || cp == '/' ) && k + 1 < e) ADD(k + 1, 0, 30);
      if (cp == BD_CH_SHY && k > i) ADD(k + 1, 1, 0);
      ws = k + 1;
    }
    if (wide) {                                   /* longer than a line: may break anywhere */
      int keep = 0;
      while (keep < nb && B[keep].pos <= i) keep++;
      nb = keep;
      for (int q = i + 1; q < e; q++) if (!c->sh[q].cont) ADD(q, 0, 2000);
    }
    i = e;
  }
  ADD(n, 0, 0);
  Node *N = NULL;
  int nn = 0, cn = 0;
  int *act = NULL, na = 0, ca = 0;
  BD_NEED(N, cn, 1);
  N[nn++] = (Node) {
    0, 0, -1, 0, 0
  };
  BD_NEED(act, ca, 1);
  act[na++] = 0;
  int greedy = p->pa->greedy;
  for (int b = 1; b < nb; b++) {
    int final = b == nb - 1, nc = 0;
    Node cand[12];
    int em = -1;
    double emd = 1e300;
    for (int i = 0; i < na; i++) {
      Node a = N[act[i]];
      Slot s = *slot_at(c, p, a.line, &have);
      bounds(p, &s, a.line, &x0, &x1);
      int ls = line_from(c, B[a.brk].pos, a.brk == 0, n), le = line_to(c, ls, B[b].pos);
      if (le < ls) le = ls;
      double av = BD_MAX(x1 - x0, 1), nat = natural(c, ls, le, B[b].hy), bad, fit = 1;
      int just = p->pa->align >= BD_JUSTIFY;
      if (nat > av + 0.01) {
        double Z = just && le > ls ? c->Z[le - 1] - c->Z[ls] : 0, r = Z > 0 ? (nat - av) / Z : 1e9;
        if (r > 1) {
          fit = 0;
          bad = 1e7 + (nat - av) * 1e4;
        }
        else bad = 100 * r * r * r;
      } else if (final) bad = p->pa->align == BD_JUSTIFY_ALL ? 50 : 0;
      else {
        double Y = just && le > ls ? c->Y[le - 1] - c->Y[ls] : av * 0.12 + 6, r = Y > 0 ? (av - nat) / Y : 20;
        bad = BD_MIN(100 * r * r * r, 1e6);
        if (greedy) bad = (av - nat) * 1000;
      }
      double dem = (10 + bad + B[b].pen) * (10 + bad + B[b].pen);
      if (B[b].hy && a.hy) dem += 10000;
      dem += a.dem;
      Node q = {b, a.line + 1, act[i], dem, B[b].hy};
      if (!fit) {
        if (dem < emd) {
          emd = dem;
          em = act[i];
        }
        act[i] = -1;
        continue;
      }
      int k = 0;
      while (k < nc && cand[k].line != q.line) k++;
      if (k < nc) {
        if (q.dem < cand[k].dem) cand[k] = q;
      }
      else if (nc < 12) cand[nc++] = q;
    }
    int w = 0;
    for (int i = 0; i < na; i++) if (act[i] >= 0) act[w++] = act[i];
    na = w;
    if (!nc && !na && em >= 0) cand[nc++] = (Node) {
      b, N[em].line + 1, em, emd, B[b].hy
    };
    if (final) na = 0;
    for (int k = 0; k < nc; k++) {
      BD_NEED(N, cn, nn + 1);
      N[nn] = cand[k];
      BD_NEED(act, ca, na + 1);
      act[na++] = nn++;
    }
  }
  int best = act[0];
  for (int i = 1; i < na; i++) if (N[act[i]].dem < N[best].dem) best = act[i];
  int lines = N[best].line, *seq = bd_alloc((size_t)(lines + 1) * sizeof(int));
  for (int q = best, k = lines; q >= 0; q = N[q].prev) seq[k--] = N[q].brk;
  int ok = 1;
  for (int k = 0; k < lines && ok; k++) {
    Slot s = *slot_at(c, p, k, &have);
    int from = line_from(c, B[seq[k]].pos, k == 0, n), pos = B[seq[k + 1]].pos, fin = k == lines - 1;
    if (from > pos) from = pos;
    if (!s.ok) {
      c->o->overset = p->a + from;
      ok = 0;
      break;
    }
    emit(c, p, &s, k, from, pos, fin ? n : line_from(c, pos, 0, n), B[seq[k + 1]].hy, fin);
  }
  if (ok) c->st = states[lines - 1];
  free(seq);
  free(N);
  free(act);
  free(B);
  return ok;
}
/* Tabs or mixed leading: first fit, measuring each line as it is built. */
static int compose_fit(Cx *c, Para *p) {
  int n = p->n, at = 0, k = 0;
  const BdChar *t = c->s->c + p->a;
  sums(c, n);
  do {
    double lead = c->sh[BD_MIN(at, n)].lead, asc = c->sh[BD_MIN(at, n)].asc, desc = c->sh[BD_MIN(at, n)].desc;
    St keep = c->st;
    Slot s;
    int end = n, tries = 0;
    for (;; tries++) {
      c->st = keep;
      if (!slot_next(c, lead, asc, desc, BD_MAX(24, lead), p->pa->grid, &s)) {
        c->o->overset = p->a + at;
        return 0;
      }
      double x0, x1;
      bounds(p, &s, k, &x0, &x1);
      double x = x0, L = 0, A = 0, D = 0;
      int brk = -1;
      end = n;
      for (int i = at; i < n; i++) {
        const Sh *h = &c->sh[i];
        int tb = t[i].cp == '\t';
        if (i > at && !h->cont && (h->space || ((h->cjk || c->sh[i - 1].cjk) && !c->sh[i - 1].space && !no_start(t[i].cp) && !no_end(t[i - 1].cp)) || (c->sh[i - 1].space && !h->space))) brk = i;
        double nx = tb ? s.x0 + (floor((x - s.x0) / BD_MAX(p->pa->tab, 1) + 1e-4) + 1) * BD_MAX(p->pa->tab, 1) : x + h->adv;
        if (!h->space && nx - h->tail > x1 + 0.01 && i > at) {
          end = brk > at ? brk : i;
          for (int q = end; brk <= at && q > at; q--) if (!c->sh[q].cont) {
              end = q;
              break;
            }
          break;
        }
        x = nx;
        L = BD_MAX(L, h->lead);
        A = BD_MAX(A, h->asc);
        D = BD_MAX(D, h->desc);
      }
      if (end == at) end = at + 1;
      if ((L <= lead + 0.01 && A <= asc + 0.01 && D <= desc + 0.01) || tries > 3) break;
      lead = BD_MAX(lead, L);
      asc = BD_MAX(asc, A);
      desc = BD_MAX(desc, D);
    }
    int next = end;
    if (end < n) while (next < n && t[next].cp == ' ') next++;
    emit(c, p, &s, k, at, end, next, 0, next >= n);
    at = next;
    k++;
  } while (at < n);
  return 1;
}
static void compose_para(Cx *c, int ps, int pe) {
  const BdStory *s = c->s;
  BdPAttr pa;
  bd_pattr_resolve(c->d, s->c[pe].pa, &pa);
  Para p;
  memset(&p, 0, sizeof p);
  p.pa = &pa;
  c->number = pa.list == 2 ? c->number + 1 : 0;
  if (c->st.ns > c->st.is) c->st.is = c->st.ns;
  if (!c->st.fresh) c->st.base += pa.before;
  int line0 = c->o->nl, a = ps, dropc = pa.dropcap > 1 && pe > ps && !s->vertical ? BD_MIN(pa.dropcap, 12) : 0;
  for (int first = 1;; first = 0) {
    int b = a;
    while (b < pe && s->c[b].cp != BD_CH_LINE && s->c[b].cp != BD_CH_COLBREAK && s->c[b].cp != BD_CH_FRAMEBREAK) b++;
    shape(c, a, b + 1, first && dropc);
    p.a = a;
    p.n = b - a;
    p.first_seg = first;
    p.last_seg = b == pe;
    p.lead = p.asc = p.desc = 0;
    p.mixed = p.has_tab = p.drop = 0;
    Sh cap;
    int capped = 0;
    if (first && dropc) {
      cap = c->sh[0];
      double lead = 0;
      for (int i = 1; i <= p.n; i++) lead = BD_MAX(lead, c->sh[i].lead);
      const Sh *body = &c->sh[p.n > 1 ? 1 : 0];
      double ch = bd_font_cap(cap.face);
      double sz = ((dropc - 1) * lead + (cap.cjk ? 0.88 : ch) * body->size) / (cap.cjk ? 0.88 : ch);
      cap.adv = (float)(cap.adv * sz / cap.size);
      cap.size = (float)sz;
      p.drop = dropc;
      p.dropw = cap.adv + body->size * 0.25;
      capped = 1;
      for (int i = 0; i < p.n; i++) c->sh[i] = c->sh[i + 1];
      p.a++;
      p.n--;
    }
    for (int i = 0; i <= p.n; i++) {
      Sh *h = &c->sh[i];
      if (i < p.n || !p.n) {
        if (p.lead && fabs(h->lead - p.lead) > 0.01) p.mixed = 1;
        p.lead = BD_MAX(p.lead, h->lead);
        p.asc = BD_MAX(p.asc, h->asc);
        p.desc = BD_MAX(p.desc, h->desc);
      }
      if (i < p.n && s->c[p.a + i].cp == '\t') p.has_tab = 1;
    }
    Sh body = c->sh[0];
    p.hang = pa.list ? body.size * (pa.list == 2 ? 1.8 : 1.2) : 0;
    int l0 = c->o->nl, ok = p.mixed || p.has_tab ? compose_fit(c, &p) : compose_run(c, &p);
    if (!ok && capped && c->o->nl == l0) c->o->overset = ps;
    if (c->o->nl > l0) {
      BdLine L = c->o->l[l0];
      int fi = 0;
      while (fi < c->nf - 1 && c->f[fi].id != L.frame) fi++;
      if (capped) {
        double v = L.base + (dropc - 1) * p.lead;
        add_glyph(c, &cap, cap.gid, L.x0 - p.dropw, v, ps, fi);
        set_char(c, ps, L.x0 - p.dropw, l0);
        c->o->l[l0].start = ps;
      }
      if (first && pa.list) {
        char t[16];
        snprintf(t, sizeof t, pa.list == 2 ? "%d." : "\xE2\x80\xA2", c->number);
        const char *q = t;
        int cp;
        double x = L.x0 - p.hang;
        while ((cp = bd_utf8_decode(&q))) {
          int g;
          Sh h = body;
          h.face = bd_font_for(body.face, (uint32_t)cp, 0, &g);
          h.lit = (uint32_t)cp;
          h.lig = 0;
          h.shift = 0;
          h.rot = (uint8_t)s->vertical;
          add_glyph(c, &h, g, x, L.base, ps, fi);
          x += bd_font_adv(h.face, g) * h.size;
        }
      }
      if (first && pa.rule == 1) add_deco(c, fi, L.x0 - p.hang - p.dropw, L.base - L.asc - pa.rule_w - 2, L.x1 - L.x0 + p.hang + p.dropw, pa.rule_w, pa.rule_color, 1);
    }
    if (!ok) {
      c->done = 1;
      return;
    }
    if (b == pe) break;
    c->st.is = c->st.ns;
    if (s->c[b].cp == BD_CH_COLBREAK && c->st.fi < c->nf) {
      c->st.col++;
      c->st.fresh = 1;
      if (c->st.col >= c->f[c->st.fi].cols) {
        c->st.col = 0;
        c->st.fi++;
      }
    }
    if (s->c[b].cp == BD_CH_FRAMEBREAK) {
      c->st.col = 0;
      c->st.fresh = 1;
      c->st.fi++;
    }
    a = b + 1;
  }
  if (pa.rule == 2 && c->o->nl > line0) {
    BdLine L = c->o->l[c->o->nl - 1];
    int fi = 0;
    while (fi < c->nf - 1 && c->f[fi].id != L.frame) fi++;
    double cx = c->f[fi].l + L.col * (c->f[fi].cw + c->f[fi].gut);
    add_deco(c, fi, cx + pa.left, L.base + L.desc + 2, c->f[fi].cw - pa.left - pa.right, pa.rule_w, pa.rule_color, 1);
  }
  if (!c->st.fresh) c->st.base += pa.after;
}

static uint64_t hash_bytes(uint64_t h, const void *p, size_t n) {
  const uint8_t *b = p;
  if (!n) return mix(h);
  while (n >= 8) {
    uint64_t v;
    memcpy(&v, b, 8);
    h = mix(h ^ v);
    b += 8;
    n -= 8;
  }
  uint64_t v = n;
  memcpy(&v, b, n);
  return mix(h ^ v ^ 0x51ed27);
}
static int wraps(const BdDoc *d, const BdItem *it) {
  BdLayer *l = bd_layer(d, it->layer);
  return it->wrap && !it->hidden && l && l->visible;
}

struct BdComposer {
  BdLayout **v;
  int n, cap;
};
BdComposer *bd_composer_new(void) {
  return bd_alloc(sizeof(BdComposer));
}
static void layout_free(BdLayout *l) {
  free(l->g);
  free(l->l);
  free(l->d);
  free(l->cx);
  free(l->cline);
  free(l);
}
void bd_composer_free(BdComposer *c) {
  if (!c) return;
  for (int i = 0; i < c->n; i++) layout_free(c->v[i]);
  free(c->v);
  free(c);
}

const BdLayout *bd_compose(BdComposer *cc, const BdDoc *d, int story, int page) {
  BdStory *s = bd_story(d, story);
  BdItem *head = bd_item(d, bd_story_head(d, story));
  if (!s) return NULL;
  if (head && bd_page_index(d, head->page) >= 0) page = 0;              /* only text on parents depends on the page */
  int cell = head && head->table;                                       /* nothing wraps text inside a table */
  uint64_t k = hash_bytes(nfont * 77 + 1, s->c, (size_t)s->n * sizeof(BdChar));
  k = hash_bytes(k, d->pstyle, (size_t)d->npstyle * sizeof(BdPStyle));
  k = hash_bytes(k, d->cstyle, (size_t)d->ncstyle * sizeof(BdCStyle));
  k = hash_bytes(k, d->ca, (size_t)d->nca * sizeof(BdCAttr));
  k = hash_bytes(k, d->pa, (size_t)d->npa * sizeof(BdPAttr));
  double mis[] = {s->vertical, page ? page : head ? head->page : 0, d->first_page, d->grid_start, d->grid_step, bd_page_index(d, page ? page : head ? head->page : 0)};
  k = hash_bytes(k, mis, sizeof mis);
  int guard = 0;
  for (BdItem *f = head; f && guard++ <= d->nitem; f = bd_item(d, f->next)) {
    double g[] = {f->id, f->page, f->x, f->y, f->w, f->h, f->rot, f->cols, f->gutter, f->in_t, f->in_l, f->in_b, f->in_r, f->valign, bd_page_index(d, f->page)};
    k = hash_bytes(k, g, sizeof g);
    for (int i = 0; !cell && i < d->nitem; i++) {
      BdItem *o = &d->item[i];
      if (o->page != f->page || !wraps(d, o) || (o->content == BD_C_TEXT && o->story == story)) continue;
      double w[] = {o->x, o->y, o->w, o->h, o->rot, o->wrap, o->wrap_off};
      k = hash_bytes(k, w, sizeof w);
    }
  }
  BdLayout *L = NULL;
  int slot = -1;
  for (int i = 0; i < cc->n; i++) if (cc->v[i]->story == story && (cc->v[i]->n == page)) {
      slot = i;
      if (cc->v[i]->key == k) return cc->v[i];
    }
  if (slot < 0 && cc->n > 3000) {
    for (int i = 0; i < cc->n; i++) layout_free(cc->v[i]);
    cc->n = 0;
  }
  if (slot < 0) {
    BD_NEED(cc->v, cc->cap, cc->n + 1);
    slot = cc->n++;
  }
  else layout_free(cc->v[slot]);
  L = cc->v[slot] = bd_alloc(sizeof *L);
  L->story = story;
  L->key = k;
  L->n = page;
  L->vertical = s->vertical;
  L->overset = -1;
  BD_NEED(L->cx, L->ccx, s->n + 1);
  BD_NEED(L->cline, L->ccl, s->n + 1);
  for (int i = 0; i <= s->n; i++) L->cline[i] = -1;
  Cx c;
  memset(&c, 0, sizeof c);
  c.d = d;
  c.s = s;
  c.o = L;
  c.page = page ? page : head ? head->page : 0;
  guard = 0;
  for (BdItem *f = head; f && guard++ <= d->nitem; f = bd_item(d, f->next)) {
    BD_NEED(c.f, c.cf, c.nf + 1);
    Fr *r = &c.f[c.nf++];
    memset(r, 0, sizeof *r);
    r->id = f->id;
    r->page = f->page;
    r->cols = BD_MAX(f->cols, 1);
    r->gut = f->gutter;
    if (s->vertical) {
      r->w = f->h;
      r->h = f->w;
      r->l = f->in_t;
      r->r = f->in_b;
      r->t = f->in_r;
      r->b = f->in_l;
    }
    else {
      r->w = f->w;
      r->h = f->h;
      r->l = f->in_l;
      r->r = f->in_r;
      r->t = f->in_t;
      r->b = f->in_b;
    }
    r->cw = (r->w - r->l - r->r - r->gut * (r->cols - 1)) / r->cols;
    BdMat m;
    bd_item_matrix(f, &m);
    m = bd_mat_inv(m);
    for (int i = 0; !cell && i < d->nitem; i++) {
      BdItem *o = &d->item[i];
      if (o->page != f->page || !wraps(d, o) || (o->content == BD_C_TEXT && o->story == story)) continue;
      BdRect b;
      bd_item_bounds(o, &b);
      b.x -= o->wrap_off;
      b.y -= o->wrap_off;
      b.w += 2 * o->wrap_off;
      b.h += 2 * o->wrap_off;
      double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
      for (int q = 0; q < 4; q++) {
        BdPt p = bd_mat_pt(m, b.x + (q & 1 ? b.w : 0), b.y + (q & 2 ? b.h : 0));
        x0 = BD_MIN(x0, p.x);
        x1 = BD_MAX(x1, p.x);
        y0 = BD_MIN(y0, p.y);
        y1 = BD_MAX(y1, p.y);
      }
      if (x1 < 0 || y1 < 0 || x0 > f->w || y0 > f->h) continue;
      BdRect q = s->vertical ? (BdRect) {
        y0, f->w - x1, y1 - y0, x1 - x0
} : (BdRect) {
        x0, y0, x1 - x0, y1 - y0
      };
      if (o->wrap == BD_WRAP_JUMP) {
        q.x = -1e5;
        q.w = 2e5;
      }
      BD_NEED(r->ob, r->cob, r->nob + 1);
      r->ob[r->nob++] = q;
    }
  }
  c.st.fresh = 1;
  if (!c.nf) L->overset = 0;
  for (int a = 0; a < s->n && !c.done && c.nf;) {
    int e = bd_para_end(s, a);
    compose_para(&c, a, e);
    a = e + 1;
  }
  /* A newline or forced break belongs to the line it ends. */
  for (int i = 0; i < L->nl; i++) {
    BdLine *l = &L->l[i];
    if (l->end >= s->n || !(s->c[l->end].cp == '\n' || s->c[l->end].cp == BD_CH_LINE || s->c[l->end].cp == BD_CH_COLBREAK || s->c[l->end].cp == BD_CH_FRAMEBREAK)) continue;
    if (i + 1 < L->nl && L->l[i + 1].start <= l->end) continue;
    double x = l->x0;
    BdPAttr pa;
    bd_pattr_resolve(d, s->c[l->end].pa, &pa);
    if (l->end > l->start) {
      x = l->xe;
    } else if (pa.align == BD_CENTER) x = (l->x0 + l->x1) / 2;
    else if (pa.align == BD_RIGHT) x = l->x1;
    L->cx[l->end] = (float)x;
    L->cline[l->end] = i;
    l->end++;
  }
  for (int i = 0; i < c.nf; i++) {
    BdItem *f = bd_item(d, c.f[i].id);
    double bot = -1e9;
    if (!f->valign) continue;
    for (int q = 0; q < L->nl; q++) if (L->l[q].frame == f->id) bot = BD_MAX(bot, L->l[q].base + L->l[q].desc);
    double sh = c.f[i].h - c.f[i].b - bot;
    if (f->valign == BD_V_CENTER) sh /= 2;
    if (bot < -1e8 || sh <= 0) continue;
    for (int q = 0; q < L->nl; q++) if (L->l[q].frame == f->id) {
        L->l[q].base += (float)sh;
        for (int g = L->l[q].g0; g < (q + 1 < L->nl ? L->l[q + 1].g0 : L->ng); g++) if (s->vertical) L->g[g].x -= (float)sh;
          else L->g[g].y += (float)sh;
      }
    for (int q = 0; q < L->nd; q++) if (L->d[q].frame == f->id) {
        if (s->vertical) L->d[q].x -= (float)sh;
        else L->d[q].y += (float)sh;
      }
  }
  for (int i = 0; i < c.nf; i++) free(c.f[i].ob);
  free(c.f);
  free(c.ac);
  free(c.W);
  free(c.Y);
  free(c.Z);
  free(c.sh);
  return L;
}
BdRect bd_line_box(const BdDoc *d, const BdLayout *l, const BdLine *n, double x0, double x1) {
  if (!l->vertical) return (BdRect) {
    x0, n->base - n->asc, x1 - x0, n->asc + n->desc
  };
  BdItem *f = bd_item(d, n->frame);
  return (BdRect) {
    (f ? f->w : 0) - n->base - n->desc, x0, n->asc + n->desc, x1 - x0
  };
}
int bd_caret_line(const BdDoc *d, const BdLayout *l, int ci, int *frame, BdPt *a, BdPt *b) {
  if (!l || ci < 0 || ci >= l->ccx || l->cline[ci] < 0 || l->cline[ci] >= l->nl) return 0;
  const BdLine *n = &l->l[l->cline[ci]];
  BdRect r = bd_line_box(d, l, n, l->cx[ci], l->cx[ci]);
  *frame = n->frame;
  *a = (BdPt) {
    r.x, r.y
  };
  *b = l->vertical ? (BdPt) {
    r.x + r.w, r.y
} : (BdPt) {
    r.x, r.y + r.h
  };
  return 1;
}
int bd_text_hit(const BdDoc *d, const BdLayout *l, int frame, double x, double y) {
  BdItem *f = bd_item(d, frame);
  double u = x, v = y, best = 1e18;
  const BdLine *n = NULL;
  if (!f || !l) return 0;
  if (l->vertical) {
    u = y;
    v = f->w - x;
  }
  for (int i = 0; i < l->nl; i++) {
    const BdLine *q = &l->l[i];
    if (q->frame != frame) continue;
    double dv = v < q->base - q->asc ? q->base - q->asc - v : v > q->base + q->desc ? v - q->base - q->desc : 0, du = u < q->x0 ? q->x0 - u : u > q->x1 ? u - q->x1 : 0, k = dv + du * 1000 * (f->cols > 1) + du * 1e-3;
    if (k < best) {
      best = k;
      n = q;
    }
  }
  if (!n) return l->overset >= 0 ? l->overset : 0;
  for (int i = n->start; i < n->end - 1; i++) if (u < (l->cx[i] + l->cx[i + 1]) / 2) return i;
  return BD_MAX(n->end - 1, n->start);
}

/* ════════ tables ════════ */
/* A cell is an ordinary text frame with its own story, so typing, the caret, composition
 * and export need nothing special; the table only places the cells and draws the lines. */
static int *cell_map(const BdDoc *d, const BdItem *t) {                /* item index + 1 for every place */
  int *m = bd_alloc((size_t)(t->nrow * t->ncol) * sizeof(int));
  for (int i = 0; i < d->nitem; i++) {
    const BdItem *c = &d->item[i];
    if (c->table != t->id) continue;
    for (int r = BD_MAX(c->row, 0); r < c->row + c->rspan && r < t->nrow; r++)
      for (int k = BD_MAX(c->col, 0); k < c->col + c->cspan && k < t->ncol; k++) if (!m[r * t->ncol + k]) m[r * t->ncol + k] = i + 1;
  }
  return m;
}
BdItem *bd_cell(const BdDoc *d, int table, int row, int col) {
  for (int i = 0; i < d->nitem; i++) {
    BdItem *c = &d->item[i];
    if (table && c->table == table && row >= c->row && row < c->row + c->rspan && col >= c->col && col < c->col + c->cspan) return c;
  }
  return NULL;
}
/* `like`: cell whose look the new one takes, 0 none. */
static int cell_new(BdDoc *d, int table, int row, int col, int like) {
  int st = bd_story_add(d)->id;
  BdItem t = *bd_item(d, table);
  BdItem *c = bd_item_add(d, t.page, t.layer, BD_RECT, t.x, t.y, 10, 10), *o = bd_item(d, like);
  if (o) {
    BdStory *a = bd_story(d, o->story), *b = bd_story(d, st);
    int id = c->id;
    *c = *o;
    c->id = id;
    b->vertical = a->vertical;
    b->c[0] = a->c[a->n - 1];
  }
  else c->in_t = c->in_l = c->in_b = c->in_r = 4;
  c->content = BD_C_TEXT;
  c->story = st;
  c->table = table;
  c->row = row;
  c->col = col;
  c->rspan = c->cspan = 1;
  return c->id;
}
static int table_repair(BdDoc *d, int table) {
  int fixed = 0;
  BdItem *t = bd_item(d, table);
  t->next = t->prev = t->story = 0;
  t->head = BD_CLAMP(t->head, 0, t->nrow);
  for (int i = 0; i < t->ncol; i++) if (!(t->tw[i] > 0)) t->tw[i] = 10;
  for (int i = d->nitem - 1; i >= 0; i--) {
    BdItem *c = &d->item[i];
    if (c->table != table || c->content != BD_C_TEXT) continue;
    int bad = c->row < 0 || c->col < 0 || c->rspan < 1 || c->cspan < 1 || c->row >= t->nrow || c->col >= t->ncol || c->rspan > t->nrow - c->row || c->cspan > t->ncol - c->col;
    for (int k = 0; k < i && !bad; k++) {
      const BdItem *o = &d->item[k];
      bad = o->table == table && o->row < c->row + c->rspan && c->row < o->row + o->rspan && o->col < c->col + c->cspan && c->col < o->col + o->cspan;
    }
    if (!bad) continue;
    bd_item_remove(d, c->id);
    t = bd_item(d, table);
    fixed++;
  }
  int *m = cell_map(d, t), nr = t->nrow, nc = t->ncol;
  for (int i = 0; i < nr * nc; i++) if (!m[i]) {
      cell_new(d, table, i / nc, i % nc, 0);
      fixed++;
    }
  free(m);
  return fixed;
}
int bd_table_add(BdDoc *d, int page, int layer, double x, double y, double w, double h, int rows, int cols) {
  cols = BD_CLAMP(cols, 1, BD_COLS_MAX);
  rows = BD_CLAMP(rows, 1, BD_MIN(BD_ROWS_MAX, BD_CELLS_MAX / cols));
  BdItem *t = bd_item_add(d, page, layer, BD_RECT, x, y, BD_MAX(w, cols), BD_MAX(h, rows));
  int id = t->id;
  t->content = BD_C_TABLE;
  t->nrow = rows;
  t->ncol = cols;
  t->stroke = BD_SW_BLACK;
  t->stroke_w = 0.5;
  t->th = t->h;
  t->tw = bd_alloc((size_t)(cols + 2 * rows) * sizeof(float));
  for (int i = 0; i < cols; i++) t->tw[i] = (float)(t->w / cols);
  for (int i = 0; i < 2 * rows; i++) t->tw[cols + i] = (float)(t->h / rows);
  for (int i = 0; i < rows * cols; i++) cell_new(d, id, i / cols, i % cols, 0);
  return id;
}
/* Changes the counts and copies the sizes; `at` rows or columns are kept before the change. */
static void table_dims(BdItem *t, int rows, int at, int n) {
  int nc = t->ncol + (rows ? 0 : n), nr = t->nrow + (rows ? n : 0);
  float *w = bd_alloc((size_t)(nc + 2 * nr) * sizeof(float));
#define OLD(i, max) BD_CLAMP((i) < at ? (i) : n > 0 && (i) < at + n ? (at ? at - 1 : 0) : (i) - n, 0, (max) - 1)
  for (int i = 0; i < nc; i++) w[i] = t->tw[rows ? i : OLD(i, t->ncol)];
  for (int i = 0; i < nr; i++) for (int k = 0; k < 2; k++) w[nc + k * nr + i] = t->tw[t->ncol + k * t->nrow + (rows ? OLD(i, t->nrow) : i)];
#undef OLD
  free(t->tw);
  t->tw = w;
  t->ncol = nc;
  t->nrow = nr;
  t->w = 0;
  t->h = 0;
  for (int i = 0; i < nc; i++) t->w += w[i];
  for (int i = 0; i < nr; i++) t->h += w[nc + nr + i];
  t->th = t->h;
}
int bd_table_insert(BdDoc *d, int table, int rows, int at, int n) {
  BdItem *t = bd_item(d, table);
  if (!t || t->content != BD_C_TABLE || n < 1) return 0;
  int nr = t->nrow + (rows ? n : 0), nc = t->ncol + (rows ? 0 : n);
  if (nr > BD_ROWS_MAX || nc > BD_COLS_MAX || nr * nc > BD_CELLS_MAX) return 0;
  at = BD_CLAMP(at, 0, rows ? t->nrow : t->ncol);
  for (int i = 0; i < d->nitem; i++) {
    BdItem *c = &d->item[i];
    if (c->table != table) continue;
    int *p = rows ? &c->row : &c->col, *s = rows ? &c->rspan : &c->cspan;
    if (*p >= at) *p += n;
    else if (*p + *s > at) *s += n;
  }
  table_dims(t, rows, at, n);
  int *m = cell_map(d, t), like = at ? at - 1 : n;
  for (int i = 0; i < nr * nc; i++) if (!m[i]) {
      int k = m[rows ? like * nc + i % nc : i / nc * nc + like];
      cell_new(d, table, i / nc, i % nc, k ? d->item[k - 1].id : 0);
    }
  free(m);
  return 1;
}
int bd_table_delete(BdDoc *d, int table, int rows, int at, int n) {
  BdItem *t = bd_item(d, table);
  if (!t || t->content != BD_C_TABLE || at < 0) return 0;
  int max = rows ? t->nrow : t->ncol;
  n = BD_MIN(n, max - at);
  if (n < 1 || n >= max) return 0;
  for (int i = d->nitem - 1; i >= 0; i--) {
    BdItem *c = &d->item[i];
    if (c->table != table) continue;
    int *p = rows ? &c->row : &c->col, *s = rows ? &c->rspan : &c->cspan, a = *p, e = *p + *s;
    int cut = BD_MAX(BD_MIN(e, at + n) - BD_MAX(a, at), 0);
    if (cut == *s) {
      bd_item_remove(d, c->id);
      i = BD_MIN(i, d->nitem);
      continue;
    }
    *s -= cut;
    if (a >= at + n) *p = a - n;
    else if (a > at) *p = at;
  }
  t = bd_item(d, table);
  table_dims(t, rows, at, -n);
  t->head = BD_MIN(t->head, t->nrow);
  return 1;
}
int bd_table_merge(BdDoc *d, int table, int r0, int c0, int r1, int c1) {
  for (int again = 1; again;) {                                         /* the range must hold whole cells */
    again = 0;
    for (int i = 0; i < d->nitem; i++) {
      const BdItem *c = &d->item[i];
      if (c->table != table || c->row > r1 || c->col > c1 || c->row + c->rspan <= r0 || c->col + c->cspan <= c0) continue;
      int a = BD_MIN(r0, c->row), b = BD_MIN(c0, c->col), e = BD_MAX(r1, c->row + c->rspan - 1), f = BD_MAX(c1, c->col + c->cspan - 1);
      again |= a != r0 || b != c0 || e != r1 || f != c1;
      r0 = a, c0 = b, r1 = e, c1 = f;
    }
  }
  BdItem *k = bd_cell(d, table, r0, c0);
  if (!k || (k->rspan == r1 - r0 + 1 && k->cspan == c1 - c0 + 1)) return 0;
  int id = k->id, story = k->story;
  for (int r = r0; r <= r1; r++) for (int c = c0; c <= c1; c++) {
      BdItem *o = bd_cell(d, table, r, c);
      if (!o || o->id == id) continue;
      BdStory *a = bd_story(d, story), *b = bd_story(d, o->story);
      if (b->n > 1) {                                                   /* the texts follow each other as paragraphs */
        if (a->n > 1) bd_story_insert(a, a->n, b->c, b->n);
        else {
          bd_story_insert(a, 0, b->c, b->n);
          a->n--;
        }
      }
      bd_item_remove(d, o->id);
    }
  k = bd_item(d, id);
  k->rspan = r1 - r0 + 1;
  k->cspan = c1 - c0 + 1;
  return id;
}
int bd_table_split(BdDoc *d, int cell) {
  BdItem *c = bd_item(d, cell);
  if (!c || !c->table || (c->rspan == 1 && c->cspan == 1)) return 0;
  BdItem k = *c;
  c->rspan = c->cspan = 1;
  for (int i = 1; i < k.rspan * k.cspan; i++) cell_new(d, k.table, k.row + i / k.cspan, k.col + i % k.cspan, cell);
  return 1;
}
int bd_table_lines(const BdDoc *d, const BdItem *t, BdTabLine **out) {
  int *m = cell_map(d, t), n = 0, cap = 0, nr = t->nrow, nc = t->ncol;
  BdTabLine *v = NULL;
  const float *w = t->tw, *h = t->tw + nc + nr;
  for (int dir = 0; dir < 2; dir++) {                                   /* 0 horizontal lines, 1 vertical ones */
    int lines = dir ? nc : nr, units = dir ? nr : nc;
    double pos = 0;
    for (int i = 0; i <= lines; i++) {
      double u = 0;
      int last = -1;
      for (int k = 0; k < units; k++) {
        double len = dir ? h[k] : w[k];
        int a = i ? m[dir ? k * nc + i - 1 : (i - 1) * nc + k] : 0, b = i < lines ? m[dir ? k * nc + i : i * nc + k] : 0;
        const BdItem *x = a ? &d->item[a - 1] : NULL, *y = b ? &d->item[b - 1] : NULL;
        int outer = !i || i == lines, col = outer ? t->stroke : dir ? t->vline : t->hline;
        float wd = outer ? t->stroke_w : dir ? t->vline_w : t->hline_w;
        if (x) {
          float o = dir ? x->br : x->bb;
          if (o >= 0) wd = o, col = x->stroke ? x->stroke : col ? col : BD_SW_BLACK;
        }
        if (y) {
          float o = dir ? y->bl : y->bt;
          if (o >= 0 && !(x && (dir ? x->br : x->bb) > o)) wd = o, col = y->stroke ? y->stroke : col ? col : BD_SW_BLACK;
        }
        if (a == b || !col || wd <= 0) last = -1;
        else if (last >= 0 && v[last].w == wd && v[last].color == col) *(dir ? &v[last].y1 : &v[last].x1) = u + len;
        else {
          BD_NEED(v, cap, n + 1);
          v[n] = dir ? (BdTabLine) {
            pos, u, pos, u + len, wd, 1, col
} : (BdTabLine) {
            u, pos, u + len, pos, wd, 1, col
          };
          last = n++;
        }
        u += len;
      }
      if (i < lines) pos += dir ? w[i] : h[i];
    }
  }
  for (int i = 0; i < n; i++) {                                         /* square ends close the corners */
    double e = v[i].w / 2;
    if (v[i].y0 == v[i].y1) v[i].x0 -= e, v[i].x1 += e;
    else v[i].y0 -= e, v[i].y1 += e;
  }
  free(m);
  *out = v;
  return n;
}
static uint64_t table_key(const BdDoc *d, const BdItem *t, uint64_t styles) {
  double g[] = {t->id, t->page, t->layer, t->x, t->y, t->w, t->h, t->rot, t->hidden, t->locked, t->nrow, t->ncol, t->th};
  uint64_t k = hash_bytes(styles, g, sizeof g);
  k = hash_bytes(k, t->tw, (size_t)(t->ncol + 2 * t->nrow) * sizeof(float));
  for (int i = 0; i < d->nitem; i++) {
    const BdItem *c = &d->item[i];
    if (c->table != t->id) continue;
    double q[] = {c->id, c->page, c->layer, c->x, c->y, c->w, c->h, c->rot, c->row, c->col, c->rspan, c->cspan, c->in_t, c->in_l, c->in_b, c->in_r, c->cols, c->gutter, c->hidden, c->locked};
    k = hash_bytes(k, q, sizeof q);
    const BdStory *s = bd_story(d, c->story);
    k = hash_bytes(k + (uint64_t)s->vertical, s->c, (size_t)s->n * sizeof(BdChar));
  }
  return k;
}
static double cell_need(BdComposer *cp, BdDoc *d, BdItem *c) {          /* least height of its text */
  const BdStory *s = bd_story(d, c->story);
  if (s->vertical) return c->in_t + c->in_b;
  double h = c->h, e = c->in_t;
  int va = c->valign;
  c->h = 14400;
  c->valign = 0;
  const BdLayout *l = bd_compose(cp, d, c->story, 0);
  for (int i = 0; l && i < l->nl; i++) e = BD_MAX(e, l->l[i].base + l->l[i].desc);
  c->h = h;
  c->valign = va;
  return e + c->in_b;
}
void bd_tables_update(BdComposer *cp, BdDoc *d) {
  uint64_t styles = 0;
  for (int i = 0; i < d->nitem; i++) {
    BdItem *t = &d->item[i];
    if (t->content != BD_C_TABLE) continue;
    if (!styles) {
      styles = hash_bytes(nfont + 1, d->pstyle, (size_t)d->npstyle * sizeof(BdPStyle));
      styles = hash_bytes(styles, d->cstyle, (size_t)d->ncstyle * sizeof(BdCStyle));
      styles = hash_bytes(styles, d->ca, (size_t)d->nca * sizeof(BdCAttr));
      styles = hash_bytes(styles, d->pa, (size_t)d->npa * sizeof(BdPAttr)) | 1;
    }
    if (table_key(d, t, styles) == t->tkey) continue;
    int nr = t->nrow, nc = t->ncol;
    float *w = t->tw, *min = w + nc, *h = min + nr;
    double sw = 0, sh = 0;
    for (int k = 0; k < nc; k++) sw += w[k];
    t->w = BD_MAX(t->w, nc * 2);
    if (fabs(sw - t->w) > 1e-3) for (int k = 0; k < nc; k++) w[k] = (float)(sw > 0 ? w[k] * t->w / sw : t->w / nc);
    if (t->th > 0 && fabs(t->h - t->th) > 1e-3) for (int k = 0; k < nr; k++) min[k] = (float)(h[k] * t->h / t->th);
    for (int k = 0; k < nr; k++) h[k] = BD_MAX(min[k], 2);
    for (int pass = 0; pass < 2; pass++) for (int k = 0; k < d->nitem; k++) {       /* cells over several rows last */
        BdItem *c = &d->item[k];
        if (c->table != t->id || (c->rspan > 1) != pass) continue;
        c->w = 0;
        for (int q = 0; q < c->cspan; q++) c->w += w[c->col + q];
        double need = cell_need(cp, d, c), have = 0;
        for (int q = 0; q < c->rspan; q++) have += h[c->row + q];
        if (need > have) h[c->row + c->rspan - 1] += (float)(need - have);
      }
    for (int k = 0; k < nr; k++) sh += h[k];
    BdMat m;
    bd_item_matrix(t, &m);
    BdPt o = bd_mat_pt(m, 0, 0);
    t->h = t->th = sh;
    double a = t->rot * BD_PI / 180, cs = cos(a), sn = sin(a);
    m = (BdMat) {
      cs, sn, -sn, cs, o.x, o.y                                          /* the first corner stays when the height changes */
    };
    BdPt q = bd_mat_pt(m, t->w / 2, t->h / 2);
    if (t->rot != 0) t->x = q.x - t->w / 2, t->y = q.y - t->h / 2;
    for (int k = 0; k < d->nitem; k++) {
      BdItem *c = &d->item[k];
      if (c->table != t->id) continue;
      double x = 0, y = 0;
      c->h = 0;
      for (int z = 0; z < c->col; z++) x += w[z];
      for (int z = 0; z < c->row; z++) y += h[z];
      for (int z = 0; z < c->rspan; z++) c->h += h[c->row + z];
      q = bd_mat_pt(m, x + c->w / 2, y + c->h / 2);
      c->x = q.x - c->w / 2;
      c->y = q.y - c->h / 2;
      c->rot = t->rot;
      c->page = t->page;
      c->layer = t->layer;
      c->hidden = t->hidden;
      c->locked = t->locked;
    }
    t->tkey = table_key(d, t, styles);
  }
}
/* A cell as it is painted: with the table's opacity and its row's fill. */
static BdItem cell_look(const BdItem *t, const BdItem *c) {
  BdItem v = *c;
  v.opacity *= t->opacity;
  v.stroke = 0;
  if (!v.fill) {
    if (c->row < t->head) v.fill = t->headfill, v.fill_tint = t->headtint;
    else if ((c->row - t->head) & 1) v.fill = t->alt, v.fill_tint = t->alttint;
  }
  return v;
}

/* ════════ page rendering ════════ */
static uint32_t stop_rgb(const BdStop *s, double tint) {
  float c[3];
  if (s->cmyk) bd_cmyk_rgb(s->c, c);
  else memcpy(c, s->c, sizeof c);
  uint32_t v = 0;
  for (int i = 0; i < 3; i++) v = v << 8 | (uint32_t)lround((1 - (1 - c[i]) * tint) * 255);
  return v;
}
/* Gradient axis across a box: direction by angle, long enough to reach the corners. */
static void grad_axis(BdRect b, double angle, BdPt *p0, BdPt *p1) {
  double a = angle * BD_PI / 180, c = cos(a), s = -sin(a), l = (fabs(c) * b.w + fabs(s) * b.h) / 2, mx = b.x + b.w / 2, my = b.y + b.h / 2;
  *p0 = (BdPt) {
    mx - c * l, my - s * l
  };
  *p1 = (BdPt) {
    mx + c * l, my + s * l
  };
}
void bd_swatch_ink(const BdDoc *d, int sw, double tint, double angle, double op, BdRect b, BdMat m, BdInk *k) {
  BdSwatch *s = bd_swatch(d, sw);
  float c[3];
  bd_swatch_rgb(d, sw, tint, c);
  *k = bd_ink(c[0], c[1], c[2], (float)(s ? op : 0));
  if (!s || s->mode < BD_SW_LINEAR || s->nstop < 2) return;
  k->kind = s->mode == BD_SW_LINEAR ? 1 : 2;
  BdMat g;
  if (k->kind == 1) {
    BdPt p, q;
    grad_axis(b, angle, &p, &q);
    double dx = q.x - p.x, dy = q.y - p.y;
    if (hypot(dx, dy) < 1e-6) dx = 1;
    g = (BdMat) {
      dx, dy, -dy, dx, p.x, p.y
    };
  }
  else {
    double r = BD_MAX(hypot(b.w, b.h) / 2, 1e-3);
    g = (BdMat) {
      r, 0, 0, r, b.x + b.w / 2, b.y + b.h / 2
    };
  }
  k->inv = bd_mat_inv(bd_mat_mul(m, g));
  for (int i = 0, j = 0; i < 256; i++) {
    float t = (float)i / 255;
    while (j < s->nstop - 2 && t > s->stop[j + 1].pos) j++;
    const BdStop *u = &s->stop[j], *v = &s->stop[j + 1];
    float f = v->pos > u->pos ? BD_CLAMP((t - u->pos) / (v->pos - u->pos), 0, 1) : t >= v->pos;
    uint32_t A = stop_rgb(u, tint), B = stop_rgb(v, tint), o = 0;
    for (int sh = 16; sh >= 0; sh -= 8) {
      float x = (float)(A >> sh & 255), y = (float)(B >> sh & 255);
      o |= (uint32_t)(x + (y - x) * f + 0.5f) << sh;
    }
    k->lut[i] = o;
  }
}
static double mat_scale(BdMat m) {
  return sqrt(fabs(m.a * m.d - m.b * m.c));
}
static void text_paths(BdComposer *cp, const BdDoc *d, const BdItem *it, BdMat m, int page, BdPath *p) {
  const BdLayout *l = bd_compose(cp, d, it->story, page);
  for (int i = 0; l && i < l->nl; i++) {
    if (l->l[i].frame != it->id) continue;
    for (int g = l->l[i].g0; g < (i + 1 < l->nl ? l->l[i + 1].g0 : l->ng); g++) {
      const BdGlyph *q = &l->g[g];
      bd_font_outline(q->face, q->gid, p, bd_mat_mul(m, glyph_mat(q->x, q->y, q->size, q->rot)), 0.1);
    }
  }
}
static int solid(const BdItem *it) {
  return it->fill || (it->content == BD_C_IMAGE && it->image);
}
void bd_item_shadow_mask(BdComposer *cp, const BdDoc *d, const BdItem *it, BdMat m, int page, BdMask *o) {
  double s = mat_scale(m), blur = it->sh_blur * s;
  BdPath p = {0};
  if (solid(it) || it->content != BD_C_TEXT) {
    bd_item_outline(it, &p, 0.1 / BD_MAX(s, 1e-3));
    bd_path_transform(&p, m);
  }
  else text_paths(cp, d, it, m, page, &p);
  double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
  for (int i = 0; i < p.n; i++) {
    x0 = BD_MIN(x0, p.p[i].x);
    x1 = BD_MAX(x1, p.p[i].x);
    y0 = BD_MIN(y0, p.p[i].y);
    y1 = BD_MAX(y1, p.p[i].y);
  }
  memset(o, 0, sizeof *o);
  if (p.n && x1 - x0 < 12000 && y1 - y0 < 12000) {
    int pad = (int)ceil(blur * 1.6) + 2;
    bd_mask_init(o, (int)floor(x0) - pad, (int)floor(y0) - pad, (int)ceil(x1 - x0) + 2 * pad + 1, (int)ceil(y1 - y0) + 2 * pad + 1);
    bd_mask_add(o, &p);
    bd_mask_blur(o, blur / 2);
  }
  bd_path_free(&p);
}
void bd_render_item(BdCanvas *c, BdComposer *cp, const BdDoc *d, const BdItem *it, BdMat pm, int page) {
  BdMat im;
  bd_item_matrix(it, &im);
  BdMat m = bd_mat_mul(pm, im);
  double s = mat_scale(m), ext = it->stroke_w * 2 + (it->shadow ? fabs(it->sh_x) + fabs(it->sh_y) + 2 * it->sh_blur : 0) + (it->content == BD_C_TEXT ? 40 : 0);
  double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
  for (int i = 0; i < 4; i++) {
    BdPt q = bd_mat_pt(m, i & 1 ? it->w + ext : -ext, i & 2 ? it->h + ext : -ext);
    x0 = BD_MIN(x0, q.x);
    x1 = BD_MAX(x1, q.x);
    y0 = BD_MIN(y0, q.y);
    y1 = BD_MAX(y1, q.y);
  }
  if (x1 < c->cx0 || y1 < c->cy0 || x0 > c->cx1 || y0 > c->cy1) return;
  BdPath p = {0};
  bd_item_outline(it, &p, 0.1 / BD_MAX(s, 1e-3));
  bd_path_transform(&p, m);
  BdRect box = {0, 0, it->w, it->h};
  BdInk k;
  if (it->shadow && it->sh_opacity > 0) {
    BdMask mk;
    bd_item_shadow_mask(cp, d, it, m, page, &mk);
    if (mk.v) {
      bd_swatch_ink(d, it->sh_color, 1, 0, it->sh_opacity * it->opacity, box, m, &k);
      k.kind = 0;
      bd_mask_paint(c, &mk, (int)lround(it->sh_x * s), (int)lround(it->sh_y * s), &k);
    }
    bd_mask_free(&mk);
  }
  if (it->fill && it->shape != BD_LINE) {
    bd_swatch_ink(d, it->fill, it->fill_tint, it->fill_angle, it->opacity, box, m, &k);
    bd_fill(c, &p, &k);
  }
  BdImage *img = it->content == BD_C_IMAGE ? bd_image(d, it->image) : NULL;
  if (img && bd_blob_decode(img->blob)) {
    double per = 1 / BD_MAX(it->img_s * s, 1e-9);
    const BdMip *mp = bd_blob_mip(img->blob, per);
    double ux = it->img_s * img->blob->w / mp->w, uy = it->img_s * img->blob->h / mp->h;
    k = bd_ink(0, 0, 0, it->opacity);
    k.kind = 3;
    k.mip = mp;
    k.inv = bd_mat_inv(bd_mat_mul(m, (BdMat) {
      ux, 0, 0, uy, it->img_x, it->img_y
    }));
    bd_fill(c, &p, &k);
  }
  if (it->content == BD_C_TABLE) {
    bd_path_free(&p);
    for (int i = 0; i < d->nitem; i++) if (d->item[i].table == it->id) {
        BdItem v = cell_look(it, &d->item[i]);
        bd_render_item(c, cp, d, &v, pm, page);
      }
    BdTabLine *l;
    int n = bd_table_lines(d, it, &l);
    for (int i = 0; i < n; i++) {
      BdPt a = bd_mat_pt(m, l[i].x0, l[i].y0), b = bd_mat_pt(m, l[i].x1, l[i].y1);
      bd_swatch_ink(d, l[i].color, l[i].tint, 0, it->opacity, box, m, &k);
      bd_line(c, a.x, a.y, b.x, b.y, l[i].w * s, &k);
    }
    free(l);
    return;
  }
  if (it->stroke && it->stroke_w > 0) {
    bd_swatch_ink(d, it->stroke, it->stroke_tint, it->fill_angle, it->opacity, box, m, &k);
    double w = it->stroke_w * s;
    if (it->dash) {
      BdPath q = {0};
      bd_dash(&p, &q, it->dash == BD_DASH_DASH ? w * 4 : w, it->dash == BD_DASH_DASH ? w * 2.5 : w);
      bd_stroke(c, &q, w, &k);
      bd_path_free(&q);
    }
    else bd_stroke(c, &p, w, &k);
  }
  bd_path_free(&p);
  if (it->content != BD_C_TEXT) return;
  const BdLayout *l = bd_compose(cp, d, it->story, page);
  int col = -1;
  float tint = -1;
  int upright = fabs(m.b) < 1e-9 && fabs(m.c) < 1e-9 && m.a > 0;
  for (int i = 0; l && i < l->nl; i++) {
    if (l->l[i].frame != it->id) continue;
    for (int g = l->l[i].g0; g < (i + 1 < l->nl ? l->l[i + 1].g0 : l->ng); g++) {
      const BdGlyph *q = &l->g[g];
      if (q->color != col || q->tint != tint) {
        bd_swatch_ink(d, q->color, q->tint, it->fill_angle, it->opacity, box, m, &k);
        col = q->color;
        tint = q->tint;
      }
      if (upright) {
        BdPt o = bd_mat_pt(m, q->x, q->y);
        bd_glyph(c, q->face, q->gid, o.x, o.y, q->size * s, q->rot, &k);
        continue;
      }
      BdPath gp = {0};
      bd_font_outline(q->face, q->gid, &gp, bd_mat_mul(m, glyph_mat(q->x, q->y, q->size, q->rot)), 0.1);
      bd_fill(c, &gp, &k);
      bd_path_free(&gp);
    }
  }
  for (int i = 0; l && i < l->nd; i++) {
    const BdDeco *q = &l->d[i];
    BdPath r = {0};
    if (q->frame != it->id) continue;
    bd_path_move(&r, q->x, q->y);
    bd_path_line(&r, q->x + q->w, q->y);
    bd_path_line(&r, q->x + q->w, q->y + q->h);
    bd_path_line(&r, q->x, q->y + q->h);
    bd_path_close(&r);
    bd_path_transform(&r, m);
    bd_swatch_ink(d, q->color, q->tint, 0, it->opacity, box, m, &k);
    bd_fill(c, &r, &k);
    bd_path_free(&r);
  }
}
int bd_page_items(const BdDoc *d, int page, const BdItem ***out) {
  const BdItem **v = NULL;
  int n = 0, cap = 0, idx = bd_page_index(d, page), pp = 0;
  if (idx >= 0) {
    BdParent *p = bd_parent(d, d->page[idx].parent);
    if (p) pp = p->npage == 1 ? p->page[0] : p->page[bd_page_side(d, idx)];
  }
  for (int l = 0; l < d->nlayer; l++) {
    if (!d->layer[l].visible) continue;
    for (int pass = 0; pass < 2; pass++) {
      int want = pass ? page : pp;
      for (int i = 0; want && i < d->nitem; i++) {
        const BdItem *it = &d->item[i];
        if (it->page != want || it->layer != d->layer[l].id || it->hidden || it->table) continue;
        BD_NEED(v, cap, n + 1);
        v[n++] = it;
      }
    }
  }
  *out = v;
  return n;
}
/* A page alone, including what reaches over from the other page of its spread. */
void bd_render_page(BdCanvas *c, BdComposer *cp, const BdDoc *d, int index, BdMat m) {
  if (index < 0 || index >= d->npage) return;
  bd_proof(d);
  const BdItem **v;
  int n, o = -1;
  double dx = 0;
  if (d->facing) {
    int side = bd_page_side(d, index);
    int first = d->rtl ? side == 1 : side == 0;
    o = first ? index + 1 : index - 1;
    dx = side == 0 ? d->w : -d->w;
    if (o < 0 || o >= d->npage) o = -1;
  }
  if (o >= 0) {
    n = bd_page_items(d, d->page[o].id, &v);
    for (int i = 0; i < n; i++) if (v[i]->page == d->page[o].id) bd_render_item(c, cp, d, v[i], bd_mat_mul(m, (BdMat) {
        1, 0, 0, 1, dx, 0
      }), d->page[o].id);
    free(v);
  }
  n = bd_page_items(d, d->page[index].id, &v);
  for (int i = 0; i < n; i++) bd_render_item(c, cp, d, v[i], m, d->page[index].id);
  free(v);
}
uint8_t *bd_export_png(BdComposer *cp, const BdDoc *d, int index, double dpi, size_t *n) {
  double s = BD_CLAMP(dpi, 9, 1200) / 72;
  if (d->w * s * d->h * s > 3e8) s = sqrt(3e8 / (d->w * d->h));
  BdCanvas c = {0};
  bd_canvas_init(&c, (int)lround(d->w * s), (int)lround(d->h * s));
  memset(c.px, 255, (size_t)c.w * (size_t)c.h * 4);
  bd_render_page(&c, cp, d, index, (BdMat) {
    s, 0, 0, s, 0, 0
  });
  uint8_t *p = png_pack(c.px, c.w, c.h, 4, n);
  bd_canvas_free(&c);
  return p;
}

/* ════════ PDF ════════ */
typedef struct {
  BdBuf o;
  int *off;
  int n, cap;
} Pdf;
static int pdf_new(Pdf *p) {
  BD_NEED(p->off, p->cap, p->n + 2);
  return ++p->n;
}
static void pdf_begin(Pdf *p, int id) {
  p->off[id] = p->o.n;
  bd_buf_fmt(&p->o, "%d 0 obj\n", id);
}
static void pdf_stream(Pdf *p, int id, const char *dict, const void *data, size_t n, int pack) {
  size_t zn = 0;
  uint8_t *z = pack ? df_zlib(data, n, &zn) : NULL;
  pdf_begin(p, id);
  bd_buf_fmt(&p->o, "<<%s%s/Length %d>>\nstream\n", dict, z ? "/Filter/FlateDecode" : "", (int)(z ? zn : n));
  bd_buf_put(&p->o, z ? (void *)z : data, z ? zn : n);
  bd_buf_str(&p->o, "\nendstream\nendobj\n");
  free(z);
}
typedef struct {
  int obj, *pair, w, h;
} PImg;
typedef struct {
  Pdf p;
  int x, rgbcs;                        /* PDF/X kind; ICCBased sRGB profile, 0 = DeviceRGB */
  BdIcc *cmyk;                         /* set: everything becomes CMYK */
  float *cube;
  const BdDoc *d;
  BdComposer *cp;
  BdBuf c, res_x, res_g, res_s;
  uint8_t **used;
  uint32_t **uni;
  int *fobj;
  int *imgobj;
  int nx, ng, ns;
  double H;
} Px;
static void num(BdBuf *b, double v) {
  bd_buf_num(b, v);
  bd_buf_put(b, " ", 1);
}
static void nums(BdBuf *b, const double *v, int n, const char *op) {
  for (int i = 0; i < n; i++) num(b, v[i]);
  bd_buf_str(b, op);
  bd_buf_put(b, "\n", 1);
}
static void cm(BdBuf *b, BdMat m) {
  double v[6] = {m.a, m.b, m.c, m.d, m.e, m.f};
  nums(b, v, 6, "cm");
}
static void pdf_path(BdBuf *b, const BdItem *it) {
  if (it->shape == BD_PATH || it->shape == BD_ELLIPSE || (it->shape == BD_RECT && it->corner)) {     /* keep real curves for free paths */
    if (it->shape == BD_PATH) {
      for (int i = 0; i < it->npt + (it->closed ? 1 : 0); i++) {
        const BdAnchor *a = &it->pt[i % it->npt], *q = i ? &it->pt[i - 1] : a;
        if (!i) {
          double v[2] = {a->p.x, a->p.y};
          nums(b, v, 2, "m");
        }
        else {
          double v[6] = {q->out.x, q->out.y, a->in.x, a->in.y, a->p.x, a->p.y};
          nums(b, v, 6, "c");
        }
      }
      if (it->closed) bd_buf_str(b, "h\n");
      return;
    }
  }
  BdPath p = {0};
  bd_item_outline(it, &p, 0.01);
  for (int s = 0; s < p.ns; s++) {
    int a = p.start[s], e = s + 1 < p.ns ? p.start[s + 1] : p.n;
    for (int i = a; i < e; i++) {
      double v[2] = {p.p[i].x, p.p[i].y};
      nums(b, v, 2, i == a ? "m" : "l");
    }
    if (p.closed[s]) bd_buf_str(b, "h\n");
  }
  bd_path_free(&p);
}
/* RGB to CMYK for flat colours: neutral ones use black ink only, so that text stays sharp. */
static void pdf_cmyk(const Px *x, const float rgb[3], float c[4]) {
  if (fabsf(rgb[0] - rgb[1]) > 0.002f || fabsf(rgb[1] - rgb[2]) > 0.002f) {
    bd_icc_from_rgb(x->cmyk, rgb, c);
    return;
  }
  float k[4] = {0, 0, 0, 0}, o[3], lo = 0, hi = 1;
  for (int i = 0; i < 12; i++) {
    k[3] = (lo + hi) / 2;
    bd_icc_to_rgb(x->cmyk, k, o);
    if (o[1] > rgb[1]) lo = k[3];
    else hi = k[3];
  }
  memset(c, 0, 4 * sizeof *c);
  c[3] = rgb[1] > 0.998f ? 0 : rgb[1] < 0.002f ? 1 : hi;
}
static const char *pdf_rgbcs(const Px *x, char t[32]) {
  if (x->rgbcs) snprintf(t, 32, "[/ICCBased %d 0 R]", x->rgbcs);
  else bd_copy(t, 32, "/DeviceRGB");
  return t;
}
static void pdf_solid(Px *x, int sw, double tint, int stroke) {
  BdSwatch *s = bd_swatch(x->d, sw);
  double v[4];
  if (s && s->mode == BD_SW_CMYK) {
    for (int i = 0; i < 4; i++) v[i] = s->c[i] * tint;
    nums(&x->c, v, 4, stroke ? "K" : "k");
    return;
  }
  float c[3];
  bd_swatch_rgb(x->d, sw, tint, c);
  if (x->cmyk) {
    float k[4];
    pdf_cmyk(x, c, k);
    for (int i = 0; i < 4; i++) v[i] = k[i];
    nums(&x->c, v, 4, stroke ? "K" : "k");
    return;
  }
  for (int i = 0; i < 3; i++) v[i] = c[i];
  if (x->rgbcs) bd_buf_str(&x->c, stroke ? "/RGB CS " : "/RGB cs ");
  nums(&x->c, v, 3, x->rgbcs ? stroke ? "SC" : "sc" : stroke ? "RG" : "rg");
}
static void pdf_alpha(Px *x, double a) {
  if (a > 0.999) return;
  bd_buf_fmt(&x->res_g, "/G%d<</ca ", ++x->ng);
  num(&x->res_g, a);
  bd_buf_str(&x->res_g, "/CA ");
  num(&x->res_g, a);
  bd_buf_str(&x->res_g, ">>");
  bd_buf_fmt(&x->c, "/G%d gs\n", x->ng);
}
static int is_grad(const BdDoc *d, int sw) {
  BdSwatch *s = bd_swatch(d, sw);
  return s && s->mode >= BD_SW_LINEAR && s->nstop > 1;
}
/* Paints a gradient through the current clip, in item coordinates. */
static void pdf_shade(Px *x, int sw, double tint, double angle, BdRect b) {
  BdSwatch *s = bd_swatch(x->d, sw);
  BdBuf *r = &x->res_s;
  int cmyk = 1, n = s->nstop, ns = 0;
  char cs[32];
  struct {
    double pos;
    float c[4];
  } st[16 * 8 + 1];
  for (int i = 0; i < n; i++) cmyk &= s->stop[i].cmyk;
  for (int i = 0; i < n; i++) {
    const BdStop *t = &s->stop[i], *u = i + 1 < n ? t + 1 : t;
    uint32_t c0 = stop_rgb(t, tint), c1 = stop_rgb(u, tint);
    int steps = i + 1 < n && x->cmyk && !cmyk ? 8 : 1;                   /* converted colours follow the RGB blend */
    for (int k = 0; k < steps; k++, ns++) {
      double f = (double)k / steps;
      float v[3];
      st[ns].pos = t->pos + (u->pos - t->pos) * f;
      for (int q = 0; q < 3; q++) v[q] = (float)(((c0 >> (16 - 8 * q) & 255) * (1 - f) + (c1 >> (16 - 8 * q) & 255) * f) / 255);
      if (cmyk) for (int q = 0; q < 4; q++) st[ns].c[q] = (float)(t->c[q] * tint);
      else if (x->cmyk) bd_icc_from_rgb(x->cmyk, v, st[ns].c);
      else memcpy(st[ns].c, v, sizeof v);
    }
  }
  n = ns;
  int nc = cmyk || x->cmyk ? 4 : 3;
  bd_buf_fmt(r, "/S%d<</ShadingType %d/ColorSpace%s/Extend[true true]/Coords[", ++x->ns, s->mode == BD_SW_LINEAR ? 2 : 3, nc == 4 ? "/DeviceCMYK" : pdf_rgbcs(x, cs));
  if (s->mode == BD_SW_LINEAR) {
    BdPt p, q;
    grad_axis(b, angle, &p, &q);
    num(r, p.x);
    num(r, p.y);
    num(r, q.x);
    num(r, q.y);
  }
  else {
    double cx = b.x + b.w / 2, cy = b.y + b.h / 2;
    num(r, cx);
    num(r, cy);
    num(r, 0);
    num(r, cx);
    num(r, cy);
    num(r, hypot(b.w, b.h) / 2);
  }
  bd_buf_str(r, "]/Function<</FunctionType 3/Domain[0 1]/Functions[");
  for (int i = 0; i + 1 < n; i++) {
    bd_buf_str(r, "<</FunctionType 2/Domain[0 1]/N 1");
    for (int e = 0; e < 2; e++) {
      bd_buf_str(r, e ? "/C1[" : "/C0[");
      for (int k = 0; k < nc; k++) num(r, st[i + e].c[k]);
      bd_buf_str(r, "]");
    }
    bd_buf_str(r, ">>");
  }
  bd_buf_str(r, "]/Bounds[");
  for (int i = 1; i + 1 < n; i++) num(r, BD_CLAMP(st[i].pos, 0.0001 * i, 1 - 0.0001 * (n - i)));
  bd_buf_str(r, "]/Encode[");
  for (int i = 0; i + 1 < n; i++) bd_buf_str(r, "0 1 ");
  bd_buf_str(r, "]>>>>");
  bd_buf_fmt(&x->c, "/S%d sh\n", x->ns);
}
static int pdf_image(Px *x, int ix) {
  if (x->imgobj[ix]) return x->imgobj[ix];
  BdBlob *b = x->d->image[ix].blob;
  if (!bd_blob_decode(b)) return 0;
  int id = pdf_new(&x->p), sm = 0;
  size_t n = (size_t)b->w * (size_t)b->h;
  char t[256];
  PdfPic pic = {0};
  const uint8_t *px = b->mip[0].px;
  char cs[32];
  int inv;
  size_t il;
  uint8_t *ic;
  int comp = picture_info(b, &inv, &ic, &il);                            /* 0 unless a JPEG */
  if (comp == 1 || comp == 4 || (comp == 3 && !x->cmyk)) {               /* goes in as it is */
    BdIcc *pr = comp == 3 ? bd_icc_open(ic, il) : NULL;
    if (pr && pr->n == 3) {
      int po = pdf_new(&x->p);
      pdf_stream(&x->p, po, "/N 3/Alternate/DeviceRGB", ic, il, 1);
      snprintf(cs, sizeof cs, "[/ICCBased %d 0 R]", po);
    } else pdf_rgbcs(x, cs);
    bd_icc_free(pr);
    snprintf(t, sizeof t, "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace%s%s/Filter/DCTDecode", b->w, b->h, comp == 1 ? "/DeviceGray" : comp == 4 ? "/DeviceCMYK" : cs, comp == 4 && inv ? "/Decode[1 0 1 0 1 0 1 0]" : "");
    pdf_stream(&x->p, id, t, b->bytes, b->len, 0);
  } else if (!x->cmyk && pdf_pic(b->bytes, b->len, &pic) && pic.comps == 3 && !pic.icc) {
    snprintf(t, sizeof t, "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace%s%s", b->w, b->h, pdf_rgbcs(x, cs), strstr(pic.dict, "/Filter"));
    pdf_stream(&x->p, id, t, pic.p, pic.n, 0);
  } else {
    uint8_t *q = bd_alloc(n * 4);
    int nc = x->cmyk ? 4 : 3;
    if (b->alpha) {
      for (size_t i = 0; i < n; i++) q[i] = px[4 * i + 3];
      sm = pdf_new(&x->p);
      snprintf(t, sizeof t, "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/DeviceGray", b->w, b->h);
      pdf_stream(&x->p, sm, t, q, n, 1);
    }
    if (x->cmyk) {
      if (!x->cube) x->cube = cube_make(x->cmyk, 1);
      for (size_t i = 0; i < n; i++) {
        float v[4];
        for (int k = 0; k < 3; k++) v[k] = px[4 * i + (size_t)k] / 255.0f;
        clut_at(x->cube, cube_grid, 3, 4, v, v);
        for (int k = 0; k < 4; k++) q[4 * i + (size_t)k] = (uint8_t)(v[k] * 255 + 0.5f);
      }
    } else for (size_t i = 0; i < n; i++) memcpy(q + 3 * i, px + 4 * i, 3);
    snprintf(t, sizeof t, "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace%s", b->w, b->h, x->cmyk ? "/DeviceCMYK" : pdf_rgbcs(x, cs));
    if (sm) snprintf(t + strlen(t), 40, "/SMask %d 0 R", sm);
    pdf_stream(&x->p, id, t, q, n * (size_t)nc, 1);
    free(q);
  }
  free(pic.own);
  free(ic);
  return x->imgobj[ix] = id;
}
static void pdf_text(Px *x, const BdItem *it, int page) {
  const BdLayout *l = bd_compose(x->cp, x->d, it->story, page);
  BdStory *s = bd_story(x->d, it->story);
  BdBuf *b = &x->c;
  BdRect box = {0, 0, it->w, it->h};
  for (int i = 0; l && i < l->nl; i++) {
    if (l->l[i].frame != it->id) continue;
    int end = i + 1 < l->nl ? l->l[i + 1].g0 : l->ng;
    for (int g = l->l[i].g0, e; g < end; g = e) {
      const BdGlyph *q = &l->g[g];
      BdFontInfo fi;
      bd_font_info(q->face, &fi);
      for (e = g + 1; e < end; e++) {
        const BdGlyph *r = &l->g[e];
        if (r->face != q->face || r->size != q->size || r->color != q->color || r->tint != q->tint || r->rot != q->rot || q->rot || r->y != q->y) break;
      }
      if (fi.cff || is_grad(x->d, q->color)) {                   /* no subset: outlines */
        BdPath p = {0};
        for (int k = g; k < e; k++) bd_font_outline(l->g[k].face, l->g[k].gid, &p, glyph_mat(l->g[k].x, l->g[k].y, l->g[k].size, l->g[k].rot), 0.01);
        bd_buf_str(b, "q\n");
        for (int z = 0; z < p.ns; z++) {
          int a = p.start[z], f = z + 1 < p.ns ? p.start[z + 1] : p.n;
          for (int k = a; k < f; k++) {
            double v[2] = {p.p[k].x, p.p[k].y};
            nums(b, v, 2, k == a ? "m" : "l");
          }
          bd_buf_str(b, "h\n");
        }
        if (is_grad(x->d, q->color)) {
          bd_buf_str(b, "W n\n");
          pdf_shade(x, q->color, q->tint, it->fill_angle, box);
        }
        else {
          pdf_solid(x, q->color, q->tint, 0);
          bd_buf_str(b, "f\n");
        }
        bd_buf_str(b, "Q\n");
        bd_path_free(&p);
        continue;
      }
      if (!x->used[q->face]) {
        x->used[q->face] = bd_alloc((size_t)fi.glyphs + 1);
        x->uni[q->face] = bd_alloc(((size_t)fi.glyphs + 1) * 4 * sizeof(uint32_t));
        x->fobj[q->face] = pdf_new(&x->p);
      }
      pdf_solid(x, q->color, q->tint, 0);
      bd_buf_fmt(b, "BT /F%d ", q->face);
      num(b, q->size);
      bd_buf_str(b, "Tf ");
      double v[6] = {1, 0, 0, -1, q->x, q->y};
      if (q->rot) {
        v[0] = 0;
        v[1] = 1;
        v[2] = 1;
        v[3] = 0;
      }
      nums(b, v, 6, "Tm");
      bd_buf_str(b, "[<");
      double pen = q->x;
      for (int k = g; k < e; k++) {
        const BdGlyph *r = &l->g[k];
        double adj = (pen - r->x) / r->size * 1000;
        if (fabs(adj) > 0.5) {
          bd_buf_str(b, ">");
          num(b, round(adj * 10) / 10);
          bd_buf_str(b, "<");
          pen = r->x;
        }
        bd_buf_fmt(b, "%04X", (unsigned)r->gid);
        pen += bd_font_adv(r->face, r->gid) * r->size;
        x->used[r->face][r->gid] = 1;
        uint32_t *u = &x->uni[r->face][4 * r->gid];
        for (int z = 0; !u[0] || z; z++) {                       /* up to four characters stand behind a glyph */
          if (z == 4 || z == r->n) break;
          u[z] = r->cp ? r->cp : s->c[r->ci + z].cp;
        }
      }
      bd_buf_str(b, ">]TJ ET\n");
    }
  }
  for (int i = 0; l && i < l->nd; i++) {
    const BdDeco *q = &l->d[i];
    if (q->frame != it->id) continue;
    pdf_solid(x, q->color, q->tint, 0);
    double v[4] = {q->x, q->y, q->w, q->h};
    nums(b, v, 4, "re");
    bd_buf_str(b, "f\n");
  }
}
static void pdf_item(Px *x, const BdItem *it, BdMat pm, int page) {
  BdBuf *b = &x->c;
  BdMat m;
  bd_item_matrix(it, &m);
  BdRect box = {0, 0, it->w, it->h};
  m = bd_mat_mul(pm, m);
  if (it->shadow && it->sh_opacity > 0) {
    double s = 150.0 / 72;
    BdMask k;
    bd_item_shadow_mask(x->cp, x->d, it, bd_mat_mul((BdMat) {
      s, 0, 0, s, 0, 0
    }, m), page, &k);
    if (k.v) {
      size_t n = (size_t)k.w * (size_t)k.h;
      uint8_t *q = bd_alloc(n), c[4];
      char t[256], cs[32];
      float rgb[4];
      int nc = x->cmyk ? 4 : 3;
      bd_swatch_rgb(x->d, it->sh_color, 1, rgb);
      for (size_t i = 0; i < n; i++) q[i] = (uint8_t)lround(BD_MIN(k.v[i], 1) * it->sh_opacity * it->opacity * 255);
      if (x->cmyk) {
        float k4[4];
        pdf_cmyk(x, rgb, k4);
        memcpy(rgb, k4, sizeof k4);
      }
      for (int i = 0; i < nc; i++) c[i] = (uint8_t)lround(rgb[i] * 255);
      int sm = pdf_new(&x->p), im = pdf_new(&x->p);
      snprintf(t, sizeof t, "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/DeviceGray", k.w, k.h);
      pdf_stream(&x->p, sm, t, q, n, 1);
      snprintf(t, sizeof t, "/Type/XObject/Subtype/Image/Width 1/Height 1/BitsPerComponent 8/ColorSpace%s/SMask %d 0 R", nc == 4 ? "/DeviceCMYK" : pdf_rgbcs(x, cs), sm);
      pdf_stream(&x->p, im, t, c, (size_t)nc, 0);
      bd_buf_fmt(&x->res_x, "/X%d %d 0 R", ++x->nx, im);
      bd_buf_str(b, "q\n");
      cm(b, (BdMat) {
        k.w / s, 0, 0, -k.h / s, k.x / s + it->sh_x, (k.y + k.h) / s + it->sh_y
      });
      bd_buf_fmt(b, "/X%d Do Q\n", x->nx);
      free(q);
    }
    bd_mask_free(&k);
  }
  bd_buf_str(b, "q\n");
  pdf_alpha(x, it->opacity);
  cm(b, m);
  if (it->fill && it->shape != BD_LINE) {
    if (is_grad(x->d, it->fill)) {
      bd_buf_str(b, "q\n");
      pdf_path(b, it);
      bd_buf_str(b, "W n\n");
      pdf_shade(x, it->fill, it->fill_tint, it->fill_angle, box);
      bd_buf_str(b, "Q\n");
    }
    else {
      pdf_solid(x, it->fill, it->fill_tint, 0);
      pdf_path(b, it);
      bd_buf_str(b, "f\n");
    }
  }
  BdImage *im = it->content == BD_C_IMAGE ? bd_image(x->d, it->image) : NULL;
  int io = im ? pdf_image(x, (int)(im - x->d->image)) : 0;
  if (io) {
    bd_buf_fmt(&x->res_x, "/X%d %d 0 R", ++x->nx, io);
    bd_buf_str(b, "q\n");
    pdf_path(b, it);
    bd_buf_str(b, "W n\n");
    double w = im->blob->w * it->img_s, h = im->blob->h * it->img_s;
    cm(b, (BdMat) {
      w, 0, 0, -h, it->img_x, it->img_y + h
    });
    bd_buf_fmt(b, "/X%d Do Q\n", x->nx);
  }
  if (it->content == BD_C_TABLE) {
    bd_buf_str(b, "Q\n");
    for (int i = 0; i < x->d->nitem; i++) if (x->d->item[i].table == it->id) {
        BdItem v = cell_look(it, &x->d->item[i]);
        pdf_item(x, &v, pm, page);
      }
    BdTabLine *l;
    int n = bd_table_lines(x->d, it, &l);
    bd_buf_str(b, "q\n");
    pdf_alpha(x, it->opacity);
    cm(b, m);
    for (int i = 0; i < n; i++) {
      double p[4] = {l[i].x0, l[i].y0, l[i].x1, l[i].y1};
      pdf_solid(x, l[i].color, l[i].tint, 1);
      num(b, l[i].w);
      bd_buf_str(b, "w ");
      nums(b, p, 2, "m");
      nums(b, p + 2, 2, "l S");
    }
    bd_buf_str(b, "Q\n");
    free(l);
    return;
  }
  if (it->stroke && it->stroke_w > 0) {
    pdf_solid(x, it->stroke, it->stroke_tint, 1);
    num(b, it->stroke_w);
    bd_buf_str(b, "w 4 M\n");
    if (it->dash) {
      bd_buf_str(b, "[");
      num(b, it->stroke_w * (it->dash == BD_DASH_DASH ? 4 : 1));
      num(b, it->stroke_w * (it->dash == BD_DASH_DASH ? 2.5 : 1));
      bd_buf_str(b, "] 0 d\n");
    }
    pdf_path(b, it);
    bd_buf_str(b, "S\n");
  }
  if (it->content == BD_C_TEXT) pdf_text(x, it, page);
  bd_buf_str(b, "Q\n");
}
static void pdf_str(BdBuf *b, const char *s) {
  bd_buf_str(b, "<FEFF");
  int c;
  while ((c = bd_utf8_decode(&s))) {
    if (c < 0x10000) bd_buf_fmt(b, "%04X", c);
    else bd_buf_fmt(b, "%04X%04X", 0xD800 + ((c - 0x10000) >> 10), 0xDC00 + ((c - 0x10000) & 0x3FF));
  }
  bd_buf_str(b, ">");
}
int bd_pdf_transparent(const BdDoc *d, int from, int to) {
  for (int i = BD_MAX(from, 0); i <= to && i < d->npage; i++) {
    int side = bd_page_side(d, i), o = !d->facing ? i : (d->rtl ? side == 1 : side == 0) ? i + 1 : i - 1;
    for (int pass = 0; pass < 2; pass++, o = i) {
      if (o < 0 || o >= d->npage) continue;
      const BdItem **v;
      int n = bd_page_items(d, d->page[o].id, &v), hit = 0;
      for (int k = 0; k < n && !hit; k++) {
        BdImage *im = v[k]->content == BD_C_IMAGE ? bd_image(d, v[k]->image) : NULL;
        hit = v[k]->opacity <= 0.999 || (v[k]->shadow && v[k]->sh_opacity > 0) || (im && bd_blob_decode(im->blob) && im->blob->alpha);
      }
      free(v);
      if (hit) return i + 1;
    }
  }
  return 0;
}
static void xml_esc(BdBuf *b, const char *s) {
  for (; *s; s++) {
    if (*s == '&') bd_buf_str(b, "&amp;");
    else if (*s == '<') bd_buf_str(b, "&lt;");
    else if (*s == '>') bd_buf_str(b, "&gt;");
    else if (*s == '"') bd_buf_str(b, "&quot;");
    else if ((uint8_t)*s >= 32 || *s == '\t') bd_buf_put(b, s, 1);
  }
}
uint8_t *bd_export_pdf(BdComposer *cp, const BdDoc *d, const BdPdfOpt *opt, size_t *n) {
  Px x;
  memset(&x, 0, sizeof x);
  bd_proof(d);
  if (opt->x == 1 && bd_pdf_transparent(d, opt->from, opt->to)) return NULL;
  x.x = opt->x;
  const BdBlob *prof = d->icc ? d->icc : opt->x || opt->cmyk ? generic_cmyk() : NULL;
  if (opt->x == 1 || opt->cmyk) x.cmyk = bd_icc_open(prof->bytes, prof->len);
  x.d = d;
  x.cp = cp;
  x.used = bd_alloc((size_t)nfont * sizeof(void *));
  x.uni = bd_alloc((size_t)nfont * sizeof(void *));
  x.fobj = bd_alloc((size_t)nfont * sizeof(int));
  x.imgobj = bd_alloc((size_t)(d->nimage + 1) * sizeof(int));
  Pdf *p = &x.p;
  bd_buf_str(&p->o, opt->x == 1 ? "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n" : "%PDF-1.6\n%\xE2\xE3\xCF\xD3\n");
  int cat = pdf_new(p), pages = pdf_new(p), info = pdf_new(p), fres = pdf_new(p), outp = 0, meta = 0;
  if (opt->x) {
    outp = pdf_new(p);
    pdf_stream(p, outp, "/N 4", prof->bytes, prof->len, 1);
    if (!x.cmyk) {
      size_t sl;
      uint8_t *s = icc_srgb(&sl);
      x.rgbcs = pdf_new(p);
      pdf_stream(p, x.rgbcs, "/N 3/Alternate/DeviceRGB", s, sl, 1);
      free(s);
    }
  }
  BdBuf kids = {0};
  int np = 0;
  double bl = opt->bleed ? d->bleed : 0, mk = opt->marks ? 24 : 0, off = BD_MAX(bl, 0) + mk, W = d->w + 2 * off, H = d->h + 2 * off;
  for (int i = BD_MAX(opt->from, 0); i <= opt->to && i < d->npage; i++) {
    x.c.n = x.res_x.n = x.res_g.n = x.res_s.n = 0;
    x.nx = x.ng = x.ns = 0;
    BdMat pm = {1, 0, 0, 1, off, off};
    bd_buf_str(&x.c, "q\n");
    cm(&x.c, (BdMat) {
      1, 0, 0, -1, 0, H
    });
    double r[4] = {off - bl, off - bl, d->w + 2 * bl, d->h + 2 * bl};
    bd_buf_str(&x.c, "q\n");
    nums(&x.c, r, 4, "re W n");
    const BdItem **v;
    int cnt, o = -1;
    double dx = 0;
    if (d->facing) {
      int side = bd_page_side(d, i), first = d->rtl ? side == 1 : side == 0;
      o = first ? i + 1 : i - 1;
      dx = side == 0 ? d->w : -d->w;
      if (o < 0 || o >= d->npage) o = -1;
    }
    if (o >= 0) {
      cnt = bd_page_items(d, d->page[o].id, &v);
      for (int k = 0; k < cnt; k++) {
        BdRect q;
        bd_item_bounds(v[k], &q);
        if (v[k]->page == d->page[o].id && q.x + dx < d->w + bl && q.x + q.w + dx > -bl) pdf_item(&x, v[k], bd_mat_mul(pm, (BdMat) {
          1, 0, 0, 1, dx, 0
        }), d->page[o].id);
      }
      free(v);
    }
    cnt = bd_page_items(d, d->page[i].id, &v);
    for (int k = 0; k < cnt; k++) pdf_item(&x, v[k], pm, d->page[i].id);
    free(v);
    bd_buf_str(&x.c, "Q\n");
    if (opt->marks) {
      bd_buf_str(&x.c, "1 1 1 1 K 0.25 w\n");
      double g = BD_MAX(bl, 6), e = off - 2;
      for (int c = 0; c < 4; c++) {
        double cx = c & 1 ? off + d->w : off, cy = c & 2 ? off + d->h : off, sx = c & 1 ? 1 : -1, sy = c & 2 ? 1 : -1;
        double a[4] = {cx + sx * g, cy, cx + sx * e, cy}, b[4] = {cx, cy + sy * g, cx, cy + sy * e};
        nums(&x.c, a, 2, "m");
        nums(&x.c, a + 2, 2, "l S");
        nums(&x.c, b, 2, "m");
        nums(&x.c, b + 2, 2, "l S");
      }
    }
    bd_buf_str(&x.c, "Q\n");
    int cont = pdf_new(p), pg = pdf_new(p);
    pdf_stream(p, cont, "", x.c.s, (size_t)x.c.n, 1);
    pdf_begin(p, pg);
    bd_buf_fmt(&p->o, "<</Type/Page/Parent %d 0 R/Contents %d 0 R/MediaBox[0 0 ", pages, cont);
    num(&p->o, W);
    num(&p->o, H);
    bd_buf_str(&p->o, "]/BleedBox[");
    num(&p->o, off - bl);
    num(&p->o, off - bl);
    num(&p->o, off + d->w + bl);
    num(&p->o, off + d->h + bl);
    bd_buf_str(&p->o, "]/TrimBox[");
    num(&p->o, off);
    num(&p->o, off);
    num(&p->o, off + d->w);
    num(&p->o, off + d->h);
    bd_buf_fmt(&p->o, "]%s/Resources<</Font %d 0 R", opt->x == 1 ? "" : opt->x || x.cmyk ? "/Group<</S/Transparency/CS/DeviceCMYK>>" : "/Group<</S/Transparency/CS/DeviceRGB>>", fres);
    if (x.rgbcs) bd_buf_fmt(&p->o, "/ColorSpace<</RGB[/ICCBased %d 0 R]>>", x.rgbcs);
    bd_buf_str(&p->o, "/XObject<<");
    bd_buf_put(&p->o, x.res_x.s, (size_t)x.res_x.n);
    bd_buf_str(&p->o, ">>/ExtGState<<");
    bd_buf_put(&p->o, x.res_g.s, (size_t)x.res_g.n);
    bd_buf_str(&p->o, ">>/Shading<<");
    bd_buf_put(&p->o, x.res_s.s, (size_t)x.res_s.n);
    bd_buf_str(&p->o, ">>>>>>\nendobj\n");
    bd_buf_fmt(&kids, "%d 0 R ", pg);
    np++;
  }
  for (int f = 0; f < nfont; f++) {
    if (!x.used[f]) continue;
    BdFontInfo fi;
    bd_font_info(f, &fi);
    size_t fn;
    uint8_t *sub = bd_font_subset(f, x.used[f], &fn);
    int file = pdf_new(p), desc = pdf_new(p), cid = pdf_new(p), tu = pdf_new(p);
    char t[64];
    snprintf(t, sizeof t, "/Length1 %d", (int)fn);
    pdf_stream(p, file, t, sub ? (void *)sub : "", sub ? fn : 0, 1);
    free(sub);
    char nm[80];
    int k = 0;
    snprintf(nm, sizeof nm, "BDSGN%c+", 'A' + f % 26);
    k = 7;
    for (char *q = fi.name; *q && k < 78; q++) if (*q > 32 && *q < 127 && !strchr("()<>[]{}/%#", *q)) nm[k++] = *q;
    nm[k] = 0;
    pdf_begin(p, desc);
    bd_buf_fmt(&p->o, "<</Type/FontDescriptor/FontName/%s/Flags %d/ItalicAngle %d/Ascent %d/Descent %d/CapHeight %d/StemV 80/FontBBox[%d %d %d %d]/FontFile2 %d 0 R>>\nendobj\n", nm, fi.italic ? 68 : 4, (int)fi.italic,
               (int)(fi.asc * 1000), (int)(fi.desc * 1000), (int)(bd_font_cap(f) * 1000), (int)(fi.bbox[0] * 1000), (int)(fi.bbox[1] * 1000), (int)(fi.bbox[2] * 1000), (int)(fi.bbox[3] * 1000), file);
    pdf_begin(p, cid);
    bd_buf_fmt(&p->o, "<</Type/Font/Subtype/CIDFontType2/BaseFont/%s/CIDSystemInfo<</Registry(Adobe)/Ordering(Identity)/Supplement 0>>/CIDToGIDMap/Identity/FontDescriptor %d 0 R/DW 1000/W[", nm, desc);
    BdBuf m = {0};
    bd_buf_str(&m, "/CIDInit/ProcSet findresource begin 12 dict begin begincmap/CMapName/BD def/CMapType 2 def 1 begincodespacerange<0000><FFFF>endcodespacerange\n");
    for (int g = 0; g < fi.glyphs; g++) {
      if (!x.used[f][g]) continue;
      bd_buf_fmt(&p->o, "%d[", g);
      bd_buf_num(&p->o, round(bd_font_adv(f, g) * 10000) / 10);
      bd_buf_str(&p->o, "]");
      const uint32_t *u = &x.uni[f][4 * g];
      if (!u[0]) continue;
      bd_buf_fmt(&m, "1 beginbfchar<%04X><", g);
      for (int k = 0; k < 4 && u[k]; k++)
        if (u[k] < 0x10000) bd_buf_fmt(&m, "%04X", u[k]);
        else bd_buf_fmt(&m, "%04X%04X", 0xD800 + ((u[k] - 0x10000) >> 10), 0xDC00 + ((u[k] - 0x10000) & 0x3FF));
      bd_buf_str(&m, ">endbfchar\n");
    }
    bd_buf_str(&p->o, "]>>\nendobj\n");
    bd_buf_str(&m, "endcmap end end\n");
    pdf_stream(p, tu, "", m.s, (size_t)m.n, 1);
    bd_buf_free(&m);
    pdf_begin(p, x.fobj[f]);
    bd_buf_fmt(&p->o, "<</Type/Font/Subtype/Type0/BaseFont/%s/Encoding/Identity-H/DescendantFonts[%d 0 R]/ToUnicode %d 0 R>>\nendobj\n", nm, cid, tu);
  }
  pdf_begin(p, fres);
  bd_buf_str(&p->o, "<<");
  for (int f = 0; f < nfont; f++) if (x.fobj[f]) bd_buf_fmt(&p->o, "/F%d %d 0 R", f, x.fobj[f]);
  bd_buf_str(&p->o, ">>\nendobj\n");
  time_t now = time(NULL);
  struct tm *tm = gmtime(&now);
  char when[40], iso[40];
  strftime(when, sizeof when, "D:%Y%m%d%H%M%SZ", tm);
  strftime(iso, sizeof iso, "%Y-%m-%dT%H:%M:%SZ", tm);
  uint64_t h1 = 1469598103934665603u, h2 = (uint64_t)now;               /* file identifier */
  for (int i = 0; i < p->o.n; i++) h1 = (h1 ^ (uint8_t)p->o.s[i]) * 1099511628211u, h2 = h2 * 31 + h1;
  if (opt->x == 4) {
    BdBuf m = {0};
    meta = pdf_new(p);
    bd_buf_str(&m, "<?xpacket begin=\"\xEF\xBB\xBF\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
               "<rdf:Description rdf:about=\"\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\" xmlns:xmpMM=\"http://ns.adobe.com/xap/1.0/mm/\" xmlns:pdf=\"http://ns.adobe.com/pdf/1.3/\" xmlns:pdfxid=\"http://www.npes.org/pdfx/ns/id/\">"
               "<dc:format>application/pdf</dc:format><dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">");
    xml_esc(&m, d->title);
    bd_buf_fmt(&m, "</rdf:li></rdf:Alt></dc:title><xmp:CreatorTool>bDesign " BD_VERSION "</xmp:CreatorTool><xmp:CreateDate>%s</xmp:CreateDate><xmp:ModifyDate>%s</xmp:ModifyDate><xmp:MetadataDate>%s</xmp:MetadataDate>"
                   "<pdf:Producer>bDesign " BD_VERSION "</pdf:Producer><pdf:Trapped>False</pdf:Trapped><xmpMM:DocumentID>uuid:%08x-%04x-4%03x-8%03x-%012llx</xmpMM:DocumentID><xmpMM:VersionID>1</xmpMM:VersionID><xmpMM:RenditionClass>default</xmpMM:RenditionClass>"
                   "<pdfxid:GTS_PDFXVersion>PDF/X-4</pdfxid:GTS_PDFXVersion></rdf:Description></rdf:RDF></x:xmpmeta>\n", iso, iso, iso, (unsigned)(h1 >> 32), (unsigned)(h1 >> 16 & 0xffff), (unsigned)(h1 & 0xfff), (unsigned)(h2 >> 48 & 0xfff), (unsigned long long)(h2 & 0xffffffffffffu));
    for (int i = 0; i < 20; i++) bd_buf_str(&m, "                                                                                                   \n");
    bd_buf_str(&m, "<?xpacket end=\"w\"?>");
    pdf_stream(p, meta, "/Type/Metadata/Subtype/XML", m.s, (size_t)m.n, 0);
    bd_buf_free(&m);
  }
  pdf_begin(p, cat);
  bd_buf_str(&p->o, "<<");
  if (meta) bd_buf_fmt(&p->o, "/Metadata %d 0 R", meta);
  if (outp) {
    BdIcc *q = bd_icc_open(prof->bytes, prof->len);
    bd_buf_str(&p->o, "/OutputIntents[<</Type/OutputIntent/S/GTS_PDFX/OutputConditionIdentifier(Custom)/OutputCondition");
    pdf_str(&p->o, q ? q->name : "CMYK");
    bd_buf_str(&p->o, "/Info");
    pdf_str(&p->o, q ? q->name : "CMYK");
    bd_buf_fmt(&p->o, "/DestOutputProfile %d 0 R>>]", outp);
    bd_icc_free(q);
  }
  bd_buf_fmt(&p->o, "/Type/Catalog/Pages %d 0 R%s%s>>\nendobj\n", pages, d->facing ? "/PageLayout/TwoPageRight" : "", d->rtl ? "/ViewerPreferences<</Direction/R2L>>" : "");
  pdf_begin(p, pages);
  bd_buf_fmt(&p->o, "<</Type/Pages/Count %d/Kids[", np);
  if (kids.n) bd_buf_put(&p->o, kids.s, (size_t)kids.n);
  bd_buf_str(&p->o, "]>>\nendobj\n");
  pdf_begin(p, info);
  bd_buf_fmt(&p->o, "<</Producer(bDesign " BD_VERSION ")/Creator(bDesign " BD_VERSION ")/CreationDate(%s)/ModDate(%s)/Trapped/False%s/Title", when, when, opt->x == 1 ? "/GTS_PDFXVersion(PDF/X-1a:2003)" : opt->x ? "/GTS_PDFXVersion(PDF/X-4)" : "");
  pdf_str(&p->o, d->title);
  bd_buf_str(&p->o, ">>\nendobj\n");
  int xr = p->o.n;
  bd_buf_fmt(&p->o, "xref\n0 %d\n0000000000 65535 f \n", p->n + 1);
  for (int i = 1; i <= p->n; i++) bd_buf_fmt(&p->o, "%010d 00000 n \n", p->off[i]);
  bd_buf_fmt(&p->o, "trailer<</Size %d/Root %d 0 R/Info %d 0 R/ID[<%016llx%016llx><%016llx%016llx>]>>\nstartxref\n%d\n%%%%EOF\n", p->n + 1, cat, info,
             (unsigned long long)h1, (unsigned long long)h2, (unsigned long long)h1, (unsigned long long)h2, xr);
  bd_icc_free(x.cmyk);
  free(x.cube);
  for (int f = 0; f < nfont; f++) {
    free(x.used[f]);
    free(x.uni[f]);
  }
  free(x.used);
  free(x.uni);
  free(x.fobj);
  free(x.imgobj);
  bd_buf_free(&x.c);
  bd_buf_free(&x.res_x);
  bd_buf_free(&x.res_g);
  bd_buf_free(&x.res_s);
  bd_buf_free(&kids);
  free(p->off);
  *n = (size_t)p->o.n;
  return (uint8_t *)p->o.s;
}

/* ════════ IDML (InDesign interchange) ════════ */
/* A ZIP package of XML files.  Written for DOM version 8.0 (CS6) so that every later InDesign opens it. */
static uint32_t l16(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}
static uint32_t l32(const uint8_t *p) {
  return l16(p) | l16(p + 2) << 16;
}
static char *zip_get(const uint8_t *z, size_t n, const char *name, size_t *len) {
  size_t e = n, nl = strlen(name);
  if (n < 22) return NULL;
  for (e = n - 22; e > 0 && n - e < 65600 && l32(z + e) != 0x06054b50; e--);
  if (l32(z + e) != 0x06054b50) return NULL;
  size_t p = l32(z + e + 16);
  for (uint32_t i = l16(z + e + 10); i && p + 46 <= n && l32(z + p) == 0x02014b50; i--) {
    size_t k = l16(z + p + 28), cs = l32(z + p + 20), us = l32(z + p + 24), at = l32(z + p + 42);
    if (k == nl && p + 46 + k <= n && !memcmp(z + p + 46, name, nl)) {
      if (at > n || n - at < 30) return NULL;
      size_t q = at + 30 + l16(z + at + 26) + l16(z + at + 28);
      if (q > n || cs > n - q || us > 0x1fffffff) return NULL;
      char *o = bd_alloc(us + 1);
      uint32_t m = l16(z + p + 10);
      if (m == 0 && cs == us) memcpy(o, z + q, us);
      else if (m != 8 || (us && stbi_zlib_decode_noheader_buffer(o, (int)us, (const char *)z + q, (int)cs) != (int)us)) {
        free(o);
        return NULL;
      }
      *len = us;
      return o;
    }
    p += 46 + k + l16(z + p + 30) + l16(z + p + 32);
  }
  return NULL;
}
typedef struct {
  BdBuf o, dir;
  int n;
} Zip;
static void p16(BdBuf *b, uint32_t v) {
  uint8_t t[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
  bd_buf_put(b, t, 2);
}
static void p32(BdBuf *b, uint32_t v) {
  p16(b, v & 0xffff);
  p16(b, v >> 16);
}
static void zip_put(Zip *z, const char *name, BdBuf *b, int pack) {       /* empties b */
  size_t cn = 0;
  uint32_t crc = df_crc32(0, (uint8_t *)b->s, (size_t)b->n), at = (uint32_t)z->o.n;
  uint8_t *c = pack ? df_zlib(b->s, (size_t)b->n, &cn) : NULL;
  uint32_t cs = c ? (uint32_t)cn - 6 : (uint32_t)b->n;                    /* without the zlib frame */
  for (int dir = 0; dir < 2; dir++) {
    BdBuf *o = dir ? &z->dir : &z->o;
    p32(o, dir ? 0x02014b50 : 0x04034b50);
    if (dir) p16(o, 20);
    p16(o, 20);
    p16(o, 0x800);
    p16(o, c ? 8 : 0);
    p32(o, 0x5a210000);
    p32(o, crc);
    p32(o, cs);
    p32(o, (uint32_t)b->n);
    p16(o, (uint32_t)strlen(name));
    p16(o, 0);
    if (dir) {
      p16(o, 0);
      p32(o, 0);
      p32(o, 0);
      p32(o, at);
    }
    bd_buf_str(o, name);
  }
  bd_buf_put(&z->o, c ? (char *)c + 2 : b->s, cs);
  free(c);
  z->n++;
  bd_buf_free(b);
}

/* ── XML ── */
typedef struct Xa {
  const char *k, *v;
  struct Xa *next;
} Xa;
typedef struct Xn {
  const char *name, *text;             /* text nodes have no name; instructions are named "?target" */
  Xa *a;
  struct Xn *child, *last, *next, *up;
} Xn;
typedef struct {
  void **blk;
  int n, cap;
  size_t used, size;
} Xml;
static void *xml_mem(Xml *x, size_t n) {
  n = (n + 15) & ~(size_t)15;
  if (!x->n || x->used + n > x->size) {
    BD_NEED(x->blk, x->cap, x->n + 1);
    x->size = BD_MAX(n, (size_t)65536);
    x->blk[x->n++] = bd_alloc(x->size);
    x->used = 0;
  }
  void *p = (char *)x->blk[x->n - 1] + x->used;
  x->used += n;
  return p;
}
static void xml_keep(Xml *x, void *p) {                                   /* freed with the tree */
  BD_NEED(x->blk, x->cap, x->n + 1);
  if (x->n) {
    x->blk[x->n] = x->blk[x->n - 1];
    x->blk[x->n - 1] = p;
  } else {
    x->blk[0] = p;
    x->used = x->size = 0;
  }
  x->n++;
}
static void xml_free(Xml *x) {
  for (int i = 0; i < x->n; i++) free(x->blk[i]);
  free(x->blk);
  memset(x, 0, sizeof *x);
}
static Xn *xml_add(Xml *x, Xn *up, const char *name, const char *text) {
  Xn *n = xml_mem(x, sizeof *n);
  memset(n, 0, sizeof *n);
  n->name = name;
  n->text = text;
  n->up = up;
  if (up) {
    if (up->last) up->last->next = n;
    else up->child = n;
    up->last = n;
  }
  return n;
}
static void xml_decode(char *s) {                                         /* entities, in place */
  char *w = s;
  while (*s) {
    if (*s != '&') {
      *w++ = *s++;
      continue;
    }
    static const char *const nm[] = {"lt;", "gt;", "amp;", "quot;", "apos;"};
    int k = 0;
    while (k < 5 && strncmp(s + 1, nm[k], strlen(nm[k]))) k++;
    if (k < 5) {
      *w++ = "<>&\"'"[k];
      s += 1 + strlen(nm[k]);
    } else if (s[1] == '#') {
      char *e;
      unsigned long c = s[2] == 'x' ? strtoul(s + 3, &e, 16) : strtoul(s + 2, &e, 10);
      if (*e == ';' && c && c < 0x110000 && e - s >= 3) {
        w += bd_utf8_encode((uint32_t)c, w);
        s = e + 1;
      } else *w++ = *s++;
    } else *w++ = *s++;
  }
  *w = 0;
}
static int xml_space(int c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}
/* Takes the NUL-terminated buffer. NULL when the markup is broken. */
static Xn *xml_parse(Xml *x, char *s) {
  xml_keep(x, s);
  Xn *root = xml_add(x, NULL, "", NULL), *cur = root;
  int depth = 0;
  while (*s) {
    if (*s != '<') {
      char *t = s;
      while (*s && *s != '<') s++;
      char save = *s;
      *s = 0;
      xml_decode(t);
      if (*t) xml_add(x, cur, NULL, t);
      if (!save) break;
      /* the tag starts at s, whose '<' is gone */
    }
    s++;
    if (!strncmp(s, "!--", 3)) {
      if (!(s = strstr(s + 3, "-->"))) return NULL;
      s += 3;
    } else if (!strncmp(s, "![CDATA[", 8)) {
      char *t = s + 8;
      if (!(s = strstr(t, "]]>"))) return NULL;
      *s = 0;
      xml_add(x, cur, NULL, t);
      s += 3;
    } else if (*s == '!') {
      while (*s && *s != '>') s++;
      if (*s) s++;
    } else if (*s == '?') {
      char *t = s, *e = strstr(s, "?>"), *a;
      if (!e) return NULL;
      *e = 0;
      for (a = t; *a && !xml_space(*a); a++);
      if (*a) *a++ = 0;
      xml_add(x, cur, t, a);
      s = e + 2;
    } else if (*s == '/') {
      char *t = s + 1;
      while (*s && *s != '>') s++;
      if (!*s || !cur->up) return NULL;
      size_t l = strlen(cur->name);
      if (strncmp(t, cur->name, l) || (t[l] != '>' && !xml_space(t[l]))) return NULL;
      s++;
      cur = cur->up;
      depth--;
    } else {
      char *t = s;
      while (*s && !xml_space(*s) && *s != '>' && *s != '/') s++;
      if (s == t || !*s) return NULL;
      Xn *n = xml_add(x, cur, t, NULL);
      Xa **tail = &n->a;
      char c = *s;
      *s++ = 0;
      for (;;) {
        while (xml_space(c)) c = *s++;
        if (!c) return NULL;
        if (c == '/') {
          if (*s++ != '>') return NULL;
          break;
        }
        if (c == '>') {
          cur = n;
          if (++depth > 150) return NULL;
          break;
        }
        char *k = s - 1, *v;
        while (*s && *s != '=' && !xml_space(*s)) s++;
        if (!*s) return NULL;
        c = *s;
        *s++ = 0;
        while (c && c != '=') c = *s ? *s++ : 0;
        while (xml_space(*s)) s++;
        char q = *s;
        if (q != '"' && q != '\'') return NULL;
        v = ++s;
        while (*s && *s != q) s++;
        if (!*s) return NULL;
        *s++ = 0;
        xml_decode(v);
        Xa *a = xml_mem(x, sizeof *a);
        *a = (Xa) {
          k, v, NULL
        };
        *tail = a;
        tail = &a->next;
        c = *s;
        if (c) s++;
      }
    }
  }
  return cur == root ? root : NULL;
}
static const char *xa(const Xn *n, const char *k) {
  if (n) for (const Xa *a = n->a; a; a = a->next) if (!strcmp(a->k, k)) return a->v;
  return NULL;
}
static double xnum(const Xn *n, const char *k, double def) {
  const char *v = xa(n, k), *e;
  if (!v || !*v) return def;
  double d = bd_strtod(v, &e);
  return e == v || !(fabs(d) < 1e7) ? def : d;
}
static int xis(const Xn *n, const char *k, const char *v) {
  const char *s = xa(n, k);
  return s && !strcmp(s, v);
}
static Xn *xc(const Xn *n, const char *name) {
  if (n) for (Xn *c = n->child; c; c = c->next) if (c->name && !strcmp(c->name, name)) return c;
  return NULL;
}
static const char *xtext(const Xn *n) {
  if (n) for (const Xn *c = n->child; c; c = c->next) if (!c->name) return c->text;
  return NULL;
}
static double xval(const Xn *n) {                                         /* a length written as text */
  const char *s = xtext(n);
  double v = s ? bd_strtod(s, &s) : 0;
  return BD_CLAMP(v, 0, 5000);
}
static Xn *xprop(const Xn *n, const char *name) {
  return xc(xc(n, "Properties"), name);
}

/* ── reading ── */
typedef struct {
  const char *k;
  int v, gen, next;
  float tint;
  Xn *n;
} Ref;
typedef struct {
  int story, pos, page, layer;
  Xn *n;
} Anchor;
typedef struct {
  int id;
  BdMat m;                             /* page to spread */
  double w, h;
} IPage;
typedef struct {
  BdDoc *d;
  const uint8_t *z;
  size_t zn;
  const char *path;
  Xml x;
  Xn *styles;
  Ref *ref;
  int nref, cref, bucket[1024], gen, lost;
  Anchor *an;
  int nan, can;
  struct {
    int item;
    const char *next;
  } *th;
  int nth, cth;
  BdCAttr rc;
  BdPAttr rp;                          /* [No paragraph style] */
  int plain;                           /* the paragraph style made for it, when used */
} In;
static unsigned ref_hash(const char *k) {
  unsigned h = 2166136261u;
  while (*k) h = (h ^ (uint8_t) * k++) * 16777619u;
  return h & 1023;
}
static Ref *ref_get(In *c, const char *k) {
  if (k) for (int i = c->bucket[ref_hash(k)]; i; i = c->ref[i - 1].next) if (!strcmp(c->ref[i - 1].k, k)) return &c->ref[i - 1];
  return NULL;
}
static void ref_put(In *c, const char *k, int v, Xn *n) {
  if (!k) return;
  Ref *r = ref_get(c, k);
  if (!r) {
    unsigned h = ref_hash(k);
    BD_NEED(c->ref, c->cref, c->nref + 1);
    r = &c->ref[c->nref++];
    *r = (Ref) {
      .k = k, .next = c->bucket[h]
    };
    c->bucket[h] = c->nref;
  }
  r->v = v;
  r->n = n;
  r->gen = c->gen;
  r->tint = 1;
}
static Xn *part(In *c, const char *name) {
  size_t l;
  char *s = name ? zip_get(c->z, c->zn, name, &l) : NULL;
  if (!s) return NULL;
  char *t = s;
  if (!strncmp(s, "\xEF\xBB\xBF", 3)) memset(t, ' ', 3);
  return xml_parse(&c->x, s);
}
static BdMat mat_of(const Xn *n, const char *k) {
  const char *s = xa(n, k), *e;
  double v[6];
  if (!s) return BD_IDENT;
  for (int i = 0; i < 6; i++) {
    v[i] = bd_strtod(s, &e);
    if (e == s || !(fabs(v[i]) < 1e7)) return BD_IDENT;
    s = e;
  }
  return (BdMat) {
    v[0], v[1], v[2], v[3], v[4], v[5]
  };
}
static const char *plain_name(const char *s) {
  return !s ? "" : !strncmp(s, "$ID/", 4) ? s + 4 : s;
}
static int make_color(In *c, Xn *n, int named) {
  static const int cnt[] = {4, 3, 3};
  const char *sp = xa(n, "Space"), *v = xa(n, "ColorValue"), *e;
  int mode = sp && !strcmp(sp, "RGB") ? 1 : sp && !strcmp(sp, "LAB") ? 2 : 0;
  double q[4] = {0, 0, 0, 1};
  for (int i = 0; v && i < cnt[mode]; i++) {
    q[i] = bd_strtod(v, &e);
    if (e == v) break;
    v = e;
  }
  float f[4];
  if (mode == 2) {
    double x[3];
    lab_xyz(q, x);
    xyz_srgb(x, f);
  } else for (int i = 0; i < 4; i++) f[i] = (float)(q[i] / (mode ? 255 : 100));
  int m = mode ? BD_SW_RGB : BD_SW_CMYK;
  return named ? bd_swatch_add(c->d, plain_name(xa(n, "Name")), m, f)->id : bd_swatch_for(c->d, m, f);
}
static int color_of(In *c, const char *k, float *tint) {
  if (!k || !*k || !strcmp(k, "n") || !strcmp(k, "Swatch/None")) return 0;
  Ref *r = ref_get(c, k);
  if (!r) return BD_SW_BLACK;
  if (r->v < 0) r->v = make_color(c, r->n, 0);                             /* colours without a name appear when used */
  if (tint) *tint *= r->tint;
  return r->v;
}
static void read_colors(In *c, Xn *g) {
  if (!g) return;
  for (Xn *n = g->child; n; n = n->next) {
    if (!n->name || strcmp(n->name, "Color")) continue;
    const char *s = xa(n, "Self");
    if (s && !strcmp(s, "Color/Paper")) ref_put(c, s, BD_SW_PAPER, n);
    else if (s && !strcmp(s, "Color/Black")) ref_put(c, s, BD_SW_BLACK, n);
    else ref_put(c, s, -1, n);
    if (s && ref_get(c, s)->v < 0 && xis(n, "Visible", "true") && *plain_name(xa(n, "Name")) && strcmp(s, "Color/Registration")) {
      int id = make_color(c, n, 1);
      ref_get(c, s)->v = id;
    }
  }
  for (Xn *n = g->child; n; n = n->next) {
    if (!n->name) continue;
    if (!strcmp(n->name, "Gradient")) {
      int rad = xis(n, "Type", "Radial"), k = 0;
      BdStop st[6];
      for (Xn *q = n->child; q; q = q->next) {
        if (!q->name || strcmp(q->name, "GradientStop")) continue;
        if (k == 6) {
          c->lost |= BD_L_GRADIENT;
          break;
        }
        BdSwatch *s = bd_swatch(c->d, color_of(c, xa(q, "StopColor"), NULL));
        st[k] = (BdStop) {
          .pos = (float)BD_CLAMP(xnum(q, "Location", 0) / 100, 0, 1), .cmyk = s && s->mode == BD_SW_CMYK
        };
        if (s) memcpy(st[k].c, s->c, sizeof st[k].c);
        k++;
      }
      BdSwatch *s = bd_swatch_add(c->d, *plain_name(xa(n, "Name")) ? plain_name(xa(n, "Name")) : "Gradient", rad ? BD_SW_RADIAL : BD_SW_LINEAR, NULL);
      s->nstop = k;
      memcpy(s->stop, st, sizeof st);
      ref_put(c, xa(n, "Self"), s->id, n);
    } else if (!strcmp(n->name, "Tint")) {
      int b = color_of(c, xa(n, "BaseColor"), NULL);
      ref_put(c, xa(n, "Self"), b, n);
      Ref *r = ref_get(c, xa(n, "Self"));
      if (r) r->tint = (float)BD_CLAMP(xnum(n, "TintValue", 100) / 100, 0, 1);
    }
  }
}
static int has_ci(const char *s, const char *w) {
  for (; *s; s++) {
    int i = 0;
    while (w[i] && (s[i] | 32) == (w[i] | 32)) i++;
    if (!w[i]) return 1;
  }
  return 0;
}
static void setf(const BdField *t, void *o, uint32_t *mask, const char *name, double v, const char *s) {
  int i = 0;
  const BdField *f = bd_field_find(t, name, &i);
  bd_field_set(f, o, v, s);
  *mask |= 1u << i;
}
static void read_ca(In *c, const Xn *n, BdCAttr *o) {
#define C(name, v) setf(bd_cattr_fields, o, &o->mask, name, v, NULL)
  const char *s;
  if (xa(n, "PointSize")) C("size", BD_CLAMP(xnum(n, "PointSize", 12), 0.5, 1296));
  Xn *l = xprop(n, "Leading");
  if (l) C("leading", xis(l, "type", "unit") ? xval(l) : 0);
  if ((s = xtext(xprop(n, "AppliedFont")))) setf(bd_cattr_fields, o, &o->mask, "family", 0, s);
  if ((s = xa(n, "FontStyle"))) {
    const char *w = strchr(s, 'W');
    C("bold", has_ci(s, "bold") || has_ci(s, "black") || has_ci(s, "heavy") || has_ci(s, "demi") || (w && w[1] >= '6' && w[1] <= '9'));
    C("italic", has_ci(s, "italic") || has_ci(s, "oblique"));
  }
  if (xa(n, "Tracking")) C("tracking", xnum(n, "Tracking", 0));
  if (xa(n, "BaselineShift")) C("shift", xnum(n, "BaselineShift", 0));
  float t = 1;
  if ((s = xa(n, "FillColor"))) {
    C("color", color_of(c, s, &t));
    if (t < 1) C("tint", t);
  }
  if (xa(n, "FillTint")) C("tint", t * (xnum(n, "FillTint", -1) < 0 ? 1 : BD_MIN(xnum(n, "FillTint", 100), 100) / 100));
  if ((s = xa(n, "Underline"))) C("underline", !strcmp(s, "true"));
  if ((s = xa(n, "StrikeThru"))) C("strike", !strcmp(s, "true"));
  if ((s = xa(n, "Capitalization"))) C("caps", !strcmp(s, "AllCaps"));
  if ((s = xa(n, "Ligatures"))) C("liga", !strcmp(s, "true"));
  if (xa(n, "RubyFlag") && (s = xa(n, "RubyString"))) {
    char r[64];
    int w = 0;
    bd_copy(r, sizeof r, xnum(n, "RubyFlag", 0) > 0 || xis(n, "RubyFlag", "true") ? s : "");
    for (int i = 0; r[i]; i++) {                                           /* full-width spaces separate, too */
      if (!strncmp(r + i, "\xE3\x80\x80", 3)) r[w++] = ' ', i += 2;
      else r[w++] = r[i];
    }
    r[w] = 0;
    setf(bd_cattr_fields, o, &o->mask, "ruby", 0, r);
  }
#undef C
}
static void read_pa(In *c, const Xn *n, BdPAttr *o) {
#define P(name, v) setf(bd_pattr_fields, o, &o->mask, name, v, NULL)
  static const struct {
    const char *k, *f;
  } nm[] = {{"LeftIndent", "left"}, {"RightIndent", "right"}, {"FirstLineIndent", "first"}, {"SpaceBefore", "before"}, {"SpaceAfter", "after"}};
  const char *s;
  for (int i = 0; i < 5; i++) if (xa(n, nm[i].k)) P(nm[i].f, xnum(n, nm[i].k, 0));
  if ((s = xa(n, "Justification"))) P("align", !strcmp(s, "CenterAlign") || !strcmp(s, "CenterJustified") ? BD_CENTER : !strcmp(s, "RightAlign") || !strcmp(s, "RightJustified") || !strcmp(s, "AwayFromBindingSide") ? BD_RIGHT : !strcmp(s, "LeftJustified") ? BD_JUSTIFY : !strcmp(s, "FullyJustified") ? BD_JUSTIFY_ALL : BD_LEFT);
  if ((s = xa(n, "Hyphenation"))) P("hyphen", !strcmp(s, "true"));
  if (xa(n, "DropCapLines")) {
    int k = (int)xnum(n, "DropCapLines", 0);
    P("dropcap", k > 1 ? BD_MIN(k, 20) : 0);
  }
  if ((s = xa(n, "BulletsAndNumberingListType"))) P("list", !strcmp(s, "BulletList") ? 1 : !strcmp(s, "NumberedList") ? 2 : 0);
  if ((s = xa(n, "GridAlignment"))) P("grid", !strcmp(s, "AlignBaseline"));
  if ((s = xa(n, "Composer"))) P("greedy", strstr(s, "Single") != NULL);
  int ab = xis(n, "RuleAbove", "true"), be = xis(n, "RuleBelow", "true");
  if (xa(n, "RuleAbove") || xa(n, "RuleBelow")) P("rule", ab ? 1 : be ? 2 : 0);
  const char *side = be && !ab ? "RuleBelowLineWeight" : "RuleAboveLineWeight";
  if (ab || be || xa(n, side)) P("rule_w", xnum(n, side, 1));
  if ((s = xtext(xprop(n, be && !ab ? "RuleBelowColor" : "RuleAboveColor")))) P("rule_color", strcmp(s, "Text Color") ? color_of(c, s, NULL) : BD_SW_BLACK);
  Xn *tl = xc(xprop(n, "TabList"), "ListItem");
  if (xc(tl, "Position")) P("tab", xval(xc(tl, "Position")));
#undef P
}
static const char *based_on(In *c, const Xn *n, const char *kind) {
  const char *s = xtext(xprop(n, "BasedOn"));
  if (!s) return NULL;
  if (!strncmp(s, "$ID/", 4)) {
    char *t = xml_mem(&c->x, strlen(s) + 32);
    sprintf(t, "%s/%s", kind, s);
    return t;
  }
  return s;
}
static void style_nodes(In *c, Xn *g, int pass) {
  for (Xn *n = g ? g->child : NULL; n; n = n->next) {
    if (!n->name) continue;
    const char *s = xa(n, "Self"), *nm = plain_name(xa(n, "Name"));
    if (!strcmp(n->name, "ParagraphStyle") && s) {
      if (!strcmp(nm, "[No paragraph style]")) {
        if (!pass) {
          read_ca(c, n, &c->rc);
          read_pa(c, n, &c->rp);
          ref_put(c, s, -1, n);
        }
      } else if (!pass) ref_put(c, s, !strcmp(nm, "NormalParagraphStyle") ? c->d->pstyle[0].id : bd_pstyle_add(c->d, nm, 0)->id, n);
      else {
        Ref *b = ref_get(c, based_on(c, n, "ParagraphStyle"));
        BdPStyle *p = bd_pstyle(c->d, ref_get(c, s)->v);
        if (b && b->v > 0 && b->v != p->id) p->based = b->v;
        read_ca(c, n, &p->ca);
        read_pa(c, n, &p->pa);
      }
    } else if (!strcmp(n->name, "CharacterStyle") && s && strcmp(nm, "[No character style]")) {
      BdDoc *d = c->d;
      if (!pass) {
        BD_NEED(d->cstyle, d->ccstyle, d->ncstyle + 1);
        BdCStyle *q = &d->cstyle[d->ncstyle++];
        memset(q, 0, sizeof *q);
        q->id = d->next_id++;
        bd_copy(q->name, sizeof q->name, nm);
        ref_put(c, s, q->id, n);
      } else {
        const Xn *chain[8];
        int k = 0;
        for (const Xn *q = n; q && k < 8;) {                               /* ours have no parents: copies what they inherit */
          chain[k++] = q;
          Ref *b = ref_get(c, based_on(c, q, "CharacterStyle"));
          q = b ? b->n : NULL;
        }
        BdCStyle *q = bd_cstyle(d, ref_get(c, s)->v);
        while (k--) read_ca(c, chain[k], &q->ca);
      }
    } else if (!strcmp(n->name, "ObjectStyle") || !strcmp(n->name, "TableStyle") || !strcmp(n->name, "CellStyle")) {
      if (!pass) ref_put(c, s, 0, n);
    } else if (strstr(n->name, "Group")) style_nodes(c, n, pass);
  }
}
/* What [No paragraph style] says differently from this program goes into the styles based on it. */
static void root_merge(In *c, BdPStyle *p) {
  BdCAttr bc;
  BdPAttr bp;
  bd_cattr_resolve(c->d, -1, -1, &bc);
  bd_pattr_resolve(c->d, -1, &bp);
  for (int pass = 0; pass < 2; pass++) {
    const BdField *t = pass ? bd_pattr_fields : bd_cattr_fields;
    const void *r = pass ? (void *)&c->rp : (void *)&c->rc, *b = pass ? (void *)&bp : (void *)&bc;
    void *o = pass ? (void *)&p->pa : (void *)&p->ca;
    uint32_t m = pass ? c->rp.mask : c->rc.mask, *om = pass ? &p->pa.mask : &p->ca.mask;
    for (int i = 0; t[i].name; i++) {
      if (!(m >> i & 1) || *om >> i & 1 || !memcmp((const char *)r + t[i].off, (const char *)b + t[i].off, (size_t)t[i].size)) continue;
      memcpy((char *)o + t[i].off, (const char *)r + t[i].off, (size_t)t[i].size);
      *om |= 1u << i;
    }
  }
}
static int pstyle_of(In *c, const char *k) {
  Ref *r = ref_get(c, k);
  if (!r) return c->d->pstyle[0].id;
  if (r->v < 0) {
    BdPStyle *p = bd_pstyle_add(c->d, "[No Paragraph Style]", 0);
    r->v = p->id;
    root_merge(c, p);
  }
  return r->v;
}
/* An attribute of an object, or of its object style. */
static const char *deep(In *c, const Xn *n, const char *pref, const char *k) {
  const char *kind = "AppliedObjectStyle";
  for (int i = 0; n && i < 12; i++) {
    const char *v = xa(pref ? xc(n, pref) : n, k);
    if (v) return v;
    const char *s = i ? based_on(c, n, "ObjectStyle") : xa(n, kind);
    Ref *r = ref_get(c, s);
    n = r ? r->n : NULL;
  }
  return NULL;
}
static double deep_num(In *c, const Xn *n, const char *pref, const char *k, double def) {
  const char *v = deep(c, n, pref, k), *e;
  if (!v) return def;
  double d = bd_strtod(v, &e);
  return e == v || !(fabs(d) < 1e6) ? def : d;
}
/* ── text ── */
typedef struct {
  In *c;
  BdStory *s;
  BdPAttr pa;
  int ca, pai, cell;
} Walk;
static void put_cp(Walk *w, uint32_t cp) {
  BdChar q = {cp, w->ca, w->pai};
  bd_story_insert(w->s, w->s->n - 1, &q, 1);
}
static int is_shape(const Xn *n) {
  static const char *const k[] = {"Rectangle", "Oval", "Polygon", "GraphicLine", "TextFrame", "Group"};
  for (int i = 0; n->name && i < 6; i++) if (!strcmp(n->name, k[i])) return i + 1;
  return 0;
}
static void walk_text(Walk *w, const Xn *n) {
  for (Xn *q = n->child; q; q = q->next) {
    if (!q->name) continue;
    if (!strcmp(q->name, "ParagraphStyleRange")) {
      memset(&w->pa, 0, sizeof w->pa);
      w->pa.style = pstyle_of(w->c, xa(q, "AppliedParagraphStyle"));
      read_pa(w->c, q, &w->pa);
      w->pai = bd_pa_intern(w->c->d, &w->pa);
      walk_text(w, q);
    } else if (!strcmp(q->name, "CharacterStyleRange")) {
      BdCAttr a;
      memset(&a, 0, sizeof a);
      Ref *r = ref_get(w->c, xa(q, "AppliedCharacterStyle"));
      a.style = r ? r->v : 0;
      read_ca(w->c, q, &a);
      w->ca = bd_ca_intern(w->c->d, &a);
      walk_text(w, q);
    } else if (!strcmp(q->name, "Content")) {
      for (const Xn *t = q->child; t; t = t->next) {
        if (t->name) {
          if (!strcmp(t->name, "?ACE") && atoi(t->text) == 18) put_cp(w, BD_CH_PAGENUM);
          continue;
        }
        const char *s = t->text;
        for (uint32_t cp; (cp = bd_utf8_decode(&s));) {
          if (cp == 0xFEFF || cp == '\r' || (cp >= 0xE000 && cp <= 0xE002)) continue;
          put_cp(w, cp == 0x2029 ? '\n' : cp == 0xAD ? BD_CH_SHY : cp);
        }
      }
    } else if (!strcmp(q->name, "Br")) {
      const char *b = xa(n, "ParagraphBreakType");
      put_cp(w, '\n');
      if (b && !strcmp(b, "NextColumn")) put_cp(w, BD_CH_COLBREAK);
      else if (b && !strncmp(b, "Next", 4)) put_cp(w, BD_CH_FRAMEBREAK);
    } else if (!strcmp(q->name, "Table") || is_shape(q)) {
      In *c = w->c;
      if (w->cell) {                                                       /* no objects inside cells here: keep the words */
        c->lost |= BD_L_NESTED;
        if (!strcmp(q->name, "Table")) for (Xn *t = q->child; t; t = t->next) if (t->name && !strcmp(t->name, "Cell")) {
              walk_text(w, t);
              put_cp(w, '\t');
            }
        continue;
      }
      BD_NEED(c->an, c->can, c->nan + 1);
      c->an[c->nan++] = (Anchor) {
        w->s->id, w->s->n - 1, 0, 0, q
      };
    } else if (!strcmp(q->name, "Change")) {
      if (!xis(q, "ChangeType", "DeletedText")) walk_text(w, q);
    } else if (!strcmp(q->name, "Footnote") || !strcmp(q->name, "Endnote") || !strcmp(q->name, "Note")) w->c->lost |= BD_L_NOTES;
    else if (!strcmp(q->name, "XMLElement") || !strncmp(q->name, "Hyperlink", 9) || !strncmp(q->name, "CrossRef", 8)) walk_text(w, q);
  }
}
static void fill_story(In *c, int story, const Xn *n, int cell) {
  Walk w = {.c = c, .s = bd_story(c->d, story), .cell = cell};
  w.pa.style = c->d->pstyle[0].id;
  w.pai = bd_pa_intern(c->d, &w.pa);
  walk_text(&w, n);
  BdStory *s = w.s;
  s->c[s->n - 1] = (BdChar) {
    '\n', w.ca, w.pai
  };
}
static int story_of(In *c, const char *self) {
  Ref *r = ref_get(c, self);
  if (r && r->gen == c->gen) return r->v;
  char t[200];
  snprintf(t, sizeof t, "Stories/Story_%s.xml", self);
  int id = bd_story_add(c->d)->id;
  ref_put(c, self, id, NULL);
  Xn *s = xc(xc(part(c, t), "idPkg:Story"), "Story");
  if (!s) {
    c->lost |= BD_L_BROKEN;
    return id;
  }
  bd_story(c->d, id)->vertical = xis(xc(s, "StoryPreference"), "StoryOrientation", "Vertical");
  fill_story(c, id, s, 0);
  return id;
}
/* ── page items ── */
static int read_image(In *c, const Xn *im) {
  const char *s = xtext(xprop(im, "Contents")), *uri = xa(xc(im, "Link"), "LinkResourceURI");
  char nm[300], p[1400];
  size_t n = 0;
  uint8_t *b = NULL;
  const char *base = uri ? uri : "image";
  for (const char *q = base; *q; q++) if (*q == '/' || *q == '\\' || *q == ':') base = q + 1;
  int w = 0;
  for (; *base && w < 299; base++) {                                       /* %20 and the like */
    int v = 0;
    if (*base == '%' && sscanf(base + 1, "%2x", (unsigned *)&v) == 1 && v > 31) base += 2;
    else v = (uint8_t) * base;
    nm[w++] = (char)v;
  }
  nm[w] = 0;
  for (; s && !b && *s;) b = bd_base64_get(s, strlen(s), &n), s = "";
  if (!b && c->path && *nm && uri) {                                       /* a linked file beside the document */
    const char *e = c->path;
    for (const char *q = e; *q; q++) if (*q == '/' || *q == '\\') e = q + 1;
    static const char *const sub[] = {"", "Links/"};
    for (int i = 0; i < 2 && !b; i++) {
      snprintf(p, sizeof p, "%.*s%s%s", (int)BD_MIN(e - c->path, 1000), c->path, sub[i], nm);
      b = bd_read_file(p, &n);
    }
  }
  int id = b ? bd_image_add(c->d, nm, b, n) : 0;
  free(b);
  if (!id) c->lost |= BD_L_IMAGE;
  return id;
}
static BdItem *read_item(In *c, const Xn *n, BdMat up, const IPage *pg, int np, int group) {
  BdMat m = bd_mat_mul(up, mat_of(n, "ItemTransform"));
  double det = m.a * m.d - m.b * m.c, th = atan2(m.b, m.a);
  if (det < 0 && fabs(th) > BD_PI / 2) th = atan2(-m.b, -m.a);              /* mirrored, not turned */
  if (fabs(th) < 1e-6) th = 0;
  BdMat un = {cos(th), -sin(th), sin(th), cos(th), 0, 0};                  /* spread to the frame's own axes */
  BdMat q = bd_mat_mul(un, m);
  BdAnchor *a = NULL;
  int na = 0, ca = 0, open = 1, paths = 0, *st = NULL, cst = 0;
  Xn *geo = xprop(n, "PathGeometry");
  for (Xn *g = geo ? geo->child : NULL; g; g = g->next) {
    Xn *arr = xc(g, "PathPointArray");
    if (!arr) continue;
    int at = na;
    for (Xn *k = arr->child; k; k = k->next) {
      static const char *const nm[] = {"Anchor", "LeftDirection", "RightDirection"};
      BdPt v[3];
      if (!k->name || !xa(k, "Anchor") || na > 100000) continue;
      for (int i = 0; i < 3; i++) {
        const char *s = xa(k, nm[i]), *e = s;
        double x = s ? bd_strtod(s, &e) : 0, y = s ? bd_strtod(e, &e) : 0;
        v[i] = s && fabs(x) < 1e7 && fabs(y) < 1e7 ? bd_mat_pt(q, x, y) : v[0];
      }
      BD_NEED(a, ca, na + 3);
      a[na++] = (BdAnchor) {
        v[0], v[1], v[2]
      };
    }
    if (na == at) continue;
    if (!paths++) open = xis(g, "PathOpen", "true");
    BD_NEED(st, cst, paths + 1);
    st[paths - 1] = at;
    st[paths] = na;
  }
  if (paths > 1) {                                                         /* holes: closed parts joined by a bridge there and back */
    BdAnchor *o = bd_alloc((size_t)(na + 2 * paths) * sizeof *o);
    int k = 0;
    for (int i = 0; i < paths; i++) {
      BdPt p = a[st[i]].p, in = a[st[i]].in;
      memcpy(o + k, a + st[i], (size_t)(st[i + 1] - st[i]) * sizeof *o);
      o[k].in = p;
      k += st[i + 1] - st[i];
      o[k++] = (BdAnchor) {
        p, in, p
      };
      if (i) o[k++] = (BdAnchor) {
        a[0].p, a[0].p, a[0].p
      };
    }
    free(a);
    a = o;
    na = k;
    open = 0;
  }
  free(st);
  if (na < 1) {
    free(a);
    return NULL;
  }
  BdItem t;
  item_defaults(&t);
  double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
  int straight = 1;
  for (int i = 0; i < na; i++) {
    x0 = BD_MIN(x0, a[i].p.x);
    y0 = BD_MIN(y0, a[i].p.y);
    x1 = BD_MAX(x1, a[i].p.x);
    y1 = BD_MAX(y1, a[i].p.y);
  }
  int box = na == 4 && !open && paths == 1;
  for (int i = 0; i < na; i++) {
    straight &= fabs(a[i].in.x - a[i].p.x) + fabs(a[i].in.y - a[i].p.y) + fabs(a[i].out.x - a[i].p.x) + fabs(a[i].out.y - a[i].p.y) < 0.02;
    box &= (fabs(a[i].p.x - x0) < 0.02 || fabs(a[i].p.x - x1) < 0.02) && (fabs(a[i].p.y - y0) < 0.02 || fabs(a[i].p.y - y1) < 0.02);
  }
  t.x = x0;
  t.y = y0;
  t.w = x1 - x0;
  t.h = y1 - y0;
  t.rot = th * 180 / BD_PI;
  t.shape = box && straight ? BD_RECT : !strcmp(n->name, "Oval") && na == 4 ? BD_ELLIPSE : BD_PATH;
  t.closed = !open;
  if (t.shape == BD_PATH) {
    BdPath f = {0};                                                        /* the box of the curves, not of the anchors */
    t.pt = a;
    t.npt = na;
    for (int i = 0; i < na; i++) {
      BdAnchor *k = &a[i];
      k->p.x -= x0, k->in.x -= x0, k->out.x -= x0;
      k->p.y -= y0, k->in.y -= y0, k->out.y -= y0;
    }
    bd_item_outline(&t, &f, 0.05);
    double fx = 1e18, fy = 1e18, gx = -1e18, gy = -1e18;
    for (int i = 0; i < f.n; i++) {
      fx = BD_MIN(fx, f.p[i].x), gx = BD_MAX(gx, f.p[i].x);
      fy = BD_MIN(fy, f.p[i].y), gy = BD_MAX(gy, f.p[i].y);
    }
    bd_path_free(&f);
    if (gx >= fx) {
      for (int i = 0; i < na; i++) {
        BdAnchor *k = &a[i];
        k->p.x -= fx, k->in.x -= fx, k->out.x -= fx;
        k->p.y -= fy, k->in.y -= fy, k->out.y -= fy;
      }
      t.x += fx, t.y += fy, t.w = gx - fx, t.h = gy - fy;
    }
  } else free(a);
  BdPt axes = {t.x, t.y};                                                  /* the corner in the frame's own axes */
  BdPt mid = bd_mat_pt(bd_mat_inv(un), t.x + t.w / 2, t.y + t.h / 2);      /* in the spread */
  int p = 0;
  double best = 1e18;
  for (int i = 0; i < np; i++) {
    BdPt k = bd_mat_pt(bd_mat_inv(pg[i].m), mid.x, mid.y);
    double dx = BD_MAX(BD_MAX(-k.x, k.x - pg[i].w), 0), dy = BD_MAX(BD_MAX(-k.y, k.y - pg[i].h), 0);
    if (dx + dy < best) {
      best = dx + dy;
      p = i;
    }
  }
  if (np) mid = bd_mat_pt(bd_mat_inv(pg[p].m), mid.x, mid.y);
  t.x = mid.x - t.w / 2;
  t.y = mid.y - t.h / 2;
  t.page = np ? pg[p].id : 0;
  t.group = group;
  Ref *lr = ref_get(c, xa(n, "ItemLayer"));
  t.layer = lr ? lr->v : c->d->layer[c->d->nlayer - 1].id;
  t.locked = xis(n, "Locked", "true");
  t.hidden = xis(n, "Visible", "false");
  bd_copy(t.name, sizeof t.name, plain_name(xa(n, "Name")));
  /* look */
  t.fill = color_of(c, deep(c, n, NULL, "FillColor"), &t.fill_tint);
  double ti = deep_num(c, n, NULL, "FillTint", -1);
  if (ti >= 0) t.fill_tint *= (float)(BD_MIN(ti, 100) / 100);
  t.fill_angle = (float)deep_num(c, n, NULL, "GradientFillAngle", 0);
  t.stroke = color_of(c, deep(c, n, NULL, "StrokeColor"), &t.stroke_tint);
  ti = deep_num(c, n, NULL, "StrokeTint", -1);
  if (ti >= 0) t.stroke_tint *= (float)(BD_MIN(ti, 100) / 100);
  t.stroke_w = (float)BD_CLAMP(deep_num(c, n, NULL, "StrokeWeight", 1), 0, 1000);
  if (t.stroke_w <= 0) t.stroke = 0;
  const char *s = deep(c, n, NULL, "StrokeType");
  if (s) t.dash = strstr(s, "Dot") ? BD_DASH_DOT : strstr(s, "Dash") ? BD_DASH_DASH : BD_DASH_SOLID;
  s = deep(c, n, NULL, "TopLeftCornerOption");
  if (!s) s = deep(c, n, NULL, "CornerOption");
  if (s) t.corner = !strcmp(s, "RoundedCorner") ? BD_CORNER_ROUND : !strcmp(s, "BeveledCorner") ? BD_CORNER_BEVEL : strstr(s, "Inverse") || !strcmp(s, "InsetCorner") ? BD_CORNER_INSET : BD_CORNER_NONE;
  t.radius = (float)BD_CLAMP(deep_num(c, n, NULL, "TopLeftCornerRadius", deep_num(c, n, NULL, "CornerRadius", 12)), 0, 5000);
  Xn *tr = xc(n, "TransparencySetting");
  if (!tr) {
    Ref *r = ref_get(c, xa(n, "AppliedObjectStyle"));
    tr = r ? xc(r->n, "TransparencySetting") : NULL;
  }
  t.opacity = (float)BD_CLAMP(xnum(xc(tr, "BlendingSetting"), "Opacity", 100) / 100, 0, 1);
  s = xa(xc(tr, "BlendingSetting"), "BlendMode");
  if (s && strcmp(s, "Normal")) c->lost |= BD_L_EFFECT;
  Xn *ds = xc(tr, "DropShadowSetting");
  if (xis(ds, "Mode", "Drop")) {
    t.shadow = 1;
    t.sh_x = (float)xnum(ds, "XOffset", 7);
    t.sh_y = (float)xnum(ds, "YOffset", 7);
    t.sh_blur = (float)BD_CLAMP(xnum(ds, "Size", 5), 0, 250);
    t.sh_opacity = (float)BD_CLAMP(xnum(ds, "Opacity", 75) / 100, 0, 1);
    s = xa(ds, "EffectColor");
    t.sh_color = s && strcmp(s, "n") ? color_of(c, s, NULL) : BD_SW_BLACK;
  }
  s = deep(c, n, "TextWrapPreference", "TextWrapMode");
  if (s && strcmp(s, "None")) {
    t.wrap = strstr(s, "Jump") || strstr(s, "NextColumn") ? BD_WRAP_JUMP : BD_WRAP_BOX;
    t.wrap_off = (float)BD_CLAMP(xnum(xprop(xc(n, "TextWrapPreference"), "TextWrapOffset"), "Top", 0), 0, 1000);
  }
  /* content */
  if (!strcmp(n->name, "TextFrame")) {
    t.content = BD_C_TEXT;
    t.cols = (int)BD_CLAMP(deep_num(c, n, "TextFramePreference", "TextColumnCount", 1), 1, 40);
    t.gutter = (float)BD_CLAMP(deep_num(c, n, "TextFramePreference", "TextColumnGutter", 12), 0, 2000);
    s = deep(c, n, "TextFramePreference", "VerticalJustification");
    t.valign = s && !strcmp(s, "CenterAlign") ? BD_V_CENTER : s && !strcmp(s, "BottomAlign") ? BD_V_BOTTOM : BD_V_TOP;
    Xn *in = xprop(xc(n, "TextFramePreference"), "InsetSpacing");
    for (Ref *r = ref_get(c, xa(n, "AppliedObjectStyle")); !in && r; r = NULL) in = xprop(xc(r->n, "TextFramePreference"), "InsetSpacing");
    float *to[4] = {&t.in_t, &t.in_l, &t.in_b, &t.in_r};
    if (in && xc(in, "ListItem")) {
      int i = 0;
      for (Xn *k = in->child; k && i < 4; k = k->next) if (k->name && xtext(k)) *to[i++] = (float)xval(k);
    } else if (in && xtext(in)) for (int i = 0; i < 4; i++) *to[i] = (float)xval(in);
    if (xc(n, "TextPath")) c->lost |= BD_L_EFFECT;
  } else for (Xn *k = n->child; k; k = k->next) {
      if (!k->name) continue;
      if (!strcmp(k->name, "PDF") || !strcmp(k->name, "EPS") || !strcmp(k->name, "ImportedPage") || !strcmp(k->name, "WMF") || !strcmp(k->name, "PICT")) {
        t.content = BD_C_IMAGE;
        c->lost |= BD_L_IMAGE;
        if (!t.name[0]) bd_copy(t.name, sizeof t.name, k->name);
      } else if (!strcmp(k->name, "Image")) {
        t.content = BD_C_IMAGE;
        t.image = read_image(c, k);
        BdImage *im = bd_image(c->d, t.image);
        Xn *gb = xprop(k, "GraphicBounds");
        if (im && bd_blob_decode(im->blob)) {
          BdMat f = bd_mat_mul(q, mat_of(k, "ItemTransform"));             /* picture to the frame's own axes */
          double l = xnum(gb, "Left", 0), top = xnum(gb, "Top", 0), gw = xnum(gb, "Right", im->blob->w) - l;
          BdPt o = bd_mat_pt(f, l, top);
          if (gw <= 0) gw = im->blob->w;
          t.img_s = hypot(f.a, f.b) * gw / im->blob->w;
          if (!(t.img_s > 1e-6)) t.img_s = 1;
          t.img_x = o.x - axes.x;
          t.img_y = o.y - axes.y;
          if (fabs(f.b) > 1e-3 * fabs(f.a) || f.a < 0 || f.d < 0) c->lost |= BD_L_TURNED;
        }
      } else if (is_shape(k)) c->lost |= BD_L_NESTED;                      /* pasted into the frame */
    }
  int id = bd_item_add(c->d, t.page, t.layer, t.shape, 0, 0, 1, 1)->id;
  t.id = id;
  *bd_item(c->d, id) = t;
  if (t.content == BD_C_TEXT) {
    int st = story_of(c, xa(n, "ParentStory") ? xa(n, "ParentStory") : "");
    bd_item(c->d, id)->story = st;
    s = xa(n, "NextTextFrame");
    ref_put(c, xa(n, "Self"), id, NULL);
    if (s && strcmp(s, "n")) {
      BD_NEED(c->th, c->cth, c->nth + 1);
      c->th[c->nth].item = id;
      c->th[c->nth++].next = s;
    }
  }
  return bd_item(c->d, id);
}
static void read_items(In *c, const Xn *n, BdMat up, const IPage *pg, int np, int group, const char *skip) {
  for (Xn *q = n->child; q; q = q->next) {
    int k = is_shape(q);
    const char *s = xa(q, "Self"), *at = skip && s ? strstr(skip, s) : NULL;
    size_t l = s ? strlen(s) : 0;
    if (at && (at == skip || at[-1] == ' ') && (at[l] == ' ' || !at[l])) continue;
    if (k == 6) {
      BdDoc *d = c->d;
      BD_NEED(d->group, d->cgroup, d->ngroup + 1);
      int g = d->next_id++;
      d->group[d->ngroup++] = (BdGroup) {
        g, group
      };
      read_items(c, q, bd_mat_mul(up, mat_of(q, "ItemTransform")), pg, np, g, skip);
    } else if (k) read_item(c, q, up, pg, np, group);
    else if (q->name && (!strcmp(q->name, "Button") || !strcmp(q->name, "MultiStateObject") || strstr(q->name, "Field") || !strcmp(q->name, "CheckBox"))) c->lost |= BD_L_NESTED;
  }
}
static int read_pages(const Xn *sp, IPage *pg, Xn **node, int max) {
  int n = 0;
  for (Xn *q = sp->child; q && n < max; q = q->next) {
    if (!q->name || strcmp(q->name, "Page")) continue;
    const char *s = xa(q, "GeometricBounds"), *e;
    double b[4] = {0, 0, 0, 0};
    for (int i = 0; s && i < 4; i++) {
      b[i] = bd_strtod(s, &e);
      s = e;
    }
    pg[n] = (IPage) {
      0, bd_mat_mul(mat_of(q, "ItemTransform"), (BdMat) {
        1, 0, 0, 1, b[1], b[0]
      }), b[3] - b[1], b[2] - b[0]
    };
    node[n++] = q;
  }
  return n;
}
/* ── tables and objects inside the text ── */
static double edge(In *c, const Xn *cell, const Xn *style, const char *side, const char *what, double def) {
  char t[64];
  (void)c;
  snprintf(t, sizeof t, "%sEdge%s", side, what);
  return xnum(cell, t, xnum(style, t, def));
}
static int make_table(In *c, const Xn *n, const BdItem *fr, double x, double y) {
  double cw[BD_COLS_MAX], rh[BD_ROWS_MAX];
  int nr = 0, nc = 0;
  for (Xn *q = n->child; q; q = q->next) {
    if (!q->name) continue;
    if (!strcmp(q->name, "Row") && nr < BD_ROWS_MAX) rh[nr++] = BD_CLAMP(xnum(q, "SingleRowHeight", xnum(q, "MinimumHeight", 14)), 1, 5000);
    if (!strcmp(q->name, "Column") && nc < BD_COLS_MAX) cw[nc++] = BD_CLAMP(xnum(q, "SingleColumnWidth", 50), 1, 5000);
  }
  if (!nr || !nc || nr * nc > BD_CELLS_MAX) {
    c->lost |= BD_L_NESTED;
    return 0;
  }
  BdDoc *d = c->d;
  int id = bd_table_add(d, fr->page, fr->layer, x, y, 1, 1, nr, nc);
  Ref *sr = ref_get(c, xa(n, "AppliedTableStyle"));
  const Xn *ts = sr ? sr->n : NULL;
#define TA(k) (xa(n, k) ? xa(n, k) : xa(ts, k))
  BdItem *t = bd_item(d, id);
  t->w = t->h = 0;
  for (int i = 0; i < nc; i++) t->w += t->tw[i] = (float)cw[i];
  for (int i = 0; i < nr; i++) t->h += t->tw[nc + i] = t->tw[nc + nr + i] = (float)rh[i];
  t->th = t->h;
  t->head = (int)BD_CLAMP(xnum(n, "HeaderRowCount", 0), 0, nr);
  t->stroke_w = (float)BD_CLAMP(xnum(n, "TopBorderStrokeWeight", xnum(ts, "TopBorderStrokeWeight", 1)), 0, 100);
  if (TA("TopBorderStrokeColor")) t->stroke = color_of(c, TA("TopBorderStrokeColor"), NULL);
  t->hline_w = t->vline_w = 1;
  if (xis(n, "AlternatingFills", "AlternatingRows") && xnum(n, "StartRowFillCount", 0) == 1 && xnum(n, "EndRowFillCount", 0) == 1) {
    t->alt = color_of(c, TA("EndRowFillColor"), &t->alttint);
    double v = xnum(n, "EndRowFillTint", 100);
    t->alttint *= (float)(v < 0 ? 1 : BD_MIN(v, 100) / 100);
  }
#undef TA
  int same = 1, seen = 0;
  float w0 = 1;
  for (int pass = 0; pass < 2; pass++) for (Xn *q = n->child; q; q = q->next) {
      if (!q->name || strcmp(q->name, "Cell") || !xa(q, "Name")) continue;
      int col = 0, row = 0, rs = (int)BD_CLAMP(xnum(q, "RowSpan", 1), 1, nr), cs = (int)BD_CLAMP(xnum(q, "ColumnSpan", 1), 1, nc);
      if (sscanf(xa(q, "Name"), "%d:%d", &col, &row) != 2 || col < 0 || row < 0 || col >= nc || row >= nr) continue;
      if (!pass) {
        if (rs > 1 || cs > 1) bd_table_merge(d, id, row, col, BD_MIN(row + rs, nr) - 1, BD_MIN(col + cs, nc) - 1);
        continue;
      }
      BdItem *k = bd_cell(d, id, row, col);
      if (!k || k->row != row || k->col != col) continue;
      Ref *cr = ref_get(c, xa(q, "AppliedCellStyle"));
      const Xn *st = cr ? cr->n : NULL;
      const char *s = xa(q, "FillColor") ? xa(q, "FillColor") : xa(st, "FillColor");
      k->fill = color_of(c, s, &k->fill_tint);
      double v = xnum(q, "FillTint", xnum(st, "FillTint", -1));
      if (v >= 0) k->fill_tint *= (float)(BD_MIN(v, 100) / 100);
      static const char *const sd[] = {"Top", "Left", "Bottom", "Right"};
      float *in[4] = {&k->in_t, &k->in_l, &k->in_b, &k->in_r}, *bw[4] = {&k->bt, &k->bl, &k->bb, &k->br};
      for (int i = 0; i < 4; i++) {
        char nm[40], n2[40];
        snprintf(nm, sizeof nm, "%sInset", sd[i]);
        snprintf(n2, sizeof n2, "Text%sInset", sd[i]);
        *in[i] = (float)BD_CLAMP(xnum(q, n2, xnum(q, nm, xnum(st, n2, xnum(st, nm, 4)))), 0, 1000);
        int outer = i == 0 ? row == 0 : i == 1 ? col == 0 : i == 2 ? row + k->rspan == nr : col + k->cspan == nc;
        double e = edge(c, q, st, sd[i], "StrokeWeight", -1);
        if (e < 0) continue;
        *bw[i] = (float)BD_MIN(e, 100);
        if (outer) continue;
        if (!seen++) w0 = *bw[i];
        same &= *bw[i] == w0;
      }
      char ck[40];
      snprintf(ck, sizeof ck, "%sEdgeStrokeColor", row + k->rspan < nr ? "Bottom" : "Top");
      if ((s = xa(q, ck))) bd_item(d, id)->hline = bd_item(d, id)->vline = color_of(c, s, NULL);
      s = xa(q, "VerticalJustification") ? xa(q, "VerticalJustification") : xa(st, "VerticalJustification");
      k->valign = s && !strcmp(s, "CenterAlign") ? BD_V_CENTER : s && !strcmp(s, "BottomAlign") ? BD_V_BOTTOM : BD_V_TOP;
      fill_story(c, k->story, q, 1);
    }
  if (seen && same) {                                                      /* all inner lines alike: a property of the table */
    t = bd_item(d, id);
    t->hline_w = t->vline_w = w0;
    for (int i = 0; i < d->nitem; i++) {
      BdItem *k = &d->item[i];
      if (k->table != id) continue;
      if (k->row) k->bt = -1;
      if (k->col) k->bl = -1;
      if (k->row + k->rspan < nr) k->bb = -1;
      if (k->col + k->cspan < nc) k->br = -1;
    }
  }
  return id;
}
/* A point of a frame, in page coordinates, for an object of the given size with the frame's rotation. */
static void put_in_frame(BdItem *it, const BdItem *fr, double x, double y) {
  BdMat m;
  bd_item_matrix(fr, &m);
  BdPt c = bd_mat_pt(m, x + it->w / 2, y + it->h / 2);
  it->x = c.x - it->w / 2;
  it->y = c.y - it->h / 2;
  it->rot = fr->rot;
}
static void place_anchored(In *c) {
  BdDoc *d = c->d;
  BdComposer *cp = bd_composer_new();
  for (int i = 0; i < c->nan; i++) {
    Anchor a = c->an[i];
    BdStory *s = bd_story(d, a.story);
    int head = s ? bd_story_head(d, a.story) : 0, blank = 1, others = 0, tab = !strcmp(a.n->name, "Table");
    if (!head) continue;
    for (int k = 0; k < s->n && blank; k++) blank = s->c[k].cp == '\n' || s->c[k].cp == ' ';
    for (int k = 0; k < c->nan; k++) others += c->an[k].story == a.story;
    BdItem f = *bd_item(d, head);
    if (tab && blank && others == 1 && !f.next) {                          /* a frame that only holds this table */
      int id = make_table(c, a.n, &f, 0, 0);
      if (!id) continue;
      put_in_frame(bd_item(d, id), &f, f.in_l, f.in_t);
      BdItem *t = bd_item(d, id);
      t->group = f.group;
      t->wrap = f.wrap;
      t->wrap_off = f.wrap_off;
      t->opacity = f.opacity;
      t->shadow = f.shadow;
      bd_copy(t->name, sizeof t->name, f.name);
      if (!f.fill && !f.stroke) bd_item_remove(d, head);
      continue;
    }
    int ps = bd_para_start(s, a.pos), lone = s->c[ps].cp == '\n' && ps < s->n - 1;
    const BdLayout *l = bd_compose(cp, d, a.story, bd_page_index(d, f.page) >= 0 ? f.page : 0);
    int li = a.pos < l->ccx ? l->cline[a.pos] : -1;
    if (l->overset >= 0 && a.pos >= l->overset) li = -1;
    double x = 0, y = 0;
    if (li >= 0) {
      f = *bd_item(d, l->l[li].frame);
      x = lone || tab ? l->l[li].x0 : l->cx[a.pos];
      y = l->l[li].base - l->l[li].asc;
    } else c->lost |= BD_L_FLOW;
    if (s->vertical) {
      x = f.in_l;
      y = f.in_t;
      c->lost |= BD_L_FLOW;
    }
    int id = 0;
    if (tab) id = make_table(c, a.n, &f, 0, 0);
    else {
      IPage pg = {f.page, BD_IDENT, d->w, d->h};
      if (is_shape(a.n) == 6) c->lost |= BD_L_NESTED;
      else {
        BdItem *q = read_item(c, a.n, BD_IDENT, &pg, 1, 0);
        id = q ? q->id : 0;
      }
    }
    if (!id) continue;
    BdItem *t = bd_item(d, id);
    if (li < 0) y = BD_MAX(f.h - t->h, 0);
    put_in_frame(t, &f, x, y);
    if (!tab) t->layer = f.layer;
    if (lone) {                                                            /* the text goes on below */
      t->wrap = BD_WRAP_JUMP;
      bd_story_delete(bd_story(d, a.story), ps, 1);
      for (int k = i + 1; k < c->nan; k++) if (c->an[k].story == a.story && c->an[k].pos > ps) c->an[k].pos--;
    }
    if (y + t->h > f.h + 1) c->lost |= BD_L_FLOW;
  }
  bd_composer_free(cp);
}
static void link_threads(In *c) {
  for (int i = 0; i < c->nth; i++) {
    Ref *r = ref_get(c, c->th[i].next);
    BdItem *a = bd_item(c->d, c->th[i].item), *b = r ? bd_item(c->d, r->v) : NULL;
    if (a && b && a != b && a->story == b->story && !b->prev) {
      a->next = b->id;
      b->prev = a->id;
    }
  }
  c->nth = 0;
}
int bd_is_idml(const uint8_t *d, size_t n) {
  static const char mt[] = "application/vnd.adobe.indesign-idml-package";
  return n > 100 && l32(d) == 0x04034b50 && !memcmp(d + 30, "mimetype", 8) && l16(d + 28) < 40 && !memcmp(d + 38 + l16(d + 28), mt, sizeof mt - 1);
}
BdDoc *bd_idml_load(const uint8_t *data, size_t n, const char *path, int *lost) {
  In *c = bd_alloc(sizeof *c);
  BdDoc *d = NULL;
  c->z = data;
  c->zn = n;
  c->path = path;
  *lost = 0;
  Xn *map = xc(part(c, "designmap.xml"), "Document");
  if (!map) goto out;
#define SRC(name) xa(xc(map, name), "src")
  Xn *pf = xc(part(c, SRC("idPkg:Preferences")), "idPkg:Preferences"), *dp = xc(pf, "DocumentPreference");
  c->styles = xc(part(c, SRC("idPkg:Styles")), "idPkg:Styles");
  Xn *gr = xc(part(c, SRC("idPkg:Graphic")), "idPkg:Graphic"), *mp = xc(pf, "MarginPreference"), *first = NULL;
#undef SRC
  /* the margins of the first page count */
  for (Xn *q = map->child; q && !first; q = q->next)
    if (q->name && !strcmp(q->name, "idPkg:Spread")) first = xc(xc(xc(part(c, xa(q, "src")), "idPkg:Spread"), "Spread"), "Page");
  if (xc(first, "MarginPreference")) mp = xc(first, "MarginPreference");
  IPage pg[10];
  Xn *node[10], fake = {.child = first};
  double W = xnum(dp, "PageWidth", 595.276), H = xnum(dp, "PageHeight", 841.89);
  if (first) {
    Xn *keep = first->next;
    first->next = NULL;
    if (read_pages(&fake, pg, node, 1) && pg[0].w > 1 && pg[0].h > 1) W = pg[0].w, H = pg[0].h;
    first->next = keep;
  }
  int facing = xis(dp, "FacingPages", "true");
  BdDocSetup s = {.w = W, .h = H, .m_t = xnum(mp, "Top", 36), .m_b = xnum(mp, "Bottom", 36), .m_in = xnum(mp, "Left", 36), .m_out = xnum(mp, "Right", 36), .bleed = BD_CLAMP(xnum(dp, "DocumentBleedTopOffset", 0), 0, 200), .gutter = xnum(mp, "ColumnGutter", 12), .cols = (int)xnum(mp, "ColumnCount", 1), .pages = 1, .facing = facing, .rtl = xis(dp, "PageBinding", "RightToLeft")};
  d = c->d = bd_doc_new(&s);
  d->nswatch = 2;
  d->npage = d->nparent = 0;
  d->grid_start = xnum(xc(pf, "GridPreference"), "BaselineStart", 36);
  d->grid_step = BD_CLAMP(xnum(xc(pf, "GridPreference"), "BaselineDivision", 12), 1, 1000);
  d->first_page = first && atoi(xa(first, "Name") ? xa(first, "Name") : "") > 0 ? atoi(xa(first, "Name")) : 1;
  int nl = 0, il = 0;
  for (Xn *q = map->child; q; q = q->next) nl += q->name && !strcmp(q->name, "Layer");
  if (nl) {
    BD_NEED(d->layer, d->clayer, nl);
    d->nlayer = nl;
    static const uint32_t col[] = {0x4f9de8, 0xe85d4f, 0x58b368, 0x9a6be0, 0xe0a93b, 0x3bb8c4};
    for (Xn *q = map->child; q; q = q->next) {                             /* listed from the top */
      if (!q->name || strcmp(q->name, "Layer")) continue;
      BdLayer *l = &d->layer[nl - 1 - il];
      memset(l, 0, sizeof *l);
      l->id = d->next_id++;
      l->visible = !xis(q, "Visible", "false");
      l->locked = xis(q, "Locked", "true");
      l->color = col[(nl - 1 - il++) % 6];
      bd_copy(l->name, sizeof l->name, plain_name(xa(q, "Name")));
      ref_put(c, xa(q, "Self"), l->id, q);
    }
  }
  read_colors(c, gr);
  style_nodes(c, c->styles, 0);
  style_nodes(c, c->styles, 1);
  for (int i = 0; i < d->npstyle; i++) if (!d->pstyle[i].based) root_merge(c, &d->pstyle[i]);
  /* parents first, so that pages can refer to them */
  for (int pass = 0; pass < 2; pass++) for (Xn *q = map->child; q; q = q->next) {
      const char *kind = pass ? "idPkg:Spread" : "idPkg:MasterSpread";
      if (!q->name || strcmp(q->name, kind)) continue;
      Xn *sp = xc(xc(part(c, xa(q, "src")), kind), pass ? "Spread" : "MasterSpread");
      if (!sp) {
        c->lost |= BD_L_BROKEN;
        continue;
      }
      int np = read_pages(sp, pg, node, 10);
      if (!np) continue;
      if (!pass) {
        BdParent *p = parent_add(d, plain_name(xa(sp, "Name")));
        p->npage = facing && np > 1 ? 2 : 1;
        int sw = np > 1 && pg[0].m.e > pg[1].m.e;                          /* left page first */
        for (int i = 0; i < np; i++) pg[i].id = i < p->npage ? p->page[p->npage == 2 ? i ^ sw : 0] : 0;
        ref_put(c, xa(sp, "Self"), p->id, sp);
        read_items(c, sp, BD_IDENT, pg, p->npage, 0, NULL);
        if (xa(node[0], "AppliedMaster") && strcmp(xa(node[0], "AppliedMaster"), "n")) c->lost |= BD_L_MASTER;
        continue;
      }
      for (int i = 0; i < np; i++) {
        Ref *r = ref_get(c, xa(node[i], "AppliedMaster"));
        const char *ov = xa(node[i], "OverrideList");
        int par = r && !xis(sp, "ShowMasterItems", "false") ? r->v : 0, own = par && ov && *ov;
        bd_page_insert(d, d->npage, own ? 0 : par);
        pg[i].id = d->page[d->npage - 1].id;
        if (fabs(pg[i].w - d->w) > 0.5 || fabs(pg[i].h - d->h) > 0.5) c->lost |= BD_L_SIZES;
        if (own && r->n) {                                                 /* some items of the parent were changed here: the others become the page's own */
          IPage mg[10];
          Xn *mn[10];
          int k = read_pages(r->n, mg, mn, 10), side = facing && k > 1 ? (pg[i].m.e + pg[i].w / 2 < 0 ? 0 : 1) : 0;
          if (k > 1 && mg[0].m.e > mg[1].m.e) side = !side;
          int n0 = d->nitem;
          c->gen++;
          for (int a = 0; a < k; a++) mg[a].id = a == side ? pg[i].id : -1;
          read_items(c, r->n, BD_IDENT, mg, k, 0, ov);
          link_threads(c);
          for (int a = d->nitem - 1; a >= n0; a--) if (d->item[a].page == -1) bd_item_remove(d, d->item[a].id);
        }
      }
      for (Xn *g = sp->child; g; g = g->next) {
        int i = (int)xnum(g, "PageIndex", 0);
        if (!g->name || strcmp(g->name, "Guide") || i < 0 || i >= np) continue;
        BD_NEED(d->guide, d->cguide, d->nguide + 1);
        d->guide[d->nguide++] = (BdGuide) {
          pg[i].id, xis(g, "Orientation", "Vertical"), xnum(g, "Location", 0)
        };
      }
      read_items(c, sp, BD_IDENT, pg, np, 0, NULL);
      link_threads(c);
    }
  link_threads(c);
  if (!d->nparent) parent_add(d, "A-Parent");
  if (!d->npage) bd_page_insert(d, 0, d->parent[0].id);
  place_anchored(c);
  bd_doc_check(d);
  const char *b = path ? path : "";
  for (const char *q = b; *q; q++) if (*q == '/' || *q == '\\') b = q + 1;
  if (*b) {
    bd_copy(d->title, sizeof d->title, b);
    char *e = strrchr(d->title, '.');
    if (e && e > d->title) *e = 0;
  }
  *lost = c->lost;
out:
  xml_free(&c->x);
  free(c->ref);
  free(c->an);
  free(c->th);
  free(c);
  return d;
}

/* ── writing ── */
#define IDPKG(kind) "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<idPkg:" kind " xmlns:idPkg=\"http://ns.adobe.com/AdobeInDesign/idml/1.0/packaging\" DOMVersion=\"8.0\">\n"
typedef struct {
  const BdDoc *d;
  Zip z;
} Out;
static void xk(BdBuf *b, const char *k, double v) {
  bd_buf_fmt(b, " %s=\"", k);
  bd_buf_num(b, v);
  bd_buf_str(b, "\"");
}
static void xs(BdBuf *b, const char *k, const char *v) {
  bd_buf_fmt(b, " %s=\"", k);
  xml_esc(b, v);
  bd_buf_str(b, "\"");
}
static void xm(BdBuf *b, BdMat m) {
  double v[6] = {m.a, m.b, m.c, m.d, m.e, m.f};
  bd_buf_str(b, " ItemTransform=\"");
  for (int i = 0; i < 6; i++) {
    char t[40];
    snprintf(t, sizeof t, "%.8g", v[i]);
    for (char *q = t; *q; q++) if (*q == ',') *q = '.';
    bd_buf_fmt(b, i ? " %s" : "%s", t);
  }
  bd_buf_str(b, "\"");
}
static const char *sw_ref(const BdDoc *d, int id) {
  static char t[4][40];
  static int k;
  const BdSwatch *s = bd_swatch(d, id);
  k = (k + 1) & 3;
  if (!s) return "Swatch/None";
  if (id == BD_SW_PAPER) return "Color/Paper";
  if (id == BD_SW_BLACK) return "Color/Black";
  snprintf(t[k], sizeof t[k], s->mode >= BD_SW_LINEAR ? "Gradient/u%x" : "Color/u%x", (unsigned)id);
  return t[k];
}
static void put_ca_attrs(BdBuf *b, const BdDoc *d, const BdCAttr *a, uint32_t m, const BdCAttr *full) {
  int i = 0;
#define ON(f) (bd_field_find(bd_cattr_fields, f, &i), m >> i & 1)
  if (ON("family") || ON("bold") || ON("italic")) xs(b, "FontStyle", full->bold ? full->italic ? "Bold Italic" : "Bold" : full->italic ? "Italic" : "Regular");
  if (ON("size")) xk(b, "PointSize", a->size);
  if (ON("tracking")) xk(b, "Tracking", a->tracking);
  if (ON("shift")) xk(b, "BaselineShift", a->shift);
  if (ON("color")) xs(b, "FillColor", sw_ref(d, a->color));
  if (ON("tint")) xk(b, "FillTint", a->tint >= 1 ? -1 : a->tint * 100);
  if (ON("underline")) xs(b, "Underline", a->underline ? "true" : "false");
  if (ON("strike")) xs(b, "StrikeThru", a->strike ? "true" : "false");
  if (ON("caps")) xs(b, "Capitalization", a->caps ? "AllCaps" : "Normal");
  if (ON("liga")) xs(b, "Ligatures", a->liga ? "true" : "false");
  if (ON("ruby")) {
    xs(b, "RubyFlag", a->ruby[0] ? "1" : "0");
    xs(b, "RubyString", a->ruby);
    xs(b, "RubyType", strchr(a->ruby, ' ') ? "PerCharacterRuby" : "GroupRuby");
  }
}
static void put_ca_props(BdBuf *b, const BdCAttr *a, uint32_t m, const BdCAttr *full) {
  int i = 0;
  if (ON("leading")) {
    if (a->leading > 0) {
      bd_buf_str(b, "<Leading type=\"unit\">");
      bd_buf_num(b, a->leading);
      bd_buf_str(b, "</Leading>");
    } else bd_buf_str(b, "<Leading type=\"enumeration\">Auto</Leading>");
  }
  if (ON("family") || ON("bold") || ON("italic")) {
    bd_buf_str(b, "<AppliedFont type=\"string\">");
    xml_esc(b, full->family);
    bd_buf_str(b, "</AppliedFont>");
  }
}
#undef ON
#define ON(f) (bd_field_find(bd_pattr_fields, f, &i), a->mask >> i & 1)
static void put_pa_attrs(BdBuf *b, const BdPAttr *a) {
  static const char *const al[] = {"LeftAlign", "CenterAlign", "RightAlign", "LeftJustified", "FullyJustified"};
  int i = 0;
  if (ON("align")) xs(b, "Justification", al[BD_CLAMP(a->align, 0, 4)]);
  if (ON("left")) xk(b, "LeftIndent", a->left);
  if (ON("right")) xk(b, "RightIndent", a->right);
  if (ON("first")) xk(b, "FirstLineIndent", a->first);
  if (ON("before")) xk(b, "SpaceBefore", a->before);
  if (ON("after")) xk(b, "SpaceAfter", a->after);
  if (ON("hyphen")) xs(b, "Hyphenation", a->hyphen ? "true" : "false");
  if (ON("dropcap")) {
    xk(b, "DropCapLines", a->dropcap > 1 ? a->dropcap : 0);
    xk(b, "DropCapCharacters", a->dropcap > 1);
  }
  if (ON("list")) xs(b, "BulletsAndNumberingListType", a->list == 1 ? "BulletList" : a->list == 2 ? "NumberedList" : "NoList");
  if (ON("grid")) xs(b, "GridAlignment", a->grid ? "AlignBaseline" : "None");
  if (ON("greedy")) xs(b, "Composer", a->greedy ? "HL Single J" : "HL Composer J");
  if (ON("rule")) {
    xs(b, "RuleAbove", a->rule == 1 ? "true" : "false");
    xs(b, "RuleBelow", a->rule == 2 ? "true" : "false");
  }
  if (ON("rule_w")) {
    xk(b, "RuleAboveLineWeight", a->rule_w);
    xk(b, "RuleBelowLineWeight", a->rule_w);
  }
}
static void put_pa_props(BdBuf *b, const BdDoc *d, const BdPAttr *a) {
  int i = 0;
  if (ON("rule_color")) for (int k = 0; k < 2; k++) {
      const char *t = k ? "RuleBelowColor" : "RuleAboveColor";
      bd_buf_fmt(b, "<%s type=\"object\">%s</%s>", t, sw_ref(d, a->rule_color), t);
    }
  if (ON("tab") && a->tab > 0) {
    bd_buf_str(b, "<TabList type=\"list\">");
    for (int k = 1; k <= 20; k++) {
      bd_buf_str(b, "<ListItem type=\"record\"><Alignment type=\"enumeration\">LeftAlign</Alignment><AlignmentCharacter type=\"string\">.</AlignmentCharacter><Leader type=\"string\"></Leader><Position type=\"unit\">");
      bd_buf_num(b, a->tab * (float)k);
      bd_buf_str(b, "</Position></ListItem>");
    }
    bd_buf_str(b, "</TabList>");
  }
}
#undef ON
static void put_style_name(BdBuf *b, const BdDoc *d, int id, int para) {
  if (para && (!bd_pstyle(d, id) || id == d->pstyle[0].id)) bd_buf_str(b, "ParagraphStyle/$ID/NormalParagraphStyle");
  else if (!para && !bd_cstyle(d, id)) bd_buf_str(b, "CharacterStyle/$ID/[No character style]");
  else bd_buf_fmt(b, para ? "ParagraphStyle/u%x" : "CharacterStyle/u%x", (unsigned)id);
}
static void put_text(BdBuf *b, const BdDoc *d, const BdStory *s) {
  for (int a = 0; a < s->n;) {
    int e = bd_para_end(s, a);
    const BdPAttr *pa = &d->pa[BD_CLAMP(s->c[e].pa, 0, d->npa - 1)];
    bd_buf_str(b, "<ParagraphStyleRange AppliedParagraphStyle=\"");
    put_style_name(b, d, pa->style, 1);
    bd_buf_str(b, "\"");
    put_pa_attrs(b, pa);
    bd_buf_str(b, ">");
    BdBuf pr = {0};
    put_pa_props(&pr, d, pa);
    if (pr.n) {
      bd_buf_str(b, "<Properties>");
      bd_buf_put(b, pr.s, (size_t)pr.n);
      bd_buf_str(b, "</Properties>");
    }
    bd_buf_free(&pr);
    int last = e == s->n - 1;
    for (int i = a; i <= e;) {
      int k = i, brk = 0;
#define SPECIAL(cp) ((cp) == '\n' || (cp) == BD_CH_COLBREAK || (cp) == BD_CH_FRAMEBREAK)
      while (k < e && s->c[k].ca == s->c[i].ca && !SPECIAL(s->c[k].cp)) k++;
      /* one range: the characters i..k and, when a break follows with the same look, that */
      int nl = SPECIAL(s->c[k].cp) && s->c[k].ca == s->c[i].ca, br = nl && !(k == e && last);
      if (nl && s->c[k].cp != '\n') brk = s->c[k].cp == BD_CH_COLBREAK ? 1 : 2;
      else if (br && k + 1 < s->n && (s->c[k + 1].cp == BD_CH_COLBREAK || s->c[k + 1].cp == BD_CH_FRAMEBREAK)) brk = s->c[k + 1].cp == BD_CH_COLBREAK ? 1 : 2;
      if (brk && k > i) {                                                  /* the break is a property of its range */
        br = nl = brk = 0;
      }
      const BdCAttr *ca = &d->ca[BD_CLAMP(s->c[i].ca, 0, d->nca - 1)];
      BdCAttr full;
      bd_cattr_resolve(d, s->c[i].ca, s->c[e].pa, &full);
      bd_buf_str(b, "<CharacterStyleRange AppliedCharacterStyle=\"");
      put_style_name(b, d, ca->style, 0);
      bd_buf_str(b, "\"");
      put_ca_attrs(b, d, ca, ca->mask, &full);
      if (brk) xs(b, "ParagraphBreakType", brk == 1 ? "NextColumn" : "NextFrame");
      bd_buf_str(b, ">");
      put_ca_props(&pr, ca, ca->mask, &full);
      if (pr.n) {
        bd_buf_str(b, "<Properties>");
        bd_buf_put(b, pr.s, (size_t)pr.n);
        bd_buf_str(b, "</Properties>");
      }
      bd_buf_free(&pr);
      if (k > i) {
        bd_buf_str(b, "<Content>");
        for (int q = i; q < k; q++) {
          char t[8] = {0};
          if (s->c[q].cp == BD_CH_PAGENUM) bd_buf_str(b, "<?ACE 18?>");
          else {
            bd_utf8_encode(s->c[q].cp, t);
            xml_esc(b, t);
          }
        }
        bd_buf_str(b, "</Content>");
      }
      if (br) bd_buf_str(b, "<Br/>");
      bd_buf_str(b, "</CharacterStyleRange>");
      if (brk && s->c[k].cp == '\n') k++;                                  /* the break character itself */
      i = nl ? k + 1 : k;
      if (i > e + 1) e = i - 1;
    }
    bd_buf_str(b, "</ParagraphStyleRange>\n");
    a = e + 1;
  }
}
static void put_table(BdBuf *b, const BdDoc *d, const BdItem *t) {
  static const char *const va[] = {"TopAlign", "CenterAlign", "BottomAlign"}, *const sd[] = {"Top", "Left", "Bottom", "Right"};
  bd_buf_str(b, "<ParagraphStyleRange AppliedParagraphStyle=\"ParagraphStyle/$ID/NormalParagraphStyle\"><CharacterStyleRange AppliedCharacterStyle=\"CharacterStyle/$ID/[No character style]\">");
  bd_buf_fmt(b, "<Table Self=\"u%xt\" HeaderRowCount=\"%d\" FooterRowCount=\"0\" BodyRowCount=\"%d\" ColumnCount=\"%d\" AppliedTableStyle=\"TableStyle/$ID/[Basic Table]\" TableDirection=\"LeftToRightDirection\"", (unsigned)t->id, t->head, t->nrow - t->head, t->ncol);
  for (int i = 0; i < 4; i++) {
    char k[60];
    snprintf(k, sizeof k, "%sBorderStrokeWeight", sd[i]);
    xk(b, k, t->stroke ? t->stroke_w : 0);
    snprintf(k, sizeof k, "%sBorderStrokeColor", sd[i]);
    xs(b, k, sw_ref(d, t->stroke));
  }
  bd_buf_str(b, ">\n");
  const float *h = t->tw + t->ncol + t->nrow;
  for (int r = 0; r < t->nrow; r++) {
    bd_buf_fmt(b, "<Row Self=\"u%xtRow%d\" Name=\"%d\"", (unsigned)t->id, r, r);
    xk(b, "SingleRowHeight", h[r]);
    xk(b, "MinimumHeight", BD_MAX(h[r], 3));
    bd_buf_str(b, " AutoGrow=\"true\"/>\n");
  }
  for (int i = 0; i < t->ncol; i++) {
    bd_buf_fmt(b, "<Column Self=\"u%xtColumn%d\" Name=\"%d\"", (unsigned)t->id, i, i);
    xk(b, "SingleColumnWidth", t->tw[i]);
    bd_buf_str(b, "/>\n");
  }
  for (int r = 0; r < t->nrow; r++) for (int i = 0; i < t->ncol; i++) {
      const BdItem *c = bd_cell(d, t->id, r, i);
      if (!c || c->row != r || c->col != i) continue;
      BdItem v = cell_look(t, c);
      bd_buf_fmt(b, "<Cell Self=\"u%xti%d\" Name=\"%d:%d\" RowSpan=\"%d\" ColumnSpan=\"%d\" AppliedCellStyle=\"CellStyle/$ID/[None]\" AppliedCellStylePriority=\"0\"", (unsigned)t->id, r * t->ncol + i, i, r, c->rspan, c->cspan);
      const float in[4] = {c->in_t, c->in_l, c->in_b, c->in_r}, bw[4] = {c->bt, c->bl, c->bb, c->br};
      for (int k = 0; k < 4; k++) {
        char n[60];
        int outer = k == 0 ? r == 0 : k == 1 ? i == 0 : k == 2 ? r + c->rspan == t->nrow : i + c->cspan == t->ncol, hz = k % 2 == 0;
        int col = outer ? t->stroke : hz ? t->hline : t->vline;
        snprintf(n, sizeof n, "Text%sInset", sd[k]);
        xk(b, n, in[k]);
        snprintf(n, sizeof n, "%sEdgeStrokeWeight", sd[k]);
        xk(b, n, bw[k] >= 0 ? bw[k] : !col ? 0 : outer ? t->stroke_w : hz ? t->hline_w : t->vline_w);
        snprintf(n, sizeof n, "%sEdgeStrokeColor", sd[k]);
        xs(b, n, sw_ref(d, col));
      }
      xs(b, "VerticalJustification", va[BD_CLAMP(c->valign, 0, 2)]);
      xs(b, "FillColor", sw_ref(d, v.fill));
      xk(b, "FillTint", v.fill_tint >= 1 ? -1 : v.fill_tint * 100);
      bd_buf_str(b, ">\n");
      put_text(b, d, bd_story(d, c->story));
      bd_buf_str(b, "</Cell>\n");
    }
  bd_buf_str(b, "</Table></CharacterStyleRange></ParagraphStyleRange>\n");
}
static void put_story(Out *o, const char *self, int vertical, const BdStory *s, const BdItem *table) {
  BdBuf b = {0};
  char n[160];
  bd_buf_str(&b, IDPKG("Story"));
  bd_buf_fmt(&b, "<Story Self=\"%s\" AppliedTOCStyle=\"n\" TrackChanges=\"false\" StoryTitle=\"$ID/\" AppliedNamedGrid=\"n\">\n<StoryPreference OpticalMarginAlignment=\"false\" OpticalMarginSize=\"12\" FrameType=\"TextFrameType\" StoryOrientation=\"%s\" StoryDirection=\"LeftToRightDirection\"/>\n", self, vertical ? "Vertical" : "Horizontal");
  if (table) put_table(&b, o->d, table);
  else put_text(&b, o->d, s);
  bd_buf_str(&b, "</Story>\n</idPkg:Story>\n");
  snprintf(n, sizeof n, "Stories/Story_%.100s.xml", self);
  zip_put(&o->z, n, &b, 1);
}
static void put_point(BdBuf *b, const BdAnchor *a) {
  bd_buf_str(b, "<PathPointType");
  static const char *const k[] = {"Anchor", "LeftDirection", "RightDirection"};
  const BdPt *p[3] = {&a->p, &a->in, &a->out};
  for (int i = 0; i < 3; i++) {
    bd_buf_fmt(b, " %s=\"", k[i]);
    bd_buf_num(b, p[i]->x);
    bd_buf_str(b, " ");
    bd_buf_num(b, p[i]->y);
    bd_buf_str(b, "\"");
  }
  bd_buf_str(b, "/>");
}
static void put_item(Out *o, BdBuf *b, const BdItem *it, BdMat pm) {
  const BdDoc *d = o->d;
  int tab = it->content == BD_C_TABLE, text = it->content == BD_C_TEXT || tab;
  const char *tag = text ? "TextFrame" : it->shape == BD_RECT ? "Rectangle" : it->shape == BD_ELLIPSE ? "Oval" : it->shape == BD_LINE || (it->shape == BD_PATH && !it->closed && it->npt == 2) ? "GraphicLine" : "Polygon";
  BdMat m;
  bd_item_matrix(it, &m);
  bd_buf_fmt(b, "<%s Self=\"u%x\"", tag, (unsigned)it->id);
  if (text) {
    bd_buf_fmt(b, tab ? " ParentStory=\"u%xs\"" : " ParentStory=\"u%x\"", (unsigned)(tab ? it->id : it->story));
    for (int i = 0; i < 2; i++) {
      int k = tab ? 0 : i ? it->next : it->prev;
      bd_buf_fmt(b, i ? " NextTextFrame=\"" : " PreviousTextFrame=\"");
      if (k) bd_buf_fmt(b, "u%x\"", (unsigned)k);
      else bd_buf_str(b, "n\"");
    }
  }
  xs(b, "ContentType", text ? "TextType" : it->content == BD_C_IMAGE ? "GraphicType" : "Unassigned");
  bd_buf_fmt(b, " ItemLayer=\"u%x\" Locked=\"%s\" Visible=\"%s\"", (unsigned)it->layer, it->locked ? "true" : "false", it->hidden ? "false" : "true");
  xs(b, "Name", it->name[0] ? it->name : "$ID/");
  xs(b, "AppliedObjectStyle", "ObjectStyle/$ID/[None]");
  xs(b, "FillColor", sw_ref(d, tab ? 0 : it->fill));
  if (it->fill && it->fill_tint < 1 && !tab) xk(b, "FillTint", it->fill_tint * 100);
  if (it->fill_angle != 0) xk(b, "GradientFillAngle", it->fill_angle);
  xs(b, "StrokeColor", sw_ref(d, tab ? 0 : it->stroke));
  xk(b, "StrokeWeight", it->stroke && !tab ? it->stroke_w : 0);
  if (it->stroke && it->stroke_tint < 1 && !tab) xk(b, "StrokeTint", it->stroke_tint * 100);
  if (it->dash) xs(b, "StrokeType", it->dash == BD_DASH_DOT ? "StrokeStyle/$ID/Japanese Dots" : "StrokeStyle/$ID/Dashed");
  if (it->shape == BD_RECT && it->corner && !tab) {
    static const char *const cn[] = {"TopLeft", "TopRight", "BottomLeft", "BottomRight"}, *const co[] = {"None", "RoundedCorner", "BeveledCorner", "InverseRoundedCorner"};
    for (int i = 0; i < 4; i++) {
      char k[40];
      snprintf(k, sizeof k, "%sCornerOption", cn[i]);
      xs(b, k, co[it->corner & 3]);
      snprintf(k, sizeof k, "%sCornerRadius", cn[i]);
      xk(b, k, it->radius);
    }
  }
  xm(b, bd_mat_mul(pm, m));
  bd_buf_str(b, ">\n<Properties><PathGeometry>");
  double w = it->w, h = it->h;
  int open = it->shape == BD_LINE || (it->shape == BD_PATH && !it->closed);
  bd_buf_fmt(b, "<GeometryPathType PathOpen=\"%s\"><PathPointArray>", open && !text ? "true" : "false");
  if (tab || it->shape == BD_RECT) {
    const double q[4][2] = {{0, 0}, {0, h}, {w, h}, {w, 0}};
    for (int i = 0; i < 4; i++) {
      BdPt p = {q[i][0], q[i][1]};
      put_point(b, &(BdAnchor) {
        p, p, p
      });
    }
  } else if (it->shape == BD_ELLIPSE) {
    double rx = w / 2, ry = h / 2, kx = rx * 0.5522847498, ky = ry * 0.5522847498;
    put_point(b, &(BdAnchor) {
      {rx, 0}, {rx + kx, 0}, {rx - kx, 0}
    });
    put_point(b, &(BdAnchor) {
      {0, ry}, {0, ry - ky}, {0, ry + ky}
    });
    put_point(b, &(BdAnchor) {
      {rx, h}, {rx - kx, h}, {rx + kx, h}
    });
    put_point(b, &(BdAnchor) {
      {w, ry}, {w, ry + ky}, {w, ry - ky}
    });
  } else if (it->shape == BD_PATH) for (int i = 0; i < it->npt; i++) put_point(b, &it->pt[i]);
  else {
    BdPath p = {0};
    bd_item_outline(it, &p, 0.02);
    for (int i = 0; i < p.n; i++) put_point(b, &(BdAnchor) {
      p.p[i], p.p[i], p.p[i]
    });
    bd_path_free(&p);
  }
  bd_buf_str(b, "</PathPointArray></GeometryPathType></PathGeometry></Properties>\n");
  if (text) {
    static const char *const va[] = {"TopAlign", "CenterAlign", "BottomAlign"};
    bd_buf_str(b, "<TextFramePreference");
    xk(b, "TextColumnCount", tab ? 1 : it->cols);
    xk(b, "TextColumnGutter", it->gutter);
    xs(b, "VerticalJustification", va[tab ? 0 : BD_CLAMP(it->valign, 0, 2)]);
    if (tab) xs(b, "AutoSizingType", "HeightOnly"), xs(b, "AutoSizingReferencePoint", "TopCenterPoint");
    bd_buf_str(b, "><Properties><InsetSpacing type=\"list\">");
    float in[4] = {it->in_t, it->in_l, it->in_b, it->in_r};
    for (int i = 0; i < 4; i++) {
      bd_buf_str(b, "<ListItem type=\"unit\">");
      bd_buf_num(b, tab ? 0 : in[i]);
      bd_buf_str(b, "</ListItem>");
    }
    bd_buf_str(b, "</InsetSpacing></Properties></TextFramePreference>\n");
  }
  bd_buf_fmt(b, "<TextWrapPreference Inverse=\"false\" ApplyToMasterPageOnly=\"false\" TextWrapSide=\"BothSides\" TextWrapMode=\"%s\"><Properties><TextWrapOffset", it->wrap == BD_WRAP_BOX ? "BoundingBoxTextWrap" : it->wrap == BD_WRAP_JUMP ? "JumpObjectTextWrap" : "None");
  xk(b, "Top", it->wrap_off);
  xk(b, "Left", it->wrap_off);
  xk(b, "Bottom", it->wrap_off);
  xk(b, "Right", it->wrap_off);
  bd_buf_str(b, "/></Properties></TextWrapPreference>\n");
  if (it->opacity < 0.999 || it->shadow) {
    bd_buf_str(b, "<TransparencySetting><BlendingSetting BlendMode=\"Normal\"");
    xk(b, "Opacity", it->opacity * 100);
    bd_buf_str(b, "/>");
    if (it->shadow) {
      bd_buf_str(b, "<DropShadowSetting Mode=\"Drop\" BlendMode=\"Multiply\"");
      xk(b, "Opacity", it->sh_opacity * 100);
      xk(b, "XOffset", it->sh_x);
      xk(b, "YOffset", it->sh_y);
      xk(b, "Size", it->sh_blur);
      xs(b, "EffectColor", sw_ref(d, it->sh_color));
      bd_buf_str(b, "/>");
    }
    bd_buf_str(b, "</TransparencySetting>\n");
  }
  BdImage *im = it->content == BD_C_IMAGE ? bd_image(d, it->image) : NULL;
  if (im && bd_blob_decode(im->blob)) {
    const BdBlob *q = im->blob;
    const char *fm = q->bytes[0] == 0xFF ? "$ID/JPEG" : q->bytes[0] == 0x89 ? "$ID/Portable Network Graphics (PNG)" : q->bytes[0] == '8' ? "$ID/Photoshop" : q->bytes[0] == 'B' ? "$ID/Windows Bitmap" : "$ID/CompuServe GIF";
    bd_buf_fmt(b, "<Image Self=\"u%xi\" Space=\"%s\" ActualPpi=\"72 72\"", (unsigned)it->id, q->cmyk ? "$ID/#Links_CMYK" : "$ID/#Links_RGB");
    bd_buf_fmt(b, " EffectivePpi=\"%d %d\"", (int)(72 / it->img_s), (int)(72 / it->img_s));
    xs(b, "ImageTypeName", fm);
    xs(b, "AppliedObjectStyle", "ObjectStyle/$ID/[None]");
    xm(b, (BdMat) {
      it->img_s, 0, 0, it->img_s, it->img_x, it->img_y
    });
    bd_buf_fmt(b, " Visible=\"true\" Name=\"$ID/\"><Properties><GraphicBounds Left=\"0\" Top=\"0\" Right=\"%d\" Bottom=\"%d\"/><Contents><![CDATA[", q->w, q->h);
    bd_base64_put(b, q->bytes, q->len);
    bd_buf_fmt(b, "]]></Contents></Properties><Link Self=\"u%xl\"", (unsigned)it->id);
    char u[120];
    snprintf(u, sizeof u, "file:%s", im->name);
    for (char *k = u; *k; k++) if (*k == ' ' || *k == '%' || *k == '#') *k = '_';
    xs(b, "LinkResourceURI", u);
    xs(b, "LinkResourceFormat", fm);
    bd_buf_str(b, " StoredState=\"Embedded\" CanEmbed=\"false\" CanUnembed=\"true\"/></Image>\n");
  }
  bd_buf_fmt(b, "</%s>\n", tag);
}
/* Items of one page; members of a group are written together, where the topmost of them lies. */
static void put_items(Out *o, BdBuf *b, const BdItem **v, int n, int group, BdMat pm) {
  const BdDoc *d = o->d;
#define UNDER(g) ({ int r_ = g, u_ = 0; for (int k_ = 0; r_ && r_ != group && k_ < 64; k_++) { u_ = r_; int p_ = 0; for (int q_ = 0; q_ < d->ngroup; q_++) if (d->group[q_].id == r_) p_ = d->group[q_].parent; r_ = p_; } r_ == group ? u_ : 0; })
  const BdItem **sub = bd_alloc((size_t)(n + 1) * sizeof *sub);
  for (int i = 0; i < n; i++) {
    int g = v[i]->group == group ? 0 : UNDER(v[i]->group), top = 1, m = 0;
    if (!g) {
      put_item(o, b, v[i], pm);
      continue;
    }
    for (int k = i + 1; k < n && top; k++) top = v[k]->group == group || UNDER(v[k]->group) != g;
    if (!top) continue;
    for (int k = 0; k <= i; k++) if (v[k]->group != group && UNDER(v[k]->group) == g) sub[m++] = v[k];
    bd_buf_fmt(b, "<Group Self=\"u%xg%x\" ItemLayer=\"u%x\" Locked=\"false\" Visible=\"true\" Name=\"$ID/\" AppliedObjectStyle=\"ObjectStyle/$ID/[None]\" ItemTransform=\"1 0 0 1 0 0\">\n", (unsigned)g, (unsigned)v[i]->page, (unsigned)v[i]->layer);
    put_items(o, b, sub, m, g, pm);
    bd_buf_str(b, "</Group>\n");
  }
#undef UNDER
  free(sub);
}
static void put_page_items(Out *o, BdBuf *b, int page, BdMat pm) {
  const BdDoc *d = o->d;
  const BdItem **v = bd_alloc((size_t)(d->nitem + 1) * sizeof *v);
  int n = 0;
  for (int l = 0; l < d->nlayer; l++) for (int i = 0; i < d->nitem; i++) if (d->item[i].page == page && !d->item[i].table && d->item[i].layer == d->layer[l].id) v[n++] = &d->item[i];
  put_items(o, b, v, n, 0, pm);
  free(v);
}
static void put_margin(BdBuf *b, const BdDoc *d) {
  bd_buf_str(b, "<MarginPreference");
  xk(b, "ColumnCount", d->cols);
  xk(b, "ColumnGutter", d->gutter);
  xk(b, "Top", d->m_t);
  xk(b, "Bottom", d->m_b);
  xk(b, "Left", d->m_in);
  xk(b, "Right", d->m_out);
  bd_buf_str(b, " ColumnDirection=\"Horizontal\"/>");
}
static void put_page(BdBuf *b, const BdDoc *d, int id, const char *name, const char *master, double x) {
  bd_buf_fmt(b, "<Page Self=\"u%x\" GeometricBounds=\"0 0 ", (unsigned)id);
  bd_buf_num(b, d->h);
  bd_buf_str(b, " ");
  bd_buf_num(b, d->w);
  bd_buf_str(b, "\"");
  xm(b, (BdMat) {
    1, 0, 0, 1, x, -d->h / 2
  });
  xs(b, "Name", name);
  bd_buf_fmt(b, " AppliedTrapPreset=\"TrapPreset/$ID/kDefaultTrapStyleName\" OverrideList=\"\" AppliedMaster=\"%s\" MasterPageTransform=\"1 0 0 1 0 0\" TabOrder=\"\" GridStartingPoint=\"TopOutside\" UseMasterGrid=\"true\">", master);
  put_margin(b, d);
  bd_buf_str(b, "</Page>\n");
}
uint8_t *bd_idml_save(const BdDoc *d, size_t *len) {
  Out *o = bd_alloc(sizeof *o);
  BdBuf b = {0}, map = {0};
  char t[200];
  o->d = d;
  bd_buf_str(&b, "application/vnd.adobe.indesign-idml-package");
  zip_put(&o->z, "mimetype", &b, 0);
  bd_buf_str(&map, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<?aid style=\"50\" type=\"document\" readerVersion=\"6.0\" featureSet=\"257\" product=\"8.0(370)\" ?>\n"
                   "<Document xmlns:idPkg=\"http://ns.adobe.com/AdobeInDesign/idml/1.0/packaging\" DOMVersion=\"8.0\" Self=\"d\" StoryList=\"");
  for (int i = 0; i < d->nitem; i++) {
    const BdItem *it = &d->item[i];
    if (it->content == BD_C_TABLE) bd_buf_fmt(&map, "u%xs ", (unsigned)it->id);
    else if (it->content == BD_C_TEXT && !it->table && !it->prev) bd_buf_fmt(&map, "u%x ", (unsigned)it->story);
  }
  bd_buf_str(&map, "ubacking\"");
  xs(&map, "Name", d->title);
  bd_buf_fmt(&map, " ZeroPoint=\"0 0\" ActiveLayer=\"u%x\">\n", (unsigned)d->layer[d->nlayer - 1].id);
  bd_buf_str(&map, "<Language Self=\"Language/$ID/Japanese\" Name=\"$ID/Japanese\" PrimaryLanguageName=\"$ID/Japanese\" SublanguageName=\"$ID/\" Id=\"1041\" HyphenationVendor=\"$ID/\" SpellingVendor=\"$ID/\"/>\n"
                   "<idPkg:Graphic src=\"Resources/Graphic.xml\"/>\n<idPkg:Fonts src=\"Resources/Fonts.xml\"/>\n<idPkg:Styles src=\"Resources/Styles.xml\"/>\n<idPkg:Preferences src=\"Resources/Preferences.xml\"/>\n<idPkg:Tags src=\"XML/Tags.xml\"/>\n");
  static const char *const lc[] = {"LightBlue", "Red", "Green", "Blue", "Yellow", "Magenta"};
  for (int i = d->nlayer - 1; i >= 0; i--) {
    const BdLayer *l = &d->layer[i];
    bd_buf_fmt(&map, "<Layer Self=\"u%x\"", (unsigned)l->id);
    xs(&map, "Name", l->name);
    bd_buf_fmt(&map, " Visible=\"%s\" Locked=\"%s\" IgnoreWrap=\"false\" ShowGuides=\"true\" LockGuides=\"false\" UI=\"true\" Expendable=\"true\" Printable=\"true\"><Properties><LayerColor type=\"enumeration\">%s</LayerColor></Properties></Layer>\n", l->visible ? "true" : "false", l->locked ? "true" : "false", lc[i % 6]);
  }
  /* colours */
  bd_buf_str(&b, IDPKG("Graphic"));
  bd_buf_str(&b, "<Color Self=\"Color/Black\" Model=\"Process\" Space=\"CMYK\" ColorValue=\"0 0 0 100\" ColorOverride=\"Specialblack\" AlternateSpace=\"NoAlternateColor\" AlternateColorValue=\"\" Name=\"Black\" ColorEditable=\"false\" ColorRemovable=\"false\" Visible=\"true\" SwatchCreatorID=\"7937\"/>\n"
                 "<Color Self=\"Color/Paper\" Model=\"Process\" Space=\"CMYK\" ColorValue=\"0 0 0 0\" ColorOverride=\"Specialpaper\" AlternateSpace=\"NoAlternateColor\" AlternateColorValue=\"\" Name=\"Paper\" ColorEditable=\"true\" ColorRemovable=\"false\" Visible=\"true\" SwatchCreatorID=\"7937\"/>\n"
                 "<Color Self=\"Color/Registration\" Model=\"Registration\" Space=\"CMYK\" ColorValue=\"100 100 100 100\" ColorOverride=\"Specialregistration\" AlternateSpace=\"NoAlternateColor\" AlternateColorValue=\"\" Name=\"Registration\" ColorEditable=\"false\" ColorRemovable=\"false\" Visible=\"true\" SwatchCreatorID=\"7937\"/>\n");
  BdBuf gr = {0};
  for (int i = 0; i < d->nswatch; i++) {
    const BdSwatch *s = &d->swatch[i];
    if (s->id == BD_SW_PAPER || s->id == BD_SW_BLACK) continue;
    int same = 0;
    for (int k = 0; k < i; k++) same |= !strcmp(d->swatch[k].name, s->name);
    snprintf(t, sizeof t, same || !strcmp(s->name, "Black") || !strcmp(s->name, "Paper") ? "%s (%d)" : "%s", s->name, i);
#define COLOR(self, nm, vis, cm, v) do { \
    bd_buf_fmt(&b, "<Color Self=\"%s\" Model=\"Process\" Space=\"%s\" ColorValue=\"", self, cm ? "CMYK" : "RGB"); \
    for (int k_ = 0; k_ < (cm ? 4 : 3); k_++) { if (k_) bd_buf_str(&b, " "); bd_buf_num(&b, (v)[k_] * (cm ? 100 : 255)); } \
    bd_buf_str(&b, "\" ColorOverride=\"Normal\" AlternateSpace=\"NoAlternateColor\" AlternateColorValue=\"\""); \
    xs(&b, "Name", nm); \
    bd_buf_fmt(&b, " ColorEditable=\"true\" ColorRemovable=\"true\" Visible=\"%s\" SwatchCreatorID=\"7937\"/>\n", vis); \
  } while (0)
    if (s->mode < BD_SW_LINEAR) {
      COLOR(sw_ref(d, s->id), t, "true", s->mode == BD_SW_CMYK, s->c);
      continue;
    }
    bd_buf_fmt(&gr, "<Gradient Self=\"%s\" Type=\"%s\"", sw_ref(d, s->id), s->mode == BD_SW_RADIAL ? "Radial" : "Linear");
    xs(&gr, "Name", t);
    bd_buf_str(&gr, " ColorEditable=\"true\" ColorRemovable=\"true\" Visible=\"true\" SwatchCreatorID=\"7937\">");
    for (int k = 0; k < s->nstop; k++) {
      snprintf(t, sizeof t, "Color/u%xs%d", (unsigned)s->id, k);
      COLOR(t, "$ID/", "false", s->stop[k].cmyk, s->stop[k].c);
      bd_buf_fmt(&gr, "<GradientStop Self=\"u%xGradientStop%d\" StopColor=\"%s\"", (unsigned)s->id, k, t);
      xk(&gr, "Location", s->stop[k].pos * 100);
      bd_buf_str(&gr, k ? " Midpoint=\"50\"/>" : "/>");
    }
    bd_buf_str(&gr, "</Gradient>\n");
#undef COLOR
  }
  if (gr.n) bd_buf_put(&b, gr.s, (size_t)gr.n);
  bd_buf_free(&gr);
  bd_buf_str(&b, "<Swatch Self=\"Swatch/None\" Name=\"None\" ColorEditable=\"false\" ColorRemovable=\"false\" Visible=\"true\" SwatchCreatorID=\"7937\"/>\n<StrokeStyle Self=\"StrokeStyle/$ID/Solid\" Name=\"$ID/Solid\"/>\n<StrokeStyle Self=\"StrokeStyle/$ID/Dashed\" Name=\"$ID/Dashed\"/>\n<StrokeStyle Self=\"StrokeStyle/$ID/Japanese Dots\" Name=\"$ID/Japanese Dots\"/>\n</idPkg:Graphic>\n");
  zip_put(&o->z, "Resources/Graphic.xml", &b, 1);
  /* fonts in use */
  bd_buf_str(&b, IDPKG("Fonts"));
  BdCAttr base, *used = bd_alloc((size_t)(d->nca + d->npstyle + d->ncstyle + 1) * sizeof *used);
  int nu = 0;
  bd_cattr_resolve(d, -1, -1, &base);
  used[nu++] = base;
  for (int i = 0; i < d->nca + d->npstyle + d->ncstyle; i++) {
    const BdCAttr *a = i < d->nca ? &d->ca[i] : i < d->nca + d->npstyle ? &d->pstyle[i - d->nca].ca : &d->cstyle[i - d->nca - d->npstyle].ca;
    int k = 0;
    if (!(a->mask & 1)) continue;
    while (k < nu && strcmp(used[k].family, a->family)) k++;
    if (k == nu) used[nu++] = *a;
  }
  for (int i = 0; i < nu; i++) {
    static const char *const st[] = {"Regular", "Bold", "Italic", "Bold Italic"};
    bd_buf_fmt(&b, "<FontFamily Self=\"font%d\"", i);
    xs(&b, "Name", used[i].family);
    bd_buf_str(&b, ">");
    for (int k = 0; k < 4; k++) {
      bd_buf_fmt(&b, "<Font Self=\"font%dFontn%d\"", i, k);
      xs(&b, "FontFamily", used[i].family);
      snprintf(t, sizeof t, "%s %s", used[i].family, st[k]);
      xs(&b, "Name", t);
      xs(&b, "FontStyleName", st[k]);
      bd_buf_str(&b, "/>");
    }
    bd_buf_str(&b, "</FontFamily>\n");
  }
  free(used);
  bd_buf_str(&b, "</idPkg:Fonts>\n");
  zip_put(&o->z, "Resources/Fonts.xml", &b, 1);
  /* styles */
  BdPAttr rp;
  bd_pattr_resolve(d, -1, &rp);
  base.mask = 0xfff | 1u << 13;
  rp.mask = 0x7fff;
  bd_buf_str(&b, IDPKG("Styles"));
  bd_buf_str(&b, "<RootCharacterStyleGroup Self=\"ucg\"><CharacterStyle Self=\"CharacterStyle/$ID/[No character style]\" Imported=\"false\" Name=\"$ID/[No character style]\"/>\n");
  for (int i = 0; i < d->ncstyle; i++) {
    const BdCStyle *s = &d->cstyle[i];
    BdCAttr f = base;
    apply(bd_cattr_fields, &f, &s->ca, s->ca.mask);
    bd_buf_fmt(&b, "<CharacterStyle Self=\"CharacterStyle/u%x\" Imported=\"false\"", (unsigned)s->id);
    xs(&b, "Name", s->name);
    put_ca_attrs(&b, d, &s->ca, s->ca.mask, &f);
    bd_buf_str(&b, "><Properties><BasedOn type=\"string\">$ID/[No character style]</BasedOn>");
    put_ca_props(&b, &s->ca, s->ca.mask, &f);
    bd_buf_str(&b, "</Properties></CharacterStyle>\n");
  }
  bd_buf_str(&b, "</RootCharacterStyleGroup>\n<RootParagraphStyleGroup Self=\"upg\"><ParagraphStyle Self=\"ParagraphStyle/$ID/[No paragraph style]\" Name=\"$ID/[No paragraph style]\" Imported=\"false\" AutoLeading=\"120\" AppliedLanguage=\"$ID/Japanese\" KerningMethod=\"$ID/Metrics\"");
  put_ca_attrs(&b, d, &base, base.mask, &base);
  put_pa_attrs(&b, &rp);
  bd_buf_str(&b, "><Properties>");
  put_ca_props(&b, &base, base.mask, &base);
  bd_buf_str(&b, "</Properties></ParagraphStyle>\n");
  for (int i = 0; i < d->npstyle; i++) {
    const BdPStyle *s = &d->pstyle[i];
    BdCAttr f;
    BdPAttr only = {.style = s->id};
    int pi = bd_pa_intern((BdDoc *)d, &only);
    bd_cattr_resolve(d, -1, pi, &f);
    bd_buf_str(&b, "<ParagraphStyle Self=\"");
    put_style_name(&b, d, s->id, 1);
    bd_buf_str(&b, "\" Imported=\"false\"");
    xs(&b, "Name", i ? s->name : "$ID/NormalParagraphStyle");
    put_ca_attrs(&b, d, &s->ca, s->ca.mask, &f);
    put_pa_attrs(&b, &s->pa);
    bd_buf_str(&b, "><Properties>");
    if (bd_pstyle(d, s->based)) {
      bd_buf_str(&b, "<BasedOn type=\"object\">");
      put_style_name(&b, d, s->based, 1);
      bd_buf_str(&b, "</BasedOn>");
    } else bd_buf_str(&b, "<BasedOn type=\"string\">$ID/[No paragraph style]</BasedOn>");
    put_ca_props(&b, &s->ca, s->ca.mask, &f);
    put_pa_props(&b, d, &s->pa);
    bd_buf_str(&b, "</Properties></ParagraphStyle>\n");
  }
  bd_buf_str(&b, "</RootParagraphStyleGroup>\n<RootCellStyleGroup Self=\"ucsg\"><CellStyle Self=\"CellStyle/$ID/[None]\" AppliedParagraphStyle=\"ParagraphStyle/$ID/[No paragraph style]\" Name=\"$ID/[None]\"/></RootCellStyleGroup>\n"
                 "<RootTableStyleGroup Self=\"utsg\"><TableStyle Self=\"TableStyle/$ID/[No table style]\" Name=\"$ID/[No table style]\"/><TableStyle Self=\"TableStyle/$ID/[Basic Table]\" Name=\"$ID/[Basic Table]\"><Properties><BasedOn type=\"string\">$ID/[No table style]</BasedOn></Properties></TableStyle></RootTableStyleGroup>\n"
                 "<RootObjectStyleGroup Self=\"uosg\"><ObjectStyle Self=\"ObjectStyle/$ID/[None]\" Name=\"$ID/[None]\" AppliedParagraphStyle=\"ParagraphStyle/$ID/[No paragraph style]\" FillColor=\"Swatch/None\" StrokeWeight=\"0\" StrokeColor=\"Swatch/None\" StrokeType=\"StrokeStyle/$ID/Solid\"/></RootObjectStyleGroup>\n</idPkg:Styles>\n");
  zip_put(&o->z, "Resources/Styles.xml", &b, 1);
  /* preferences */
  bd_buf_str(&b, IDPKG("Preferences"));
  bd_buf_str(&b, "<DocumentPreference");
  xk(&b, "PageHeight", d->h);
  xk(&b, "PageWidth", d->w);
  xk(&b, "PagesPerDocument", d->npage);
  xs(&b, "FacingPages", d->facing ? "true" : "false");
  static const char *const bk[] = {"DocumentBleedTopOffset", "DocumentBleedBottomOffset", "DocumentBleedInsideOrLeftOffset", "DocumentBleedOutsideOrRightOffset"};
  for (int i = 0; i < 4; i++) xk(&b, bk[i], d->bleed);
  bd_buf_fmt(&b, " DocumentBleedUniformSize=\"true\" AllowPageShuffle=\"true\" PreserveLayoutWhenShuffling=\"true\" Intent=\"PrintIntent\" PageBinding=\"%s\" ColumnDirection=\"Horizontal\"/>\n", d->rtl ? "RightToLeft" : "LeftToRight");
  put_margin(&b, d);
  bd_buf_str(&b, "\n<GridPreference");
  xk(&b, "BaselineStart", d->grid_start);
  xk(&b, "BaselineDivision", d->grid_step);
  bd_buf_str(&b, " BaselineGridRelativeOption=\"TopOfPageOfBaselineGridRelativeOption\"/>\n</idPkg:Preferences>\n");
  zip_put(&o->z, "Resources/Preferences.xml", &b, 1);
  bd_buf_str(&b, IDPKG("Tags"));
  bd_buf_str(&b, "<XMLTag Self=\"XMLTag/Root\" Name=\"Root\"><Properties><TagColor type=\"enumeration\">LightBlue</TagColor></Properties></XMLTag>\n</idPkg:Tags>\n");
  zip_put(&o->z, "XML/Tags.xml", &b, 1);
  /* parents */
  for (int i = 0; i < d->nparent; i++) {
    const BdParent *p = &d->parent[i];
    const char *dash = strchr(p->name, '-');
    char pre[16] = "";
    if (dash && dash - p->name < 5 && dash > p->name) snprintf(pre, sizeof pre, "%.*s", (int)(dash - p->name), p->name);
    else snprintf(pre, sizeof pre, "%c", 'A' + i % 26);
    bd_buf_str(&b, IDPKG("MasterSpread"));
    bd_buf_fmt(&b, "<MasterSpread Self=\"u%x\" ItemTransform=\"1 0 0 1 0 ", (unsigned)p->id);
    bd_buf_num(&b, i * (d->h + 200));
    bd_buf_str(&b, "\"");
    snprintf(t, sizeof t, "%s-%s", pre, *pre && dash && dash - p->name < 5 ? dash + 1 : p->name);
    xs(&b, "Name", t);
    xs(&b, "NamePrefix", pre);
    xs(&b, "BaseName", strchr(t, '-') + 1);
    bd_buf_fmt(&b, " ShowMasterItems=\"true\" PageCount=\"%d\" OverriddenPageItemProps=\"\">\n", p->npage);
    for (int k = 0; k < p->npage; k++) put_page(&b, d, p->page[k], pre, "n", p->npage == 2 ? k ? 0 : -d->w : 0);
    for (int k = 0; k < p->npage; k++) put_page_items(o, &b, p->page[k], (BdMat) {
      1, 0, 0, 1, p->npage == 2 ? k ? 0 : -d->w : 0, -d->h / 2
    });
    bd_buf_str(&b, "</MasterSpread>\n</idPkg:MasterSpread>\n");
    snprintf(t, sizeof t, "MasterSpreads/MasterSpread_u%x.xml", (unsigned)p->id);
    zip_put(&o->z, t, &b, 1);
    bd_buf_fmt(&map, "<idPkg:MasterSpread src=\"%s\"/>\n", t);
  }
  /* spreads: with facing pages the spine is at x = 0 */
  for (int i = 0, sn = 0; i < d->npage; sn++) {
    int n = 1, before = 0;
    if (d->facing && i + 1 < d->npage && bd_page_side(d, i) != bd_page_side(d, i + 1) && bd_page_side(d, i) == (d->rtl ? 1 : 0)) n = 2;
    for (int k = 0; k < n; k++) before += d->facing && bd_page_side(d, i + k) == (d->rtl ? 1 : 0);
    bd_buf_str(&b, IDPKG("Spread"));
    bd_buf_fmt(&b, "<Spread Self=\"us%x\" FlattenerOverride=\"Default\" AllowPageShuffle=\"true\" ShowMasterItems=\"true\" PageCount=\"%d\" BindingLocation=\"%d\"", (unsigned)d->page[i].id, n, before);
    xm(&b, (BdMat) {
      1, 0, 0, 1, 0, sn * (d->h + 200)
    });
    bd_buf_str(&b, ">\n");
    for (int k = 0; k < n; k++) {
      char m[24] = "n", nm[16];
      const BdParent *p = bd_parent(d, d->page[i + k].parent);
      if (p) snprintf(m, sizeof m, "u%x", (unsigned)p->id);
      snprintf(nm, sizeof nm, "%d", d->first_page + i + k);
      put_page(&b, d, d->page[i + k].id, nm, m, d->facing && !bd_page_side(d, i + k) ? -d->w : 0);
    }
    for (int k = 0; k < n; k++) for (int g = 0; g < d->nguide; g++) if (d->guide[g].page == d->page[i + k].id) {
          bd_buf_fmt(&b, "<Guide Self=\"ug%x\" Orientation=\"%s\"", (unsigned)g, d->guide[g].vertical ? "Vertical" : "Horizontal");
          xk(&b, "Location", d->guide[g].pos);
          bd_buf_fmt(&b, " FitToPage=\"true\" ViewThreshold=\"5\" Locked=\"false\" ItemLayer=\"u%x\" PageIndex=\"%d\"/>\n", (unsigned)d->layer[d->nlayer - 1].id, k);
        }
    for (int k = 0; k < n; k++) put_page_items(o, &b, d->page[i + k].id, (BdMat) {
      1, 0, 0, 1, d->facing && !bd_page_side(d, i + k) ? -d->w : 0, -d->h / 2
    });
    bd_buf_str(&b, "</Spread>\n</idPkg:Spread>\n");
    snprintf(t, sizeof t, "Spreads/Spread_us%x.xml", (unsigned)d->page[i].id);
    zip_put(&o->z, t, &b, 1);
    bd_buf_fmt(&map, "<idPkg:Spread src=\"%s\"/>\n", t);
    i += n;
  }
  bd_buf_fmt(&map, "<Section Self=\"usection\" Length=\"%d\" Name=\"\" ContinueNumbering=\"%s\" IncludeSectionPrefix=\"false\" PageNumberStart=\"%d\" Marker=\"\" PageStart=\"u%x\" SectionPrefix=\"\"><Properties><PageNumberStyle type=\"enumeration\">Arabic</PageNumberStyle></Properties></Section>\n", d->npage, d->first_page == 1 ? "true" : "false", d->first_page, (unsigned)d->page[0].id);
  bd_buf_str(&b, IDPKG("BackingStory"));
  bd_buf_str(&b, "<XmlStory Self=\"ubacking\" AppliedTOCStyle=\"n\" TrackChanges=\"false\" StoryTitle=\"$ID/\" AppliedNamedGrid=\"n\"><ParagraphStyleRange AppliedParagraphStyle=\"ParagraphStyle/$ID/NormalParagraphStyle\"><CharacterStyleRange AppliedCharacterStyle=\"CharacterStyle/$ID/[No character style]\"><XMLElement Self=\"di2\" MarkupTag=\"XMLTag/Root\"/></CharacterStyleRange></ParagraphStyleRange></XmlStory>\n</idPkg:BackingStory>\n");
  zip_put(&o->z, "XML/BackingStory.xml", &b, 1);
  bd_buf_str(&map, "<idPkg:BackingStory src=\"XML/BackingStory.xml\"/>\n");
  for (int i = 0; i < d->nitem; i++) {
    const BdItem *it = &d->item[i];
    int tab = it->content == BD_C_TABLE;
    if (!tab && (it->content != BD_C_TEXT || it->table || it->prev)) continue;
    snprintf(t, sizeof t, tab ? "u%xs" : "u%x", (unsigned)(tab ? it->id : it->story));
    put_story(o, t, tab ? 0 : bd_story(d, it->story)->vertical, tab ? NULL : bd_story(d, it->story), tab ? it : NULL);
    bd_buf_fmt(&map, "<idPkg:Story src=\"Stories/Story_%s.xml\"/>\n", t);
  }
  bd_buf_str(&map, "</Document>\n");
  zip_put(&o->z, "designmap.xml", &map, 1);
  bd_buf_str(&b, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles><rootfile full-path=\"designmap.xml\" media-type=\"text/xml\"/></rootfiles></container>\n");
  zip_put(&o->z, "META-INF/container.xml", &b, 1);
  uint32_t at = (uint32_t)o->z.o.n, dn = (uint32_t)o->z.dir.n;
  bd_buf_put(&o->z.o, o->z.dir.s, dn);
  p32(&o->z.o, 0x06054b50);
  p32(&o->z.o, 0);
  p16(&o->z.o, (uint32_t)o->z.n);
  p16(&o->z.o, (uint32_t)o->z.n);
  p32(&o->z.o, dn);
  p32(&o->z.o, at);
  p16(&o->z.o, 0);
  bd_buf_free(&o->z.dir);
  uint8_t *r = (uint8_t *)o->z.o.s;
  *len = (size_t)o->z.o.n;
  free(o);
  return r;
}

/* ════════ sample documents ════════ */
typedef struct {
  BdDoc *d;
  int serif, sans;
} Sm;
static int sw_hex(BdDoc *d, const char *name, uint32_t c) {
  float v[4] = {(float)(c >> 16 & 255) / 255, (float)(c >> 8 & 255) / 255, (float)(c & 255) / 255, 0};
  return bd_swatch_add(d, name, BD_SW_RGB, v)->id;
}
static int sw_grad(BdDoc *d, const char *name, int mode, int n, const uint32_t *c, const float *pos) {
  BdSwatch *s = bd_swatch_add(d, name, mode, NULL);
  s->nstop = n;
  for (int i = 0; i < n; i++) {
    s->stop[i].pos = pos[i];
    for (int k = 0; k < 3; k++) s->stop[i].c[k] = (float)(c[i] >> (16 - 8 * k) & 255) / 255;
  }
  return s->id;
}
static int style(BdDoc *d, const char *name, int based, const char *family, int bold, int italic, double size, double lead, int color, int align, double first, double after) {
  BdPStyle *s = bd_pstyle_add(d, name, based);
#define SC(f, v) (s->ca.f = v, s->ca.mask |= 1u << cbit(#f))
#define SP(f, v) (s->pa.f = v, s->pa.mask |= 1u << pbit(#f))
  int i = 0;
#define cbit(n) (bd_field_find(bd_cattr_fields, n, &i), i)
#define pbit(n) (bd_field_find(bd_pattr_fields, n, &i), i)
  bd_copy(s->ca.family, sizeof s->ca.family, family);
  s->ca.mask |= 1u << cbit("family");
  SC(bold, bold);
  SC(italic, italic);
  SC(size, (float)size);
  SC(leading, (float)lead);
  SC(color, color);
  SP(align, align);
  SP(first, (float)first);
  SP(after, (float)after);
  return s->id;
}
static int text_frame(BdDoc *d, int page, double x, double y, double w, double h, int story) {
  if (!story) story = bd_story_add(d)->id;
  BdItem *it = bd_item_add(d, page, 0, BD_RECT, x, y, w, h);
  it->content = BD_C_TEXT;
  it->story = story;
  return it->id;
}
static void put(BdDoc *d, int story, int pstyle, const char *text) {
  BdStory *s = bd_story(d, story);
  BdPAttr pa;
  memset(&pa, 0, sizeof pa);
  pa.style = pstyle;
  BdCAttr ca;
  memset(&ca, 0, sizeof ca);
  int p = bd_pa_intern(d, &pa), c = bd_ca_intern(d, &ca), n;
  if (s->n == 1) {
    s->c[0].pa = p;
    s->c[0].ca = c;
    bd_story_insert_utf8(s, 0, text, c, p, &n);
    return;
  }
  BdChar nl = {'\n', c, p};
  bd_story_insert(s, s->n, &nl, 1);
  bd_story_insert_utf8(s, s->n - 1, text, c, p, &n);
}
static int label_frame(BdDoc *d, int page, double x, double y, double w, double h, int st, const char *t) {
  int f = text_frame(d, page, x, y, w, h, 0);
  put(d, bd_item(d, f)->story, st, t);
  return f;
}
static void hill(BdDoc *d, int page, double x, double y, double w, double h, int sw, double phase, double amp) {
  BdItem *it = bd_item_add(d, page, 0, BD_PATH, x, y, w, h);
  int n = 6;
  it->pt = bd_alloc((size_t)(n + 2) * sizeof(BdAnchor));
  it->npt = n + 2;
  it->fill = sw;
  for (int i = 0; i < n; i++) {
    double t = (double)i / (n - 1), px = t * w, py = amp * (1 + sin(phase + t * 5.2)) / 2, dx = w / (n - 1) / 3, dy = amp * cos(phase + t * 5.2) * 2.6 / (n - 1) / 3;
    it->pt[i] = (BdAnchor) { {px, py}, {px - dx, py - dy}, {px + dx, py + dy}
    };
  }
  it->pt[0].in = it->pt[0].p;
  it->pt[n - 1].out = it->pt[n - 1].p;
  BdPt a = {w, h}, b = {0, h};
  it->pt[n] = (BdAnchor) {
    a, a, a
  };
  it->pt[n + 1] = (BdAnchor) {
    b, b, b
  };
}
static void landscape(BdDoc *d, int page, double x, double y, double w, double h, const int *c) {
  BdItem *it = bd_item_add(d, page, 0, BD_RECT, x, y, w, h);
  it->fill = c[0];
  it->fill_angle = 270;
  double r = w * 0.2;
  it = bd_item_add(d, page, 0, BD_ELLIPSE, x + w * 0.62, y + h * 0.36, r, r);
  it->fill = c[1];
  hill(d, page, x, y + h * .58, w, h * .42, c[2], 0.4, h * .1);
  hill(d, page, x, y + h * .68, w, h * .32, c[3], 2.6, h * .1);
  hill(d, page, x, y + h * .82, w, h * .18, c[4], 4.4, h * .08);
}
static BdDoc *sample_magazine(void) {
  BdDocSetup s = {.w = 595.276, .h = 779.528, .m_t = 54, .m_b = 62, .m_in = 51, .m_out = 42, .bleed = 8.504, .gutter = 14, .cols = 3, .pages = 4, .facing = 1};
  BdDoc *d = bd_doc_new(&s);
  bd_copy(d->title, sizeof d->title, "Tide - Issue 01");
  int ink = sw_hex(d, "Deep Sea", 0x12324a), coral = sw_hex(d, "Coral", 0xe8604c), sand = sw_hex(d, "Sand", 0xfaf1e2), grey = sw_hex(d, "Slate", 0x5b6b78);
  static const uint32_t sky[] = {0x17406b, 0x5c86a8, 0xf4a981, 0xfbd9a0};
  static const float sp[] = {0, .42f, .78f, 1};
  static const uint32_t sun[] = {0xfff6da, 0xffe19a};
  static const float up[] = {0, 1};
  static const uint32_t bar[] = {0x12324a, 0xe8604c};
  int c[5] = {sw_grad(d, "Dusk", BD_SW_LINEAR, 4, sky, sp), sw_grad(d, "Sun", BD_SW_RADIAL, 2, sun, up), sw_hex(d, "Ridge 1", 0x3c6480), sw_hex(d, "Ridge 2", 0x234a66), sw_hex(d, "Ridge 3", 0x0f2a40)};
  int gbar = sw_grad(d, "Accent bar", BD_SW_LINEAR, 2, bar, up), base = d->pstyle[0].id;
  int body = style(d, "Body", base, "Source Serif 4", 0, 0, 9.6, 14, BD_SW_BLACK, BD_JUSTIFY, 12, 0), lead = style(d, "Body first", body, "Source Serif 4", 0, 0, 9.6, 14, BD_SW_BLACK, BD_JUSTIFY, 0, 0);
  BdPStyle *ls = bd_pstyle(d, lead);
  int i = 0;
  ls->pa.dropcap = 3;
  ls->pa.mask |= 1u << pbit("dropcap");
  int head = style(d, "Headline", base, "Source Serif 4", 1, 0, 34, 37, ink, BD_LEFT, 0, 0), deck = style(d, "Deck", base, "Source Serif 4", 0, 1, 14.5, 20, grey, BD_LEFT, 0, 0);
  int kick = style(d, "Kicker", base, "Source Sans 3", 1, 0, 8.5, 12, coral, BD_LEFT, 0, 0), folio = style(d, "Folio", base, "Source Sans 3", 1, 0, 7.5, 10, grey, BD_LEFT, 0, 0), cap = style(d, "Caption", base, "Source Sans 3", 0, 0, 7.5, 10, grey, BD_LEFT, 0, 0);
  int quote = style(d, "Pull quote", base, "Source Serif 4", 0, 1, 20, 26, ink, BD_LEFT, 0, 0), title = style(d, "Cover title", base, "Source Serif 4", 1, 0, 64, 62, BD_SW_PAPER, BD_LEFT, 0, 0), cdeck = style(d, "Cover deck", base, "Source Serif 4", 0, 1, 17, 23, BD_SW_PAPER, BD_LEFT, 0, 0);
  int bul = style(d, "List", body, "Source Serif 4", 0, 0, 9.6, 14, BD_SW_BLACK, BD_LEFT, 0, 3);
  bd_pstyle(d, bul)->pa.list = 1;
  bd_pstyle(d, bul)->pa.mask |= 1u << pbit("list");
  BdPStyle *ks = bd_pstyle(d, kick);
  ks->ca.tracking = 140;
  ks->ca.mask |= 1u << cbit("tracking");
  ks = bd_pstyle(d, folio);
  ks->ca.tracking = 90;
  ks->ca.mask |= 1u << cbit("tracking");
  BdParent A = d->parent[0];
  char t[64], pn[5];
  pn[bd_utf8_encode(BD_CH_PAGENUM, pn)] = 0;
  snprintf(t, sizeof t, "%s  ·  TIDE", pn);
  label_frame(d, A.page[0], 42, 735, 200, 14, folio, t);
  snprintf(t, sizeof t, "ISSUE 01  ·  %s", pn);
  int fr = label_frame(d, A.page[1], 353, 735, 200, 14, folio, t);
  {
    BdStory *st = bd_story(d, bd_item(d, fr)->story);
    BdPAttr pa = d->pa[st->c[0].pa];
    pa.align = BD_RIGHT;
    pa.mask |= 1;
    int p = bd_pa_intern(d, &pa);
    for (int k = 0; k < st->n; k++) st->c[k].pa = p;
  }
  int p1 = d->page[0].id, p2 = d->page[1].id, p3 = d->page[2].id, p4 = d->page[3].id;
  d->page[0].parent = 0;
  double b = d->bleed;
  landscape(d, p1, 0, -b, d->w + b, d->h + 2 * b, c);
  label_frame(d, p1, 51, 50, 300, 16, kick, "TIDE  ·  ISSUE 01");
  {
    BdItem *it = &d->item[d->nitem - 1];
    BdStory *st = bd_story(d, it->story);
    BdCAttr ca = {0};
    ca.color = BD_SW_PAPER;
    ca.mask = 1u << cbit("color");
    int k = bd_ca_intern(d, &ca);
    for (int q = 0; q < st->n; q++) st->c[q].ca = k;
  }
  label_frame(d, p1, 49, 74, 470, 200, title, "Where the page meets the sea");
  label_frame(d, p1, 51, 226, 300, 60, cdeck, "Four pages about margins, rhythm and the quiet work of setting type.");
  label_frame(d, p2, 42, 54, 300, 14, kick, "FEATURE  ·  CRAFT");
  BdItem *rl = bd_item_add(d, p2, 0, BD_LINE, 42, 71, 90, 0);
  rl->stroke = coral;
  rl->stroke_w = 1.5f;
  label_frame(d, p2, 42, 80, 500, 46, head, "The margin is a shoreline");
  label_frame(d, p2, 42, 128, 400, 46, deck, "Text arrives in waves. The white space around it decides how far each wave may run.");
  landscape(d, p2, 42, 190, 502, 250, c);
  label_frame(d, p2, 42, 446, 400, 12, cap, "Evening over three ridges. Every shape is a vector path with a named swatch.");
  int f1 = text_frame(d, p2, 42, 474, 502, 243, 0), st = bd_item(d, f1)->story;
  bd_item(d, f1)->cols = 3;
  bd_item(d, f1)->gutter = 14;
  put(d, st, lead, "Before a single word is placed, a page already has a shape. Its edges are fixed, its proportions are chosen, and the empty rectangle inside the margins waits like a beach at low tide. The first decision in any layout is how much of that beach to leave dry.");
  static const char *const para[] = {
    "Generous margins slow a reader down. They give thumbs a place to rest and eyes a place to turn. Narrow margins hurry everything along, which suits a timetable but rarely an essay. Neither is wrong; each sets a tempo that the rest of the design has to follow.",
    "Columns continue the same argument at a smaller scale. A line of nine or ten words is comfortable because the eye can find the beginning of the next one without searching. When a measure grows too wide, readers lose their footing. When it grows too narrow, the spaces between words open like cracks in dry sand.",
    "Good composition hides those cracks. Instead of filling one line after another, the paragraph composer considers all the possible endings together and chooses the set that leaves the most even texture. A slightly loose line near the top may rescue three poor ones at the bottom, and hyphenation is used only where it genuinely helps.",
    "Styles keep the surface calm. Each heading, caption and paragraph on this spread refers to a named description, so one correction travels through the whole publication. The same is true of colour: change a swatch and every ridge, rule and headline that uses it changes too.",
    "Pictures behave like rocks in the current. Give an object a text wrap and the story divides around it, then closes again on the far side. The quotation on the facing page works in exactly this way; drag it somewhere else and the columns will rearrange themselves while you move it.",
    "Finally there is the thread that joins one frame to the next. This story begins under the picture on the left and flows into the frame on the right without a break. Edit a sentence here and the last line over there moves to make room, just as water finds its own level."
  };
  for (int k = 0; k < 6; k++) put(d, st, body, para[k]);
  for (int k = 0; k < 11; k++) put(d, st, body, para[(k * 5 + 1) % 6]);
  int f2 = text_frame(d, p3, 51, 54, 502, 560, st);
  BdItem *a2 = bd_item(d, f2), *a1 = bd_item(d, f1);
  a2->cols = 3;
  a2->gutter = 14;
  a1->next = f2;
  a2->prev = f1;
  int q = label_frame(d, p3, 224, 250, 329, 112, quote, "“Leave enough shore, and the words will find their own way in.”");
  BdItem *qi = bd_item(d, q);
  qi->fill = sand;
  qi->in_l = qi->in_r = 20;
  qi->valign = BD_V_CENTER;
  qi->wrap = BD_WRAP_BOX;
  qi->wrap_off = 10;
  BdItem *br = bd_item_add(d, p3, 0, BD_RECT, 51, 632, 502, 5);
  br->fill = gbar;
  int l = text_frame(d, p3, 51, 652, 502, 66, 0);
  bd_item(d, l)->cols = 2;
  bd_item(d, l)->gutter = 14;
  int ls2 = bd_item(d, l)->story;
  put(d, ls2, bul, "Set the margins before the type size.");
  put(d, ls2, bul, "Name every style you use twice.");
  put(d, ls2, bul, "Let one element per spread be loud.");
  put(d, ls2, bul, "Print a page and hold it at arm's length.");
  BdItem *bg = bd_item_add(d, p4, 0, BD_RECT, -b, -b, d->w + 2 * b, d->h + 2 * b);
  bg->fill = ink;
  d->page[3].parent = 0;
  label_frame(d, p4, 42, 54, 300, 14, kick, "NEXT ISSUE");
  int h4 = label_frame(d, p4, 42, 78, 480, 90, head, "Colour, ink and paper");
  {
    BdStory *s4 = bd_story(d, bd_item(d, h4)->story);
    BdCAttr ca = {0};
    ca.color = BD_SW_PAPER;
    ca.mask = 1u << cbit("color");
    int k = bd_ca_intern(d, &ca);
    for (int z = 0; z < s4->n; z++) s4->c[z].ca = k;
  }
  int cs[4] = {c[2], coral, c[0], sand};
  static const char *const nm[4] = {"Ridge", "Coral", "Dusk", "Sand"};
  for (int k = 0; k < 4; k++) {
    BdItem *e = bd_item_add(d, p4, 0, BD_ELLIPSE, 42 + k * 128, 210, 104, 104);
    e->fill = cs[k];
    e->shadow = 1;
    e->sh_y = 5;
    e->sh_x = 0;
    e->sh_blur = 12;
    int lf = label_frame(d, p4, 42 + k * 128, 328, 104, 14, kick, nm[k]);
    BdStory *s4 = bd_story(d, bd_item(d, lf)->story);
    BdPAttr pa = d->pa[s4->c[0].pa];
    pa.align = BD_CENTER;
    pa.mask |= 1;
    int p = bd_pa_intern(d, &pa);
    for (int z = 0; z < s4->n; z++) s4->c[z].pa = p;
  }
  return d;
}
static BdDoc *sample_vertical(void) {
  BdDocSetup s = {.w = 419.528, .h = 595.276, .m_t = 57, .m_b = 57, .m_in = 48, .m_out = 40, .bleed = 8.504, .gutter = 20, .cols = 1, .pages = 3, .facing = 1, .rtl = 1};
  BdDoc *d = bd_doc_new(&s);
  bd_copy(d->title, sizeof d->title, "潮だより");
  int ai = sw_hex(d, "藍", 0x1d3d5c), shu = sw_hex(d, "朱", 0xc8452d), kin = sw_hex(d, "生成り", 0xf6efe0), base = d->pstyle[0].id;
  int body = style(d, "本文", base, "Noto Serif JP", 0, 0, 12.5, 23, BD_SW_BLACK, BD_JUSTIFY, 0, 0), head = style(d, "見出し", base, "Noto Serif JP", 1, 0, 24, 36, ai, BD_LEFT, 0, 12), title = style(d, "表題", base, "Noto Serif JP", 1, 0, 54, 70, ai, BD_LEFT, 0, 0), sub = style(d, "副題", base, "Noto Sans JP", 0, 0, 11, 18, shu, BD_LEFT, 0, 0), no = style(d, "ノンブル", base, "Noto Sans JP", 0, 0, 8, 10, ai, BD_CENTER, 0, 0);
  char pn[5];
  pn[bd_utf8_encode(BD_CH_PAGENUM, pn)] = 0;
  label_frame(d, d->parent[0].page[0], 40, 556, 60, 12, no, pn);
  label_frame(d, d->parent[0].page[1], 319.5, 556, 60, 12, no, pn);
  int p1 = d->page[0].id;
  d->page[0].parent = 0;
  double b = d->bleed;
  BdItem *bg = bd_item_add(d, p1, 0, BD_RECT, -b, -b, d->w + b, d->h + 2 * b);
  bg->fill = kin;
  hill(d, p1, -b, 400, d->w + b, 204, ai, 1.2, 60);
  hill(d, p1, -b, 470, d->w + b, 134, shu, 3.4, 40);
  int t = text_frame(d, p1, 250, 70, 90, 300, 0);
  bd_story(d, bd_item(d, t)->story)->vertical = 1;
  put(d, bd_item(d, t)->story, title, "潮だより");
  t = text_frame(d, p1, 205, 120, 30, 250, 0);
  bd_story(d, bd_item(d, t)->story)->vertical = 1;
  put(d, bd_item(d, t)->story, sub, "余白と文字をめぐる小さな冊子");
  int prev = 0, st = bd_story_add(d)->id;
  bd_story(d, st)->vertical = 1;
  static const char *const ps[] = {
    "　机の上に白い紙を一枚置く。まだ何も書かれていないのに、紙にはもう形がある。縦と横の長さがあり、端があり、手で触れれば厚みもある。文字を置く前の紙は、潮が引いたあとの砂浜によく似ている。",
    "　余白を広くとると、読む速さは少しゆるやかになる。「急がなくてもよい」と紙のほうから言ってくれるのだ。反対に、余白を詰めた紙面は人を急がせる。時刻表には向いているが、手紙には向かない。",
    "　縦に組んだ文章は、上から下へ、そして右から左へと流れていく。行と行のあいだの空きが狭すぎると、目は次の行を見失う。広すぎれば、行はばらばらの棒になってしまう。ちょうどよい間隔を探すのは、波打ちぎわを歩く位置を決めることに近い。",
    "　句読点や括弧にも、それぞれの居場所がある。行の頭に「。」や「、」が来ないように、組版はそっと前の行へ送り込む。読む人はその働きに気づかない。気づかれないことが、よい仕事のしるしである。",
    "　色は多くなくてよい。墨と、藍と、すこしの朱。名前をつけた色を決めておけば、あとからひとつを直すだけで、冊子ぜんたいの表情が変わる。",
    "　最後のページまで来たら、いちど紙に刷って、腕をのばして眺めてみる。文字が読めない距離でも、紙面の明るさと重さは見える。そこに静かな波のようなむらがなければ、この冊子はもう岸に着いている。",
    "　道具はいつも控えめなほうがいい。けれど、定規の目盛りが読みやすく、線がすっと引けて、まちがえたらすぐに戻れること。その三つがそろっているだけで、手は紙のことだけを考えられる。",
    "　冊子を閉じると、紙のにおいが少しだけ残る。次の号では、この浜辺に小さな写真を一枚だけ置いてみようと思う。文字たちはきっと、そのまわりに静かな入り江をつくるだろう。"
  };
  put(d, st, head, "余白という浜辺");
  for (int k = 0; k < 8; k++) put(d, st, body, ps[k]);
  for (int p = 1; p < 3; p++) {
    BdRect m;
    bd_page_margins(d, d->page[p].id, &m);
    int f = text_frame(d, d->page[p].id, m.x, m.y, m.w, m.h, st);
    BdItem *it = bd_item(d, f);
    it->cols = 1;
    if (prev) {
      bd_item(d, prev)->next = f;
      it->prev = prev;
    }
    prev = f;
  }
  return d;
}
void bd_sample(BdDoc **out, int which) {
  *out = which ? sample_vertical() : sample_magazine();
  bd_doc_check(*out);
}
