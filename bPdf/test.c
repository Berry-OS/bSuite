/* bPdf editor form regression test. SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bpdf_core.h"

int main(void)
{
  FILE *fp = fopen("widgets.pdf", "rb");
  unsigned char buf[16384];
  assert(fp);
  size_t n = fread(buf, 1, sizeof buf, fp);
  fclose(fp);
  BpDoc *d = bp_doc_open(buf, n, "", NULL, 0, NULL);
  BpWidget f;
  double r[4];
  assert(d && bp_doc_widget_rect(d, 0, 0, r) && r[0] == 100 && r[1] == 80);
  assert(!bp_doc_widget_rect(d, 0, 4, r)); /* link */
  assert(bp_doc_widget_get(d, 0, 0, &f) == BP_FIELD_TEXT && !strcmp(f.value, "old"));
  bp_widget_free(&f);
  assert(bp_doc_widget_set(d, 0, 0, "山田 太郎", -1));
  assert(bp_doc_widget_set(d, 0, 1, NULL, -1));
  assert(bp_doc_widget_set(d, 0, 2, NULL, -1));
  assert(bp_doc_widget_set(d, 0, 3, NULL, -1));
  assert(bp_doc_widget_set(d, 0, 5, NULL, 1));
  assert(!bp_doc_widget_rect(d, 0, 6, r));
  assert(!bp_doc_widget_set(d, 0, 6, "locked", -1));
  assert(!bp_doc_widget_set(d, 0, 7, "123456", -1));
  assert(bp_doc_widget_set(d, 0, 7, "日本\n語", -1));
  assert(bp_doc_modified(d));
  unsigned char *saved = bp_doc_save(d, &n);
  assert(saved);
  bp_doc_free(d);
  d = bp_doc_open(saved, n, "", NULL, 0, NULL);
  assert(d && bp_doc_widget_get(d, 0, 0, &f) == BP_FIELD_TEXT);
  assert(!strcmp(f.value, "山田 太郎"));
  bp_widget_free(&f);
  assert(bp_doc_widget_get(d, 0, 5, &f) == BP_FIELD_CHOICE && f.selected == 1);
  assert(!strcmp(f.value, "OSA") && !strcmp(f.options[1], "Osaka"));
  bp_widget_free(&f);
  assert(bp_doc_widget_get(d, 0, 7, &f) == BP_FIELD_MULTI && !strcmp(f.value, "日本\n語"));
  bp_widget_free(&f);
  assert(!bp_doc_widget_set(d, 0, 3, NULL, -1)); /* selected radio cannot be cleared */
  unsigned char *px = bp_doc_render(d, 0, 400, 300);
  assert(px);
  int ink = 0;
  for (int y = 80; y < 100; y++) for (int x = 100; x < 300; x++)
    if (px[(y * 400 + x) * 4] < 180) ink++;
  assert(ink > 10);
  free(px);
  bp_doc_free(d);
  free(saved);
  return 0;
}
