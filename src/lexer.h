#ifndef RELIC_LEXER_H
#define RELIC_LEXER_H

#include "token.h"
#include "diag.h"

typedef struct {
    const char *src;
    size_t len;
    size_t pos;
    size_t line;
    size_t col;
    const char *file;
    Diag *diag;
} Lexer;

void lexer_init(Lexer *l, const char *src, size_t len, const char *file, Diag *diag);
Token lexer_next(Lexer *l);

#endif
