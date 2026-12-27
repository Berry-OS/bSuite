/*
 * cats_xml.h - a small non-validating XML DOM parser exposing the handful of
 * libxml2 names cats_svg.h uses (xmlNodePtr, xmlGetNoNsProp, ...). No external
 * dependency. DTD internal subsets with <!ENTITY> are rejected (like the
 * original, which stops at the first entity declaration); external subsets are
 * never read. Input is UTF-8 (ISO-8859-1 / US-ASCII declarations are converted).
 */
#ifndef CATS_XML_H
#define CATS_XML_H

#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <strings.h>

typedef unsigned char xmlChar;
#define BAD_CAST (xmlChar *)
typedef enum { XML_ELEMENT_NODE = 1, XML_ATTRIBUTE_NODE = 2, XML_TEXT_NODE = 3, XML_CDATA_SECTION_NODE = 4 } xmlElementType;

typedef struct xmlNs { struct xmlNs *next; const xmlChar *href; const xmlChar *prefix; } xmlNs;
typedef struct xmlAttr { struct xmlAttr *next; xmlChar *name; xmlChar *value; xmlNs *ns; } xmlAttr;
typedef struct xmlNode {
  int type;
  xmlChar *name;
  xmlChar *content;
  struct xmlNode *parent, *children, *last, *next;
  xmlNs *ns, *nsDef;
  xmlAttr *properties;
} xmlNode, *xmlNodePtr;
typedef struct xmlDoc {
  xmlNodePtr root;
  void **mem;
  size_t nmem, cap;
} xmlDoc, *xmlDocPtr;

static inline void xmlFree(void *p) { free(p); }
static inline int xmlStrEqual(const xmlChar *a, const xmlChar *b)
{
  if (a == b) return 1;
  if (!a || !b) return 0;
  return !strcmp((const char *)a, (const char *)b);
}

static inline void *cats_xml__alloc(xmlDocPtr d, size_t n)
{
  void *p = calloc(1, n ? n : 1);
  if (!p) return NULL;
  if (d->nmem == d->cap) {
    size_t c = d->cap ? d->cap * 2 : 256;
    void **m = (void **)realloc(d->mem, c * sizeof(void *));
    if (!m) { free(p); return NULL; }
    d->mem = m;
    d->cap = c;
  }
  d->mem[d->nmem++] = p;
  return p;
}
static inline void xmlFreeDoc(xmlDocPtr d)
{
  if (!d) return;
  for (size_t i = 0; i < d->nmem; i++) free(d->mem[i]);
  free(d->mem);
  free(d);
}
static inline xmlNodePtr xmlDocGetRootElement(xmlDocPtr d) { return d ? d->root : NULL; }

static inline xmlChar *cats_xml__strndup(xmlDocPtr d, const char *s, size_t n)
{
  xmlChar *r = (xmlChar *)cats_xml__alloc(d, n + 1);
  if (r) memcpy(r, s, n);
  return r;
}

static inline xmlChar *xmlGetNoNsProp(xmlNodePtr n, const xmlChar *name)
{
  if (!n) return NULL;
  for (xmlAttr *a = n->properties; a; a = a->next)
    if (!a->ns && xmlStrEqual(a->name, name)) return (xmlChar *)strdup((const char *)a->value);
  return NULL;
}
static inline xmlChar *xmlGetNsProp(xmlNodePtr n, const xmlChar *name, const xmlChar *href)
{
  if (!n) return NULL;
  for (xmlAttr *a = n->properties; a; a = a->next)
    if (a->ns && xmlStrEqual(a->name, name) && xmlStrEqual(a->ns->href, href)) return (xmlChar *)strdup((const char *)a->value);
  return NULL;
}
static inline void cats_xml__text_of(xmlNodePtr n, char **buf, size_t *len, size_t *cap)
{
  for (xmlNodePtr c = n->children; c; c = c->next) {
    if (c->type == XML_TEXT_NODE || c->type == XML_CDATA_SECTION_NODE) {
      size_t l = strlen((const char *)c->content);
      if (*len + l + 1 > *cap) { *cap = (*len + l + 1) * 2; *buf = (char *)realloc(*buf, *cap); }
      memcpy(*buf + *len, c->content, l);
      *len += l;
      (*buf)[*len] = 0;
    } else if (c->type == XML_ELEMENT_NODE) cats_xml__text_of(c, buf, len, cap);
  }
}
static inline xmlChar *xmlNodeGetContent(xmlNodePtr n)
{
  if (!n) return NULL;
  if (n->type == XML_TEXT_NODE || n->type == XML_CDATA_SECTION_NODE) return (xmlChar *)strdup((const char *)n->content);
  char *buf = (char *)calloc(1, 64);
  size_t len = 0, cap = 64;
  cats_xml__text_of(n, &buf, &len, &cap);
  return (xmlChar *)buf;
}

/* ------------------------------------------------------------------ parser */

typedef struct {
  xmlDocPtr doc;
  const char *p, *end;
  int err;
  char *tmp;             /* decode buffer */
  size_t tmp_len, tmp_cap;
} CatsXmlP;

static inline void cats_xml__put(CatsXmlP *x, const char *s, size_t n)
{
  if (x->tmp_len + n + 1 > x->tmp_cap) {
    size_t c = (x->tmp_len + n + 1) * 2;
    char *t = (char *)realloc(x->tmp, c);
    if (!t) { x->err = 1; return; }
    x->tmp = t;
    x->tmp_cap = c;
  }
  memcpy(x->tmp + x->tmp_len, s, n);
  x->tmp_len += n;
  x->tmp[x->tmp_len] = 0;
}
static inline void cats_xml__utf8(CatsXmlP *x, unsigned long c)
{
  char b[4];
  int n;
  if (c < 0x80) { b[0] = (char)c; n = 1; }
  else if (c < 0x800) { b[0] = (char)(0xC0 | c >> 6); b[1] = (char)(0x80 | (c & 63)); n = 2; }
  else if (c < 0x10000) { b[0] = (char)(0xE0 | c >> 12); b[1] = (char)(0x80 | (c >> 6 & 63)); b[2] = (char)(0x80 | (c & 63)); n = 3; }
  else { b[0] = (char)(0xF0 | c >> 18); b[1] = (char)(0x80 | (c >> 12 & 63)); b[2] = (char)(0x80 | (c >> 6 & 63)); b[3] = (char)(0x80 | (c & 63)); n = 4; }
  cats_xml__put(x, b, (size_t)n);
}
/* decodes a reference at p ('&'); returns the pointer after ';' or NULL on error */
static inline const char *cats_xml__ref(CatsXmlP *x, const char *p)
{
  const char *e = p + 1;
  while (e < x->end && *e != ';' && e - p < 12) e++;
  if (e >= x->end || *e != ';') return NULL;
  size_t n = (size_t)(e - p - 1);
  const char *s = p + 1;
  if (n == 2 && !memcmp(s, "lt", 2)) cats_xml__put(x, "<", 1);
  else if (n == 2 && !memcmp(s, "gt", 2)) cats_xml__put(x, ">", 1);
  else if (n == 3 && !memcmp(s, "amp", 3)) cats_xml__put(x, "&", 1);
  else if (n == 4 && !memcmp(s, "quot", 4)) cats_xml__put(x, "\"", 1);
  else if (n == 4 && !memcmp(s, "apos", 4)) cats_xml__put(x, "'", 1);
  else if (n >= 2 && s[0] == '#') {
    unsigned long c = 0;
    if (s[1] == 'x') {
      if (n < 3) return NULL;
      for (size_t i = 2; i < n; i++) {
        int v = s[i] >= '0' && s[i] <= '9' ? s[i] - '0' : s[i] >= 'a' && s[i] <= 'f' ? s[i] - 'a' + 10 : s[i] >= 'A' && s[i] <= 'F' ? s[i] - 'A' + 10 : -1;
        if (v < 0) return NULL;
        c = c * 16 + (unsigned long)v;
      }
    } else {
      for (size_t i = 1; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return NULL;
        c = c * 10 + (unsigned long)(s[i] - '0');
      }
    }
    if (c == 0 || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) return NULL;
    cats_xml__utf8(x, c);
  } else return NULL; /* undefined entity */
  return e + 1;
}
static inline int cats_xml__space(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static inline int cats_xml__namechar(int c)
{
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == ':' || (c & 0x80);
}
static inline xmlNs *cats_xml__lookup_ns(xmlNodePtr n, const char *prefix, size_t plen)
{
  for (; n; n = n->parent)
    for (xmlNs *s = n->nsDef; s; s = s->next) {
      size_t l = s->prefix ? strlen((const char *)s->prefix) : 0;
      if (l == plen && (!plen || !memcmp(s->prefix, prefix, plen))) return s->href && *s->href ? s : NULL;
    }
  return NULL;
}
static inline void cats_xml__append(xmlNodePtr parent, xmlNodePtr n)
{
  n->parent = parent;
  if (parent->last) parent->last->next = n;
  else parent->children = n;
  parent->last = n;
}

static inline void cats_xml__skip_to(CatsXmlP *x, const char *tok)
{
  size_t l = strlen(tok);
  while (x->p + l <= x->end && memcmp(x->p, tok, l)) x->p++;
  if (x->p + l > x->end) { x->err = 1; return; }
  x->p += l;
}
static inline void cats_xml__doctype(CatsXmlP *x)
{
  char quote = 0;
  int brackets = 0;
  while (x->p < x->end) {
    char c = *x->p;
    if (quote) { if (c == quote) quote = 0; }
    else if (c == '\'' || c == '"') quote = c;
    else if (c == '[') brackets++;
    else if (c == ']' && brackets) brackets--;
    else if (c == '<' && brackets && x->end - x->p >= 8 && !memcmp(x->p, "<!ENTITY", 8)) { x->err = 1; return; }
    else if (c == '>' && !brackets) { x->p++; return; }
    x->p++;
  }
  x->err = 1;
}

/* text with references decoded and line ends normalised, up to '<' */
static inline void cats_xml__text(CatsXmlP *x, xmlNodePtr parent, int attr_norm, char quote)
{
  x->tmp_len = 0;
  if (x->tmp) x->tmp[0] = 0;
  const char *p = x->p;
  while (p < x->end) {
    char c = *p;
    if (attr_norm ? c == quote : c == '<') break;
    if (c == '<' && attr_norm) { x->err = 1; return; }
    if (c == '&') {
      p = cats_xml__ref(x, p);
      if (!p) { x->err = 1; return; }
    } else if (c == '\r') {
      cats_xml__put(x, attr_norm ? " " : "\n", 1);
      p++;
      if (p < x->end && *p == '\n') p++;
    } else if (attr_norm && (c == '\n' || c == '\t')) {
      cats_xml__put(x, " ", 1);
      p++;
    } else {
      const char *q = p;
      while (q < x->end && *q != '&' && *q != '\r' && *q != (attr_norm ? quote : '<') && !(attr_norm && (*q == '\n' || *q == '\t' || *q == '<'))) q++;
      cats_xml__put(x, p, (size_t)(q - p));
      p = q;
    }
    if (x->err) return;
  }
  x->p = p;
  if (!parent || attr_norm) return;
  if (!x->tmp_len) return;
  xmlNodePtr n = (xmlNodePtr)cats_xml__alloc(x->doc, sizeof(xmlNode));
  if (!n) { x->err = 1; return; }
  n->type = XML_TEXT_NODE;
  n->name = (xmlChar *)"text";
  n->content = cats_xml__strndup(x->doc, x->tmp, x->tmp_len);
  cats_xml__append(parent, n);
}

static inline xmlDocPtr cats_xml_parse(const char *data, size_t size)
{
  if (!data || !size) return NULL;
  xmlDocPtr doc = (xmlDocPtr)calloc(1, sizeof(xmlDoc));
  if (!doc) return NULL;
  CatsXmlP x = {doc, data, data + size, 0, NULL, 0, 0};
  char *conv = NULL;
  if (size >= 3 && !memcmp(data, "\xef\xbb\xbf", 3)) x.p += 3;
  /* declared single-byte encodings */
  if (x.end - x.p > 20 && !memcmp(x.p, "<?xml", 5)) {
    const char *q = x.p, *e = q;
    while (e < x.end - 1 && !(e[0] == '?' && e[1] == '>')) e++;
    const char *enc = NULL;
    for (const char *s = q; s + 9 < e; s++) if (!memcmp(s, "encoding=", 9)) { enc = s + 10; break; }
    if (enc && (!strncasecmp(enc, "iso-8859-1", 10) || !strncasecmp(enc, "latin1", 6) || !strncasecmp(enc, "windows-1252", 12))) {
      size_t n = (size_t)(x.end - x.p);
      conv = (char *)malloc(n * 2 + 1);
      size_t o = 0;
      for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)x.p[i];
        if (c < 0x80) conv[o++] = (char)c;
        else { conv[o++] = (char)(0xC0 | c >> 6); conv[o++] = (char)(0x80 | (c & 63)); }
      }
      x.p = conv;
      x.end = conv + o;
    }
  }
  xmlNode top;
  memset(&top, 0, sizeof top);
  xmlNodePtr cur = &top;
  int depth = 0;
  while (!x.err && x.p < x.end) {
    if (*x.p != '<') {
      if (cur == &top) { /* only whitespace allowed outside the root */
        while (x.p < x.end && cats_xml__space(*x.p)) x.p++;
        if (x.p < x.end && *x.p != '<') x.err = 1;
        continue;
      }
      cats_xml__text(&x, cur, 0, 0);
      continue;
    }
    if (x.end - x.p >= 4 && !memcmp(x.p, "<!--", 4)) { x.p += 4; cats_xml__skip_to(&x, "-->"); continue; }
    if (x.end - x.p >= 9 && !memcmp(x.p, "<![CDATA[", 9)) {
      if (cur == &top) { x.err = 1; break; }
      x.p += 9;
      const char *s = x.p;
      cats_xml__skip_to(&x, "]]>");
      if (x.err) break;
      xmlNodePtr n = (xmlNodePtr)cats_xml__alloc(doc, sizeof(xmlNode));
      if (!n) { x.err = 1; break; }
      n->type = XML_CDATA_SECTION_NODE;
      n->name = (xmlChar *)"text";
      n->content = cats_xml__strndup(doc, s, (size_t)(x.p - 3 - s));
      cats_xml__append(cur, n);
      continue;
    }
    if (x.end - x.p >= 2 && !memcmp(x.p, "<?", 2)) { x.p += 2; cats_xml__skip_to(&x, "?>"); continue; }
    if (x.end - x.p >= 9 && !memcmp(x.p, "<!DOCTYPE", 9)) {
      if (cur != &top || top.children) { x.err = 1; break; }
      x.p += 9;
      cats_xml__doctype(&x);
      continue;
    }
    if (x.end - x.p >= 2 && x.p[1] == '/') { /* end tag */
      x.p += 2;
      const char *s = x.p;
      while (x.p < x.end && cats_xml__namechar(*x.p)) x.p++;
      size_t nl = (size_t)(x.p - s);
      while (x.p < x.end && cats_xml__space(*x.p)) x.p++;
      if (x.p >= x.end || *x.p != '>' || cur == &top) { x.err = 1; break; }
      x.p++;
      /* compare with the open element's qualified name */
      const char *qn = (const char *)cur->content; /* qualified name saved at open */
      if (!qn || strlen(qn) != nl || memcmp(qn, s, nl)) { x.err = 1; break; }
      cur->content = NULL;
      cur = cur->parent;
      depth--;
      continue;
    }
    /* start tag */
    if (cur == &top && top.children) { x.err = 1; break; } /* second root */
    if (depth >= 256) { x.err = 1; break; }
    x.p++;
    const char *s = x.p;
    while (x.p < x.end && cats_xml__namechar(*x.p)) x.p++;
    size_t nl = (size_t)(x.p - s);
    if (!nl) { x.err = 1; break; }
    xmlNodePtr n = (xmlNodePtr)cats_xml__alloc(doc, sizeof(xmlNode));
    if (!n) { x.err = 1; break; }
    n->type = XML_ELEMENT_NODE;
    n->content = cats_xml__strndup(doc, s, nl); /* qualified name, kept for the end-tag check; cleared on close */
    n->parent = cur;
    /* attributes (collected raw, namespaces resolved after the xmlns ones are known) */
    struct raw { const char *name; size_t nl; xmlChar *val; } *raws = NULL;
    size_t nraw = 0, capraw = 0;
    int selfclose = 0;
    for (;;) {
      while (x.p < x.end && cats_xml__space(*x.p)) x.p++;
      if (x.p >= x.end) { x.err = 1; break; }
      if (*x.p == '>') { x.p++; break; }
      if (*x.p == '/' && x.p + 1 < x.end && x.p[1] == '>') { x.p += 2; selfclose = 1; break; }
      const char *an = x.p;
      while (x.p < x.end && cats_xml__namechar(*x.p)) x.p++;
      size_t anl = (size_t)(x.p - an);
      if (!anl) { x.err = 1; break; }
      while (x.p < x.end && cats_xml__space(*x.p)) x.p++;
      if (x.p >= x.end || *x.p != '=') { x.err = 1; break; }
      x.p++;
      while (x.p < x.end && cats_xml__space(*x.p)) x.p++;
      if (x.p >= x.end || (*x.p != '"' && *x.p != '\'')) { x.err = 1; break; }
      char q = *x.p++;
      cats_xml__text(&x, NULL, 1, q);
      if (x.err || x.p >= x.end) { x.err = 1; break; }
      x.p++;
      xmlChar *val = cats_xml__strndup(doc, x.tmp ? x.tmp : "", x.tmp_len);
      for (size_t i = 0; i < nraw; i++) if (raws[i].nl == anl && !memcmp(raws[i].name, an, anl)) x.err = 1; /* duplicate */
      if (nraw == capraw) {
        capraw = capraw ? capraw * 2 : 8;
        struct raw *r = (struct raw *)realloc(raws, capraw * sizeof *raws);
        if (!r) { x.err = 1; break; }
        raws = r;
      }
      raws[nraw++] = (struct raw){an, anl, val};
    }
    if (x.err) { free(raws); break; }
    /* namespace declarations first */
    for (size_t i = 0; i < nraw; i++) {
      if (raws[i].nl == 5 && !memcmp(raws[i].name, "xmlns", 5)) {
        xmlNs *ns = (xmlNs *)cats_xml__alloc(doc, sizeof *ns);
        ns->href = raws[i].val;
        ns->next = n->nsDef;
        n->nsDef = ns;
      } else if (raws[i].nl > 6 && !memcmp(raws[i].name, "xmlns:", 6)) {
        xmlNs *ns = (xmlNs *)cats_xml__alloc(doc, sizeof *ns);
        ns->prefix = cats_xml__strndup(doc, raws[i].name + 6, raws[i].nl - 6);
        ns->href = raws[i].val;
        ns->next = n->nsDef;
        n->nsDef = ns;
      }
    }
    /* element name */
    {
      const char *colon = memchr(s, ':', nl);
      xmlNs *ns = NULL;
      if (colon && colon > s && (size_t)(colon - s) + 1 < nl) {
        ns = cats_xml__lookup_ns(n, s, (size_t)(colon - s));
        n->name = ns ? cats_xml__strndup(doc, colon + 1, nl - (size_t)(colon - s) - 1) : cats_xml__strndup(doc, s, nl);
      } else {
        ns = cats_xml__lookup_ns(n, "", 0);
        n->name = cats_xml__strndup(doc, s, nl);
      }
      n->ns = ns;
    }
    xmlAttr **tail = &n->properties;
    for (size_t i = 0; i < nraw; i++) {
      const char *an = raws[i].name;
      size_t anl = raws[i].nl;
      if ((anl == 5 && !memcmp(an, "xmlns", 5)) || (anl > 6 && !memcmp(an, "xmlns:", 6))) continue;
      xmlAttr *a = (xmlAttr *)cats_xml__alloc(doc, sizeof *a);
      const char *colon = memchr(an, ':', anl);
      if (colon && colon > an && (size_t)(colon - an) + 1 < anl) {
        size_t pl = (size_t)(colon - an);
        xmlNs *ns = NULL;
        if (pl == 3 && !memcmp(an, "xml", 3)) {
          static xmlNs xmlns_xml = {NULL, (const xmlChar *)"http://www.w3.org/XML/1998/namespace", (const xmlChar *)"xml"};
          ns = &xmlns_xml;
        } else ns = cats_xml__lookup_ns(n, an, pl);
        a->ns = ns;
        a->name = ns ? cats_xml__strndup(doc, colon + 1, anl - pl - 1) : cats_xml__strndup(doc, an, anl);
      } else a->name = cats_xml__strndup(doc, an, anl);
      a->value = raws[i].val;
      *tail = a;
      tail = &a->next;
    }
    free(raws);
    cats_xml__append(cur, n);
    if (cur == &top) doc->root = n;
    if (selfclose) n->content = NULL;
    else { cur = n; depth++; }
  }
  if (!x.err && cur != &top) x.err = 1; /* unclosed element */
  free(x.tmp);
  free(conv);
  if (x.err || !doc->root) { xmlFreeDoc(doc); return NULL; }
  /* qualified names kept in content for end-tag matching are not text */
  doc->root->parent = NULL;
  return doc;
}

#endif /* CATS_XML_H */
