/*
 * bEpub
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * test.c - tests of book.c with books made in memory: `make test`
 */
#include "book.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_bad, g_n;
#define OK(c) (g_n++, (c) ? (void)0 : (g_bad++, (void)printf("%s:%d: %s\n", __FILE__, __LINE__, #c)))

/* ── an archive of stored files ────────────────────────────────────── */
typedef struct {
  Buf z, dir;
  int n;
} Arc;
static void w16(Buf *b, unsigned v) {
  char t[2] = { (char)v, (char)(v >> 8) };
  buf_add(b, t, 2);
}
static void w32(Buf *b, unsigned v) {
  w16(b, v & 65535);
  w16(b, v >> 16);
}
static unsigned crc(const char *p, size_t n) {
  unsigned c = ~0u;
  while (n--) {
    c ^= (unsigned char) * p++;
    for (int i = 0; i < 8; i++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1)));
  }
  return ~c;
}
static void add_n(Arc *a, const char *name, const void *text, size_t size) {
  unsigned at = (unsigned)a->z.n, n = (unsigned)size, l = (unsigned)strlen(name), c = crc(text, n);
  w32(&a->z, 0x04034b50);
  for (int i = 0; i < 2; i++) {                        /* the same fields in the directory */
    Buf *b = i ? &a->dir : &a->z;
    if (i) w32(b, 0x02014b50), w16(b, 20);
    w16(b, 20);
    w16(b, 0);
    w16(b, 0);
    w32(b, 0);
    w32(b, c);
    w32(b, n);
    w32(b, n);
    w16(b, l);
    w16(b, 0);
    if (i) w16(b, 0), w16(b, 0), w16(b, 0), w32(b, 0), w32(b, at);
    buf_add(b, name, l);
  }
  buf_add(&a->z, text, n);
  a->n++;
}
static void add(Arc *a, const char *name, const char *text) {
  add_n(a, name, text, strlen(text));
}
static void end(Arc *a) {
  unsigned at = (unsigned)a->z.n;
  buf_add(&a->z, a->dir.p, a->dir.n);
  w32(&a->z, 0x06054b50);
  w32(&a->z, 0);
  w16(&a->z, (unsigned)a->n);
  w16(&a->z, (unsigned)a->n);
  w32(&a->z, (unsigned)a->dir.n);
  w32(&a->z, at);
  w16(&a->z, 0);
  free(a->dir.p);
}
#define CONTAINER "<container><rootfiles><rootfile full-path=\"O/c.opf\"/></rootfiles></container>"
#define PAGE(head, body) "<?xml version=\"1.0\"?><html class=\"v\"><head><title>t</title>" head "</head><body>" body "</body></html>"
static Arc sample(int drm) {
  Arc a = {{0}, {0}, 0};
  Buf l = {0};
  add(&a, "mimetype", "application/epub+zip");
  add(&a, "META-INF/container.xml", CONTAINER);
  if (drm) add(&a, "META-INF/encryption.xml", "<encryption><EncryptedData><EncryptionMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#aes128-cbc\"/></EncryptedData></encryption>");
  add(&a, "O/c.opf", "<package unique-identifier=\"u\"><metadata><dc:title>本の題 &amp; T</dc:title><dc:creator>著者</dc:creator><dc:language>ja</dc:language><dc:identifier id=\"u\">urn:1</dc:identifier></metadata><manifest>"
      "<item id=\"n\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/><item id=\"a\" href=\"t/ch%201.xhtml\" media-type=\"application/xhtml+xml\"/><item id=\"b\" href=\"t/2.xhtml\" media-type=\"application/xhtml+xml\"/><item id=\"c\" href=\"t/3.xhtml\" media-type=\"application/xhtml+xml\"/><item id=\"s\" href=\"flow0001.css\" media-type=\"text/css\"/></manifest>"
      "<spine page-progression-direction=\"rtl\"><itemref idref=\"a\"/><itemref idref=\"b\"/><itemref idref=\"c\"/></spine></package>");
  add(&a, "O/nav.xhtml", "<html><body><nav epub:type=\"landmarks\"><ol><li><a href=\"t/2.xhtml\">no</a></li></ol></nav><nav epub:type=\"toc\"><ol><li><a href=\"t/ch%201.xhtml\">第一章</a><ol><li><a href=\"t/ch%201.xhtml#s2\">一の二</a></li></ol></li><li><a href=\"t/2.xhtml\">第二章</a></li></ol></nav></body></html>");
  add(&a, "O/s.css", "@import url(kindle:flow:0001?mime=text/css);\n.gone { display: none } .t { text-combine-upright: all }");
  add(&a, "O/flow0001.css", "/* c */ html.v { writing-mode: vertical-rl; -webkit-writing-mode: vertical-rl }");
  buf_str(&l, PAGE("<link rel=\"stylesheet\" href=\"../s.css\"/>", "<h1>第一章</h1><p>吾輩は<ruby>猫<rt>ねこ</rt></ruby>である。「<span class=\"t\">12</span>」<span class=\"gone\">見えない</span></p>"));
  l.n -= strlen("</body></html>");
  l.p[l.n] = 0;
  for (int i = 0; i < 300; i++) buf_str(&l, "<p>　名前はまだ無い。どこで生れたか、とんと見当がつかぬ。</p>");
  buf_str(&l, "<p id=\"s2\">ここが<a href=\"2.xhtml#x\">次の章</a>への道。ＡＢＣ</p></body></html>");
  add(&a, "O/t/ch 1.xhtml", l.p);
  free(l.p);
  add(&a, "O/t/2.xhtml", PAGE("<style>html { writing-mode: horizontal-tb }</style>", "<p>Second part, with some English words to break into lines.</p><p id=\"x\">目的地 &#x732B; &hellip;</p>"));
  add(&a, "O/t/3.xhtml", PAGE("<link rel=\"stylesheet\" href=\"../s.css\"/>", "<p>\x01\x02 a\x03</p><p style=\"font-size: 900em\">big</p><p>unclosed <b>bold <i>both</p><table><tr><td>cell</td></tr></table><img src=\"none.png\"/>"));
  end(&a);
  return a;
}
static const View V = { 480, 640, 36, 36, 20, 1.7f, 1, WM_BOOK, FONT_MINCHO, 1 };

static void reading(void) {
  Arc a = sample(0);
  char e[200] = "", f[200], t[300];
  Book *b = book_open((unsigned char *)a.z.p, a.z.n, e, sizeof e);
  int n;
  OK(b != NULL);
  if (!b) return;
  OK(!strcmp(b->title, "本の題 & T") && !strcmp(b->author, "著者") && b->rtl && b->ja && !b->fixed);
  OK(b->nparts == 3 && b->part[0].at == 0 && b->part[1].at > .8);
  OK(b->ntoc == 3 && b->toc[1].level == 1 && b->toc[1].part == 0 && b->toc[1].frag && !strcmp(b->toc[1].frag, "s2") && b->toc[2].part == 1);
  Chap *c = book_part(b, 0, &V);
  OK(c->vert == 1 && c->npages > 5);
  int at = part_anchor(c, "s2"), pages = c->npages, last = 0;
  OK(at > 0 && part_page(c, at) == c->npages - 1 && part_anchor(c, "none") == -1);
  for (int i = 0; i < c->npages; i++) {                /* pages and characters agree */
    int s = page_start(c, i);
    OK(part_page(c, s) == i && s >= last);
    last = s;
  }
  part_text(c, at, 5, t, sizeof t);
  OK(!strcmp(t, "ここが次の"));
  int found = 0;                                       /* the link is where its letters are */
  for (int y = 0; y < V.h && !found; y += 4) for (int x = 0; x < V.w && !found; x += 4) {
      const char *l = part_link(c, c->npages - 1, (float)x, (float)y);
      if (l) found = !strcmp(l, "2.xhtml#x");
    }
  OK(found);
  OK(book_link(b, 0, "2.xhtml#x", f, sizeof f) == 1 && !strcmp(f, "x"));
  OK(book_link(b, 0, "http://example.org/", f, sizeof f) == -1 && book_link(b, 0, "none.xhtml", f, sizeof f) == -1);
  /* other letters and shapes: the place stays */
  View v = V;
  v.size = 40;
  c = book_part(b, 0, &v);
  OK(c->npages > pages * 2 && part_anchor(c, "s2") == at);
  v.wm = WM_HORIZONTAL;
  c = book_part(b, 0, &v);
  OK(!c->vert && part_anchor(c, "s2") == at);
  c = book_part(b, 1, &V);
  OK(!c->vert && part_anchor(c, "x") > 0);
  v = V;
  v.wm = WM_VERTICAL;
  OK(book_part(b, 1, &v)->vert);
  /* searching */
  OK(part_find(b, 0, "吾輩は猫である", 0, &n, t, sizeof t) >= 0 && n == 7);
  OK(part_find(b, 0, "abc", 0, &n, t, sizeof t) > at && n == 3);
  OK(part_find(b, 0, "見えない", 0, &n, t, sizeof t) == -1);
  Buf o = {0};
  for (int i = 0; i < b->nparts; i++) book_text(b, i, &o);
  OK(strstr(o.p, "目的地 猫 …") && strstr(o.p, "unclosed bold both") && strstr(o.p, "cell"));
  free(o.p);
  /* drawing: something is there, and it stays inside of what it was given */
  size_t sz = (size_t)V.w * (size_t)V.h * 4;
  uint8_t *px = xalloc(sz);
  Ink k = { 0xFFFFFF, 0, 0x0000FF, 0xFFFF00, 1 };
  memset(px, 255, sz);
  c = book_part(b, 0, &V);
  Mark mark = { 0, 3, 0xFFFF00 };
  page_draw(b, c, 0, &k, px, V.w, V.h, 0, &mark, 1);
  long dark = 0, yellow = 0;
  for (size_t i = 0; i < sz; i += 4) dark += px[i] < 90, yellow += px[i] > 200 && px[i + 2] < 90;
  OK(yellow > 100);
#ifndef NO_FONTS
  OK(dark > 300);
#endif
  page_draw(b, c, 0, &k, px, V.w, V.h, V.w - 100, NULL, 0);     /* half outside */
  page_draw(b, c, 0, &k, px, V.w, V.h, -200, NULL, 0);
  page_draw(b, c, 9999, &k, px, V.w, V.h, 0, NULL, 0);
  free(px);
  for (int w = 1; w < 200; w += 37) {                  /* pages too small for a letter */
    v = V;
    v.w = w;
    v.h = 200 - w;
    v.wm = w & 2 ? WM_VERTICAL : WM_HORIZONTAL;
    OK(book_part(b, 0, &v)->npages > 0);
  }
  book_free(b);
  free(a.z.p);
}
static void broken(void) {
  char e[200] = "";
  Arc d = sample(1);
  OK(!book_open((unsigned char *)d.z.p, d.z.n, e, sizeof e) && strstr(e, "DRM"));
  free(d.z.p);
  OK(!book_open((const unsigned char *)"", 0, e, sizeof e));
  OK(!book_open((const unsigned char *)"PK\3\4 nothing", 12, e, sizeof e) && *e);
  Arc a = sample(0);
  unsigned r = 12345;
  for (int i = 0; i < 400; i++) {                      /* damaged: any answer but a crash */
    size_t n = a.z.n;
    unsigned char *p = xalloc(n);
    memcpy(p, a.z.p, n);
    for (int k = 0; k < 1 + i % 12; k++) {
      r = r * 1103515245 + 12345;
      size_t at = i & 1 ? n - 1 - (r >> 8) % 900 : (r >> 4) % n;
      p[at] = (unsigned char)(r >> 16);
    }
    if (i % 5 == 0) n = (r >> 5) % n;
    unsigned char *q = xalloc(n + 1);                  /* its end is the end of the memory */
    memcpy(q, p, n);
    Book *b = book_open(q, n, e, sizeof e);
    if (b) {
      for (int k = 0; k < b->nparts && k < 4; k++) {
        Chap *c = book_part(b, k, &V);
        part_page(c, c->nchars);
      }
      book_free(b);
    }
    free(q);
    free(p);
  }
  free(a.z.p);
}
/* ── tables, formulas, pictures, sounds and fonts ──────────────────── */
static Arc rich(const unsigned char *font, size_t n, int how) {   /* how: 1 scrambled, 2 WOFF */
  Arc a = {{0}, {0}, 0};
  Buf l = {0};
  add(&a, "mimetype", "application/epub+zip");
  add(&a, "META-INF/container.xml", CONTAINER);
  if (how == 1) add(&a, "META-INF/encryption.xml", "<encryption><enc:EncryptedData><enc:EncryptionMethod Algorithm=\"http://www.idpf.org/2008/embedding\"/><enc:CipherData><enc:CipherReference URI=\"O/f.ttf\"/></enc:CipherData></enc:EncryptedData></encryption>");
  add(&a, "O/c.opf", "<package unique-identifier=\"u\"><metadata><dc:title>t</dc:title><dc:identifier>other</dc:identifier><dc:identifier id=\"u\"> urn:abc </dc:identifier><dc:language>en</dc:language></metadata><manifest>"
      "<item id=\"a\" href=\"1.xhtml\" media-type=\"application/xhtml+xml\"/></manifest><spine><itemref idref=\"a\"/></spine></package>");
  add(&a, "O/s.css", "@font-face { font-family: 'My Font'; src: url(\"f.woff2\") format('woff2'), url(f.ttf) } .m { font-family: \"My Font\", serif } td { border: 1px solid }");
  add(&a, "O/p.svg", "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"60\" height=\"40\"><rect width=\"60\" height=\"40\" fill=\"#ff0000\"/></svg>");
  add(&a, "O/s.mp3", "ID3");
  buf_str(&l, "<html><head><link rel=\"stylesheet\" href=\"s.css\"/></head><body><table id=\"t\"><tr><th>Name</th><th colspan=\"2\">Two columns</th></tr><tr><td rowspan=\"2\">Tall</td><td>b1</td><td>c1 with some more words that take several lines in a narrow column</td></tr><tr><td>b2</td><td>c2<table><tr><td>in</td><td>ner</td></tr></table></td></tr></table>"
      "<p id=\"f\">So <math><mfrac><mrow><mo>-</mo><mi>b</mi></mrow><mrow><mn>2</mn><mi>a</mi></mrow></mfrac><msqrt><msup><mi>x</mi><mn>2</mn></msup></msqrt></math> it is.</p><math display=\"block\" alttext=\"E=mc^2\"><mrow><mo>(</mo><mtable><mtr><mtd><mn>1</mn></mtd><mtd><mn>0</mn></mtd></mtr><mtr><mtd><munderover><mo>&#x2211;</mo><mi>i</mi><mi>n</mi></munderover></mtd></mtr></mtable><mo>)</mo></mrow></math>"
      "<p class=\"m\" id=\"w\">Words in the font</p><p><img src=\"p.svg\"/></p><audio controls=\"\"><source src=\"s.mp3\"/>no</audio><video src=\"http://example.org/a.mp4\"></video><table><tr><td>");
  for (int i = 0; i < 400; i++) buf_str(&l, "longer than a page ");
  buf_str(&l, "</td><td>x</td></tr></table>");
  for (int i = 0; i < 60; i++) buf_str(&l, i ? "<tr><td>r</td><td>s</td></tr>" : "<table>");
  buf_str(&l, "</table></body></html>");
  add(&a, "O/1.xhtml", l.p);
  free(l.p);
  if (font) {
    Buf w = {0};
    buf_add(&w, font, n);
    if (how == 1) {                                    /* SHA-1 of "urn:abc" */
      static const unsigned char key[20] = { 0x62, 0x01, 0x3e, 0x71, 0xed, 0xdc, 0xfe, 0x1d, 0x9a, 0xc1, 0x4e, 0xb0, 0x98, 0x96, 0xaa, 0x96, 0x76, 0x05, 0x82, 0x05 };
      for (size_t i = 0; i < 1040 && i < n; i++) w.p[i] ^= (char)key[i % 20];
    }
    if (how == 2) {                                    /* tables as they are, which WOFF allows */
      unsigned nt = font[4] * 256u + font[5];
      if (12 + 16 * (size_t)nt > n) nt = (unsigned)((n - 12) / 16);
      size_t shift = 44 + 20 * (size_t)nt;
      unsigned char *o = xalloc(shift + n);
      memcpy(o, "wOFF", 4);
      memcpy(o + 4, font, 4);
      memcpy(o + 12, font + 4, 2);
      for (unsigned k = 0; k < nt; k++) {
        const unsigned char *e = font + 12 + 16 * k;
        unsigned off = ((unsigned)e[8] << 24 | e[9] << 16 | e[10] << 8 | e[11]) + (unsigned)shift;
        memcpy(o + 44 + 20 * k, e, 4);
        for (int j = 0; j < 4; j++) o[44 + 20 * k + 4 + j] = (unsigned char)(off >> (24 - 8 * j));
        memcpy(o + 44 + 20 * k + 8, e + 12, 4);
        memcpy(o + 44 + 20 * k + 12, e + 12, 4);
      }
      memcpy(o + shift, font, n);
      w.n = 0;
      buf_add(&w, o, shift + n);
      free(o);
    }
    add_n(&a, "O/f.ttf", w.p, w.n);
    free(w.p);
  }
  end(&a);
  return a;
}
static uint8_t *painted(Book *b, const View *v, int page) {
  Ink k = { 0xFFFFFF, 0, 0x0000FF, 0xFFFF00, 1 };
  uint8_t *px = xalloc((size_t)v->w * (size_t)v->h * 4);
  memset(px, 255, (size_t)v->w * (size_t)v->h * 4);
  page_draw(b, book_part(b, 0, v), page, &k, px, v->w, v->h, 0, NULL, 0);
  return px;
}
static void riches(int only, int part) {                  /* only: 0 the features, 1 damaged fonts, 2 damaged markup; part of 4 */
  char e[200];
  size_t n = 0, m = 0;
  unsigned char *font = file_read("../luna-ui/fonts/Inter-Regular.ttf", &n), *cff = file_read("../luna-ui/fonts/LunaSymbols-Solid.otf", &m);
  uint8_t *want = NULL;
  unsigned r = 99 + (unsigned)part * 1000;
  OK(font && cff);
  if (!font || !cff) return;
  for (int how = only ? 3 : -1; how < 3; how++) {                 /* without the font, then plain, scrambled, in WOFF: the same picture */
    Arc a = rich(how < 0 ? NULL : font, n, how);
    Book *b = book_open((unsigned char *)a.z.p, a.z.n, e, sizeof e);
    View v = V;
    v.font = FONT_BOOK;
    v.h = 1000;
    OK(b != NULL);
    if (!b) return;
    Chap *c = book_part(b, 0, &v);
    int w = part_anchor(c, "w"), p = part_page(c, w);
    uint8_t *px = painted(b, &v, p);
    if (how <= 0) {
      if (want) OK(memcmp(want, px, (size_t)v.w * (size_t)v.h * 4) != 0), free(want);
      want = px;
    } else {
      OK(!memcmp(want, px, (size_t)v.w * (size_t)v.h * 4));
      free(px);
    }
    if (how == 0) {
      long red = 0;
      for (int i = 0; i < v.w * v.h; i++) red += want[i * 4] > 240 && want[i * 4 + 1] < 20;
      OK(red > 1000);
      Buf o = {0};
      part_copy(c, 0, c->nchars, &o);
      OK(!strncmp(o.p, "Name\tTwo columns\nTall\tb1\tc1 with", 32) && strstr(o.p, "E=mc^2") && strstr(o.p, "So -b2ax2 it is."));
      free(o.p);
      /* the point of a letter gives the letter back, and the line of the sound is a link */
      int hits = 0, media = 0;
      for (int y = 0; y < v.h; y += 5) for (int x = 0; x < v.w; x += 5) {
          float off;
          int at = part_at(c, p, (float)x, (float)y, &off);
          OK(at >= page_start(c, p) && at <= c->nchars);
          hits += at >= w && at < w + 17;
          const char *l = part_link(c, p, (float)x, (float)y);
          media += l && !strcmp(l, "media:O/s.mp3");
        }
      OK(hits > 50 && media > 5);
      int wa, wb;
      part_word(c, w + 7, &wa, &wb);                   /* "in" of "Words in the font" */
      OK(wa == w + 6 && wb == w + 8);
      part_word(c, c->nchars + 5, &wa, &wb);
      OK(wa < wb && wb == c->nchars);
      unsigned char *f = book_file(b, "O/s.mp3", &n);
      OK(f && n == 3 && !memcmp(f, "ID3", 3));
      free(f);
      free(file_read("test.c", &n));
      n = 0;
      free(font);
      font = file_read("../luna-ui/fonts/Inter-Regular.ttf", &n);
      for (int i = 0; i < 40; i++) {                   /* every shape of a page, both directions */
        View q = v;
        q.w = 40 + i * 23;
        q.h = 900 - i * 21;
        q.size = (float)(8 + i % 7 * 6);
        q.wm = i & 1 ? WM_VERTICAL : WM_HORIZONTAL;
        c = book_part(b, 0, &q);
        for (int k = 1; k < c->npages; k++) OK(page_start(c, k) >= page_start(c, k - 1));
        free(painted(b, &q, i % c->npages));
      }
    }
    book_free(b);
    free(a.z.p);
  }
  free(want);
  for (int i = part; only == 1 && i < 400; i += 4) {   /* fonts that are damaged */
    const unsigned char *src = i % 3 ? font : cff;
    size_t len = i % 3 ? n : m;
    unsigned char *f = xalloc(len);
    memcpy(f, src, len);
    unsigned nt = f[4] * 256u + f[5];
    for (int k = 0; k < 1 + i % 9; k++) {
      r = r * 1103515245 + 12345;
      size_t at = (r >> 3) % len;
      if (i % 4 == 0) at = (r >> 8) % (12 + 16 * nt);
      if (i % 4 == 1) {                                /* the beginning of a table */
        const unsigned char *t = src + 12 + 16 * ((r >> 9) % nt);
        at = (((size_t)t[8] << 24 | (size_t)t[9] << 16 | (size_t)t[10] << 8 | t[11]) + (r >> 20) % 64) % len;
      }
      f[at] = (unsigned char)(r >> 16);
    }
    Arc a = rich(f, i % 7 == 0 ? len / 2 : len, i % 3 == 2 ? 2 : 0);
    Book *b = book_open((unsigned char *)a.z.p, a.z.n, e, sizeof e);
    if (b) {
      View v = V;
      v.font = FONT_BOOK;
      Chap *c = book_part(b, 0, &v);
      free(painted(b, &v, part_page(c, part_anchor(c, "w"))));
      book_free(b);
    }
    free(a.z.p);
    free(f);
  }
  Arc a = rich(NULL, 0, 0);                            /* damaged markup: tables and formulas that do not close */
  for (int i = part; only == 2 && i < 400; i += 4) {
    unsigned char *q = xalloc(a.z.n);
    memcpy(q, a.z.p, a.z.n);
    for (int k = 0; k < 6; k++) {
      r = r * 1103515245 + 12345;
      q[1500 + (r >> 6) % 2600] = (unsigned char)" <>/\"at9"[(r >> 20) % 8];
    }
    Book *b = book_open(q, a.z.n, e, sizeof e);
    if (b) {
      View v = V;
      v.wm = i & 1 ? WM_VERTICAL : WM_HORIZONTAL;
      Chap *c = book_part(b, 0, &v);
      free(painted(b, &v, i % c->npages));
      book_free(b);
    }
    free(q);
  }
  free(a.z.p);
  free(font);
  free(cff);
}
int main(int argc, char **argv) {                    /* unit GROUP [PART]; without a group all of them */
  const char *g = argc > 1 ? argv[1] : "";
  int all = !*g, part = argc > 2 ? atoi(argv[2]) : 0;
  if (all || !strcmp(g, "read")) reading();
  if (all || !strcmp(g, "broken")) broken();
  if (all || !strcmp(g, "rich")) riches(0, 0);
  for (int i = 0; i < 4; i++) if (all || i == part) {
      if (all || !strcmp(g, "fonts")) riches(1, i);
      if (all || !strcmp(g, "markup")) riches(2, i);
    }
  if (!strcmp(g, "books")) for (int i = 2; i < argc; i++) {   /* whole books, by name */
      size_t n;
      char e[200] = "";
      unsigned char *p = file_map(argv[i], &n);
      Book *b = p ? book_open(p, n, e, sizeof e) : NULL;
      long pages = 0;
      for (int k = 0; b && k < b->nparts; k++) pages += book_part(b, k, &V)->npages;
      printf("%s: %d parts, %ld pages %s\n", argv[i], b ? b->nparts : 0, pages, e);
      if (b) book_free(b);
      if (p) file_unmap(p, n);
    }
  printf("%s %d: %d checks, %d failed\n", all ? "all" : g, part, g_n, g_bad);
  return g_bad != 0;
}
