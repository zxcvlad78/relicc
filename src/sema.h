#ifndef RELIC_SEMA_H
#define RELIC_SEMA_H

#include "ast.h"
#include "types.h"
#include "diag.h"
#include "arena.h"

typedef struct {
    const char *name;
    size_t name_len;
    Type *args;
    size_t arg_count;
    FuncDecl *decl;     // template or concrete decl
    char *mangled;      // concrete name
    bool is_generic_inst;
} FuncInstance;

typedef struct {
    FuncInstance *items;
    size_t count;
    size_t cap;
} FuncInstanceList;

typedef struct {
    Arena *arena;
    Diag *diag;
    Program *prog;
    FuncInstanceList instances; // concrete functions to compile (including non-generic)
} Sema;

void sema_init(Sema *s, Arena *arena, Diag *diag, Program *prog);
bool sema_analyze(Sema *s);
FuncInstance *sema_find_instance(Sema *s, const char *name, size_t name_len, Type *args, size_t arg_count);

#endif
