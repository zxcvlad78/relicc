#ifndef RELIC_AST_H
#define RELIC_AST_H

#include <stddef.h>
#include <stdbool.h>
#include "token.h"
#include "arena.h"

typedef struct TypeRef {
    SrcLoc loc;
    const char *ns;
    size_t ns_len;
    const char *name;
    size_t name_len;
    bool is_ptr;
    bool ptr_mut;      // *mut T
    struct TypeRef *inner; // for pointer
} TypeRef;

typedef enum {
    EXPR_INT,
    EXPR_FLOAT,
    EXPR_BOOL,
    EXPR_CHAR,
    EXPR_STRING,
    EXPR_IDENT,
    EXPR_UNARY,
    EXPR_BINARY,
    EXPR_CALL,
    EXPR_ASSIGN,
    EXPR_GROUP,
    EXPR_BLOCK,
    EXPR_FIELD,      // a.b
    EXPR_DEREF,      // *p
    EXPR_ADDR,       // &x
    EXPR_INDEX,      // a[i]
    EXPR_STRUCT_LIT, // Name { field: expr }
    EXPR_CAST,       // expr as Type
    EXPR_SIZEOF,     // sizeof(Type)
    EXPR_MATCH,
} ExprKind;

typedef struct Expr Expr;
typedef struct Stmt Stmt;
typedef struct Block Block;

typedef struct { Expr **items; size_t count; size_t cap; } ExprList;
typedef struct { TypeRef *items; size_t count; size_t cap; } TypeRefList;

typedef struct { Token op; Expr *right; } UnaryExpr;
typedef struct { Expr *left; Token op; Expr *right; } BinaryExpr;
typedef struct {
    Expr *callee; // IDENT expr
    TypeRefList type_args;
    ExprList args;
} CallExpr;
typedef struct { Expr *left; Expr *value; } AssignExpr;
typedef struct { Expr *base; const char *name; size_t name_len; } FieldExpr;
typedef struct { Expr *base; Expr *index; } IndexExpr;
typedef struct { Expr *expr; TypeRef type; } CastExpr;

typedef struct {
    const char *name; size_t name_len; Expr *value; SrcLoc loc;
} FieldInit;
typedef struct { FieldInit *items; size_t count; size_t cap; } FieldInitList;
typedef struct {
    const char *ns; size_t ns_len;
    const char *name; size_t name_len; // struct name
    FieldInitList fields;
} StructLitExpr;

typedef struct MatchArm MatchArm;
typedef struct {
    MatchArm *items; size_t count; size_t cap;
} MatchArmList;

typedef enum {
    PAT_WILDCARD,
    PAT_INT,
    PAT_BOOL,
    PAT_IDENT,      // binds name
    PAT_ENUM_VARIANT, // Name.Variant(binding)
} PatKind;

typedef struct {
    PatKind kind;
    SrcLoc loc;
    const char *ns; size_t ns_len;          // namespace for enum type
    const char *name; size_t name_len;      // ident / enum name
    const char *variant; size_t variant_len; // variant
    const char *binding; size_t binding_len; // optional binding
    long long int_value;
    bool bool_value;
    bool has_binding;
} Pattern;

struct MatchArm {
    Pattern pat;
    Expr *value; // block expr or expression
    SrcLoc loc;
};

typedef struct {
    Expr *expr;
    MatchArmList arms;
} MatchExpr;

struct Block {
    SrcLoc loc;
    Stmt **items;
    size_t count;
    size_t cap;
    Expr *tail; // optional tail expression (no semicolon)
};

struct Expr {
    ExprKind kind;
    SrcLoc loc;
    union {
        long long int_lit;
        struct { double value; bool is_f32; } float_lit;
        bool bool_lit;
        struct { const char *ns; size_t ns_len; const char *name; size_t len; } ident;
        struct { const char *value; size_t len; } str;
        UnaryExpr unary;
        BinaryExpr binary;
        CallExpr call;
        AssignExpr assign;
        Expr *group;
        Block block;
        FieldExpr field;
        Expr *deref;
        struct { Expr *expr; bool is_mut; } addr;
        IndexExpr index;
        StructLitExpr struct_lit;
        CastExpr cast;
        TypeRef sizeof_type;
        MatchExpr match;
    } as;
};

typedef enum {
    STMT_LET,
    STMT_EXPR,
    STMT_RETURN,
    STMT_IF,
    STMT_WHILE,
    STMT_BLOCK,
    STMT_BREAK,
    STMT_CONTINUE,
} StmtKind;

typedef struct {
    bool is_mut;
    TypeRef type;
    bool has_type;
    const char *name;
    size_t name_len;
    Expr *init;
    SrcLoc loc;
} LetStmt;

typedef struct {
    Expr *cond;
    Block then_block;
    bool has_else;
    Block else_block;
} IfStmt;

typedef struct { Expr *cond; Block body; } WhileStmt;

struct Stmt {
    StmtKind kind;
    SrcLoc loc;
    union {
        LetStmt let;
        Expr *expr; // expr stmt
        Expr *ret;  // may be NULL for void
        IfStmt ifs;
        WhileStmt wh;
        Block block;
    } as;
};

typedef struct { TypeRef type; const char *name; size_t name_len; SrcLoc loc; } Param;
typedef struct { Param *items; size_t count; size_t cap; } ParamList;
typedef struct { const char *name; size_t name_len; SrcLoc loc; } GenericParam;
typedef struct { GenericParam *items; size_t count; size_t cap; } GenericParamList;

typedef struct FuncDecl FuncDecl;
typedef struct FuncSymbol FuncSymbol;

struct FuncDecl {
    SrcLoc loc;
    bool is_pub;
    bool is_extern;
    bool is_variadic;
    const char *extern_abi; size_t extern_abi_len;
    TypeRef ret_type;
    const char *name;
    size_t name_len;
    GenericParamList generic_params;
    ParamList params;
    Block body;
    bool is_generic;
    bool has_body;
    FuncSymbol *symbol;
    const char *module; size_t module_len; /* namespace/module owner; empty = local */
};

typedef struct { FuncDecl **items; size_t count; size_t cap; } FuncList;

typedef struct {
    const char *name; size_t name_len;
    TypeRef type;
    SrcLoc loc;
} StructField;

typedef struct { StructField *items; size_t count; size_t cap; } StructFieldList;

typedef struct {
    SrcLoc loc;
    bool is_pub;
    const char *name; size_t name_len;
    GenericParamList generic_params;
    StructFieldList fields;
    const char *module; size_t module_len;
} StructDecl;
typedef struct { StructDecl **items; size_t count; size_t cap; } StructList;

typedef struct {
    const char *name; size_t name_len;
    TypeRefList payload; // empty for no payload, one or more types
    SrcLoc loc;
    bool has_payload;
} EnumVariant;

typedef struct { EnumVariant *items; size_t count; size_t cap; } EnumVariantList;

typedef struct {
    SrcLoc loc;
    bool is_pub;
    const char *name; size_t name_len;
    GenericParamList generic_params;
    EnumVariantList variants;
    const char *module; size_t module_len;
} EnumDecl;
typedef struct { EnumDecl **items; size_t count; size_t cap; } EnumList;

typedef struct {
    SrcLoc loc;
    const char *path; size_t path_len; // module name/path
    const char *alias; size_t alias_len; // optional namespace alias
    bool has_alias;
} ImportDecl;
typedef struct { ImportDecl *items; size_t count; size_t cap; } ImportList;

typedef struct {
    FuncList funcs;
    StructList structs;
    EnumList enums;
    ImportList imports;
} Program;

/* helpers */
void exprlist_push(Arena *a, ExprList *l, Expr *e);
void typereflist_push(Arena *a, TypeRefList *l, TypeRef t);
void paramlist_push(Arena *a, ParamList *l, Param p);
void genericparamlist_push(Arena *a, GenericParamList *l, GenericParam p);
void stmtlist_push(Arena *a, Block *b, Stmt *s);
void funclist_push(Arena *a, FuncList *l, FuncDecl *f);
void structlist_push(Arena *a, StructList *l, StructDecl *s);
void enumlist_push(Arena *a, EnumList *l, EnumDecl *e);
void importlist_push(Arena *a, ImportList *l, ImportDecl i);
void fieldinitlist_push(Arena *a, FieldInitList *l, FieldInit f);
void matcharmlist_push(Arena *a, MatchArmList *l, MatchArm arm);
void enumvariantlist_push(Arena *a, EnumVariantList *l, EnumVariant v);

Expr *ast_new_expr(Arena *a, ExprKind kind, SrcLoc loc);
Stmt *ast_new_stmt(Arena *a, StmtKind kind, SrcLoc loc);

#endif
