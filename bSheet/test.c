/*
 * bSheet
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * test.c - formulas, formats, editing, undo, files. `make test`
 */
#include "sheet.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static int g_fail, g_run;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)
static Book *B;
static Sheet *S;
static void set(const char *a, const char *v) {
  Range g;
  if (parse_ref(a, &g)) cell_set_input(S, g.r0, g.c0, v);
}
static const char *get(const char *a) {
  static char t[4][256];
  static int k;
  Range g;
  char *o = t[k++ & 3];
  if (!parse_ref(a, &g)) return "?";
  cell_display(S, g.r0, g.c0, o, 256, NULL);
  return o;
}
static void is_(int line, const char *got, const char *want, const char *what) {
  g_run++;
  if (strcmp(got, want)) {
    g_fail++;
    printf("FAIL line %d: %s = \"%s\", expected \"%s\"\n", line, what, got, want);
  }
}
#define IS(a, want) is_(__LINE__, get(a), want, a)
static void ev_(int line, const char *f, const char *want) {
  char t[1024] = "";
  Val v = book_eval(B, S, 50, 30, f);
  if (v.t == T_ARR) {
    for (int i = 0; i < v.u.a->rows * v.u.a->cols; i++) {
      char q[200];
      if (i) strcat(t, i % v.u.a->cols ? "," : ";");
      fmt_value("", v.u.a->v[i], q, sizeof q, NULL);
      if (strlen(t) + strlen(q) < 1000) strcat(t, q);
    }
  } else fmt_value("", v, t, sizeof t, NULL);
  is_(line, t, want, f);
}
#define EV(f, want) ev_(__LINE__, f, want)
static void fm_(int line, const char *f, double v, const char *want) {
  char t[256];
  fmt_value(f, v_num(v), t, sizeof t, NULL);
  is_(line, t, want, f);
}
#define FM(f, v, want) fm_(__LINE__, f, v, want)
static void in_(int line, const char *t, double v, const char *f) {
  Val x;
  char q[64];
  g_run++;
  if (!parse_input(t, &x, q) || fabs(x.u.n - v) > 1e-9 || strcmp(q, f)) {
    g_fail++;
    printf("FAIL line %d: input \"%s\" -> %g [%s]\n", line, t, x.u.n, q);
  }
}
#define IN(t, v, f) in_(__LINE__, t, v, f)

static void formats(void) {
  FM("", 1234.5, "1234.5");
  FM("", 0.1 + 0.2, "0.3");
  FM("", 1e20, "1E+20");
  FM("", 123456789012.0, "1.23457E+11");
  FM("", 1.0 / 3, "0.333333333");
  FM("", -0.00001234, "-1.234E-05");
  FM("0", 2.5, "3");
  FM("0.00", 1.005, "1.01");
  FM("0.00", -1.234, "-1.23");
  FM("0.00", -0.001, "0.00");
  FM("#,##0", 1234567, "1,234,567");
  FM("#,##0", 999, "999");
  FM("#,##0.00", 1234.5, "1,234.50");
  FM("000", 7, "007");
  FM("0,000", 7, "0,007");
  FM("#,##0,", 1234567, "1,235");
  FM("0.0,,\"M\"", 12345678, "12.3M");
  FM("#", 0, "");
  FM("#.##", 0.5, ".5");
  FM("0.0#", 1.5, "1.5");
  FM("0.0#", 1.25, "1.25");
  FM("0%", 0.256, "26%");
  FM("0.0%", 0.256, "25.6%");
  FM("$#,##0.00;($#,##0.00)", -5, "($5.00)");
  FM("#,##0;[Red]-#,##0", -1500, "-1,500");
  FM("0;-0;\"-\"", 0, "-");
  FM("0.00E+00", 12345, "1.23E+04");
  FM("0.00E+00", 0.00012, "1.20E-04");
  FM("# ?/?", 1.5, "1 1/2");
  FM("# ?/?", 0.25, "1/4");
  FM("# ?\?/?\?", 3.14159, "3 14/99");
  FM("[>=100]\"big\";\"small\"", 100, "big");
  FM("[>=100]\"big\";\"small\"", 5, "small");
  FM("[$¥-411]#,##0", 1200, "¥1,200");
  FM("000-0000", 1234567, "123-4567");
  FM("yyyy/m/d", 46380, "2026/12/24");
  FM("yyyy-mm-dd hh:mm", 46380.5, "2026-12-24 12:00");
  FM("h:mm AM/PM", 0.75, "6:00 PM");
  FM("[h]:mm", 1.5, "36:00");
  FM("mm:ss.0", 0.000725694, "01:02.7");
  FM("ddd, mmm d", 46380, "Thu, Dec 24");
  FM("aaa", 46380, "木");
  FM("ggge\"年\"", 46380, "令和8年");
  FM("yyyy/m/d", 60, "1900/2/29");
  FM("yyyy/m/d", 1, "1900/1/1");
  FM("yyyy\"年\"m\"月\"d\"日\"", 46380, "2026年12月24日");
  IN("12", 12, "");
  IN("-1,234.5", -1234.5, "#,##0.00");
  IN("50%", .5, "0%");
  IN("$5", 5, "\"$\"#,##0");
  IN("1e3", 1000, "0.00E+00");
  IN("2026/12/24", 46380, "yyyy/m/d");
  IN("2026-12-24 6:00", 46380.25, "yyyy/m/d h:mm");
  IN("12/24/2026", 46380, "yyyy/m/d");
  IN("6:30 PM", 18.5 / 24, "h:mm AM/PM");
  IN("Dec 24, 2026", 46380, "d-mmm-yy");
  IN("2026年12月24日", 46380, "yyyy\"年\"m\"月\"d\"日\"");
  IN("(5)", -5, "");
  Val v;
  char q[64];
  CHECK(!parse_input("2026/13/1", &v, q));
  CHECK(!parse_input("abc", &v, q));
  CHECK(!parse_input("1-2-3-4", &v, q));
  CHECK(!parse_input("12 apples", &v, q));
  CHECK(!parse_input("-", &v, q));
  CHECK(!parse_input("may", &v, q));
  fmt_decimals("#,##0", 1, q);
  CHECK(!strcmp(q, "#,##0.0"));
  fmt_decimals("0.00%", -1, q);
  CHECK(!strcmp(q, "0.0%"));
  fmt_decimals("0.0", -1, q);
  CHECK(!strcmp(q, "0"));
  fmt_decimals("0.0;[Red]-0.0", 1, q);
  CHECK(!strcmp(q, "0.00;[Red]-0.00"));
}
static void formulas(void) {
  EV("1+2*3^2", "19");
  EV("-2^2", "4");
  EV("2^3^2", "64");
  EV("10%*50", "5");
  EV("\"a\"&1&TRUE", "a1TRUE");
  EV("1=1", "TRUE");
  EV("\"A\"=\"a\"", "TRUE");
  EV("1/0", "#DIV/0!");
  EV("foo", "#NAME?");
  EV("NOSUCH(1)", "#NAME?");
  EV("\"x\"+1", "#VALUE!");
  EV("{1,2;3,4}*2", "2,4;6,8");
  EV("1<>2", "TRUE");
  EV("SUM(1,2,\"3\")", "6");
  EV("ROUND(2.345,2)", "2.35");
  EV("ROUND(-2.5,0)", "-3");
  EV("ROUND(1234,-2)", "1200");
  EV("MOD(-3,2)", "1");
  EV("INT(-1.5)", "-2");
  EV("TRUNC(-1.57,1)", "-1.5");
  EV("CEILING(4.1,2)", "6");
  EV("FLOOR(4.9,2)", "4");
  EV("MROUND(10,3)", "9");
  EV("GCD(12,18)", "6");
  EV("LCM(4,6)", "12");
  EV("FACT(5)", "120");
  EV("COMBIN(5,2)", "10");
  EV("SQRT(-1)", "#NUM!");
  EV("EVEN(3)", "4");
  EV("ODD(2)", "3");
  EV("ODD(0)", "1");
  EV("IF(1>2,\"a\",\"b\")", "b");
  EV("IF(TRUE,1/0,2)", "#DIV/0!");
  EV("IF(FALSE,1/0,2)", "2");
  EV("IFERROR(1/0,\"e\")", "e");
  EV("IFNA(NA(),1)", "1");
  EV("IFS(FALSE,1,TRUE,2)", "2");
  EV("SWITCH(2,1,\"a\",2,\"b\",\"c\")", "b");
  EV("CHOOSE(2,1,5)", "5");
  EV("AND(TRUE,1,0)", "FALSE");
  EV("XOR(TRUE,TRUE)", "FALSE");
  EV("NOT(0)", "TRUE");
  EV("LET(x,5,y,x*2,x+y)", "15");
  EV("LAMBDA(x,x+1)(4)", "5");
  EV("MAP({1,2,3},LAMBDA(v,v*v))", "1,4,9");
  EV("REDUCE(0,{1,2,3},LAMBDA(a,v,a+v))", "6");
  EV("SCAN(0,{1,2,3},LAMBDA(a,v,a+v))", "1,3,6");
  EV("BYROW({1,2;3,4},LAMBDA(r,SUM(r)))", "3;7");
  EV("BYCOL({1,2;3,4},LAMBDA(r,MAX(r)))", "3,4");
  EV("MAKEARRAY(2,2,LAMBDA(r,c,r*10+c))", "11,12;21,22");
  EV("LET(f,LAMBDA(n,n*2),f(f(3)))", "12");
  EV("SEQUENCE(2,3)", "1,2,3;4,5,6");
  EV("SORT({3;1;2})", "1;2;3");
  EV("SORT({3;1;2},1,-1)", "3;2;1");
  EV("UNIQUE({1;2;2;1;3})", "1;2;3");
  EV("FILTER({1;2;3},{TRUE;FALSE;TRUE})", "1;3");
  EV("FILTER({1;2},{FALSE;FALSE},\"none\")", "none");
  EV("TRANSPOSE({1,2;3,4})", "1,3;2,4");
  EV("SORTBY({\"a\";\"b\";\"c\"},{3;1;2})", "b;c;a");
  EV("TAKE({1;2;3},-2)", "2;3");
  EV("DROP({1;2;3},1)", "2;3");
  EV("VSTACK({1,2},{3})", "1,2;3,#N/A");
  EV("HSTACK({1;2},{3;4})", "1,3;2,4");
  EV("TOCOL({1,2;3,4})", "1;2;3;4");
  EV("TOROW({1,2;3,4},0,TRUE)", "1,3,2,4");
  EV("WRAPROWS({1,2,3},2,0)", "1,2;3,0");
  EV("CHOOSECOLS({1,2,3},3,1)", "3,1");
  EV("EXPAND({1},2,2,0)", "1,0;0,0");
  EV("MMULT({1,2;3,4},{1;1})", "3;7");
  EV("MDETERM({1,2;3,4})", "-2");
  EV("SUMPRODUCT({1,2,3},{4,5,6})", "32");
  EV("LEFT(\"日本語\",2)", "日本");
  EV("RIGHT(\"abc\",2)", "bc");
  EV("MID(\"abcdef\",2,3)", "bcd");
  EV("LEN(\"日本\")", "2");
  EV("LENB(\"日本a\")", "5");
  EV("PROPER(\"hello world\")", "Hello World");
  EV("TRIM(\"  a   b \")", "a b");
  EV("SUBSTITUTE(\"aXbX\",\"X\",\"-\",2)", "aXb-");
  EV("REPLACE(\"abcdef\",2,3,\"X\")", "aXef");
  EV("FIND(\"c\",\"abc\")", "3");
  EV("SEARCH(\"b*d\",\"abcd\")", "2");
  EV("FIND(\"z\",\"abc\")", "#VALUE!");
  EV("TEXTJOIN(\"-\",TRUE,{1,\"\",2})", "1-2");
  EV("TEXT(1234.5,\"#,##0.00\")", "1,234.50");
  EV("TEXT(46380,\"yyyy-mm-dd\")", "2026-12-24");
  EV("VALUE(\"1,234\")", "1234");
  EV("REPT(\"ab\",3)", "ababab");
  EV("CHAR(65)", "A");
  EV("UNICODE(\"あ\")", "12354");
  EV("TEXTSPLIT(\"a,b;c\",\",\",\";\")", "a,b;c,#N/A");
  EV("TEXTBEFORE(\"a-b-c\",\"-\",-1)", "a-b");
  EV("TEXTAFTER(\"a-b-c\",\"-\")", "b-c");
  EV("FIXED(1234.567,1)", "1,234.6");
  EV("FIXED(1234.567,1,TRUE)", "1234.6");
  EV("EXACT(\"a\",\"A\")", "FALSE");
  EV("DATE(2026,12,24)", "46380");
  EV("YEAR(46380)", "2026");
  EV("WEEKDAY(46380)", "5");
  EV("EDATE(DATE(2026,1,31),1)", "46081");
  EV("DAY(EOMONTH(DATE(2024,2,1),0))", "29");
  EV("DATEDIF(DATE(2020,5,10),DATE(2026,5,9),\"y\")", "5");
  EV("NETWORKDAYS(DATE(2026,12,1),DATE(2026,12,31))", "23");
  EV("WORKDAY(DATE(2026,12,24),2)-DATE(2026,12,24)", "4");
  EV("HOUR(0.75)", "18");
  EV("ISOWEEKNUM(DATE(2026,1,1))", "1");
  EV("WEEKNUM(DATE(2026,1,4))", "2");
  EV("DATEVALUE(\"2026/12/24\")", "46380");
  EV("YEARFRAC(DATE(2026,1,1),DATE(2026,7,1))", "0.5");
  EV("ROUND(PMT(0.05/12,360,200000),2)", "-1073.64");
  EV("ROUND(FV(0.06/12,10,-200,-500,1),2)", "2581.4");
  EV("ROUND(PV(0.08/12,240,500),2)", "-59777.15");
  EV("ROUND(RATE(48,-200,8000)*100,2)", "0.77");
  EV("ROUND(NPER(0.01,-100,1000),2)", "10.59");
  EV("ROUND(NPV(0.1,-10000,3000,4200,6800),2)", "1188.44");
  EV("ROUND(IRR({-70000,12000,15000,18000,21000,26000}),4)", "0.0866");
  EV("SLN(30000,7500,10)", "2250");
  EV("ROUND(NORM.S.INV(0.975),4)", "1.96");
  EV("ROUND(NORM.DIST(42,40,1.5,TRUE),4)", "0.9088");
  EV("ROUND(BINOM.DIST(6,10,0.5,FALSE),4)", "0.2051");
  EV("DEC2HEX(255)", "FF");
  EV("DEC2BIN(-1)", "1111111111");
  EV("HEX2DEC(\"FF\")", "255");
  EV("ROMAN(1994)", "MCMXCIV");
  EV("BASE(7,2,5)", "00111");
  EV("ERROR.TYPE(1/0)", "2");
  EV("ISERROR(1/0)", "TRUE");
  EV("ISNUMBER(\"1\")", "FALSE");
  EV("ADDRESS(2,3)", "$C$2");
  EV("ADDRESS(2,3,4)", "C2");
}
static void sheet_tests(void) {
  const char *t[][2] = { { "A1", "Name" }, { "B1", "Qty" }, { "A2", "apple" }, { "B2", "10" }, { "A3", "pear" }, { "B3", "20" }, { "A4", "apple" }, { "B4", "30" }, { "A5", "fig" }, { "B5", "5" } };
  for (int i = 0; i < 10; i++) set(t[i][0], t[i][1]);
  EV("SUM(B:B)", "65");
  EV("SUMIF(A2:A5,\"apple\",B2:B5)", "40");
  EV("COUNTIF(A:A,\"*p*\")", "3");
  EV("COUNTIFS(A2:A5,\"apple\",B2:B5,\">10\")", "1");
  EV("AVERAGEIF(B2:B5,\">=10\")", "20");
  EV("MAXIFS(B2:B5,A2:A5,\"apple\")", "30");
  EV("COUNTBLANK(A1:A10)", "5");
  EV("COUNTA(A1:A10)", "5");
  EV("COUNTIF(A1:A10,\"<>\")", "5");
  EV("COUNTIF(A1:A10,\"\")", "5");
  EV("SUMIF(A2:A5,{\"apple\",\"fig\"},B2:B5)", "40,5");
  EV("VLOOKUP(\"pear\",A2:B5,2,FALSE)", "20");
  EV("VLOOKUP(\"zzz\",A2:B5,2,FALSE)", "#N/A");
  EV("XLOOKUP(\"fig\",A2:A5,B2:B5)", "5");
  EV("XLOOKUP(\"q\",A2:A5,B2:B5,\"-\")", "-");
  EV("INDEX(B2:B5,MATCH(\"pear\",A2:A5,0))", "20");
  EV("MATCH(25,{10,20,30})", "2");
  EV("MATCH(\"p*\",A2:A5,0)", "2");
  EV("SUM(OFFSET(B2,1,0,2,1))", "50");
  EV("SUM(INDIRECT(\"B2:B3\"))", "30");
  EV("SUM(INDEX(B1:B5,2):B4)", "60");
  EV("LARGE(B2:B5,2)", "20");
  EV("MEDIAN(B2:B5)", "15");
  EV("RANK(20,B2:B5)", "2");
  EV("STDEV.P({1,2,3,4})", "1.118033989");
  EV("QUARTILE(B2:B5,1)", "8.75");
  EV("ROWS(A1:B5)", "5");
  EV("SUBTOTAL(9,B2:B5)", "65");
  EV("UNIQUE(A2:A5)", "apple;pear;fig");
  EV("SUM((A2:A5=\"apple\")*B2:B5)", "40");
  EV("CORREL({1,2,3},{2,4,6})", "1");
  set("C2", "=B2*2");
  set("C3", "=C2+1");
  set("D1", "=SUM(C2:C3)");
  book_recalc(B);
  IS("C2", "20");
  IS("C3", "21");
  IS("D1", "41");
  set("B2", "11");
  book_recalc(B);
  IS("D1", "45");
  /* spills */
  set("F1", "=SEQUENCE(3)");
  set("G1", "=SUM(F1#)");
  book_recalc(B);
  IS("F3", "3");
  IS("G1", "6");
  set("F2", "x");
  book_recalc(B);
  IS("F1", "#SPILL!");
  IS("F3", "");
  set("F2", "");
  book_recalc(B);
  IS("F3", "3");
  IS("G1", "6");
  set("F1", "=SEQUENCE(2)");
  book_recalc(B);
  IS("F3", "");
  IS("G1", "3");
  /* circular */
  set("H1", "=H2");
  set("H2", "=H1+1");
  set("H3", "=5");
  book_recalc(B);
  IS("H1", "#CIRC!");
  set("H1", "1");
  book_recalc(B);
  IS("H2", "2");
  /* long chain, deeper than the evaluator recursion */
  set("J1", "1");
  for (int i = 2; i <= 5000; i++) {
    char a[16], f[32];
    snprintf(a, sizeof a, "J%d", i);
    snprintf(f, sizeof f, "=J%d+1", i - 1);
    set(a, f);
  }
  book_recalc(B);
  IS("J5000", "5000");
  set("J1", "2");
  book_recalc(B);
  IS("J5000", "5001");
  range_clear(S, mk_range(0, 9, 4999, 9), CLR_ALL);
  /* structure */
  insert_cells(B, S, 1, 2, 1);
  book_recalc(B);
  IS("C4", "23");
  IS("D1", "45");
  char *e = cell_edit_text(S, 0, 3);
  is_(__LINE__, e, "=SUM(C2:C4)", "D1");
  free(e);
  delete_cells(B, S, 1, 2, 1);
  book_recalc(B);
  IS("D1", "45");
  delete_cells(B, S, 0, 1, 1);
  book_recalc(B);
  IS("B2", "#REF!");
  insert_cells(B, S, 0, 1, 1);
  set("B2", "11");
  set("C2", "=B2*2");
  /* fill, copy, absolute refs */
  set("K1", "1");
  set("K2", "3");
  range_fill(S, mk_range(0, 10, 1, 10), mk_range(0, 10, 4, 10));
  IS("K5", "9");
  set("L1", "=K1*$K$1");
  range_fill(S, mk_range(0, 11, 0, 11), mk_range(0, 11, 4, 11));
  book_recalc(B);
  IS("L5", "9");
  set("M1", "Mon");
  range_fill(S, mk_range(0, 12, 0, 12), mk_range(0, 12, 2, 12));
  IS("M3", "Wed");
  set("M5", "Item 9");
  range_fill(S, mk_range(4, 12, 4, 12), mk_range(4, 12, 5, 12));
  IS("M6", "Item 10");
  range_copy(S, mk_range(0, 10, 4, 10), S, 9, 10, PASTE_VALUES, 1, 0);
  IS("O10", "9");
  range_copy(S, mk_range(0, 10, 0, 10), S, 20, 10, PASTE_ALL, 0, 1);
  book_recalc(B);
  e = cell_edit_text(S, 0, 11);
  is_(__LINE__, e, "=K21*$K$21", "L1");
  free(e);
  /* sheets, names */
  Sheet *s2 = book_add_sheet(B, "My Data", 1);
  cell_set_input(s2, 0, 0, "7");
  set("P1", "='My Data'!A1*2");
  book_recalc(B);
  IS("P1", "14");
  book_rename_sheet(B, 1, "D2");
  e = cell_edit_text(S, 0, 15);
  is_(__LINE__, e, "='D2'!A1*2", "P1");
  free(e);
  book_name_set(B, "rate", "'D2'!$A$1");
  set("P2", "=rate+1");
  book_recalc(B);
  IS("P2", "8");
  book_delete_sheet(B, 1);
  book_recalc(B);
  IS("P1", "#REF!");
}
static void undo_tests(void) {
  Doc d;
  Book *b = book_new(1);
  doc_init(&d, b);
#define SET(r, c, t) do { doc_begin(&d); cell_set_input(d.b->sheets[0], r, c, t); doc_end(&d); book_recalc(d.b); } while (0)
#define AT(r, c, w) do { char q[64]; cell_display(d.b->sheets[0], r, c, q, sizeof q, NULL); is_(__LINE__, q, w, #r "," #c); } while (0)
  SET(0, 0, "1");
  SET(0, 1, "=A1*2");
  SET(0, 0, "5");
  AT(0, 1, "10");
  doc_undo(&d);
  book_recalc(d.b);
  AT(0, 1, "2");
  doc_redo(&d);
  book_recalc(d.b);
  AT(0, 1, "10");
  doc_begin_full(&d);
  insert_cells(d.b, d.b->sheets[0], 1, 0, 1);
  doc_end(&d);
  book_recalc(d.b);
  AT(1, 1, "10");
  AT(0, 1, "");
  doc_undo(&d);
  book_recalc(d.b);
  AT(0, 1, "10");
  doc_undo(&d);
  doc_undo(&d);
  doc_undo(&d);
  book_recalc(d.b);
  AT(0, 0, "");
  CHECK(!doc_undo(&d));
  for (int i = 0; i < 4; i++) doc_redo(&d);
  book_recalc(d.b);
  AT(1, 1, "10");
  doc_free(&d);
}
static void sort_tests(void) {
  Book *b = book_new(1);
  Sheet *s = b->sheets[0];
  const char *n[] = { "c", "a", "b" };
  for (int i = 0; i < 3; i++) {
    char f[16];
    cell_set_input(s, i, 0, n[i]);
    snprintf(f, sizeof f, "=A%d&\"!\"", i + 1);
    cell_set_input(s, i, 1, f);
  }
  range_sort(s, mk_range(0, 0, 2, 1), 0, 0);
  book_recalc(b);
  char q[64];
  cell_display(s, 0, 1, q, sizeof q, NULL);
  is_(__LINE__, q, "a!", "sorted");
  filter_set(s, mk_range(0, 0, 2, 1));
  FilterCol *f = filter_col(s, 0, 1);
  f->hide = xmalloc(sizeof(char *));
  f->hide[0] = xstrdup("b");
  f->n = 1;
  filter_apply(s);
  CHECK(row_info(s, 1, 0) && row_info(s, 1, 0)->filtered);
  CHECK(!row_info(s, 2, 0) || !row_info(s, 2, 0)->filtered);
  range_merge(s, mk_range(5, 0, 6, 2));
  CHECK(merge_at(s, 6, 1) != NULL);
  insert_cells(b, s, 1, 0, 2);
  CHECK(merge_at(s, 8, 1) != NULL && !merge_at(s, 5, 0));
  book_free(b);
}
#ifndef NO_FILES
static void file_tests(void) {
  Book *b = book_new(1);
  Sheet *s = b->sheets[0];
  char err[200] = "", q[128];
  size_t n;
  cell_set_input(s, 0, 0, "日本語 & <x>");
  cell_set_input(s, 0, 1, "1234.5");
  cell_set_input(s, 1, 0, "=SEQUENCE(3)*2");
  cell_set_input(s, 1, 1, "2026/12/24");
  cell_set_input(s, 2, 1, "=LET(x,B1,x*2)");
  cell_set_input(s, 3, 1, "=B1>1");
  cell_set_input(s, 4, 1, "=1/0");
  cell_set_input(s, 5, 1, "=\"a\"&\" b \"");
  cell_set_input(s, 6, 1, "=SUM(rate,1)");
  cell_set_input(s, 7, 1, "=SUM(A2#)");
  Style st = *cell_style(s, 0, 0);
  st.bold = 1;
  st.fill = 0x1F7A43;
  st.color = 0xFFFFFF;
  st.border[SIDE_B] = BS_THIN;
  st.bcolor[SIDE_B] = 0x112233;
  st.halign = HA_CENTER;
  st.size = 14;
  cell_set_style(s, 0, 0, &st);
  col_info(s, 0, 1)->w = 150;
  row_info(s, 0, 1)->h = 33;
  s->frozen_r = 1;
  range_merge(s, mk_range(9, 0, 9, 2));
  book_name_set(b, "rate", "Sheet1!$B$1");
  s->conds = xcalloc(2, sizeof(CondRule));
  s->ncond = 2;
  s->conds[0].g = mk_range(0, 1, 5, 1);
  s->conds[0].type = CR_GT;
  strcpy(s->conds[0].f1, "100");
  s->conds[0].fill = 0xFFC7CE;
  s->conds[0].color = 0x9C0006;
  s->conds[1].g = mk_range(0, 1, 5, 1);
  s->conds[1].type = CR_BAR;
  s->conds[1].fill = 0x5B9BD5;
  s->conds[1].color = NO_COLOR;
  s->charts = xcalloc(1, sizeof(Chart));
  s->nchart = 1;
  Chart *c = s->charts;
  c->type = CH_LINE;
  c->legend = 1;
  strcpy(c->title, "T & U");
  c->x = 300;
  c->y = 40;
  c->w = 400;
  c->h = 240;
  c->nser = 1;
  strcpy(c->ser[0].val, "Sheet1!$A$2:$A$4");
  strcpy(c->ser[0].name, "Sheet1!$A$1");
  Sheet *s2 = book_add_sheet(b, "It's 2", 1);
  cell_set_input(s2, 0, 0, "=Sheet1!B1");
  book_recalc(b);
  unsigned char *z = xlsx_write(b, &n);
  CHECK(z && n > 500);
  FILE *f = getenv("XLSX_OUT") ? fopen(getenv("XLSX_OUT"), "wb") : NULL;
  if (f) {
    fwrite(z, 1, n, f);
    fclose(f);
  }
  Book *r = xlsx_read(z, n, err, sizeof err);
  if (!r) {
    printf("FAIL xlsx_read: %s\n", err);
    g_fail++;
    return;
  }
  book_recalc(r);
  CHECK(r->nsheet == 2);
  Sheet *t = r->sheets[0];
#define RT(rr, cc, w) do { cell_display(t, rr, cc, q, sizeof q, NULL); is_(__LINE__, q, w, "roundtrip"); } while (0)
  RT(0, 0, "日本語 & <x>");
  RT(0, 1, "1234.5");
  RT(3, 0, "6");
  RT(1, 1, "2026/12/24");
  RT(2, 1, "2469");
  RT(3, 1, "TRUE");
  RT(4, 1, "#DIV/0!");
  RT(5, 1, "a b ");
  RT(6, 1, "1235.5");
  RT(7, 1, "12");
  char *e = cell_edit_text(t, 2, 1);
  is_(__LINE__, e, "=LET(x,B1,x*2)", "formula");
  free(e);
  e = cell_edit_text(t, 7, 1);
  is_(__LINE__, e, "=SUM(A2#)", "formula");
  free(e);
  e = cell_edit_text(t, 1, 0);
  is_(__LINE__, e, "=SEQUENCE(3)*2", "formula");
  free(e);
  const Style *u = cell_style(t, 0, 0);
  CHECK(u->bold && u->fill == 0x1F7A43 && u->color == 0xFFFFFF && u->border[SIDE_B] == BS_THIN && u->bcolor[SIDE_B] == 0x112233 && u->halign == HA_CENTER && u->size == 14);
  CHECK(abs(col_width(t, 0) - 150) <= 1);
  CHECK(abs(row_height(t, 0) - 33) <= 1);
  CHECK(t->frozen_r == 1);
  CHECK(t->nmerge == 1);
  CHECK(t->ncond == 2 && t->conds[0].type == CR_GT && t->conds[0].fill == 0xFFC7CE && t->conds[1].type == CR_BAR && t->conds[1].fill == 0x5B9BD5);
  CHECK(t->nchart == 1);
  if (t->nchart) {
    c = t->charts;
    CHECK(c->type == CH_LINE && !strcmp(c->title, "T & U") && fabs(c->x - 300) < 2 && fabs(c->w - 400) < 2 && !strcmp(c->ser[0].val, "Sheet1!$A$2:$A$4"));
  }
  CHECK(!strcmp(r->sheets[1]->name, "It's 2"));
  { /* a filter away from column A survives */
    Book *fb = book_new(1);
    Sheet *fs = fb->sheets[0];
    size_t fn;
    cell_set_input(fs, 2, 3, "h");
    cell_set_input(fs, 3, 3, "x");
    cell_set_input(fs, 4, 3, "y");
    filter_set(fs, mk_range(2, 2, 4, 4));
    FilterCol *fc = filter_col(fs, 3, 1);
    fc->hide = xmalloc(sizeof(char *));
    fc->hide[0] = xstrdup("y");
    fc->n = 1;
    filter_apply(fs);
    unsigned char *fz = xlsx_write(fb, &fn);
    Book *fr = xlsx_read(fz, fn, err, sizeof err);
    CHECK(fr && fr->sheets[0]->has_filter && row_height(fr->sheets[0], 4) == 0 && row_height(fr->sheets[0], 3) > 0 && fr->sheets[0]->fcols[0].col == 3);
    free(fz);
    book_free(fb);
    if (fr) book_free(fr);
  }
  {                                              /* column widths, also after the book was given another default */
    Book *wb = book_new(1);
    size_t wn;
    col_info(wb->sheets[0], 1, 1)->w = 137;
    wb->sheets[0]->defw = 64;
    unsigned char *wz = xlsx_write(wb, &wn);
    Book *wr = xlsx_read(wz, wn, err, sizeof err);
    CHECK(wr && col_width(wr->sheets[0], 0) == 64 && col_width(wr->sheets[0], 1) == 137 && col_width(wr->sheets[0], 500) == 64);
    free(wz);
    book_free(wb);
    if (wr) book_free(wr);
  }
  /* damaged files must be refused or read, never crash */
  for (size_t i = 0; i < n; i += 7) {
    unsigned char old = z[i];
    z[i] ^= 0x55;
    Book *x = xlsx_read(z, n, err, sizeof err);
    if (x) {
      book_recalc(x);
      book_free(x);
    }
    z[i] = old;
  }
  for (size_t i = 0; i < n; i += 97) {
    Book *x = xlsx_read(z, i, err, sizeof err);
    if (x) book_free(x);
  }
  free(z);
  const char *csv = "a,\"b,\"\"q\"\"\",3\r\n4,,2026/1/2\n";
  Book *k = csv_read(csv, strlen(csv), ',');
  t = k->sheets[0];
  RT(0, 1, "b,\"q\"");
  RT(1, 2, "2026/1/2");
  char *w = csv_write(t, ',', &n);
  is_(__LINE__, w, "a,\"b,\"\"q\"\"\",3\r\n4,,2026/1/2\r\n", "csv");
  free(w);
  book_free(k);
  book_free(r);
  book_free(b);
  for (int i = 0; i < 2; i++) {
    b = sample_book(i ? "budget" : "sales");
    CHECK(b != NULL);
    book_recalc(b);
    for (int m = 0; m < b->nsheet; m++) {
      CellIt it = { 0 };
      for (Cell *x; (x = cell_each(b->sheets[m], &it));) if (x->v.t == T_ERR) {
          char *f = cell_formula(x);
          g_fail++;
          printf("FAIL sample %d %s r%d c%d: %s =%s\n", i, b->sheets[m]->name, x->r + 1, x->c + 1, err_name(x->v.u.e), f ? f : "");
          free(f);
        }
    }
    const char *dir = getenv("SAMPLE_DIR");
    if (dir) {
      char path[600];
      snprintf(path, sizeof path, "%s/%s.xlsx", dir, i ? "budget" : "sales");
      CHECK(book_save(b, 0, path, err, sizeof err));
    }
    book_free(b);
  }
}
static Book *again(Book *b) {                    /* through a file and back */
  size_t n;
  char err[200] = "";
  unsigned char *z = xlsx_write(b, &n);
  Book *r = xlsx_read(z, n, err, sizeof err);
  is_(__LINE__, err, "", "xlsx");
  for (size_t i = 0; i < n; i += 29) {
    unsigned char old = z[i];
    z[i] ^= 0x15;
    Book *x = xlsx_read(z, n, err, sizeof err);
    if (x) {
      book_recalc(x);
      book_free(x);
    }
    z[i] = old;
  }
  free(z);
  if (r) {
    is_(__LINE__, r->lost, "", "lost");
    book_recalc(r);
  }
  return r;
}
static void check_objects(void) {
  IS("F2", "60");
  IS("F3", "Qty");
  IS("F4", "40");
  IS("F5", "4");
  IS("D3", "40");
  IS("F6", "4");
  IS("F7", "60");
  CHECK(S->ntable == 1 && !strcmp(S->tables[0].name, "Fruit") && S->tables[0].g.r1 == 4);
  CHECK(S->nnote == 2 && note_at(S, 1, 0) && !strcmp(note_at(S, 1, 0)->text, "line 1\n<line> 2") && !strcmp(note_at(S, 1, 0)->author, "Me"));
  CHECK(link_at(S, 1, 5) && !strcmp(link_at(S, 1, 5)->url, "https://example.com/?a=1&b=2") && link_at(S, 2, 5) && link_at(S, 2, 5)->url[0] == '#');
  CHECK(S->npic == 2 && S->pics[0].b->n == 67 && S->pics[0].w == 40 && !memcmp(S->pics[1].b->p, S->pics[0].b->p, 67));
  const Valid *v = valid_at(S, 1, 7);
  CHECK(v && v->type == DV_LIST && !strcmp(v->f1, "\"red,green,blue\"") && !strcmp(v->error, "Pick one"));
  char *l = v ? valid_list(S, v, 1, 7) : NULL;
  is_(__LINE__, l ? l : "", "red\ngreen\nblue\n", "list");
  free(l);
  v = valid_at(S, 3, 8);
  CHECK(v && v->type == DV_WHOLE && v->op == DO_BETWEEN && !strcmp(v->f1, "1") && v->blank);
  v = valid_at(S, 1, 9);
  l = v ? valid_list(S, v, 1, 9) : NULL;
  is_(__LINE__, l ? l : "", "apple\npear\napple\nfig\n", "list of a table column");
  free(l);
  CHECK(S->page.landscape && S->page.fit && S->page.fit_h == 0 && S->page.grid && S->page.has_area && S->page.area.r1 == 9 && S->page.rep1 == 1 && fabs(S->page.margin[0] - 0.25) < 1e-9);
}
static const unsigned char g_png[67] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 1, 0, 0, 0, 1, 8, 6, 0, 0, 0, 0x1F, 0x15, 0xC4, 0x89, 0, 0, 0, 10, 'I', 'D', 'A', 'T', 0x78, 0x9C, 0x63, 0, 1, 0, 0, 5, 0, 1, 0x0D, 0x0A, 0x2D, 0xB4, 0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82 };
static void object_tests(void) {
  Book *b0 = B;
  Sheet *s0 = S;
  int w, h;
  B = book_new(2);
  S = B->sheets[0];
  const char *t[][2] = { { "A1", "Name" }, { "B1", "Qty" }, { "C1", "Price" }, { "A2", "apple" }, { "B2", "10" }, { "A3", "pear" }, { "B3", "20" }, { "A4", "apple" }, { "B4", "30" }, { "A5", "fig" }, { "C2", "3" }, { "C3", "2" } };
  for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) set(t[i][0], t[i][1]);
  CHECK(table_add(S, mk_range(0, 0, 4, 3), "Fruit", NULL, 0x4472C4) != NULL);
  CHECK(table_add(S, mk_range(3, 3, 9, 9), NULL, NULL, 0) == NULL);
  IS("D1", "Column4");
  set("D1", "Total");
  table_header_changed(S, &S->tables[0], "Column4", "Total");
  set("D2", "=[@Qty]*Fruit[@Price]");
  set("D3", "=[@Qty]*[@[Price]]");
  set("D5", "=[@Qty]*[@Price]");
  set("F2", "=SUM(Fruit[Qty])");
  set("F3", "=INDEX(Fruit[#Headers],2)");
  set("F4", "=SUMIF(Fruit[Name],\"apple\",Fruit[[#Data],[Qty]])");
  set("F5", "=ROWS(Fruit)");
  set("F6", "=COLUMNS(Fruit[[#All],[Name]:[Total]])");
  set("F7", "=SUBTOTAL(9,Fruit[Qty])");
  note_set(S, 1, 0, "Me", "line 1\n<line> 2");
  note_set(S, 5, 5, "", "日本語");
  link_set(S, mk_range(1, 5, 1, 5), "https://example.com/?a=1&b=2");
  link_set(S, mk_range(2, 5, 2, 5), "#Sheet2!A1");
  CHECK(image_kind(g_png, 67, &w, &h) && w == 1 && h == 1);
  Blob *im = blob_new(g_png, 67, "png");
  im->ref++;
  pic_add(S, im, 10, 200, 40, 30);
  pic_add(S, im, 100, 200, 40, 30);
  Valid v = { .type = DV_LIST, .blank = 1, .f1 = "\"red,green,blue\"", .error = "Pick one" };
  valid_set(S, mk_range(1, 7, 3, 7), &v);
  v = (Valid) {
    .type = DV_WHOLE, .blank = 1, .op = DO_BETWEEN, .f1 = "1", .f2 = "10"
  };
  valid_set(S, mk_range(1, 8, 9, 8), &v);
  v = (Valid) {
    .type = DV_LIST, .f1 = "Fruit[Name]"
  };
  valid_set(S, mk_range(1, 9, 1, 9), &v);
  S->page.landscape = S->page.fit = S->page.grid = S->page.has_area = 1;
  S->page.fit_h = 0;
  S->page.area = mk_range(0, 0, 9, 9);
  S->page.rep0 = 0;
  S->page.rep1 = 1;
  S->page.margin[0] = 0.25;
  book_recalc(B);
  check_objects();
  set("H2", "red");
  CHECK(valid_ok(S, valid_at(S, 1, 7), 1, 7));
  set("H2", "pink");
  CHECK(!valid_ok(S, valid_at(S, 1, 7), 1, 7));
  set("H2", "");
  set("I2", "5");
  CHECK(valid_ok(S, valid_at(S, 1, 8), 1, 8));
  set("I2", "5.5");
  CHECK(!valid_ok(S, valid_at(S, 1, 8), 1, 8));
  set("I2", "11");
  CHECK(!valid_ok(S, valid_at(S, 1, 8), 1, 8));
  set("I2", "");
  Book *r = again(B), *keep = B;
  if (r) {
    B = r;
    S = B->sheets[0];
    check_objects();
    book_free(r);
  }
  B = keep;
  S = B->sheets[0];
  Doc d;
  doc_init(&d, B);
  doc_begin_full(&d);
  insert_cells(d.b, d.b->sheets[0], 1, 0, 2);
  insert_cells(d.b, d.b->sheets[0], 0, 0, 1);
  doc_end(&d);
  book_recalc(d.b);
  S = d.b->sheets[0];
  IS("G4", "60");
  IS("G9", "60");
  CHECK(note_at(S, 3, 1) && link_at(S, 3, 6) && valid_at(S, 3, 8) && S->tables[0].g.r0 == 2 && S->page.area.r1 == 11);
  doc_begin_full(&d);
  range_copy(S, mk_range(3, 0, 5, 9), d.b->sheets[1], 0, 0, PASTE_ALL, 0, 0);
  doc_end(&d);
  CHECK(note_at(d.b->sheets[1], 0, 1) && link_at(d.b->sheets[1], 0, 6) && valid_at(d.b->sheets[1], 0, 8));
  doc_begin_full(&d);
  delete_cells(d.b, S, 1, 4, 1);
  doc_end(&d);
  book_recalc(d.b);
  IS("G4", "40");
  CHECK(S->tables[0].g.r1 == 5);
  doc_undo(&d);
  S = d.b->sheets[0];
  IS("G4", "60");
  doc_undo(&d);
  CHECK(!d.b->sheets[1]->nnote);
  doc_undo(&d);
  B = d.b;
  S = B->sheets[0];
  check_objects();
  /* a table takes in what is typed below it, with its formulas */
  set("B6", "40");
  w = table_would_grow(S, 5, 1);
  CHECK(w == 1);
  if (w) table_grow(S, w, 5, 1);
  book_recalc(B);
  IS("F2", "100");
  IS("D6", "0");
  CHECK(table_rename(S, &S->tables[0], "Food"));
  book_recalc(B);
  IS("F2", "100");
  char *e = cell_edit_text(S, 1, 5);
  is_(__LINE__, e, "=SUM(Food[Qty])", "renamed");
  free(e);
  /* pivot reports */
  const char *q[] = { "Region|Item|Units|When", "North|pen|5|1", "South|pen|7|2", "North|ink|2|1", "East|pen|1|2", "South|ink|4|1", "North|pen|6|2" };
  S = B->sheets[1];
  for (int i = 0; i < 7; i++) {
    char row[64], *p = row;
    strcpy(row, q[i]);
    for (int c = 0; c < 4; c++) {
      char *z = strchr(p, '|');
      if (z) *z = 0;
      cell_set_input(S, i, c, p);
      p = z ? z + 1 : p;
    }
  }
  int k = pivot_add(S, "A1:D7", 0, 5);
  Pivot *p = &S->pivots[k];
  pivot_field_set(&p->f[0], "Region", PW_ROW, 0);
  pivot_field_set(&p->f[1], "Item", PW_COL, 0);
  pivot_field_set(&p->f[2], "Units", PW_VALUE, PA_SUM);
  const char *why = pivot_refresh(S, k);
  is_(__LINE__, why ? why : "", "", "pivot");
  IS("F1", "Sum of Units");
  IS("G1", "Item");
  IS("F2", "Region");
  IS("G2", "ink");
  IS("H2", "pen");
  IS("I2", "Grand Total");
  IS("F3", "East");
  IS("G3", "");
  IS("H3", "1");
  IS("G4", "2");
  IS("H4", "11");
  IS("I5", "11");
  IS("F6", "Grand Total");
  IS("I6", "25");
  CHECK(p->out.r1 == 5 && p->out.c1 == 8);
  p->f[2].where = 0;
  pivot_field_set(&p->f[1], "Item", PW_ROW, 0);
  pivot_field_set(&p->f[3], "Units", PW_VALUE, PA_AVERAGE);
  pivot_field_set(&p->f[4], "Units", PW_VALUE, PA_COUNT);
  pivot_field_set(&p->f[5], "When", PW_FILTER, 0);
  p->f[5].hide = xmalloc(sizeof(char *));
  p->f[5].hide[p->f[5].nhide++] = str_ref("2");
  why = pivot_refresh(S, k);
  is_(__LINE__, why ? why : "", "", "pivot 2");
  IS("F1", "When");
  IS("G1", "(1 hidden)");
  IS("F3", "Region");
  IS("H3", "Average of Units");
  IS("F4", "North");
  IS("G4", "ink");
  IS("H4", "2");
  IS("F5", "");
  IS("G5", "pen");
  IS("H6", "3.5");
  IS("F6", "North Total");
  IS("I6", "2");
  IS("F9", "Grand Total");
  IS("I9", "3");
  set("L1", "x");
  set("F20", "y");
  cell_set_val(S, 7, 2, v_num(3));
  set("H10", "block");
  p->f[5].where = 0;
  why = pivot_refresh(S, k);
  CHECK(why != NULL);
  set("H10", "");
  why = pivot_refresh(S, k);
  CHECK(!why);
  r = again(B);
  keep = B;
  if (r) {
    B = r;
    S = B->sheets[1];
    CHECK(S->npivot == 1 && S->pivots[0].f[0].where == PW_ROW && !strcmp(S->pivots[0].f[0].name, "Region"));
    if (S->npivot) {
      set("C2", "100");
      CHECK(!pivot_refresh(S, 0));
      book_recalc(B);
      IS("H5", "53");
    }
    book_free(r);
  }
  B = keep;
  S = B->sheets[1];
  pivot_remove(S, 0, 0);
  IS("F3", "");
  CHECK(!S->npivot);
  d.b = B;
  doc_free(&d);
  B = b0;
  S = s0;
}
#endif
static void markdown_tests(void) {
  Book *keep = B;
  Sheet *ks = S;
  size_t n;
  char err[200];
  const char *doc = "---\nmarp: true\ntheme: gaia\n---\n\n# Sales *2026*\n\n<!-- say hello -->\n<!-- _class: lead -->\n\n| Item | Qty | Note |\n| :--- | ---: | :-: |\n| **Pen** | 1,200 | a\\|b |\n| [Ink](https://example.com/x \"t\") | =1+2 | `=1+2` |\n| == | 50% | x<br>y |\n\n---\n\n## Next: steps\n\n- one\n  - two\n- [x] done\n1. first\n\n```\n| a | b |\n---\n```\n";
  B = md_read(doc, strlen(doc));
  S = B->sheets[0];
  book_recalc(B);
  CHECK(B->nsheet == 2);
  is_(__LINE__, S->name, "Sales 2026", "slide name");
  IS("A1", "Sales 2026");
  IS("A3", "Item");
  IS("A4", "Pen");
  IS("B4", "1,200");
  IS("C4", "a|b");
  IS("A5", "Ink");
  IS("B5", "3");
  IS("C5", "=1+2");
  IS("A6", "==");
  IS("B6", "50%");
  IS("C6", "x\ny");
  CHECK(cell_style(S, 3, 0)->bold && cell_style(S, 0, 0)->size == 24 && cell_style(S, 3, 1)->halign == HA_RIGHT && cell_style(S, 3, 2)->halign == HA_CENTER);
  CHECK(link_at(S, 4, 0) && !strcmp(link_at(S, 4, 0)->url, "https://example.com/x"));
  CHECK(note_at(S, 0, 0) && !strcmp(note_at(S, 0, 0)->text, "say hello"));
  S = B->sheets[1];
  is_(__LINE__, S->name, "Next  steps", "slide 2");
  IS("A3", "\xE2\x80\xA2 one");
  IS("A4", "\xE2\x80\xA2 two");
  CHECK(cell_style(S, 3, 0)->indent == 1);
  IS("A5", "\xE2\x98\x91 done");
  IS("A6", "1. first");
  IS("A8", "| a | b |");
  IS("A9", "---");
  {
    char *k = md_write(B, 1, NULL, &n);
    CHECK(strstr(k, "- \xE2\x98\x91 done"));
    Book *q = md_read(k, n);
    char *e = cell_edit_text(q->sheets[1], 4, 0);
    is_(__LINE__, e, "\xE2\x98\x91 done", "check box");
    free(e);
    book_free(q);
    free(k);
  }
  /* what is written reads back the same */
  char *m = md_write(B, 0, NULL, &n);
  Book *r = md_read(m, n);
  book_recalc(r);
  CHECK(strstr(m, "| **Pen** | 1,200 | a\\|b |") && strstr(m, "[Ink](<https://example.com/x>)") && strstr(m, "x<br>y") && strstr(m, "  - two") && strstr(m, "- [x] done"));
  char *m2 = md_write(r, 0, NULL, NULL);
  Book *r2 = md_read(m2, strlen(m2));
  char *m3 = md_write(r2, 0, NULL, NULL);
  is_(__LINE__, m3, m2, "stable");
  free(m2);
  free(m3);
  book_free(r2);
  book_free(r);
  free(m);
  book_free(B);
  B = book_new(1);
  S = B->sheets[0];
  Range g;
  CHECK(md_paste(S, 1, 1, "a | b\n--|--\n1 | *x*\n2 |\n\nafter", &g) && g.r0 == 1 && g.c0 == 1 && g.r1 == 3 && g.c1 == 2);
  IS("B2", "a");
  IS("C3", "x");
  IS("B4", "2");
  IS("B5", "");
  CHECK(!md_paste(S, 0, 0, "a | b\nc | d", NULL) && !md_paste(S, 0, 0, "a\tb", NULL) && !md_paste(S, 0, 0, "", NULL) && !md_paste(S, 0, 0, "|", NULL));
  m = md_range(S, mk_range(1, 1, 3, 2));
  is_(__LINE__, m, "| a | b |\n| ---: | --- |\n| 1 | *x* |\n| 2 |  |\n", "range");
  free(m);
  book_free(B);
  B = sample_book("sales");
  book_recalc(B);
  m = md_write(B, 1, NULL, &n);
  CHECK(!strncmp(m, "---\nmarp: true\n", 15) && strstr(m, "\n---\n\n# Orders") && strstr(m, "| North |"));
  int slides = 0;
  for (char *p = m; (p = strstr(p, "\n---\n\n#")); p++) slides++;
  r = md_read(m, n);
  CHECK(r->nsheet == slides);
  book_free(r);
  uint32_t seed = 7;
  for (int i = 0; i < 3000; i++) {                               /* damaged text must not crash */
    const char *src = i % 3 ? doc : m;
    size_t k = strlen(src);
    if (k > 1500) k = 1500;
    char *t = xstrndup(src, k);
    for (int q = 0; q < 8; q++) {
      seed = seed * 1664525 + 1013904223;
      t[(seed >> 8) % k] = "|-`*[]()<>!#\\\n~&_: "[(seed >> 3) % 20];
    }
    Book *x = md_read(t, k);
    char *o = md_write(x, i & 1, NULL, NULL);
    free(o);
    book_free(x);
    free(t);
  }
  free(m);
  book_free(B);
  /* protection */
  B = book_new(1);
  S = B->sheets[0];
  set("A1", "1");
  set("B1", "=A1*2");
  Style st = *cell_style(S, 0, 0);
  st.unlocked = 1;
  cell_set_style(S, 0, 0, &st);
  st = *cell_style(S, 0, 1);
  st.conceal = 1;
  cell_set_style(S, 0, 1, &st);
  CHECK(!cells_locked(S, mk_range(0, 0, 5, 5)));
  sheet_protect(S, "p\xC3\xA4ss \xE8\xA1\xA8", PR_DEFAULT & ~(1u << PR_SORT));
  CHECK(!cells_locked(S, mk_range(0, 0, 0, 0)) && cells_locked(S, mk_range(0, 0, 0, 1)) && cells_locked(S, mk_range(0, 0, MAX_ROWS - 1, 0)));
  CHECK(sheet_password_ok(S, "p\xC3\xA4ss \xE8\xA1\xA8") == 1 && !sheet_password_ok(S, "x") && !sheet_password_ok(S, ""));
  unsigned char *z = xlsx_write(B, &n);
  r = xlsx_read(z, n, err, sizeof err);
  free(z);
  CHECK(r != NULL);
  if (r) {
    Sheet *q = r->sheets[0];
    CHECK(q->prot.on && q->prot.deny == S->prot.deny && !strcmp(q->prot.hash, S->prot.hash) && q->prot.spin == 100000 && !*r->lost && cell_style(q, 0, 0)->unlocked && cell_style(q, 0, 1)->conceal && sheet_password_ok(q, "p\xC3\xA4ss \xE8\xA1\xA8") == 1);
    book_free(r);
  }
  memset(&S->prot, 0, sizeof S->prot);
  S->prot.on = 1;
  strcpy(S->prot.hash, "83AF");
  CHECK(sheet_password_ok(S, "password") == 1 && !sheet_password_ok(S, "Password"));
  strcpy(S->prot.alg, "MD4");
  CHECK(sheet_password_ok(S, "password") == -1);
  /* the example of a known implementation: salt "AAAAAAAAAAAAAAAAAAAAAA==", 1000 rounds, "secret" */
  memset(&S->prot, 0, sizeof S->prot);
  S->prot.on = 1;
  strcpy(S->prot.alg, "SHA-512");
  S->prot.spin = 1000;
  strcpy(S->prot.salt, "AAAAAAAAAAAAAAAAAAAAAA==");
  strcpy(S->prot.hash, "/4SqaU9GMHeG5DEzS3VQLYRR0cs6Muc/c0oD2bZWmoo2tCf9nAzUzL5D0d+YS1gzRv261k4l6f2gKLVAk8Mzfg==");
  CHECK(sheet_password_ok(S, "secret") == 1);
  book_free(B);
  B = keep;
  S = ks;
}
#ifndef NO_FILES
/* A small .xls made by hand: one FAT sector, the directory, one stream. */
static uint8_t g_x[65536];
static size_t g_xn;
static void x8(int v) {
  g_x[g_xn++] = (uint8_t)v;
}
static void x16(int v) {
  x8(v);
  x8(v >> 8);
}
static void x32(uint32_t v) {
  x16((int)(v & 0xFFFF));
  x16((int)(v >> 16));
}
static void xf64(double d) {
  memcpy(g_x + g_xn, &d, 8);
  g_xn += 8;
}
static void xs(const char *s) {
  while (*s) x8(*s++);
}
static size_t xrec(int id) {                       /* xend() fills in the length */
  x16(id);
  x16(0);
  return g_xn;
}
static void xend(size_t at) {
  g_x[at - 2] = (uint8_t)(g_xn - at);
  g_x[at - 1] = (uint8_t)((g_xn - at) >> 8);
}
#define XREC(id, ...) do { size_t at_ = xrec(id); __VA_ARGS__; xend(at_); } while (0)
static void xcell(int r, int c, int xf) {
  x16(r);
  x16(c);
  x16(xf);
}
static void xfml(int r, int c, double v, int n) {  /* the head of a formula with n bytes */
  xcell(r, c, 0);
  xf64(v);
  x16(0);
  x32(0);
  x16(n);
}
static void xbof(int kind) {
  XREC(0x809, x16(0x600); x16(kind); x32(0); x32(0); x32(0));
}
/* What only shows on paper or in other programs stays in the file. */
static void paper_tests(void) {
  Book *b = book_new(1), *r;
  Sheet *s = b->sheets[0];
  Style st = *cell_style(s, 0, 0);
  char err[200] = "";
  st.font = (uint16_t)font_id("Meiryo UI");
  st.shrink = 1;
  st.border[SIDE_B] = BS_HAIR;
  cell_set_style(s, 1, 1, &st);
  row_info(s, 4, 1)->brk = 1;
  s->page.middle = 1;
  CHECK(print_range(s).r1 == 1 && print_range(s).c1 == 1 && used_range(s).r1 < 0);
  size_t n;
  unsigned char *z = xlsx_write(b, &n);
  r = xlsx_read(z, n, err, sizeof err);
  free(z);
  book_free(b);
  CHECK(r != NULL);
  if (!r) return;
  s = r->sheets[0];
  is_(__LINE__, font_name(cell_style(s, 1, 1)->font), "Meiryo UI", "font");
  CHECK(cell_style(s, 1, 1)->shrink && cell_style(s, 1, 1)->border[SIDE_B] == BS_HAIR);
  CHECK(s->nrows > 4 && s->rows[4].brk && s->page.middle);
  book_free(r);
}
static void xls_tests(void) {
  char err[200] = "", q[200];
  size_t pos[2], base = 1536;                      /* sectors: 0 FAT, 1 directory, 2- stream */
  memset(g_x, 0, sizeof g_x);
  g_xn = base;
  xbof(5);
  XREC(0x31, x16(220); x16(2); x16(0x7FFF); x16(700); x16(0); x32(0); x8(5); x8(0); xs("Arial"));
  XREC(0x31, x16(400); x16(0); x16(10); x16(400); x16(0); x32(0); x8(5); x8(0); xs("Arial"));
  for (int i = 0; i < 2; i++) XREC(0xE0, x16(i); x16(i ? 56 : 0); x16(1); x16(i ? 0x12 : 0x20); x16(0); x16(i ? 0x0021 : 0); x16(0); x32(i ? 1u << 26 : 0); x16(i ? 13 | 65 << 7 : 0));
  for (int i = 0; i < 2; i++) {
    pos[i] = g_xn + 4;
    XREC(0x85, x32(0); x16(0); x8(i ? 6 : 1); x8(0); xs(i ? "My tab" : "A"));
  }
  XREC(0x1AE, x16(2); x16(0x401));
  XREC(0x17, x16(1); x16(0); x16(1); x16(1));
  XREC(0x18, x16(0); x8(0); x8(4); x16(7); x32(0); x32(0); x8(0); xs("rate"); x8(0x3A); x16(0); x16(0); x16(0));
  XREC(0xFC, x32(2); x32(2); x16(5); x8(0); xs("Hello"); x16(4); x8(1); x16(0x65E5); x16(0x672C));
  XREC(0x3C, x8(0); xs("ok"));                     /* goes on with narrow letters */
  XREC(0x0A, (void)0);
  for (int i = 0; i < 2; i++) {
    uint32_t p = (uint32_t)(g_xn - base);
    memcpy(g_x + pos[i], &p, 4);
    xbof(0x10);
    if (i) XREC(0x203, xcell(0, 0, 0); xf64(2.5));
    else {
      XREC(0x7D, x16(1); x16(1); x16(20 * 256); x16(0); x16(0); x16(0));
      XREC(0x208, x16(2); x16(0); x16(4); x16(600); x32(0); x32(0x40));
      XREC(0xFD, xcell(0, 0, 0); x32(0));
      XREC(0xFD, xcell(0, 1, 0); x32(1));
      XREC(0xBD, x16(1); x16(0); x16(0); x32(3 << 2 | 2); x16(0); x32(450 << 2 | 3); x16(1));
      XREC(0x203, xcell(2, 0, 1); xf64(46380));
      XREC(0x06, xfml(3, 0, 7.5, 12); x8(0x44); x16(1); x16(0xC000); x8(0x44); x16(1); x16(0xC001); x8(0x03); x8(0x15));
      XREC(0x06, xfml(3, 1, 7.5, 11); x8(0x1E); x16(3); x8(0x23); x16(1); x16(0); x8(0x05); x8(0x12); x8(0x15));
      for (int k = 0; k < 2; k++) {                /* =A2*2 and one row lower */
        XREC(0x06, xfml(4 + k, 0, 0, 5); x8(1); x16(4); x16(0));
        if (!k) XREC(0x4BC, x16(4); x16(5); x8(0); x8(0); x16(0); x16(9); x8(0x4C); x16(0xFFFD); x16(0xC000); x8(0x1E); x16(2); x8(0x05));
      }
      XREC(0x06, xfml(6, 0, 0, 13); x8(0x25); x16(1); x16(1); x16(0xC000); x16(0xC001); x8(0x42); x8(1); x16(4));
      XREC(0x205, xcell(7, 0, 0); x8(0x2A); x8(1));
      XREC(0xE5, x16(1); x16(8); x16(9); x16(0); x16(1));
    }
    XREC(0x0A, (void)0);
  }
  size_t size = 60 * 512, end = base + size;       /* padded, so that it is no mini stream */
  CHECK(g_xn < end);
  uint8_t *h = g_x;
  g_xn = 0;
  x32(0xE011CFD0);
  x32(0xE11AB1A1);
  g_xn = 24;
  x32(0x0003003E);
  x32(0x0009FFFE);
  h[32] = 6;
  h[44] = 1;                                       /* one FAT sector, number 0 */
  h[48] = 1;
  h[57] = 0x10;
  memset(h + 60, 0xFF, 4);
  memset(h + 68, 0xFF, 4);
  memset(h + 80, 0xFF, 432);
  g_xn = 512;
  x32(0xFFFFFFFD);
  x32(0xFFFFFFFE);
  for (int i = 2; i < 62; i++) x32(i == 61 ? 0xFFFFFFFE : (uint32_t)i + 1);
  while (g_xn < 1024) x32(0xFFFFFFFF);
  static const char *const nm[2] = { "Root Entry", "Workbook" };
  for (int i = 0; i < 2; i++) {
    uint8_t *d = h + 1024 + 128 * i;
    size_t n = strlen(nm[i]);
    for (size_t k = 0; k < n; k++) d[2 * k] = (uint8_t)nm[i][k];
    d[64] = (uint8_t)(2 * n + 2);
    d[66] = i ? 2 : 5;
    g_xn = 1024 + 128 * (size_t)i + 116;
    x32(i ? 2 : 0xFFFFFFFE);
    x32(i ? (uint32_t)size : 0);
  }
  Book *r = xlsx_read(g_x, end, err, sizeof err);
  if (!r) {
    printf("FAIL xls: %s\n", err);
    g_fail++;
    return;
  }
  for (int pass = 0; pass < 2; pass++) {           /* then once more as .xlsx */
    book_recalc(r);
    CHECK(r->nsheet == 2 && !*r->lost);
    is_(__LINE__, r->sheets[1]->name, "My tab", "sheet name");
    Sheet *t = r->sheets[0];
#define XT(rr, cc, w) do { cell_display(t, rr, cc, q, sizeof q, NULL); is_(__LINE__, q, w, "xls"); } while (0)
    XT(0, 0, "Hello");
    XT(0, 1, "日本ok");
    XT(1, 0, "3");
    XT(1, 1, "4.5");
    XT(2, 0, "12月24日");
    XT(3, 0, "7.5");
    XT(3, 1, "7.5");
    XT(4, 0, "6");
    XT(5, 0, "92760");
    XT(6, 0, "7.5");
    XT(7, 0, "#N/A");
#undef XT
    const Style *st = cell_style(t, 2, 0);
    CHECK(st->size == 20 && st->fill == 0xFFFF00 && st->color == 0xFF0000 && !st->bold && st->halign == HA_CENTER && st->border[SIDE_L] == BS_THIN && st->border[SIDE_R] == BS_MEDIUM);
    CHECK(cell_style(t, 0, 0)->bold && cell_style(t, 0, 0)->italic);
    CHECK(t->nmerge == 1 && t->merges[0].r1 == 9 && row_height(t, 2) == 40 && col_width(t, 1) == 160);
    if (pass) break;
    size_t n;
    unsigned char *z = xlsx_write(r, &n);
    book_free(r);
    r = xlsx_read(z, n, err, sizeof err);
    free(z);
    CHECK(r);
    if (!r) return;
  }
  book_free(r);
  for (size_t i = 0; i < end; i += i < 4096 ? 7 : 601) {      /* damaged files */
    uint8_t keep = g_x[i];
    g_x[i] ^= 0xFF;
    Book *w = xlsx_read(g_x, end, err, sizeof err);
    if (w) {
      book_recalc(w);
      book_free(w);
    }
    g_x[i] = keep;
    if ((w = xlsx_read(g_x, i, err, sizeof err))) book_free(w);
  }
  CHECK(!book_save(B, 0, "never.xls", err, sizeof err));
}
/* A zip file of plain (stored) texts: name, text, name, text ..., NULL. */
static unsigned char *pack(const char *const *t, size_t *len) {
  static unsigned char z[40000];
  unsigned char *p = z, dir[4000], *q = dir;
  int k = 0;
#define P2(p, v) (*p++ = (unsigned char)(v), *p++ = (unsigned char)((v) >> 8))
#define P4(p, v) (P2(p, (v) & 0xFFFF), P2(p, (v) >> 16))
  for (; t[0]; t += 2, k++) {
    size_t at = (size_t)(p - z), nn = strlen(t[0]), n = strlen(t[1]);
    uint32_t crc = ~0u;
    for (size_t i = 0; i < n; i++) {
      crc ^= (unsigned char)t[1][i];
      for (int b = 0; b < 8; b++) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
    }
    crc = ~crc;
    P4(p, 0x04034B50u); P2(p, 20); P4(p, 0); P4(p, 0); P4(p, crc); P4(p, n); P4(p, n); P2(p, nn); P2(p, 0);
    memcpy(p, t[0], nn); p += nn;
    memcpy(p, t[1], n); p += n;
    P4(q, 0x02014B50u); P2(q, 20); P2(q, 20); P4(q, 0); P4(q, 0); P4(q, crc); P4(q, n); P4(q, n); P2(q, nn); P4(q, 0); P4(q, 0); P4(q, 0); P4(q, at);
    memcpy(q, t[0], nn); q += nn;
  }
  size_t at = (size_t)(p - z), n = (size_t)(q - dir);
  memcpy(p, dir, n); p += n;
  P4(p, 0x06054B50u); P4(p, 0); P2(p, k); P2(p, k); P4(p, n); P4(p, at); P2(p, 0);
  *len = (size_t)(p - z);
  return z;
}

/* What a printed page needs from the file: line kinds, tints, palette, rotation, looks inside a text, header and footer.
 * All of it is there after opening and again after saving. */
static void look_tests(void) {
  static const char *const parts[] = {
    "[Content_Types].xml",
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/><Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/><Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/></Types>",
    "_rels/.rels",
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>",
    "xl/workbook.xml",
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><sheets><sheet name=\"A\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>",
    "xl/_rels/workbook.xml.rels",
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/><Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/></Relationships>",
    "xl/styles.xml",
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><fonts count=\"2\"><font><sz val=\"11\"/><name val=\"Arial\"/></font><font><sz val=\"24\"/><name val=\"Arial\"/></font></fonts>"
    "<fills count=\"4\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill><fill><patternFill patternType=\"solid\"><fgColor rgb=\"FF4472C4\" tint=\"0.5\"/></patternFill></fill><fill><patternFill patternType=\"solid\"><fgColor indexed=\"9\"/></patternFill></fill></fills>"
    "<borders count=\"15\"><border/>"
    "<border><left/><right/><top/><bottom style=\"thin\"><color indexed=\"8\"/></bottom><diagonal/></border>"
    "<border><left/><right/><top/><bottom style=\"medium\"><color indexed=\"8\"/></bottom><diagonal/></border>"
    "<border><left/><right/><top/><bottom style=\"thick\"><color indexed=\"8\"/></bottom><diagonal/></border>"
    "<border><left/><right/><top/><bottom style=\"dashed\"><color indexed=\"8\"/></bottom><diagonal/></border>"
    "<border><left/><right/><top/><bottom style=\"double\"><color indexed=\"8\"/></bottom><diagonal/></border>"
    "<border><left/><right/><top/><bottom style=\"hair\"><color indexed=\"8\"/></bottom><diagonal/></border>"
    "<border><left/><right/><top/><bottom style=\"dotted\"><color indexed=\"8\"/></bottom><diagonal/></border>"
    "<border><left/><right/><top/><bottom style=\"mediumDashed\"><color indexed=\"8\"/></bottom><diagonal/></border>"
    "<border><left/><right/><top/><bottom style=\"dashDot\"><color indexed=\"8\"/></bottom><diagonal/></border>"
    "<border><left/><right/><top/><bottom style=\"mediumDashDot\"><color indexed=\"8\"/></bottom><diagonal/></border>"
    "<border><left/><right/><top/><bottom style=\"dashDotDot\"><color indexed=\"8\"/></bottom><diagonal/></border>"
    "<border><left/><right/><top/><bottom style=\"mediumDashDotDot\"><color indexed=\"8\"/></bottom><diagonal/></border>"
    "<border><left/><right/><top/><bottom style=\"slantDashDot\"><color indexed=\"8\"/></bottom><diagonal/></border>"
    "<border diagonalUp=\"1\" diagonalDown=\"1\"><left/><right/><top/><bottom/><diagonal style=\"thin\"><color rgb=\"FF00AA00\"/></diagonal></border></borders><cellXfs count=\"20\"><xf fontId=\"0\" fillId=\"0\" borderId=\"0\"/><xf fontId=\"0\" fillId=\"0\" borderId=\"1\" applyBorder=\"1\"/><xf fontId=\"0\" fillId=\"0\" borderId=\"2\" applyBorder=\"1\"/><xf fontId=\"0\" fillId=\"0\" borderId=\"3\" applyBorder=\"1\"/><xf fontId=\"0\" fillId=\"0\" borderId=\"4\" applyBorder=\"1\"/><xf fontId=\"0\" fillId=\"0\" borderId=\"5\" applyBorder=\"1\"/><xf fontId=\"0\" fillId=\"0\" borderId=\"6\" applyBorder=\"1\"/><xf fontId=\"0\" fillId=\"0\" borderId=\"7\" applyBorder=\"1\"/><xf fontId=\"0\" fillId=\"0\" borderId=\"8\" applyBorder=\"1\"/><xf fontId=\"0\" fillId=\"0\" borderId=\"9\" applyBorder=\"1\"/><xf fontId=\"0\" fillId=\"0\" borderId=\"10\" applyBorder=\"1\"/><xf fontId=\"0\" fillId=\"0\" borderId=\"11\" applyBorder=\"1\"/><xf fontId=\"0\" fillId=\"0\" borderId=\"12\" applyBorder=\"1\"/><xf fontId=\"0\" fillId=\"0\" borderId=\"13\" applyBorder=\"1\"/><xf fontId=\"0\" fillId=\"0\" borderId=\"14\" applyBorder=\"1\"/>"
    "<xf fontId=\"0\" fillId=\"2\" borderId=\"0\" applyFill=\"1\"/><xf fontId=\"0\" fillId=\"3\" borderId=\"0\" applyFill=\"1\"/>"
    "<xf fontId=\"0\" fillId=\"0\" borderId=\"0\" applyAlignment=\"1\"><alignment textRotation=\"90\"/></xf><xf fontId=\"0\" fillId=\"0\" borderId=\"0\" applyAlignment=\"1\"><alignment textRotation=\"255\" horizontal=\"distributed\"/></xf><xf fontId=\"1\" fillId=\"0\" borderId=\"0\" applyFont=\"1\"/></cellXfs>"
    "<colors><indexedColors><rgbColor rgb=\"00000000\"/><rgbColor rgb=\"00FFFFFF\"/><rgbColor rgb=\"00FF0000\"/><rgbColor rgb=\"0000FF00\"/><rgbColor rgb=\"000000FF\"/><rgbColor rgb=\"00FFFF00\"/><rgbColor rgb=\"00FF00FF\"/><rgbColor rgb=\"0000FFFF\"/><rgbColor rgb=\"00000000\"/><rgbColor rgb=\"00123456\"/></indexedColors></colors></styleSheet>",
    "xl/worksheets/sheet1.xml",
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetFormatPr defaultRowHeight=\"15\"/><sheetData>"
    "<row r=\"1\"><c r=\"A1\" s=\"1\"/><c r=\"B1\" s=\"2\"/><c r=\"C1\" s=\"3\"/><c r=\"D1\" s=\"4\"/><c r=\"E1\" s=\"5\"/><c r=\"F1\" s=\"6\"/><c r=\"G1\" s=\"7\"/><c r=\"H1\" s=\"8\"/><c r=\"I1\" s=\"9\"/><c r=\"J1\" s=\"10\"/><c r=\"K1\" s=\"11\"/><c r=\"L1\" s=\"12\"/><c r=\"M1\" s=\"13\"/><c r=\"N1\" s=\"14\"/></row>"
    "<row r=\"2\"><c r=\"A2\" s=\"15\"/><c r=\"B2\" s=\"16\"/><c r=\"C2\" s=\"17\"/><c r=\"D2\" s=\"18\"/></row>"
    "<row r=\"3\" ht=\"15\"><c r=\"A3\" s=\"19\" t=\"inlineStr\"><is><t>big</t></is></c></row>"
    "<row r=\"4\" ht=\"15\" customHeight=\"1\"><c r=\"A4\" s=\"19\" t=\"inlineStr\"><is><t>big</t></is></c></row>"
    "<row r=\"5\"><c r=\"A5\" t=\"inlineStr\"><is><r><t>ab</t></r><r><rPr><b/><sz val=\"8\"/><color rgb=\"FFFF0000\"/><rFont val=\"Arial\"/></rPr><t>cd</t></r><r><rPr><vertAlign val=\"superscript\"/><sz val=\"11\"/><rFont val=\"Arial\"/></rPr><t>2</t></r></is></c></row>"
    "</sheetData><pageMargins left=\"0.5\" right=\"0.5\" top=\"1\" bottom=\"1\" header=\"0.25\" footer=\"0.75\"/><headerFooter><oddHeader>&amp;L&amp;F&amp;C&amp;\"Arial,Bold\"&amp;14Title</oddHeader><oddFooter>&amp;P / &amp;N</oddFooter></headerFooter></worksheet>", NULL
  };
  char err[200] = "";
  size_t n;
  unsigned char *z = pack(parts, &n);
  Book *b = xlsx_read(z, n, err, sizeof err);
  CHECK(b != NULL);
  if (!b) {
    printf("%s\n", err);
    return;
  }
  for (int pass = 0; pass < 2; pass++) {
    Sheet *s = b->sheets[0];
    static const uint8_t kind[] = {BS_THIN, BS_MEDIUM, BS_THICK, BS_DASHED, BS_DOUBLE, BS_HAIR, BS_DOTTED, BS_MDASHED, BS_DASHDOT, BS_MDASHDOT, BS_DASHDOTDOT, BS_MDASHDOTDOT, BS_SLANT};
    for (int i = 0; i < 13; i++) CHECK(cell_style(s, 0, i)->border[SIDE_B] == kind[i] && !cell_style(s, 0, i)->border[SIDE_L]);
    CHECK((cell_style(s, 0, 13)->diag & 3) == 3 && cell_style(s, 0, 13)->diag >> 2 == BS_THIN && cell_style(s, 0, 13)->dcolor == 0x00AA00);
    uint32_t f = cell_style(s, 1, 0)->fill;                          /* half way to white, the hue stays */
    CHECK(abs((int)(f >> 16) - 0xA1) <= 2 && abs((int)(f >> 8 & 255) - 0xB8) <= 2 && abs((int)(f & 255) - 0xE1) <= 2);
    CHECK(cell_style(s, 1, 1)->fill == 0x123456);
    CHECK(cell_style(s, 1, 2)->rot == 90 && cell_style(s, 1, 3)->rot == 255 && cell_style(s, 1, 3)->halign == HA_SPREAD);
    CHECK(s->rows[3].fixed && !s->rows[2].fixed && row_height(s, 3) == 20);
    const Rich *r = rich_text(cell_style(s, 4, 0), "abcd2");
    CHECK(r && !rich_text(cell_style(s, 4, 0), "abcd3"));
    int bold = -1, up = -1;
    for (int i = 0; r && i < r->n; i++) {
      if (r->run[i].bold && r->run[i].color == 0xFF0000 && r->run[i].size == 8) bold = r->run[i].at;
      if (r->run[i].raise == 1) up = r->run[i].at;
    }
    CHECK(bold == 2 && up == 4);
    CHECK(fabs(s->page.edge[0] - 0.25) < 1e-6 && fabs(s->page.edge[1] - 0.75) < 1e-6);
    CHECK(s->page.hf[0] && !strcmp(s->page.hf[0], "&L&F&C&\"Arial,Bold\"&14Title") && s->page.hf[1] && !strcmp(s->page.hf[1], "&P / &N"));
    if (pass) break;
    z = xlsx_write(b, &n);
    book_free(b);
    b = xlsx_read(z, n, err, sizeof err);
    free(z);
    CHECK(b != NULL);
    if (!b) return;
  }
  book_free(b);
  b = book_new(1);                                                   /* dates in Japanese years */
  char q[64];
  cell_set_input(b->sheets[0], 0, 0, "=DATEVALUE(\"H24.4.1\")");
  cell_set_input(b->sheets[0], 1, 0, "=DATEVALUE(\"平成24年4月1日\")");
  book_recalc(b);
  for (int i = 0; i < 2; i++) {
    cell_display(b->sheets[0], i, 0, q, sizeof q, NULL);
    is_(__LINE__, q, "41000", "era");
  }
  book_free(b);
}
#endif
int main(void) {
  B = book_new(1);
  S = B->sheets[0];
  formats();
  formulas();
  sheet_tests();
  undo_tests();
  sort_tests();
#ifndef NO_FILES
  file_tests();
  object_tests();
  markdown_tests();
  xls_tests();
  paper_tests();
  look_tests();
#endif
  book_free(B);
  printf("%d checks, %d failed\n", g_run, g_fail);
  return g_fail != 0;
}
