#include "types.h"
#include <string.h>
#include <stdio.h>

static bool name_is(const char *name,size_t len,const char*s){ return len==strlen(s)&&memcmp(name,s,len)==0; }

Type type_void(void) { Type t; memset(&t,0,sizeof(t)); t.kind=TY_VOID; t.name="void"; t.name_len=4; return t; }
Type type_bool(void) { Type t; memset(&t,0,sizeof(t)); t.kind=TY_BOOL; t.name="bool"; t.name_len=4; return t; }
Type type_i32(void)  { Type t; memset(&t,0,sizeof(t)); t.kind=TY_I32;  t.name="i32";  t.name_len=3; return t; }
Type type_i64(void)  { Type t; memset(&t,0,sizeof(t)); t.kind=TY_I64;  t.name="i64";  t.name_len=3; return t; }
Type type_char(void) { Type t; memset(&t,0,sizeof(t)); t.kind=TY_CHAR; t.name="char"; t.name_len=4; return t; }

Type type_f32(void) { Type t; memset(&t,0,sizeof(t)); t.kind=TY_F32; t.name="f32"; t.name_len=3; return t; }
Type type_f64(void) { Type t; memset(&t,0,sizeof(t)); t.kind=TY_F64; t.name="f64"; t.name_len=3; return t; }
Type type_unknown(void){ Type t; memset(&t,0,sizeof(t)); t.kind=TY_UNKNOWN; t.name="unknown"; t.name_len=7; return t; }

Type type_int_signed(int bits) {
    switch(bits){ case 8: {Type t;memset(&t,0,sizeof(t));t.kind=TY_I8;t.name="i8";t.name_len=2;return t;}
                  case 16:{Type t;memset(&t,0,sizeof(t));t.kind=TY_I16;t.name="i16";t.name_len=3;return t;}
                  case 32: return type_i32();
                  case 64: default: return type_i64(); }
}
Type type_int_unsigned(int bits) {
    switch(bits){ case 8: {Type t;memset(&t,0,sizeof(t));t.kind=TY_U8;t.name="u8";t.name_len=2;return t;}
                  case 16:{Type t;memset(&t,0,sizeof(t));t.kind=TY_U16;t.name="u16";t.name_len=3;return t;}
                  case 32:{Type t;memset(&t,0,sizeof(t));t.kind=TY_U32;t.name="u32";t.name_len=3;return t;}
                  case 64: default:{Type t;memset(&t,0,sizeof(t));t.kind=TY_U64;t.name="u64";t.name_len=3;return t;} }
}
Type type_ptr(Type *inner, bool mut) { Type t; memset(&t,0,sizeof(t)); t.kind=TY_PTR; t.inner=inner; t.ptr_mut=mut; t.name="ptr"; t.name_len=3; return t; }
Type type_struct(const char *name, size_t len){ Type t; memset(&t,0,sizeof(t)); t.kind=TY_STRUCT; t.name=name; t.name_len=len; return t; }
Type type_enum(const char *name, size_t len){ Type t; memset(&t,0,sizeof(t)); t.kind=TY_ENUM; t.name=name; t.name_len=len; return t; }
Type type_param(const char *name, size_t len) { Type t; memset(&t,0,sizeof(t)); t.kind = TY_PARAM; t.name = name; t.name_len = len; return t; }

bool type_is_int(Type t) {
    return t.kind==TY_I8||t.kind==TY_I16||t.kind==TY_I32||t.kind==TY_I64||
           t.kind==TY_U8||t.kind==TY_U16||t.kind==TY_U32||t.kind==TY_U64||t.kind==TY_ISIZE||t.kind==TY_USIZE||t.kind==TY_CHAR;
}
bool type_is_float(Type t) { return t.kind == TY_F32 || t.kind == TY_F64; }
bool type_is_numeric(Type t) { return type_is_int(t) || type_is_float(t); }
bool type_is_ptr(Type t) { return t.kind==TY_PTR; }

bool type_eq(Type a, Type b) {
    if (a.kind != b.kind) return false;
    if (a.kind == TY_PARAM || a.kind == TY_STRUCT || a.kind == TY_ENUM) {
        return a.name_len == b.name_len && memcmp(a.name, b.name, a.name_len) == 0;
    }
    if (a.kind == TY_PTR) {
        if (a.ptr_mut != b.ptr_mut) return false;
        if (!a.inner || !b.inner) return a.inner==b.inner;
        return type_eq(*a.inner, *b.inner);
    }
    return true;
}

const char *type_name(Type t, char *buf, size_t buf_sz) {
    switch (t.kind) {
        case TY_VOID: return "void";
        case TY_BOOL: return "bool";
        case TY_I8: return "i8"; case TY_I16: return "i16"; case TY_I32: return "i32"; case TY_I64: return "i64";
        case TY_U8: return "u8"; case TY_U16: return "u16"; case TY_U32: return "u32"; case TY_U64: return "u64";
        case TY_ISIZE: return "isize"; case TY_USIZE: return "usize";
        case TY_CHAR: return "char";
        case TY_F32: return "f32";
        case TY_F64: return "f64";
        case TY_PTR: {
            if (buf && buf_sz>8 && t.inner) {
                char inner[64]; const char *in = type_name(*t.inner, inner, sizeof(inner));
                snprintf(buf, buf_sz, "*%s%s", t.ptr_mut?"mut ":"", in);
                return buf;
            }
            return "*T";
        }
        case TY_STRUCT: case TY_ENUM: case TY_PARAM:
            if (buf && buf_sz > 0) {
                size_t n = t.name_len < buf_sz - 1 ? t.name_len : buf_sz - 1;
                memcpy(buf, t.name, n); buf[n] = '\0'; return buf;
            }
            return "<named>";
        case TY_UNKNOWN: return "unknown";
    }
    return "?";
}

Type type_from_ref(TypeRef ref, const GenericParamList *gparams, Arena *arena) {
    if (ref.is_ptr) {
        Type *inner = (Type*)arena_alloc(arena, sizeof(Type), sizeof(void*));
        *inner = type_from_ref(*ref.inner, gparams, arena);
        return type_ptr(inner, ref.ptr_mut);
    }
    if (name_is(ref.name,ref.name_len,"void")) return type_void();
    if (name_is(ref.name,ref.name_len,"bool")) return type_bool();
    if (name_is(ref.name,ref.name_len,"char")) return type_char();
    if (name_is(ref.name,ref.name_len,"f32")) return type_f32();
    if (name_is(ref.name,ref.name_len,"f64")) return type_f64();
    if (name_is(ref.name,ref.name_len,"i8")) return type_int_signed(8);
    if (name_is(ref.name,ref.name_len,"i16")) return type_int_signed(16);
    if (name_is(ref.name,ref.name_len,"i32")) return type_int_signed(32);
    if (name_is(ref.name,ref.name_len,"i64")) return type_int_signed(64);
    if (name_is(ref.name,ref.name_len,"u8")) return type_int_unsigned(8);
    if (name_is(ref.name,ref.name_len,"u16")) return type_int_unsigned(16);
    if (name_is(ref.name,ref.name_len,"u32")) return type_int_unsigned(32);
    if (name_is(ref.name,ref.name_len,"u64")) return type_int_unsigned(64);
    if (name_is(ref.name,ref.name_len,"isize")) { Type t; memset(&t,0,sizeof(t)); t.kind=TY_ISIZE; t.name="isize"; t.name_len=5; return t; }
    if (name_is(ref.name,ref.name_len,"usize")) { Type t; memset(&t,0,sizeof(t)); t.kind=TY_USIZE; t.name="usize"; t.name_len=5; return t; }
    if (gparams) {
        for (size_t i = 0; i < gparams->count; i++) {
            if (gparams->items[i].name_len == ref.name_len && memcmp(gparams->items[i].name, ref.name, ref.name_len) == 0) {
                return type_param(ref.name, ref.name_len);
            }
        }
    }
    /* could be struct or enum; sema will resolve */
    return type_struct(ref.name, ref.name_len);
}
