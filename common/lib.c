/*
 * bSuite
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * lib.c - the one copy of compression, picture files and font outlines for all apps in the suite.
 */
#undef BSUITE_SHARED
#define BSUITE_LIB
#define DF_FN
#include "deflate.h"
#include "image.h"
#include "stb.h"
