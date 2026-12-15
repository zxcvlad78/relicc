#ifndef RELIC_PKG_H
#define RELIC_PKG_H
#include <stdbool.h>
#include <stddef.h>
#include "manifest.h"
typedef struct { char **items; size_t count; size_t cap; } PkgStrList;
void pkg_strlist_push(PkgStrList *l, const char *s);
void pkg_strlist_free(PkgStrList *l);
void pkg_set_mode_flags(bool offline, bool locked, bool update);
bool pkg_prepare_manifest(Manifest *m, PkgStrList *cc_args, PkgStrList *link_args, PkgStrList *bind_sources, PkgStrList *shim_c_files, char *err, size_t errsz);
bool pkg_validate_lock_for_manifest(const Manifest *m, char *err, size_t errsz);
#endif
