/*
 * bEpub
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * book.h - the engine of bEpub (no UI; libc + the stb headers in luna-ui).
 *
 *   book.c  EPUB 2 / 3 packages, XHTML, the part of CSS that matters for reading, vertical and horizontal
 *           Japanese typesetting, pictures of pages
 *   main.c  the luna-ui application
 *
 * Nothing is converted beforehand: opening a book reads its package and contents only.  A part (one XHTML file of the
 * spine) is read and set when it is shown, and only a few of them are kept.  A place in a book is a part and a
 * character of its text, so it survives another font size or window.
 */
#ifndef BEPUB_BOOK_H
#define BEPUB_BOOK_H
#include <stddef.h>
#include <stdint.h>

#define EP_NAME "bEpub"

typedef struct Buf {
  char *p;
  size_t n, cap;
} Buf;
void *xrealloc(void *p, size_t n);
void *xalloc(size_t n);
void buf_add(Buf *b, const void *p, size_t n);
void buf_str(Buf *b, const char *s);
void buf_fmt(Buf *b, const char *f, ...);
int  u8_get(const char **s);
int  u8_put(char *o, uint32_t c);
unsigned char *file_read(const char *path, size_t *n);
unsigned char *file_map(const char *path, size_t *n);
void file_unmap(unsigned char *p, size_t n);
int  file_write(const char *path, const void *p, size_t n);
const char *path_ext(const char *p);
extern unsigned char *(*font_resource)(const char *path, size_t *n);   /* set by the UI: bundled files */
extern unsigned char *(*font_role)(int role, size_t *n);

/* ── the book ──────────────────────────────────────────────────────── */
typedef struct {
  int level, part;           /* part -1: nowhere */
  char *title, *frag;        /* frag: an id in the part, or NULL */
} Toc;
typedef struct {
  char *path;                /* in the archive */
  double at;                 /* how much of the book is before it, 0 to 1 */
  int image;                 /* the part is a picture, not a text */
} Part;
typedef struct Chap Chap;
typedef struct Book {
  char *title, *author, *lang, *id;
  int rtl;                   /* pages go from right to left */
  int fixed;                 /* pictures of pages, such as a comic */
  int ja;                    /* Japanese, Chinese or Korean */
  Part *part;
  int nparts;
  Toc *toc;
  int ntoc;
  struct Pack *pack;         /* the archive, style sheets and parts in memory */
} Book;
Book *book_open(const unsigned char *data, size_t n, char *err, size_t cap);   /* data stays with the caller, until book_free */
void book_free(Book *b);

/* ── reading ───────────────────────────────────────────────────────── */
enum { WM_BOOK, WM_VERTICAL, WM_HORIZONTAL };
enum { FONT_MINCHO, FONT_GOTHIC, FONT_BOOK };            /* FONT_BOOK: what the style sheets name, with the fonts of the book */
typedef struct {
  int w, h;                  /* a page, in pixels */
  int mx, my;                /* its margins */
  float size, pitch;         /* the letters, in pixels; the distance of lines, in letters */
  float dot;                 /* pixels for one CSS pixel */
  int wm, font, ruby;        /* ruby: the readings are shown */
} View;
struct Chap {
  int part, vert, npages, nchars;
  struct Text *t;
};
Chap *book_part(Book *b, int part, const View *v);      /* read and set; good until some other parts were asked for */
int  part_page(const Chap *c, int ch);                  /* the page with a character */
int  page_start(const Chap *c, int page);               /* the first character of a page */
int  part_anchor(const Chap *c, const char *id);        /* the character where an id is, or -1 */
int  part_text(const Chap *c, int from, int n, char *out, size_t cap);   /* UTF-8 on one line; the characters written */
const char *part_link(const Chap *c, int page, float x, float y);        /* the address at a point of a page, or NULL; "media:PATH" is a sound or a film */
int  book_link(Book *b, int part, const char *href, char *frag, size_t cap);   /* the part it leads to, or -1 */

typedef struct {
  uint32_t paper, ink, link, mark;                      /* 0xRRGGBB; mark: behind what was searched for */
  float dim;                                            /* pictures at night: 1 = as they are */
} Ink;
typedef struct {
  int a, b;                                             /* the characters [a, b) */
  uint32_t colour;
} Mark;
/* Draws a page at x0 of an RGBA picture, top row first, whose background is there already. */
void page_draw(Book *bk, const Chap *c, int page, const Ink *k, uint8_t *px, int pw, int ph, int x0, const Mark *mark, int nmark);
int  part_at(const Chap *c, int page, float x, float y, float *off);   /* the place between two characters that is next to a point, or -1; off: how far away */
void part_word(const Chap *c, int at, int *a, int *b);  /* the word around a character */
void part_copy(const Chap *c, int from, int to, Buf *out);   /* the text as it is copied: paragraphs, rows of tables */
unsigned char *book_file(const Book *b, const char *path, size_t *n);   /* a file of the archive (free) */

/* The next place at or after character `from` of a part that has the text, or -1.  Case, width and the kind of kana
 * make no difference. *n: the characters it takes. */
int  part_find(Book *b, int part, const char *what, int from, int *n, char *around, size_t cap);
void book_text(Book *b, int part, Buf *out);            /* the text of a part, a line for each paragraph */
#endif
