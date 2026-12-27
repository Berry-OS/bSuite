/*
 * bSuite
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * zip.h - ZIP archives of bPre and bWord.  Included once per app, after deflate.h, stb_image.h and buf.h.
 */
static unsigned rd16(const unsigned char *p) {
  return p[0] | (unsigned)p[1] << 8;
}
static uint32_t rd32(const unsigned char *p) {
  return rd16(p) | (uint32_t)rd16(p + 2) << 16;
}
unsigned char *zip_get(const Zip *z, const char *name, size_t *out) {
  size_t e, cd, nl = strlen(name);
  int i, n;
  *out = 0;
  if (z->n < 22) return NULL;
  for (e = z->n - 22; rd32(z->p + e) != 0x06054b50; e--) if (!e || z->n - e > 66000) return NULL;
  n = (int)rd16(z->p + e + 10);
  cd = rd32(z->p + e + 16);
  for (i = 0; i < n && cd + 46 <= z->n && rd32(z->p + cd) == 0x02014b50; i++) {
    const unsigned char *h = z->p + cd;
    size_t fl = rd16(h + 28), cs = rd32(h + 20), us = rd32(h + 24), lo = rd32(h + 42);
    if (cd + 46 + fl > z->n) return NULL;
    if (fl == nl && !memcmp(h + 46, name, nl)) {
      unsigned method = rd16(h + 10);
      size_t off;
      unsigned char *d;
      int len = 0;
      if (lo + 30 > z->n || us > 400u << 20) return NULL;
      off = lo + 30 + rd16(z->p + lo + 26) + rd16(z->p + lo + 28);
      if (off > z->n || cs > z->n - off) return NULL;
      if (method == 0) {
        d = xrealloc(NULL, cs + 1);
        memcpy(d, z->p + off, cs);
        d[cs] = 0;
        *out = cs;
        return d;
      }
      if (method != 8 || cs > 0x7FFFFFFF) return NULL;
      d = xrealloc(NULL, us + 1);                                       /* the declared size is the limit */
      len = stbi_zlib_decode_noheader_buffer((char *)d, (int)us, (const char *)z->p + off, (int)cs);
      if (len < 0) {
        free(d);
        return NULL;
      }
      d[len] = 0;
      *out = (size_t)len;
      return d;
    }
    cd += 46 + fl + rd16(h + 30) + rd16(h + 32);
  }
  return NULL;
}
static void w16(Buf *b, unsigned v) {
  unsigned char t[2] = { (unsigned char)v, (unsigned char)(v >> 8) };
  buf_add(b, t, 2);
}
static void w32(Buf *b, uint32_t v) {
  w16(b, v & 0xFFFF);
  w16(b, v >> 16);
}
void zip_add(ZipW *z, const char *name, const void *p, size_t n, int pack) {
  uint8_t *c = pack && !zip_store && n && n < 0x60000000 ? malloc(DF_BOUND(n)) : NULL;
  size_t cn = c ? df_raw(c, p, n, 1) : 0;
  uint32_t crc = df_crc32(0, p, n), at = (uint32_t)z->out.n;
  const char *d = p;
  size_t dn = n;
  int m = 0, i;
  if (c && cn < n) {
    d = (char *)c;
    dn = cn;
    m = 8;
  }
  for (i = 0; i < 2; i++) {
    Buf *b = i ? &z->cd : &z->out;
    w32(b, i ? 0x02014b50 : 0x04034b50);
    if (i) w16(b, 20);
    w16(b, 20);
    w16(b, 0x800);
    w16(b, (unsigned)m);
    w16(b, 0);
    w16(b, 0x5a21);
    w32(b, crc);
    w32(b, (uint32_t)dn);
    w32(b, (uint32_t)n);
    w16(b, (unsigned)strlen(name));
    w16(b, 0);
    if (i) {
      w16(b, 0);
      w16(b, 0);
      w16(b, 0);
      w32(b, 0);
      w32(b, at);
    }
    buf_str(b, name);
    if (!i) buf_add(b, d, dn);
  }
  z->n++;
  free(c);
}
void zip_end(ZipW *z, Buf *out) {
  uint32_t at = (uint32_t)z->out.n;
  buf_add(&z->out, z->cd.p, z->cd.n);
  w32(&z->out, 0x06054b50);
  w16(&z->out, 0);
  w16(&z->out, 0);
  w16(&z->out, (unsigned)z->n);
  w16(&z->out, (unsigned)z->n);
  w32(&z->out, (uint32_t)z->cd.n);
  w32(&z->out, at);
  w16(&z->out, 0);
  buf_add(out, z->out.p, z->out.n);
  free(z->out.p);
  free(z->cd.p);
}
