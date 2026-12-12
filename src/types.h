#ifndef RELIC_TYPES_H
#define RELIC_TYPES_H

#include <stddef.h>
#include <stdbool.h>
#include "ast.h"

typedef enum {
    TY_VOID,
    TY_BOOL,
    TY_I32,
    TY_I64,
    TY_PARAM, // unresolved generic param
} TypeKind;

typedef struct {
    TypeKind kind;
    const char *name;     // for TY_PARAM
    size_t name_len;
} Type;

Type type_void(void);
Type type_bool(void);
Type type_i32(void);
Type type_i64(void);
Type type_param(const char *name, size_t len);

bool type_eq(Type a, Type b);
bool type_is_int(Type t);
bool type_is_numeric(Type t);
const char *type_name(Type t, char *buf, size_t buf_sz);
Type type_from_ref(TypeRef ref, const GenericParamList *gparams);

#endif
