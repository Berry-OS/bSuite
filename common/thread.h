/*
 * bSuite
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * thread.h - pieces of work on helper threads while the caller goes on with the next one (packing
 * pages while the next page is drawn).  pthreads, Win32 threads, or none in a browser built without them:
 * then bs_thread_start does the work at once, so the caller is the same everywhere.
 */
#ifndef BSUITE_THREAD_H
#define BSUITE_THREAD_H
#if defined(_WIN32)
#ifndef _WINDOWS_                                            /* windows.h was not included */
__declspec(dllimport) void *__stdcall CreateThread(void *, size_t, unsigned long(__stdcall *)(void *), void *, unsigned long, unsigned long *);
__declspec(dllimport) unsigned long __stdcall WaitForSingleObject(void *, unsigned long);
__declspec(dllimport) int __stdcall CloseHandle(void *);
#endif
#include <stdlib.h>
#elif !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
#include <pthread.h>
#include <unistd.h>
#define BS_PTHREAD 1
#endif

typedef struct {
  void (*fn)(void *);
  void *arg;
  int on;                    /* started and not joined yet */
#if defined(_WIN32)
  void *h;
#elif defined(BS_PTHREAD)
  pthread_t t;
#endif
} BsThread;

#if defined(_WIN32)
static unsigned long __stdcall bs_thread_main(void *p) {
  BsThread *t = p;
  t->fn(t->arg);
  return 0;
}
#elif defined(BS_PTHREAD)
static void *bs_thread_main(void *p) {
  BsThread *t = p;
  t->fn(t->arg);
  return NULL;
}
#endif

/* Runs fn(arg) on a helper thread, or here and now if there is none (t->on tells which). */
static void bs_thread_start(BsThread *t, void (*fn)(void *), void *arg) {
  t->fn = fn;
  t->arg = arg;
  t->on = 0;
#if defined(_WIN32)
  t->on = (t->h = CreateThread(NULL, 1u << 20, bs_thread_main, t, 0, NULL)) != NULL;
#elif defined(BS_PTHREAD)
  t->on = !pthread_create(&t->t, NULL, bs_thread_main, t);
#endif
  if (!t->on) fn(arg);
}
/* How many helpers to give work to while the caller goes on: one fewer than the processors, 1 to 8. */
static int bs_thread_count(void) {
  long n = 1;
#if defined(_WIN32)
  const char *e = getenv("NUMBER_OF_PROCESSORS");
  n = e ? atol(e) : 1;
#elif defined(BS_PTHREAD) && defined(_SC_NPROCESSORS_ONLN)
  n = sysconf(_SC_NPROCESSORS_ONLN);
#endif
  n--;
  return n < 1 ? 1 : n > 8 ? 8 : (int)n;
}
/* Waits until the work of bs_thread_start is done. */
static void bs_thread_join(BsThread *t) {
  if (!t->on) return;
  t->on = 0;
#if defined(_WIN32)
  WaitForSingleObject(t->h, 0xFFFFFFFFu);
  CloseHandle(t->h);
#elif defined(BS_PTHREAD)
  pthread_join(t->t, NULL);
#endif
}
#endif
