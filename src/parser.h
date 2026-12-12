#ifndef RELIC_PARSER_H
#define RELIC_PARSER_H

#include "lexer.h"
#include "ast.h"

typedef struct {
    Lexer *lx;
    Arena *arena;
    Diag *diag;
    Token cur;
    Token prev;
    bool had_error;
    bool panic;
} Parser;

void parser_init(Parser *p, Lexer *lx, Arena *arena, Diag *diag);
Program parse_program(Parser *p);

#endif
