/* Texts of the engines: English in the source; the app shows them in its language, see lang.h.
 * The .c file of the engine defines text_tr; without an app the texts stay as written. */
#ifndef BSUITE_TR_H
#define BSUITE_TR_H
extern const char *(*text_tr)(const char *);
#define _(s) text_tr(s)
#endif
