#ifndef HX_TORTURE_H
#define HX_TORTURE_H

#include <stdlib.h>
#include <string.h>

void *hx_torture_malloc(size_t n, const char *file);
void *hx_torture_calloc(size_t n, size_t size, const char *file);
void *hx_torture_realloc(void *p, size_t n, const char *file);
char *hx_torture_strdup(const char *s, const char *file);

#undef malloc
#undef calloc
#undef realloc
#undef strdup
#define malloc(n) hx_torture_malloc(n, __FILE__)
#define calloc(n, size) hx_torture_calloc(n, size, __FILE__)
#define realloc(p, n) hx_torture_realloc(p, n, __FILE__)
#define strdup(s) hx_torture_strdup(s, __FILE__)

#endif
