#ifndef RELIC_DIAG_H
#define RELIC_DIAG_H

#include <stddef.h>
#include <stdbool.h>

typedef struct {
    const char *file;
    size_t line;
    size_t col;
} SrcLoc;

typedef struct {
    int error_count;
    const char *current_file;
} Diag;

void diag_init(Diag *d, const char *file);
void diag_error(Diag *d, SrcLoc loc, const char *fmt, ...);
void diag_errorf(Diag *d, const char *fmt, ...);
bool diag_has_errors(const Diag *d);
SrcLoc src_loc(const char *file, size_t line, size_t col);

#endif
