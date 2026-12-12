#include "types.h"
#include <string.h>
#include <stdio.h>

Type type_void(void) { Type t; t.kind = TY_VOID; t.name = "void"; t.name_len = 4; return t; }
Type type_bool(void) { Type t; t.kind = TY_BOOL; t.name = "bool"; t.name_len = 4; return t; }
Type type_i32(void)  { Type t; t.kind = TY_I32;  t.name = "i32";  t.name_len = 3; return t; }
Type type_i64(void)  { Type t; t.kind = TY_I64;  t.name = "i64";  t.name_len = 3; return t; }
Type type_param(const char *name, size_t len) { Type t; t.kind = TY_PARAM; t.name = name; t.name_len = len; return t; }

bool type_eq(Type a, Type b) {
    if (a.kind != b.kind) return false;
    if (a.kind == TY_PARAM) {
        return a.name_len == b.name_len && memcmp(a.name, b.name, a.name_len) == 0;
    }
    return true;
}

bool type_is_int(Type t) { return t.kind == TY_I32 || t.kind == TY_I64; }
bool type_is_numeric(Type t) { return type_is_int(t); }

const char *type_name(Type t, char *buf, size_t buf_sz) {
    switch (t.kind) {
        case TY_VOID: return "void";
        case TY_BOOL: return "bool";
        case TY_I32: return "i32";
        case TY_I64: return "i64";
        case TY_PARAM:
            if (buf && buf_sz > 0) {
                size_t n = t.name_len < buf_sz - 1 ? t.name_len : buf_sz - 1;
                memcpy(buf, t.name, n);
                buf[n] = '\0';
                return buf;
            }
            return "<param>";
    }
    return "?";
}

Type type_from_ref(TypeRef ref, const GenericParamList *gparams) {
    if (ref.name_len == 4 && memcmp(ref.name, "void", 4) == 0) return type_void();
    if (ref.name_len == 4 && memcmp(ref.name, "bool", 4) == 0) return type_bool();
    if (ref.name_len == 3 && memcmp(ref.name, "i32", 3) == 0) return type_i32();
    if (ref.name_len == 3 && memcmp(ref.name, "i64", 3) == 0) return type_i64();
    if (gparams) {
        for (size_t i = 0; i < gparams->count; i++) {
            if (gparams->items[i].name_len == ref.name_len &&
                memcmp(gparams->items[i].name, ref.name, ref.name_len) == 0) {
                return type_param(ref.name, ref.name_len);
            }
        }
    }
    // unknown; return param-like marker (will be diagnosed by sema)
    return type_param(ref.name, ref.name_len);
}
