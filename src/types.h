#ifndef RELIC_TYPES_H
#define RELIC_TYPES_H

#include <stddef.h>
#include <stdbool.h>
#include "ast.h"

typedef enum {
    TY_VOID,
    TY_BOOL,
    TY_I8, TY_I16, TY_I32, TY_I64,
    TY_U8, TY_U16, TY_U32, TY_U64,
    TY_ISIZE, TY_USIZE,
    TY_CHAR,
    TY_F32, TY_F64,
    TY_PTR,
    TY_STRUCT,
    TY_ENUM,
    TY_PARAM, // unresolved generic param
    TY_UNKNOWN
} TypeKind;

typedef struct Type {
    TypeKind kind;
    const char *name;     // for struct/enum/param
    size_t name_len;
    bool ptr_mut;
    struct Type *inner;
} Type;

Type type_void(void);
Type type_bool(void);
Type type_i32(void);
Type type_i64(void);
Type type_char(void);
Type type_f32(void);
Type type_f64(void);
Type type_int_signed(int bits);
Type type_int_unsigned(int bits);
Type type_ptr(Type *inner, bool mut);
Type type_struct(const char *name, size_t len);
Type type_enum(const char *name, size_t len);
Type type_param(const char *name, size_t len);
Type type_unknown(void);

bool type_eq(Type a, Type b);
bool type_is_int(Type t);
bool type_is_numeric(Type t);
bool type_is_float(Type t);
bool type_is_ptr(Type t);
const char *type_name(Type t, char *buf, size_t buf_sz);
Type type_from_ref(TypeRef ref, const GenericParamList *gparams, Arena *arena);
#endif
