/*
 * bSuite
 * Copyright © 2026 Yuichiro Nakada / MPL-2.0.
 */

#include <stdio.h>
#include <string.h>
#include <strings.h>

#define APPS(X) X(b3D) X(bCad) X(bDesign) X(bEpub) X(bIllust) X(bPdf) X(bPhoto) X(bPre) X(bSheet) X(bWord)
#define DECLARE(name) int name##_main(int, char **);
APPS(DECLARE)

static const struct {
  const char *name;
  int (*run)(int, char **);
} apps[] = {
#define ENTRY(name) {#name, name##_main},
  APPS(ENTRY)
};

int bsuite_has_app(const char *name) {
  for (size_t i = 0; i < sizeof apps / sizeof *apps; ++i)
    if (!strcasecmp(name, apps[i].name)) return 1;
  return 0;
}

int bsuite_main(int argc, char **argv) {
  const char *name = strrchr(argv[0], '/');
  name = name ? name + 1 : argv[0];
  if (!strcasecmp(name, "bsuite")) {
    if (argc < 2 || !strcmp(argv[1], "--help") || !strcmp(argv[1], "--list") || !strcmp(argv[1], "-h")) {
      if (argc < 2 || strcmp(argv[1], "--list")) puts("Usage: bsuite APP [arguments...]");
      for (size_t i = 0; i < sizeof apps / sizeof *apps; ++i) puts(apps[i].name);
      return 0;
    }
    name = *++argv;
    --argc;
  }
  for (size_t i = 0; i < sizeof apps / sizeof *apps; ++i)
    if (!strcasecmp(name, apps[i].name)) return apps[i].run(argc, argv);
  fprintf(stderr, "bsuite: unknown app '%s'. Run bsuite --list.\n", name);
  return 2;
}

#ifndef BSUITE_LIBRARY
int main(int argc, char **argv) {
  return bsuite_main(argc, argv);
}
#endif
