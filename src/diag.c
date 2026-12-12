#include "diag.h"
#include <stdio.h>
#include <stdarg.h>

void diag_init(Diag *d, const char *file) {
    d->error_count = 0;
    d->current_file = file;
}

SrcLoc src_loc(const char *file, size_t line, size_t col) {
    SrcLoc loc;
    loc.file = file;
    loc.line = line;
    loc.col = col;
    return loc;
}

void diag_error(Diag *d, SrcLoc loc, const char *fmt, ...) {
    const char *file = loc.file ? loc.file : (d->current_file ? d->current_file : "<input>");
    fprintf(stderr, "%s:%zu:%zu: error: ", file, loc.line, loc.col);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
    d->error_count++;
}

void diag_errorf(Diag *d, const char *fmt, ...) {
    const char *file = d->current_file ? d->current_file : "<input>";
    fprintf(stderr, "%s: error: ", file);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
    d->error_count++;
}

bool diag_has_errors(const Diag *d) {
    return d->error_count > 0;
}
