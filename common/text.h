/*
 * bSuite
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * text.h - UTF-8 and whole files.  Included once per app, after buf.h.
 */
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#elif !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

/* what tr.h asks for, until an app sets another one */
static const char *as_written(const char *s) {
  return s;
}
const char *(*text_tr)(const char *) = as_written;

/* ── UTF-8 ─────────────────────────────────────────────────────────── */
int u8_get(const char **s) {                                 /* the next code point, 0 at the end */
  const unsigned char *p = (const unsigned char *)*s;
  int c = *p, n = c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : 0, i;
  if (!c) return 0;
  if (!n) {
    ++*s;
    return c < 0x80 ? c : 0xFFFD;
  }
  for (c &= 0x3F >> n, i = 1; i <= n; i++) {
    if ((p[i] & 0xC0) != 0x80) {
      *s += i;
      return 0xFFFD;
    }
    c = c << 6 | (p[i] & 63);
  }
  *s += n + 1;
  return !c || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000) ? 0xFFFD : c;
}
int u8_put(char *o, uint32_t c) {                            /* the number of bytes, 1 to 4 */
  int n = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4, i;
  for (i = n - 1; i; i--, c >>= 6) o[i] = (char)(0x80 | (c & 63));
  o[0] = (char)(n == 1 ? c : (0xF00u >> n & 0xFF) | c);
  return n;
}

/* ── files ─────────────────────────────────────────────────────────── */
static FILE *open_u8(const char *path, const char *mode) {
#ifdef _WIN32
  wchar_t w[1200], m[8];
  if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1200) || !MultiByteToWideChar(CP_UTF8, 0, mode, -1, m, 8)) return NULL;
  return _wfopen(w, m);
#else
  return fopen(path, mode);
#endif
}
unsigned char *file_read(const char *path, size_t *n) {      /* followed by a 0 */
  FILE *f = open_u8(path, "rb");
  unsigned char *p = NULL;
  long len;
  if (n) *n = 0;
  if (!f) return NULL;
  if (!fseek(f, 0, SEEK_END) && (len = ftell(f)) >= 0 && len < 0x7FFFFFF0 && !fseek(f, 0, SEEK_SET) && (p = malloc((size_t)len + 1))) {
    if (fread(p, 1, (size_t)len, f) == (size_t)len) {
      p[len] = 0;
      if (n) *n = (size_t)len;
    } else {
      free(p);
      p = NULL;
    }
  }
  fclose(f);
  return p;
}
/* A file that is only read and kept, such as a font: mapped where that is possible, so only the pages in use take
 * memory, and those are the system's cache, shared and given back under pressure.  No 0 follows it.  Give it back
 * with file_unmap. */
unsigned char *file_map(const char *path, size_t *n) {
#if defined(_WIN32) || defined(__EMSCRIPTEN__) || defined(__ANDROID__)
  return file_read(path, n);
#else
  struct stat st;
  void *p = MAP_FAILED;
  int h = open(path, O_RDONLY | O_CLOEXEC);
  if (n) *n = 0;
  if (h < 0) return NULL;
  if (!fstat(h, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && (unsigned long long)st.st_size < 0x7FFFFFF0ull)
    p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, h, 0);
  close(h);
  if (p == MAP_FAILED) return NULL;
  if (n) *n = (size_t)st.st_size;
  return p;
#endif
}
void file_unmap(unsigned char *p, size_t n) {
#if defined(_WIN32) || defined(__EMSCRIPTEN__) || defined(__ANDROID__)
  (void)n;
  free(p);
#else
  if (p && n) munmap(p, n);
#endif
}
static int file_put(const char *path, const void *p, size_t n) {
  FILE *f = open_u8(path, "wb");
  int ok;
  if (!f) return -1;
  ok = fwrite(p, 1, n, f) == n;
  return !fclose(f) && ok;
}
/* Beside the old file first: a full disk must not cost what was there. */
int file_write(const char *path, const void *p, size_t n) {
  char t[1200];
  int ok;
#ifndef _WIN32
  char *real = realpath(path, NULL);                         /* a link stays one */
  struct stat st;
  int old = real && !stat(real, &st);
  if (real && strlen(real) < 1100) path = real;
  if (old && !S_ISREG(st.st_mode)) {                         /* a pipe or a device */
    ok = file_put(path, p, n) > 0;
    free(real);
    return ok;
  }
#endif
  if (snprintf(t, sizeof t, "%s.part", path) >= (int)sizeof t || (ok = file_put(t, p, n)) < 0) ok = file_put(path, p, n) > 0;   /* no room for a neighbour */
  else {
#ifdef _WIN32
    wchar_t a[1200], b[1200];
    MultiByteToWideChar(CP_UTF8, 0, t, -1, a, 1200);
    MultiByteToWideChar(CP_UTF8, 0, path, -1, b, 1200);
    if (ok) ok = MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) DeleteFileW(a);
#else
    if (ok && old) (void)!chmod(t, st.st_mode & 07777);
    if (ok) ok = !rename(t, path);
    if (!ok) remove(t);
#endif
  }
#ifndef _WIN32
  free(real);
#endif
  return ok;
}
const char *path_ext(const char *p) {                        /* without the dot; "" when there is none */
  const char *e = "";
  for (; *p; p++) if (*p == '.') e = p + 1;
    else if (*p == '/' || *p == '\\') e = "";
  return e;
}
