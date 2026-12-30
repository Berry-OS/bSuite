#!/bin/sh
# bPdf
# Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
#
# test.sh PROGRAM  - runs every tool. On macOS the results are also opened with Apple's PDFKit. KEEP=1 keeps the files.
# SPDX-License-Identifier: MPL-2.0
B=$(cd "$(dirname "$1")" && pwd)/$(basename "$1"); K=; D=${TMPDIR:-/tmp}/bpdf-test.$$
export ASAN_OPTIONS=detect_leaks=0
mkdir -p "$D" && cd "$D" || exit 1
if [ "$(uname)" = Darwin ]; then
cat >pdfcheck.m <<'EOF'
/* pdfcheck - an independent look at a PDF through Apple's PDFKit (macOS only, used by tests/run.sh)
 * usage: pdfcheck FILE [password]   prints pages, sizes, encryption, permissions, outline, annotations and text
 *        pdfcheck -png OUT.png PAGE FILE [password]
 * SPDX-License-Identifier: MPL-2.0 */
#import <Cocoa/Cocoa.h>
#import <Quartz/Quartz.h>
static int marks(PDFOutline *o) { int n = 0; for (NSUInteger i = 0; i < o.numberOfChildren; i++) n += 1 + marks([o childAtIndex:i]); return n; }
int main(int argc, char **argv)
{
  @autoreleasepool {
    int a = 1; const char *png = NULL; int pg = 0;
    if (argc > 4 && !strcmp(argv[1], "-png")) { png = argv[2]; pg = atoi(argv[3]) - 1; a = 4; }
    if (argc <= a) return 2;
    PDFDocument *d = [[PDFDocument alloc] initWithURL:[NSURL fileURLWithPath:@(argv[a])]];
    if (!d) { printf("unreadable\n"); return 1; }
    BOOL enc = d.isEncrypted, locked = d.isLocked;
    if (argc > a + 1) printf("unlock=%d\n", [d unlockWithPassword:@(argv[a + 1])]);
    if (png) {
      PDFPage *p = [d pageAtIndex:pg]; NSRect r = [p boundsForBox:kPDFDisplayBoxCropBox];
      if (p.rotation % 180) r.size = NSMakeSize(r.size.height, r.size.width);
      NSImage *im = [p thumbnailOfSize:r.size forBox:kPDFDisplayBoxCropBox];
      NSBitmapImageRep *b = [NSBitmapImageRep imageRepWithData:im.TIFFRepresentation];
      return ![[b representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@(png) atomically:YES];
    }
    NSUInteger an = 0, w = 0;
    for (NSUInteger i = 0; i < d.pageCount; i++) for (PDFAnnotation *x in [d pageAtIndex:i].annotations) { an++; if ([x.type isEqual:@"Widget"]) w++; }
    printf("pages=%lu encrypted=%d locked=%d print=%d copy=%d outline=%d annots=%lu widgets=%lu title=%s\n", (unsigned long)d.pageCount, enc, locked, d.allowsPrinting, d.allowsCopying, d.outlineRoot ? marks(d.outlineRoot) : 0, (unsigned long)an, (unsigned long)w, [[d.documentAttributes[PDFDocumentTitleAttribute] description] UTF8String] ?: "-");
    for (NSUInteger i = 0; i < d.pageCount && i < 6; i++) {
      PDFPage *p = [d pageAtIndex:i]; NSRect r = [p boundsForBox:kPDFDisplayBoxCropBox];
      NSString *t = [[p.string ?: @"" stringByReplacingOccurrencesOfString:@"\n" withString:@"/"] copy];
      printf("p%lu %.0fx%.0f rot=%ld text=%s\n", (unsigned long)i + 1, r.size.width, r.size.height, (long)p.rotation, [t substringToIndex:MIN(t.length, 4000)].UTF8String);
    }
  }
  return 0;
}
EOF
clang -fobjc-arc -w pdfcheck.m -framework Cocoa -framework Quartz -o pdfcheck && K=$D/pdfcheck
fi
n=0; bad=0; done_=""
fail() { bad=$((bad + 1)); echo "FAIL $*"; }
# t TOOL OUT ARGS...
t() { n=$((n + 1)); tool=$1; o=$2; shift 2; done_="$done_ $tool"; "$B" -en "$tool" -o "$o" "$@" >log 2>&1 || { fail "$tool: $(head -c 1500 log)"; return 1; }; grep -q 'runtime error' log && fail "$tool: $(grep 'runtime error' log | head -3)"
  case "$tool,$o" in blank-add,*|encrypt,*) ;; *,*.pdf) cp log keep; "$B" -en blank-remove ink=0.001 -o /dev/null "$o" >ink 2>&1; grep -q 'pages: none' ink || fail "$tool: empty pages in the result: $(head -3 ink)"; mv keep log ;; esac; return 0; }
no() { n=$((n + 1)); tool=$1; shift; "$B" -en "$tool" -o x.pdf "$@" >log 2>&1; r=$?; [ $r = 1 ] || [ $r = 3 ] || fail "$tool should have refused (exit $r): $(head -c 600 log)"; }
# c FILE 'pattern'... looks for each pattern in what PDFKit says
c() { [ -n "$K" ] || return 0; f=$1; shift; "$K" "$f" $PW >chk 2>/dev/null; for p in "$@"; do n=$((n + 1)); grep -qE -- "$p" chk || fail "$tool: $f lacks '$p': $(head -4 chk | cut -c1-200)"; done; }
g() { f=$1; shift; for p in "$@"; do n=$((n + 1)); grep -qE -- "$p" "$f" || fail "$tool: $f lacks '$p'"; done; }

printf '# 見出し Alpha\n\n本文**太字** `code` です。\n\n| 品名 | 数量 |\n|---|---|\n| りんご | 3 |\n| みかん | 12.5 |\n\n- item\n' >a.md
i=1; while [ $i -le 200 ]; do echo "Line number $i"; i=$((i + 1)); done >b.txt
printf 'name,qty\n"Big, red",3\nx,4.5\n' >c.csv
printf '{"a":[1,2,{"b":"\\u3042 x"}],"c":{}}' >d.json
printf '<html><head><title>no</title><style>p{}</style></head><body><h1>Head &amp; one</h1><p>Para <b>bold</b></p><ul><li>li1<li>li2</ul><table><tr><td>c1</td><td>c2</td></tr></table></body></html>' >e.html
printf 'P6\n40 20\n255\n' >i.ppm; head -c 2400 /dev/zero | tr '\0' '\200' >>i.ppm
printf '<svg xmlns="http://www.w3.org/2000/svg" width="80" height="40"><rect width="80" height="40" fill="#fff"/><circle cx="20" cy="20" r="10" fill="red"/></svg>' >s.svg
cat >f.pdf <<'EOF'
%PDF-1.4
1 0 obj << /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [5 0 R 6 0 R 7 0 R] /DR << /Font << /Helv 4 0 R >> >> /DA (/Helv 0 Tf 0 g) >>
 /OCProperties << /OCGs [10 0 R 11 0 R] /D << /Order [10 0 R 11 0 R] /OFF [11 0 R] >> >>
 /OpenAction << /S /JavaScript /JS (app.alert\('hi'\)) >> >> endobj
2 0 obj << /Type /Pages /Kids [3 0 R 13 0 R] /Count 2 /MediaBox [0 0 400 300] >> endobj
3 0 obj << /Type /Page /Parent 2 0 R /Contents 12 0 R /Annots [5 0 R 6 0 R 8 0 R 9 0 R 14 0 R]
 /Resources << /Font << /F1 4 0 R >> /Properties << /A 10 0 R /B 11 0 R >> >> >> endobj
4 0 obj << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> endobj
5 0 obj << /Type /Annot /Subtype /Widget /FT /Tx /T (name) /V (old) /Rect [100 200 300 220] /F 4 /P 3 0 R >> endobj
6 0 obj << /Type /Annot /Subtype /Widget /FT /Btn /T (agree) /AS /Off /Rect [100 170 114 184] /F 4 /P 3 0 R /AP << /N << /Yes 15 0 R /Off 16 0 R >> >> >> endobj
7 0 obj << /FT /Btn /Ff 49152 /T (pick) /Kids [8 0 R 9 0 R] /V /Off >> endobj
8 0 obj << /Type /Annot /Subtype /Widget /Parent 7 0 R /AS /Off /Rect [100 140 114 154] /F 4 /AP << /N << /one 15 0 R /Off 16 0 R >> >> >> endobj
9 0 obj << /Type /Annot /Subtype /Widget /Parent 7 0 R /AS /Off /Rect [130 140 144 154] /F 4 /AP << /N << /two 15 0 R /Off 16 0 R >> >> >> endobj
10 0 obj << /Type /OCG /Name (Base) >> endobj
11 0 obj << /Type /OCG /Name (Extra) >> endobj
12 0 obj << /Length 163 >> stream
q 0 g Q
BT /F1 14 Tf 20 260 Td (Form page) Tj ET
/OC /A BDC BT /F1 12 Tf 20 100 Td (Layer base) Tj ET EMC
/OC /B BDC BT /F1 12 Tf 20 80 Td (Layer extra) Tj ET EMC
endstream endobj
13 0 obj << /Type /Page /Parent 2 0 R /Rotate 90 /Contents 17 0 R /Resources << /Font << /F1 4 0 R >> >> >> endobj
14 0 obj << /Type /Annot /Subtype /Link /Rect [20 255 90 275] /Border [0 0 1] /Dest [13 0 R /Fit] >> endobj
15 0 obj << /Type /XObject /Subtype /Form /BBox [0 0 14 14] /Length 32 >> stream
2 w 2 2 m 12 12 l 2 12 m 12 2 l S
endstream endobj
16 0 obj << /Type /XObject /Subtype /Form /BBox [0 0 14 14] /Length 14 >> stream
0 0 14 14 re S
endstream endobj
17 0 obj << /Length 75 >> stream
1 0 0 rg 20 20 100 50 re f 0 g BT /F1 14 Tf 20 200 Td (Rotated page) Tj ET
endstream endobj
trailer << /Root 1 0 R /Size 18 >>
%%EOF
EOF

if [ -n "$2" ]; then
  sed 's@5 0 R 6 0 R 7 0 R]@5 0 R 6 0 R 7 0 R 18 0 R 19 0 R 20 0 R]@;s@9 0 R 14 0 R]@9 0 R 14 0 R 18 0 R 19 0 R 20 0 R]@;/^trailer/,$d' f.pdf >widgets.pdf
  cat >>widgets.pdf <<'EOF'
18 0 obj << /Subtype /Widget /FT /Ch /T (city) /Rect [20 30 120 50] /Opt [[(TYO) (Tokyo)] [(OSA) (Osaka)]] >> endobj
19 0 obj << /Subtype /Widget /FT /Tx /T (locked) /Rect [130 30 230 50] /Ff 1 >> endobj
20 0 obj << /Subtype /Widget /FT /Tx /T (notes) /Rect [240 30 340 70] /Ff 4096 /MaxLen 5 >> endobj
trailer << /Root 1 0 R /Size 21 >>
%%EOF
EOF
  n=$((n + 1)); "$2" || fail "editor form fields"
fi

t md2pdf a.pdf a.md;             c a.pdf 'pages=1 ' '見出し Alpha' '太字'
t txt2pdf b.pdf b.txt;           c b.pdf 'pages=5 ' 'Line number 1/'
t csv2pdf c.pdf c.csv;           c c.pdf 'Big, red'
t json2pdf d.pdf d.json;         c d.pdf '"a"'
t html2pdf e.pdf e.html;         c e.pdf 'Head & one' 'bold' 'li1' 'c2'
t img2pdf i.pdf i.ppm s.svg;     c i.pdf 'pages=2 '
t img2pdf i2.pdf paper=fit dpi=72 i.ppm; c i2.pdf '40x20'
# Exercise clip-rule attribute cleanup after rasterization.
cat >clip.svg <<'EOF'
<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32">
  <defs><clipPath id="ring" clip-rule="evenodd">
    <path d="M2 2H30V30H2Z M10 10H22V22H10Z"/>
  </clipPath></defs>
  <rect width="32" height="32" clip-path="url(#ring)"/>
</svg>
EOF
t img2pdf clip.pdf clip.svg; c clip.pdf 'pages=1 '
no img2pdf b.txt
t merge m.pdf a.pdf b.pdf f.pdf; c m.pdf 'pages=8 ' 'outline=3' 'widgets=4'
no merge a.pdf
t alternate al.pdf reverse=1 b.pdf b.pdf; c al.pdf 'pages=10 ' 'p2 .*Line number 177'
mkdir sp && t split sp every=2 b.pdf; [ "$(ls sp | wc -l)" -eq 3 ] || fail "split count"
mkdir sm && t split sm mode=marks m.pdf; [ "$(ls sm | wc -l)" -eq 3 ] || fail "split by bookmarks"; ls sm >log; g log '_02_b.pdf'
mkdir sr && t split sr mode=ranges 'ranges=1-2;last' b.pdf; c sr/b_01.pdf 'pages=2 '
t extract x.pdf pages=5,1-2 b.pdf; c x.pdf 'pages=3 ' 'p1 .*Line number 177' 'p2 .*Line number 1/'
no extract pages=9 b.pdf
no extract pages=1,abc b.pdf
t delete x.pdf pages=odd b.pdf;  c x.pdf 'pages=2 ' 'p1 .*Line number 45'
no delete pages=all b.pdf
no delete pages= b.pdf
t organize x.pdf pages=2,1,1,3- b.pdf; c x.pdf 'pages=6 '
t reverse x.pdf b.pdf;           c x.pdf 'p1 .*Line number 177'
t rotate x.pdf angle=90 pages=1 b.pdf; c x.pdf 'p1 .*rot=90' 'p2 .*rot=0'
t rotate-free x.pdf angle=10 b.pdf; c x.pdf 'pages=5 ' 'Line number 1'
t rotate-free sk.pdf angle=3 expand=0 b.pdf; t deskew x.pdf sk.pdf; g log 'Straightened 5'
t blank-add bl.pdf after=1 count=2 b.pdf; c bl.pdf 'pages=7 '
t blank-remove x.pdf bl.pdf;     c x.pdf 'pages=5 '; g log 'Removed pages: 2, 3'
t nup nu.pdf grid=2x2 border=1 b.pdf; c nu.pdf 'pages=2 ' 'Line number 1' 'Line number 45'
t divide x.pdf wide=0 dir=h b.pdf; c x.pdf 'pages=10 ' '595x421'
t booklet x.pdf b.pdf;           c x.pdf 'pages=4 ' '842x595'
t single x.pdf b.pdf;            c x.pdf 'pages=1 ' '595x4209'
t poster x.pdf grid=2x2 a.pdf;   c x.pdf 'pages=4 '
t attach at.pdf a.pdf b.txt c.csv
mkdir ag && t attach-get ag at.pdf; cmp ag/b.txt b.txt || fail "attachment differs"; cmp ag/c.csv c.csv || fail "attachment differs"
t attach-del x.pdf at.pdf; no attach-get x.pdf
t info x.txt f.pdf;              g x.txt 'Pages: 2' 'Form fields: 3'
t metadata me.pdf 'Title=題名 T' Author=me a.pdf; c me.pdf 'title=題名 T'
t metadata-remove x.pdf me.pdf;  c x.pdf 'title=-'
t compare x.pdf a.pdf me.pdf;    g log 'No visible differences'
t compare x.pdf a.pdf b.pdf;     g log 'Pages with differences: 1, 2'
t zip x.zip a.pdf b.txt;         python3 -I -c 'import zipfile,sys;z=zipfile.ZipFile("x.zip");assert z.testzip() is None and z.read("b.txt")==open("b.txt","rb").read()' || fail zip
t page-numbers x.pdf 'format={n} of {total}' f.pdf; c x.pdf '1 of 2' '2 of 2'
t header-footer x.pdf 'tl=左 {file}' b.pdf; c x.pdf '左 b' '1 / 5'
t watermark w.pdf 'text=社外秘 SECRET' b.pdf; c w.pdf '社外秘 SECRET'
t watermark x.pdf tile=1 under=1 b.pdf
t watermark x.pdf image=@i.ppm b.pdf
t stamp x.pdf b.pdf;             c x.pdf '承認済'
t sign x.pdf image=@s.svg b.pdf; no sign b.pdf
t crop x.pdf left=20 right=20 top=20 bottom=20 b.pdf; c x.pdf '482x729'
t crop x.pdf auto=1 left=0 right=0 top=0 bottom=0 a.pdf
no crop left=300 b.pdf
printf 'Part A | 1\n  Sub 一 | 2\nPart B | 3\n' >marks.txt
t bookmarks bm.pdf marks=@marks.txt b.pdf; c bm.pdf 'outline=3'
no bookmarks 'marks=x | 99' b.pdf
t toc x.pdf bm.pdf;              c x.pdf 'pages=6 ' 'p1 .*Sub 一' 'annots=3'
no toc b.pdf
printf 'name = 山田 Taro\nagree = on\npick = two\n' >form.txt
t form-fill ff.pdf fields=@form.txt f.pdf; c ff.pdf 'widgets=4'; g log 'Filled in 3'
t form-fill fl.pdf flatten=1 fields=@form.txt f.pdf; c fl.pdf 'widgets=0' '山田 Taro'
no form-fill a.pdf
t invert x.pdf b.pdf;            c x.pdf 'pages=5 ' 'Line number 1'
t greyscale x.pdf f.pdf
t background x.pdf b.pdf
t text-color x.pdf color=#ff0000 f.pdf; c x.pdf 'Form page'
t annots-remove x.pdf links=1 forms=1 f.pdf; c x.pdf 'annots=0'
t layers x.pdf "layers=Base = off
Extra = on" f.pdf
for k in jpg png tiff bmp; do mkdir o$k; t pdf2$k o$k dpi=50 f.pdf; done
[ "$(ls ojpg | wc -l)" -eq 2 ] || fail "pdf2jpg count"
command -v sips >/dev/null && for f in ojpg/* opng/* otiff/* obmp/*; do sips -g pixelWidth "$f" 2>/dev/null | grep -qE 'pixelWidth: (278|208)' || fail "image $f: $(sips -g pixelWidth "$f")"; done
t pdf2txt x.txt a.pdf;           g x.txt '見出し Alpha' 'りんご'
t pdf2docx x.docx a.pdf;         t office2pdf x.pdf x.docx; c x.pdf '見出し Alpha' 'りんご'
command -v textutil >/dev/null && { textutil -convert txt -output x.txt x.docx; g x.txt '見出し Alpha'; }
t pdf2xlsx x.xlsx a.pdf;         t office2pdf x.pdf x.xlsx; c x.pdf 'みかん' '12.5'
t pdf2xlsx x.csv format=csv a.pdf; g x.csv 'りんご,3' 'みかん,12.5'
t pdf2json x.json a.pdf;         python3 -I -c 'import json;assert len(json.load(open("x.json",encoding="utf-8"))["pages"])==1' || fail json
mkdir im && t images im i.pdf
"$B" zip -o p.cbz ojpg/* >/dev/null 2>&1; t cbz2pdf x.pdf p.cbz; c x.pdf 'pages=2 '
python3 -I - <<'P'
import zipfile
z=zipfile.ZipFile("b.epub","w");z.writestr("META-INF/container.xml",'<container><rootfiles><rootfile full-path="O/c.opf"/></rootfiles></container>')
z.writestr("O/c.opf",'<package><manifest><item id="a" href="t/1.xhtml"/><item id="b" href="t/2.xhtml"/></manifest><spine><itemref idref="a"/><itemref idref="b"/></spine></package>')
z.writestr("O/t/1.xhtml","<html><body><h1>第一章</h1><p>one</p></body></html>");z.writestr("O/t/2.xhtml",'<html><body><p>two</p><img src="../i/p.svg"/></body></html>');z.write("s.svg","O/i/p.svg");z.close()
P
t epub2pdf x.pdf b.epub;         c x.pdf 'pages=2 ' '第一章' 'two'
python3 -I - <<'P'
import zipfile
z=zipfile.ZipFile("r.epub","w");z.writestr(zipfile.ZipInfo("mimetype"),"application/epub+zip")
z.writestr("META-INF/container.xml",'<container><rootfiles><rootfile full-path="OEBPS/c.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
z.writestr("OEBPS/c.opf",'<package xmlns="http://www.idpf.org/2007/opf" version="3.0"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>本の題 T</dc:title><dc:creator>著者 A</dc:creator><dc:language>ja</dc:language></metadata>'
 '<manifest><item id="n" href="nav.xhtml" properties="nav" media-type="application/xhtml+xml"/><item id="c" href="i/p.svg" properties="cover-image" media-type="image/svg+xml"/><item id="a" href="t/ch%201.xhtml" media-type="application/xhtml+xml"/><item id="b" href="t/2.xhtml" media-type="application/xhtml+xml"/></manifest><spine><itemref idref="a"/><itemref idref="b"/></spine></package>')
z.writestr("OEBPS/nav.xhtml",'<html><body><nav epub:type="landmarks"><ol><li><a href="t/2.xhtml">no</a></li></ol></nav><nav epub:type="toc"><ol><li><a href="t/ch%201.xhtml">第一章</a><ol><li><a href="t/ch%201.xhtml#s2">一の二</a></li></ol></li><li><span>第二部</span><ol><li><a href="t/2.xhtml">第二章</a></li></ol></li></ol></nav></body></html>')
z.writestr("OEBPS/t/ch 1.xhtml",'<html><body><h1><ruby>吾輩<rp>(</rp><rt>わがはい</rt><rp>)</rp></ruby>は猫</h1>'+''.join('<p>段落 %d の文章です。</p>'%i for i in range(80))+'<h2 id="s2">一の二</h2><p>節</p></body></html>')
z.writestr("OEBPS/t/2.xhtml",'<html><body><h1>第二章</h1><p>おわり</p></body></html>');z.write("s.svg","OEBPS/i/p.svg");z.close()
z=zipfile.ZipFile("drm.epub","w");s=zipfile.ZipFile("r.epub")
for i in s.infolist(): z.writestr(i,s.read(i))
z.writestr("META-INF/encryption.xml",'<encryption><EncryptedData><EncryptionMethod Algorithm="http://www.w3.org/2001/04/xmlenc#aes128-cbc"/></EncryptedData></encryption>');z.close()
P
t epub2pdf er.pdf r.epub;        c er.pdf 'title=本の題 T' 'outline=4' '吾輩は猫'
t info x.txt er.pdf;             g x.txt 'Title: 本の題 T' 'Author: 著者 A' 'Bookmarks: 4' 'Images: 1'
t toc x.pdf shift=0 er.pdf;      t pdf2txt x.txt pages=1 x.pdf; g x.txt '第一章 2' '一の二 [3-9]' '第二部 ([0-9]+)' '第二章 [3-9]'
t pdf2txt x.txt er.pdf;          g x.txt '吾輩は猫'; grep -q 'わがはい' x.txt && fail "epub2pdf: the reading of ruby is in the text"
no epub2pdf drm.epub
# e is an EPUB: mimetype first and stored, every item of the manifest there
ok_epub() { n=$((n + 1)); python3 -I - "$1" "$2" <<'P' || fail "pdf2epub: $1 is not a good EPUB"
import sys,zipfile,re
z=zipfile.ZipFile(sys.argv[1]);i=z.infolist();assert i[0].filename=="mimetype" and i[0].compress_type==0 and z.read("mimetype")==b"application/epub+zip"
o=z.read("OEBPS/content.opf").decode();assert z.testzip() is None and 'properties="nav"' in o
for h in re.findall(r'href="([^"]+)"',o): assert "OEBPS/"+h in z.namelist(),h
assert len(re.findall(r'<itemref ',o))==int(sys.argv[2])
P
}
t pdf2epub x.epub a.pdf;         ok_epub x.epub 1; t epub2pdf x.pdf x.epub; c x.pdf '見出し Alpha' 'りんご'; t pdf2txt x.txt x.pdf; g x.txt '見出し Alpha' 'りんご'
python3 -I -c 'import zipfile;n=zipfile.ZipFile("x.epub").read("OEBPS/nav.xhtml").decode();assert "見出し Alpha" in n' || fail "pdf2epub: headings are not in the contents"
t pdf2epub x.epub layout=image dpi=40 rtl=1 f.pdf; ok_epub x.epub 2; python3 -I -c 'import zipfile;z=zipfile.ZipFile("x.epub");o=z.read("OEBPS/content.opf").decode();assert "pre-paginated" in o and "rtl" in o and len([f for f in z.namelist() if f.endswith(".jpg")])==2' || fail "pdf2epub: pictures"
t rasterize sc.pdf dpi=40 a.pdf; t pdf2epub x.epub sc.pdf; g log 'No text found'; ok_epub x.epub 1
no epub2pdf a.pdf; no office2pdf b.txt; no cbz2pdf b.txt; no pdf2epub b.txt
t compress x.pdf b.pdf;          c x.pdf 'pages=5 '
t page-size x.pdf paper=a5 b.pdf; c x.pdf '420x595'
t repair x.pdf f.pdf;            c x.pdf 'pages=2 ' 'widgets=4'; g log 'Rebuilt'
head -c 9000 b.pdf >cut.pdf;     "$B" repair -o x.pdf cut.pdf >log 2>&1; grep -qE 'runtime error|AddressSanitizer' log && fail "truncated file"
t rasterize x.pdf dpi=60 f.pdf;  c x.pdf 'pages=2 ' '400x300'
t encrypt en.pdf user=pässwörd again=pässwörd print=0 copy=0 f.pdf; c en.pdf 'locked=1'
t encrypt e2.pdf user=secret again=secret print=0 copy=0 f.pdf # PDFKit only takes ASCII passwords for AES-256, also from other programs
PW=secret; c e2.pdf 'unlock=1' 'print=0 copy=0' 'widgets=4' 'Form page'; PW=
no encrypt user=a again=b b.pdf
no decrypt en.pdf; no decrypt password=wrong en.pdf
t decrypt x.pdf password=pässwörd en.pdf; c x.pdf 'encrypted=0' 'widgets=4' 'Form page'
t permissions pe.pdf owner=boss print=0 b.pdf; c pe.pdf 'encrypted=1 locked=0 print=0 copy=1'
t sanitize x.pdf f.pdf;          strings x.pdf | grep -q JavaScript && fail "sanitize left a script"; g log 'removed: 1'
t flatten x.pdf ff.pdf;          c x.pdf 'widgets=0' '山田 Taro'
printf 'merge\nrotate angle=90\npage-numbers format="No. {n}"\nencrypt user=x again=x\n' >wf
n=$((n + 1)); "$B" -en workflow -o wf.pdf wf a.pdf b.pdf >log 2>&1 || fail "workflow: $(cat log)"
tool=workflow; PW=x; c wf.pdf 'pages=6 ' 'unlock=1' 'rot=90' 'No. 1'; PW=
for id in $("$B" list | sed -n 's/^  \([a-z0-9-]*\) .*/\1/p'); do case " $done_ " in *" $id "*) ;; *) fail "untested tool $id" ;; esac; done
echo "$n checks, $bad failures"; [ -n "$KEEP" ] && echo "$D" || rm -rf "$D"
[ $bad = 0 ]
