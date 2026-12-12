#include "ast.h"
#include <string.h>

static void *grow(Arena *a, void *old, size_t old_cap, size_t new_cap, size_t elem_size) {
    void *n = arena_alloc(a, new_cap * elem_size, sizeof(void *));
    if (old && old_cap > 0) {
        memcpy(n, old, old_cap * elem_size);
    }
    return n;
}

void exprlist_push(Arena *a, ExprList *l, Expr *e) {
    if (l->count + 1 > l->cap) {
        size_t ncap = l->cap ? l->cap * 2 : 4;
        l->items = (Expr **)grow(a, l->items, l->cap, ncap, sizeof(Expr *));
        l->cap = ncap;
    }
    l->items[l->count++] = e;
}

void typereflist_push(Arena *a, TypeRefList *l, TypeRef t) {
    if (l->count + 1 > l->cap) {
        size_t ncap = l->cap ? l->cap * 2 : 4;
        l->items = (TypeRef *)grow(a, l->items, l->cap, ncap, sizeof(TypeRef));
        l->cap = ncap;
    }
    l->items[l->count++] = t;
}

void paramlist_push(Arena *a, ParamList *l, Param p) {
    if (l->count + 1 > l->cap) {
        size_t ncap = l->cap ? l->cap * 2 : 4;
        l->items = (Param *)grow(a, l->items, l->cap, ncap, sizeof(Param));
        l->cap = ncap;
    }
    l->items[l->count++] = p;
}

void genericparamlist_push(Arena *a, GenericParamList *l, GenericParam p) {
    if (l->count + 1 > l->cap) {
        size_t ncap = l->cap ? l->cap * 2 : 4;
        l->items = (GenericParam *)grow(a, l->items, l->cap, ncap, sizeof(GenericParam));
        l->cap = ncap;
    }
    l->items[l->count++] = p;
}

void stmtlist_push(Arena *a, Block *b, Stmt *s) {
    if (b->count + 1 > b->cap) {
        size_t ncap = b->cap ? b->cap * 2 : 8;
        b->items = (Stmt **)grow(a, b->items, b->cap, ncap, sizeof(Stmt *));
        b->cap = ncap;
    }
    b->items[b->count++] = s;
}

void funclist_push(Arena *a, FuncList *l, FuncDecl *f) {
    if (l->count + 1 > l->cap) {
        size_t ncap = l->cap ? l->cap * 2 : 8;
        l->items = (FuncDecl **)grow(a, l->items, l->cap, ncap, sizeof(FuncDecl *));
        l->cap = ncap;
    }
    l->items[l->count++] = f;
}

void structlist_push(Arena *a, StructList *l, StructDecl *s) {
    if (l->count + 1 > l->cap) {
        size_t ncap = l->cap ? l->cap * 2 : 4;
        l->items = (StructDecl **)grow(a, l->items, l->cap, ncap, sizeof(StructDecl *));
        l->cap = ncap;
    }
    l->items[l->count++] = s;
}

void enumlist_push(Arena *a, EnumList *l, EnumDecl *e) {
    if (l->count + 1 > l->cap) {
        size_t ncap = l->cap ? l->cap * 2 : 4;
        l->items = (EnumDecl **)grow(a, l->items, l->cap, ncap, sizeof(EnumDecl *));
        l->cap = ncap;
    }
    l->items[l->count++] = e;
}

void importlist_push(Arena *a, ImportList *l, ImportDecl i) {
    if (l->count + 1 > l->cap) {
        size_t ncap = l->cap ? l->cap * 2 : 4;
        l->items = (ImportDecl *)grow(a, l->items, l->cap, ncap, sizeof(ImportDecl));
        l->cap = ncap;
    }
    l->items[l->count++] = i;
}

void fieldinitlist_push(Arena *a, FieldInitList *l, FieldInit f) {
    if (l->count + 1 > l->cap) {
        size_t ncap = l->cap ? l->cap * 2 : 4;
        l->items = (FieldInit *)grow(a, l->items, l->cap, ncap, sizeof(FieldInit));
        l->cap = ncap;
    }
    l->items[l->count++] = f;
}

void matcharmlist_push(Arena *a, MatchArmList *l, MatchArm arm) {
    if (l->count + 1 > l->cap) {
        size_t ncap = l->cap ? l->cap * 2 : 4;
        l->items = (MatchArm *)grow(a, l->items, l->cap, ncap, sizeof(MatchArm));
        l->cap = ncap;
    }
    l->items[l->count++] = arm;
}

void enumvariantlist_push(Arena *a, EnumVariantList *l, EnumVariant v) {
    if (l->count + 1 > l->cap) {
        size_t ncap = l->cap ? l->cap * 2 : 4;
        l->items = (EnumVariant *)grow(a, l->items, l->cap, ncap, sizeof(EnumVariant));
        l->cap = ncap;
    }
    l->items[l->count++] = v;
}

Expr *ast_new_expr(Arena *a, ExprKind kind, SrcLoc loc) {
    Expr *e = (Expr *)arena_alloc(a, sizeof(Expr), sizeof(void *));
    e->kind = kind;
    e->loc = loc;
    return e;
}

Stmt *ast_new_stmt(Arena *a, StmtKind kind, SrcLoc loc) {
    Stmt *s = (Stmt *)arena_alloc(a, sizeof(Stmt), sizeof(void *));
    s->kind = kind;
    s->loc = loc;
    return s;
}
