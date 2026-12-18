#include "ir.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef struct Local {
    const char *name;
    size_t name_len;
    int slot; /* base slot */
    const char *type_name;
    size_t type_name_len;
    bool is_struct;
    struct Local *next;
} Local;

typedef struct LocalScope {
    struct LocalScope *parent;
    Local *locals;
} LocalScope;

typedef struct {
    Arena *arena;
    Diag *diag;
    Program *prog;
    Sema *sema;
    IRGen *g;
    IRFunc *fn;
    LocalScope *scope;
    int label_id;
    bool has_sret;
    int sret_ptr_local; /* local slot holding hidden sret pointer */
    Type ret_type;
} IRCtx;

static void emit(IRCtx *c, IRInst inst) {
    IRFunc *f = c->fn;
    if (f->code.count + 1 > f->code.cap) {
        size_t ncap = f->code.cap ? f->code.cap * 2 : 32;
        IRInst *ni = (IRInst *)arena_alloc(c->arena, ncap * sizeof(IRInst), sizeof(void *));
        if (f->code.items) memcpy(ni, f->code.items, f->code.count * sizeof(IRInst));
        f->code.items = ni;
        f->code.cap = ncap;
    }
    f->code.items[f->code.count++] = inst;
}

static int new_temp(IRCtx *c) { return c->fn->temp_count++; }
static int new_local(IRCtx *c) { return c->fn->local_count++; }

static char *new_label(IRCtx *c, const char *prefix) {
    char buf[128];
    int id = c->g ? c->g->label_id++ : c->label_id++;
    snprintf(buf, sizeof(buf), ".L%s_%d", prefix, id);
    return arena_strdup(c->arena, buf, strlen(buf));
}

static void push_scope(IRCtx *c) {
    LocalScope *s = (LocalScope *)arena_alloc(c->arena, sizeof(LocalScope), sizeof(void *));
    s->parent = c->scope;
    s->locals = NULL;
    c->scope = s;
}

static void pop_scope(IRCtx *c) { if (c->scope) c->scope = c->scope->parent; }

static bool name_eq(const char *a, size_t al, const char *b, size_t bl) {
    return al == bl && memcmp(a, b, al) == 0;
}

static int struct_slot_count(Program *prog, StructDecl *sd);
static int type_ref_slot_count(Program *prog, TypeRef tr) {
    if (tr.is_ptr || !tr.name) return 1;
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd = prog->structs.items[i];
        if (name_eq(sd->name, sd->name_len, tr.name, tr.name_len)) return struct_slot_count(prog, sd);
    }
    return 1;
}
static int struct_slot_count(Program *prog, StructDecl *sd) {
    int total = 0;
    for (size_t i=0;i<sd->fields.count;i++) total += type_ref_slot_count(prog, sd->fields.items[i].type);
    if (total <= 0) total = (int)sd->fields.count;
    return total;
}
static int struct_field_offset(Program *prog, StructDecl *sd, size_t field_index) {
    /* offset from base: fields after field_index occupy lower slots */
    int off = 0;
    for (size_t i = field_index + 1; i < sd->fields.count; i++) off += type_ref_slot_count(prog, sd->fields.items[i].type);
    return off;
}
static int struct_field_size(Program *prog, StructDecl *sd, size_t field_index) {
    return type_ref_slot_count(prog, sd->fields.items[field_index].type);
}

static StructDecl *find_struct(Program *prog, const char *name, size_t len) {
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd=prog->structs.items[i];
        if (name_eq(sd->name, sd->name_len, name, len)) return sd;
    }
    return NULL;
}

static EnumDecl *find_enum(Program *prog, const char *name, size_t len) {
    for (size_t i=0;i<prog->enums.count;i++) {
        EnumDecl *ed=prog->enums.items[i];
        if (name_eq(ed->name, ed->name_len, name, len)) return ed;
    }
    return NULL;
}

static FuncDecl *find_func(Program *prog, const char *name, size_t len) {
    for (size_t i=0;i<prog->funcs.count;i++) {
        FuncDecl *fd=prog->funcs.items[i];
        if (name_eq(fd->name, fd->name_len, name, len)) return fd;
    }
    return NULL;
}

static bool is_aggregate_type(Program *prog, TypeRef ref, TypeKind *out_kind, const char **out_name, size_t *out_len) {
    if (ref.is_ptr || !ref.name) return false;
    for (size_t i=0;i<prog->structs.count;i++) { StructDecl *sd=prog->structs.items[i]; if (name_eq(sd->name, sd->name_len, ref.name, ref.name_len)) { if(out_kind)*out_kind=TY_STRUCT; if(out_name)*out_name=sd->name; if(out_len)*out_len=sd->name_len; return true; } }
    for (size_t i=0;i<prog->enums.count;i++) { EnumDecl *ed=prog->enums.items[i]; if (name_eq(ed->name, ed->name_len, ref.name, ref.name_len)) { if(out_kind)*out_kind=TY_ENUM; if(out_name)*out_name=ed->name; if(out_len)*out_len=ed->name_len; return true; } }
    return false;
}

static int agg_field_eightbyte(TypeRef *tr, TypeKind *outk) {
    if (tr->is_ptr) { *outk=TY_PTR; return 8; }
    if (!tr->name) return 0;
    if (tr->name_len==3 && memcmp(tr->name,"i64",3)==0) { *outk=TY_I64; return 8; }
    if (tr->name_len==3 && memcmp(tr->name,"u64",3)==0) { *outk=TY_U64; return 8; }
    if (tr->name_len==3 && memcmp(tr->name,"f64",3)==0) { *outk=TY_F64; return 8; }
    if (tr->name_len==3 && memcmp(tr->name,"i32",3)==0) { *outk=TY_I32; return 4; }
    if (tr->name_len==3 && memcmp(tr->name,"u32",3)==0) { *outk=TY_U32; return 4; }
    if (tr->name_len==3 && memcmp(tr->name,"f32",3)==0) { *outk=TY_F32; return 4; }
    if (tr->name_len==3 && memcmp(tr->name,"i16",3)==0) { *outk=TY_I16; return 2; }
    if (tr->name_len==3 && memcmp(tr->name,"u16",3)==0) { *outk=TY_U16; return 2; }
    if (tr->name_len==2 && memcmp(tr->name,"i8",2)==0)  { *outk=TY_I8;  return 1; }
    if (tr->name_len==2 && memcmp(tr->name,"u8",2)==0)  { *outk=TY_U8;  return 1; }
    if (tr->name_len==4 && memcmp(tr->name,"bool",4)==0){ *outk=TY_BOOL;return 1; }
    return 0;
}

/* Narrow SysV x86_64 case: struct of 1 or 2 scalar fields where each field occupies its own eightbyte
 * in C layout (no intra-eightbyte packing). This allows {i64,i32}, {i32,i64}, {f64,i32}, etc. */
static int is_supported_agg_reg(Program *prog, TypeRef ref, TypeKind kinds[2]) {
    if (ref.is_ptr || !ref.name) return 0;
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd=prog->structs.items[i];
        if (!name_eq(sd->name, sd->name_len, ref.name, ref.name_len)) continue;
        if (sd->fields.count != 1 && sd->fields.count != 2) return 0;
        int sz0=0, sz1=0;
        for (size_t j=0;j<sd->fields.count;j++) {
            int sz = agg_field_eightbyte(&sd->fields.items[j].type, &kinds[j]);
            if (sz == 0) return 0;
            if (j==0) sz0 = sz; else sz1 = sz;
        }
        if (sd->fields.count == 1) return 1;
        /* 2 fields: accept only if they are in separate eightbytes in C layout. */
        /* field 0 starts at 0. field 1 starts at align(sz1) rounded up from sz0. */
        int off1 = sz0;
        int align1 = sz1; if (align1 > 8) align1 = 8;
        int pad = (align1 - (off1 % align1)) % align1;
        off1 += pad;
        if (off1 < 8) return 0; /* same eightbyte => not a regpair, handled by packed path */
        /* both fields must be classifiable as INTEGER/SSE scalars (all our scalar kinds are) */
        return 2;
    }
    return 0;
}
static bool is_supported_agg2(Program *prog, TypeRef ref, TypeKind kinds[2]) {
    return is_supported_agg_reg(prog, ref, kinds) == 2;
}

/* SysV x86_64: 2 eightbytes, 3-4 fields; one eightbyte packs two 4B fields.
 * Each eightbyte is INTEGER (int/ptr) or SSE (one f64, or two packed f32 bits).
 * Covers {i32,i32,i32}, {i32,i32,i64}, {f64,i32,i32}, {f32,f32,i32}, {i32,i32,f64}, etc.
 * Param: INTEGER->GP reg, SSE->XMM reg; Return: INTEGER->rax/rdx, SSE->xmm0/xmm1. */
typedef struct { int nf, ne0, ne1; int sz[4]; TypeKind k[4]; TypeKind ebk[2]; } Agg2EB;

static int is_2eb_int_agg(Program *prog, TypeRef ref, Agg2EB *out) {
    if (ref.is_ptr || !ref.name) return 0;
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd=prog->structs.items[i];
        if (!name_eq(sd->name, sd->name_len, ref.name, ref.name_len)) continue;
        int nf=(int)sd->fields.count;
        if (nf<3 || nf>4) return 0; /* 1-2 field cases handled by other paths */
        int off=0, ne[2]={0,0}, sz[4], ok=1;
        int f64c[2]={0,0}, f32c[2]={0,0};
        TypeKind kk[4], ebkind[2]={TY_I64,TY_I64};
        for (int j=0;j<nf && ok;j++) {
            TypeRef *tr=&sd->fields.items[j].type;
            int ss=0; TypeKind kt=TY_I64;
            if (tr->is_ptr) { ss=8; kt=TY_PTR; }
            else if (tr->name && tr->name_len==3 && memcmp(tr->name,"i64",3)==0) { ss=8; kt=TY_I64; }
            else if (tr->name && tr->name_len==3 && memcmp(tr->name,"u64",3)==0) { ss=8; kt=TY_U64; }
            else if (tr->name && tr->name_len==3 && memcmp(tr->name,"f64",3)==0) { ss=8; kt=TY_F64;  }
            else if (tr->name && tr->name_len==3 && memcmp(tr->name,"f32",3)==0) { ss=4; kt=TY_F32; }
            else if (tr->name && tr->name_len==3 && memcmp(tr->name,"i32",3)==0) { ss=4; kt=TY_I32; }
            else if (tr->name && tr->name_len==3 && memcmp(tr->name,"u32",3)==0) { ss=4; kt=TY_U32; }
            else { ok=0; break; }
            int pad=(ss-(off%ss))%ss; off+=pad;
            int eb=off/8, ineb=off%8;
            if (eb>=2 || ineb+ss>8 || (ss==8 && ineb!=0)) { ok=0; break; }
            if (kt==TY_F64) { f64c[eb]++; ebkind[eb]=TY_F64; }
            else if (kt==TY_F32) { f32c[eb]++; ebkind[eb]=TY_F64; }
            ne[eb]++; sz[j]=ss; kk[j]=kt; off+=ss;
        }
        /* SSE eightbyte: exactly one f64 (8B) OR exactly two f32 (packed 32-bit bits). */
        for (int eb=0; eb<2 && ok; eb++) {
            if (f64c[eb]>0 && !(f64c[eb]==1 && f32c[eb]==0 && ne[eb]==1)) ok=0;
            if (f32c[eb]>0 && !(f32c[eb]==2 && f64c[eb]==0 && ne[eb]==2)) ok=0;
        }
        if (!ok || ne[0]<1 || ne[1]<1 || ne[0]>2 || ne[1]>2) return 0;
        if (out) {
            out->nf=nf; out->ne0=ne[0]; out->ne1=ne[1];
            out->ebk[0]=ebkind[0]; out->ebk[1]=ebkind[1];
            for (int j=0;j<nf;j++) { out->sz[j]=sz[j]; out->k[j]=kk[j]; }
        }
        return nf;
    }
    return 0;
}
static int is_2eb_3or4xi32_agg(Program *prog, TypeRef ref) { return is_2eb_int_agg(prog, ref, NULL) > 0; }

/* Narrow: 2x32-bit fields packed into one 8-byte INTEGER eightbyte (SysV x86_64 LE). */
static bool is_packed_2x32_agg(Program *prog, TypeRef ref, TypeKind kinds[2]) {
    if (ref.is_ptr || !ref.name) return false;
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd=prog->structs.items[i];
        if (!name_eq(sd->name, sd->name_len, ref.name, ref.name_len)) continue;
        if (sd->fields.count != 2) return false;
        for (size_t j=0;j<2;j++) {
            TypeRef *tr = &sd->fields.items[j].type;
            if (tr->is_ptr || !tr->name) return false;
            if (tr->name_len==3 && memcmp(tr->name,"i32",3)==0) { kinds[j]=TY_I32; continue; }
            if (tr->name_len==3 && memcmp(tr->name,"u32",3)==0) { kinds[j]=TY_U32; continue; }
            return false;
        }
        return true;
    }
    return false;
}

/* Narrow: 2xf32 packed into one 8-byte SSE eightbyte (SysV x86_64 LE). */
static bool is_packed_2xf32_agg(Program *prog, TypeRef ref) {
    if (ref.is_ptr || !ref.name) return false;
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd=prog->structs.items[i];
        if (!name_eq(sd->name, sd->name_len, ref.name, ref.name_len)) continue;
        if (sd->fields.count != 2) return false;
        for (size_t j=0;j<2;j++) {
            TypeRef *tr = &sd->fields.items[j].type;
            if (tr->is_ptr || !tr->name) return false;
            if (!(tr->name_len==3 && memcmp(tr->name,"f32",3)==0)) return false;
        }
        return true;
    }
    return false;
}

/* Narrow: mixed f32 + i32/u32 in one 8-byte eightbyte (SysV x86_64 LE).
 * ABI class is INTEGER (SysV: INTEGER wins over SSE when mixed in same eightbyte).
 * out_f32_index = 0 or 1 indicates which field is f32; other is i32/u32. */
static bool is_packed_f32_i32_agg(Program *prog, TypeRef ref, int *out_f32_index, TypeKind *out_int_kind) {
    if (ref.is_ptr || !ref.name) return false;
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd=prog->structs.items[i];
        if (!name_eq(sd->name, sd->name_len, ref.name, ref.name_len)) continue;
        if (sd->fields.count != 2) return false;
        int f32_idx = -1; int int_idx = -1; TypeKind ik = TY_UNKNOWN;
        for (size_t j=0;j<2;j++) {
            TypeRef *tr = &sd->fields.items[j].type;
            if (tr->is_ptr || !tr->name) return false;
            if (tr->name_len==3 && memcmp(tr->name,"f32",3)==0) { f32_idx=(int)j; }
            else if (tr->name_len==3 && memcmp(tr->name,"i32",3)==0) { int_idx=(int)j; ik=TY_I32; }
            else if (tr->name_len==3 && memcmp(tr->name,"u32",3)==0) { int_idx=(int)j; ik=TY_U32; }
            else return false;
        }
        if (f32_idx >= 0 && int_idx >= 0) { *out_f32_index = f32_idx; *out_int_kind = ik; return true; }
        return false;
    }
    return false;
}

/* General narrow case: N small scalar fields totaling <= 8 bytes (one eightbyte, LE).
 * Supports i8/u8/i16/u16/i32/u32/f32 fields. Returns field count (1..8) or 0.
 * Safety: requires C-like natural layout with NO padding and total size 8/16/32/64 bits.
 * Note: mixed f32+int in same eightbyte is INTEGER class per SysV ABI (handled by caller). */
static int is_packed_int8byte_agg(Program *prog, TypeRef ref, TypeKind kinds[8], int sizes[8]) {
    if (ref.is_ptr || !ref.name) return 0;
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd=prog->structs.items[i];
        if (!name_eq(sd->name, sd->name_len, ref.name, ref.name_len)) continue;
        if (sd->fields.count < 1 || sd->fields.count > 8) return 0;
        int total = 0;
        int off = 0;
        for (size_t j=0;j<sd->fields.count;j++) {
            TypeRef *tr = &sd->fields.items[j].type;
            if (tr->is_ptr || !tr->name) return 0;
            int sz = 0;
            if (tr->name_len==2 && memcmp(tr->name,"i8",2)==0) { kinds[j]=TY_I8; sz=8; }
            else if (tr->name_len==2 && memcmp(tr->name,"u8",2)==0) { kinds[j]=TY_U8; sz=8; }
            else if (tr->name_len==3 && memcmp(tr->name,"i16",3)==0) { kinds[j]=TY_I16; sz=16; }
            else if (tr->name_len==3 && memcmp(tr->name,"u16",3)==0) { kinds[j]=TY_U16; sz=16; }
            else if (tr->name_len==3 && memcmp(tr->name,"i32",3)==0) { kinds[j]=TY_I32; sz=32; }
            else if (tr->name_len==3 && memcmp(tr->name,"u32",3)==0) { kinds[j]=TY_U32; sz=32; }
            else if (tr->name_len==3 && memcmp(tr->name,"f32",3)==0) { kinds[j]=TY_F32; sz=32; }
            else return 0;
            int align = sz; /* natural alignment */
            int pad = (align - (off % align)) % align;
            if (pad != 0) return 0; /* no silent layout mismatch */
            sizes[j]=sz;
            off += sz;
            total += sz;
        }
        if (off != total) return 0;
        if (!(total == 64 || total == 32 || total == 16 || total == 8)) return 0;
        return (int)sd->fields.count;
    }
    return 0;
}

/* Narrow: 8x8-bit fields packed into one 8-byte INTEGER eightbyte (SysV x86_64 LE). */
static bool is_packed_8x8_agg(Program *prog, TypeRef ref, TypeKind kinds[8]) {
    if (ref.is_ptr || !ref.name) return false;
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd=prog->structs.items[i];
        if (!name_eq(sd->name, sd->name_len, ref.name, ref.name_len)) continue;
        if (sd->fields.count != 8) return false;
        for (size_t j=0;j<8;j++) {
            TypeRef *tr = &sd->fields.items[j].type;
            if (tr->is_ptr || !tr->name) return false;
            if (tr->name_len==2 && memcmp(tr->name,"i8",2)==0) { kinds[j]=TY_I8; continue; }
            if (tr->name_len==2 && memcmp(tr->name,"u8",2)==0) { kinds[j]=TY_U8; continue; }
            return false;
        }
        return true;
    }
    return false;
}

/* Narrow: 4x16-bit fields packed into one 8-byte INTEGER eightbyte (SysV x86_64 LE). */
static bool is_packed_4x16_agg(Program *prog, TypeRef ref, TypeKind kinds[4]) {
    if (ref.is_ptr || !ref.name) return false;
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd=prog->structs.items[i];
        if (!name_eq(sd->name, sd->name_len, ref.name, ref.name_len)) continue;
        if (sd->fields.count != 4) return false;
        for (size_t j=0;j<4;j++) {
            TypeRef *tr = &sd->fields.items[j].type;
            if (tr->is_ptr || !tr->name) return false;
            if (tr->name_len==3 && memcmp(tr->name,"i16",3)==0) { kinds[j]=TY_I16; continue; }
            if (tr->name_len==3 && memcmp(tr->name,"u16",3)==0) { kinds[j]=TY_U16; continue; }
            return false;
        }
        return true;
    }
    return false;
}

/* SysV MEMORY-class aggregate (by value): >=3 eightbyte scalar fields, all 8B.
 * Returned as slot count (>0) when safe to pass by memory copy; 0 otherwise. */
/* SysV MEMORY-class aggregate (by value): >=3 scalar fields, each occupying its own
 * eightbyte in C layout (field offset must be a multiple of 8). Supports 8B (i64/u64/f64/ptr)
 * and 4B (i32/u32/f32) scalar fields. Returns 8-byte slot count (== field count) or 0. */
static int sysv_memory_agg_slots(Program *prog, TypeRef ref) {
    if (ref.is_ptr || !ref.name) return 0;
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd=prog->structs.items[i];
        if (!name_eq(sd->name, sd->name_len, ref.name, ref.name_len)) continue;
        if (sd->fields.count < 3) return 0;
        int slots = 0, off = 0;
        for (size_t j=0;j<sd->fields.count;j++) {
            TypeRef *tr = &sd->fields.items[j].type;
            int sz = 0;
            if (tr->is_ptr) sz = 8;
            else if (tr->name && tr->name_len==3 && (memcmp(tr->name,"i64",3)==0 || memcmp(tr->name,"u64",3)==0 || memcmp(tr->name,"f64",3)==0)) sz = 8;
            else if (tr->name && tr->name_len==3 && (memcmp(tr->name,"i32",3)==0 || memcmp(tr->name,"u32",3)==0 || memcmp(tr->name,"f32",3)==0)) sz = 4;
            else return 0;
            int align = sz;
            int pad = (align - (off % align)) % align;
            off += pad;
            if (off % 8 != 0) return 0; /* two 4B fields sharing an eightbyte: not covered */
            off += sz;
            slots++;
        }
        return slots;
    }
    return 0;
}

static bool enum_has_payload(EnumDecl *ed) {
    if (!ed) return false;
    for(size_t i=0;i<ed->variants.count;i++) if (ed->variants.items[i].has_payload) return true;
    return false;
}

static void add_local(IRCtx *c, const char *name, size_t len, int slot, const char *type_name, size_t type_name_len, bool is_struct) {
    Local *l = (Local *)arena_alloc(c->arena, sizeof(Local), sizeof(void *));
    l->name = name; l->name_len = len; l->slot = slot;
    l->type_name = type_name; l->type_name_len = type_name_len; l->is_struct = is_struct;
    l->next = c->scope->locals;
    c->scope->locals = l;
}

static Local *find_local(IRCtx *c, const char *name, size_t len) {
    for (LocalScope *s = c->scope; s; s = s->parent) {
        for (Local *l = s->locals; l; l = l->next) {
            if (name_eq(l->name, l->name_len, name, len)) return l;
        }
    }
    return NULL;
}

static void gen_stmt(IRCtx *c, Stmt *s);
static int gen_expr(IRCtx *c, Expr *e);
static bool expr_is_float(IRCtx *c, Expr *e);
static int emit_imm(IRCtx *c, long long v);
static int emit_add(IRCtx *c, int a, int b);
static void emit_store_ptr(IRCtx *c, int addr, int val);
static int emit_addr_local(IRCtx *c, int slot);
static int emit_load_local(IRCtx *c, int slot);
static int enum_payload_slots(IRCtx *c, EnumDecl *ed);
static void gen_store_aggregate_to_ptr(IRCtx *c, Expr *e, int ptr_temp, Type agg_type);

/* Emit the two GP args for a 3xi32 aggregate argument (eightbyte0 packed in low/high 32,
 * eightbyte1 = field2). Returns true on success. */
static bool emit_3xi32_arg(IRCtx *c, Expr *a, TypeRef ptype, int *args, TypeKind *kinds, int *outi) {
    StructDecl *sd = find_struct(c->prog, ptype.name, ptype.name_len);
    Agg2EB ag;
    if (!is_2eb_int_agg(c->prog, ptype, &ag) || !sd) return false;
    int nf = ag.nf;
    int slots[4];
    bool have = false;
    if (a->kind == EXPR_IDENT) {
        Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
        if (loc && loc->is_struct) {
            for (int j=0;j<nf;j++) slots[j] = loc->slot + struct_field_offset(c->prog, sd, (size_t)j);
            have = true;
        }
    }
    if (a->kind == EXPR_STRUCT_LIT) {
        int base = c->fn->local_count; for (int k=0;k<nf;k++) new_local(c);
        for (int j=0;j<nf;j++) {
            Expr *fv=NULL;
            for (size_t q=0;q<a->as.struct_lit.fields.count;q++) {
                if (name_eq(a->as.struct_lit.fields.items[q].name,a->as.struct_lit.fields.items[q].name_len,sd->fields.items[j].name,sd->fields.items[j].name_len)) { fv=a->as.struct_lit.fields.items[q].value; break; }
            }
            int v = fv ? gen_expr(c,fv) : emit_imm(c,0);
            IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=base + struct_field_offset(c->prog,sd,(size_t)j); st.b=v; emit(c,st);
        }
        for (int j=0;j<nf;j++) slots[j] = base + struct_field_offset(c->prog,sd,(size_t)j);
        have = true;
    }
    if (!have) return false;
    int mask=emit_imm(c,0xFFFFFFFFLL);
    int sh=emit_imm(c,32);
    int n_e[2]={ag.ne0, ag.ne1};
    int b_e[2]={0, ag.ne0};
    for (int eb=0; eb<2; eb++) {
        int val;
        bool sse_f32pair = (ag.ebk[eb]==TY_F64 && n_e[eb]==2);
        if (n_e[eb]==1) {
            val = emit_load_local(c, slots[b_e[eb]]);
        } else {
            int fa=emit_load_local(c,slots[b_e[eb]]);
            int fb=emit_load_local(c,slots[b_e[eb]+1]);
            if (sse_f32pair) {
                fa=new_temp(c); IRInst ca; memset(&ca,0,sizeof(ca)); ca.op=IR_OP_F64_TO_F32BITS; ca.dst=fa; ca.a=emit_load_local(c,slots[b_e[eb]]); emit(c,ca);
                fb=new_temp(c); IRInst cb; memset(&cb,0,sizeof(cb)); cb.op=IR_OP_F64_TO_F32BITS; cb.dst=fb; cb.a=emit_load_local(c,slots[b_e[eb]+1]); emit(c,cb);
            }
            int lo=new_temp(c); IRInst i1; memset(&i1,0,sizeof(i1)); i1.op=IR_OP_AND; i1.dst=lo; i1.a=fa; i1.b=mask; emit(c,i1);
            int hi=new_temp(c); IRInst i2; memset(&i2,0,sizeof(i2)); i2.op=IR_OP_AND; i2.dst=hi; i2.a=fb; i2.b=mask; emit(c,i2);
            int his=new_temp(c); IRInst i3; memset(&i3,0,sizeof(i3)); i3.op=IR_OP_SHL; i3.dst=his; i3.a=hi; i3.b=sh; emit(c,i3);
            val=new_temp(c); IRInst i4; memset(&i4,0,sizeof(i4)); i4.op=IR_OP_OR; i4.dst=val; i4.a=lo; i4.b=his; emit(c,i4);
        }
        args[*outi]=val; kinds[*outi]=ag.ebk[eb]; (*outi)++;
    }
    return true;
}

static bool call_has_3xi32_param(IRCtx *c, FuncDecl *fd) {
    if (!fd) return false;
    for (size_t j=0;j<fd->params.count;j++) if (is_2eb_3or4xi32_agg(c->prog, fd->params.items[j].type)) return true;
    return false;
}

/* Unified lowering for extern calls whose only aggregate involvement is a 3xi32 regpair
 * (return and/or params). All other params must be scalars. sret_ptr >= 0 stores a returned
 * struct into sret_ptr's slots. Returns the scalar result temp (or 0 for struct return). */
static int gen_call_3xi32(IRCtx *c, Expr *e, int sret_ptr) {
    FuncDecl *fd = NULL;
    if (e->as.call.callee && e->as.call.callee->kind == EXPR_IDENT)
        fd = find_func(c->prog, e->as.call.callee->as.ident.name, e->as.call.callee->as.ident.len);
    size_t n = e->as.call.args.count;
    size_t n_exp = 0;
    for (size_t i=0;i<n;i++) {
        if (fd && i < fd->params.count && is_2eb_3or4xi32_agg(c->prog, fd->params.items[i].type)) n_exp += 2;
        else n_exp += 1;
    }
    int *args = n_exp ? (int*)arena_alloc(c->arena, n_exp*sizeof(int), sizeof(void*)) : NULL;
    TypeKind *kinds = n_exp ? (TypeKind*)arena_alloc(c->arena, n_exp*sizeof(TypeKind), sizeof(void*)) : NULL;
    int *mem = n_exp ? (int*)arena_alloc(c->arena, n_exp*sizeof(int), sizeof(void*)) : NULL;
    if (mem) for (size_t z=0;z<n_exp;z++) mem[z]=0;
    size_t outi=0;
    for (size_t i=0;i<n;i++) {
        Expr *a = e->as.call.args.items[i];
        if (fd && i < fd->params.count && is_2eb_3or4xi32_agg(c->prog, fd->params.items[i].type)) {
            if (!emit_3xi32_arg(c, a, fd->params.items[i].type, args, kinds, (int*)&outi)) {
                /* unsupported arg shape: encode as stack pointer (conservative) */
                args[outi]=gen_expr(c,a); kinds[outi]=TY_PTR; outi++;
            }
            continue;
        }
        args[outi]=gen_expr(c,a);
        TypeKind k=TY_UNKNOWN;
        if (fd && i < fd->params.count) { TypeRef tr=fd->params.items[i].type; if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f32",3)==0) k=TY_F32; else if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f64",3)==0) k=TY_F64; }
        kinds[outi]=k; outi++;
    }
    bool ret3 = fd && is_2eb_3or4xi32_agg(c->prog, fd->ret_type);
    IRInst ins; memset(&ins,0,sizeof(ins));
    ins.op=IR_OP_CALL;
    ins.dst=new_temp(c);
    ins.call_name=arena_strdup(c->arena, e->as.call.callee->as.ident.name, e->as.call.callee->as.ident.len);
    ins.args=args; ins.arg_count=outi; ins.arg_type_kinds=kinds; ins.arg_mem_slots=mem;
    if (ret3) {
        Agg2EB rag; is_2eb_int_agg(c->prog, fd->ret_type, &rag);
        ins.b=new_temp(c);
        ins.call_ret_agg2=2;
        ins.call_ret_agg2_kinds[0]=rag.ebk[0];
        ins.call_ret_agg2_kinds[1]=rag.ebk[1];
    } else if (fd) {
        if (!fd->ret_type.is_ptr && fd->ret_type.name_len==3 && memcmp(fd->ret_type.name,"f32",3)==0) ins.call_ret_kind=TY_F32;
        else if (!fd->ret_type.is_ptr && fd->ret_type.name_len==3 && memcmp(fd->ret_type.name,"f64",3)==0) ins.call_ret_kind=TY_F64;
    }
    emit(c,ins);
    if (ret3) {
        if (sret_ptr < 0) return 0;
        StructDecl *sd=find_struct(c->prog, fd->ret_type.name, fd->ret_type.name_len);
        Agg2EB ag;
        is_2eb_int_agg(c->prog, fd->ret_type, &ag);
        int nf=ag.nf;
        int total=struct_slot_count(c->prog,sd);
        int top=total-1;
        int dsts[2]={ins.dst, ins.b};
        int sh=emit_imm(c,32);
        int mask=emit_imm(c,0xFFFFFFFFLL);
        for (int ri=0; ri<nf; ri++) {
            int eb = (ri < ag.ne0) ? 0 : 1;
            int pos = (eb==0) ? ri : ri - ag.ne0;
            int n = (eb==0) ? ag.ne0 : ag.ne1;
            int src;
            if (n==1) src = dsts[eb];
            else if (pos==0) { src=new_temp(c); IRInst a; memset(&a,0,sizeof(a)); a.op=IR_OP_AND; a.dst=src; a.a=dsts[eb]; a.b=mask; emit(c,a); }
            else { int t=new_temp(c); IRInst s; memset(&s,0,sizeof(s)); s.op=IR_OP_SHR; s.dst=t; s.a=dsts[eb]; s.b=sh; emit(c,s); src=new_temp(c); IRInst a; memset(&a,0,sizeof(a)); a.op=IR_OP_AND; a.dst=src; a.a=t; a.b=mask; emit(c,a); }
            int val2=src;
            if (ag.ebk[eb]==TY_F64 && n==2) {
                /* SSE eightbyte with two packed f32: bits -> f64 representation */
                val2=new_temp(c); IRInst cv; memset(&cv,0,sizeof(cv)); cv.op=IR_OP_F32BITS_TO_F64; cv.dst=val2; cv.a=src; emit(c,cv);
            } else if (ag.sz[ri]==4) {
                /* sign-extend 32-bit */
                int val=new_temp(c); IRInst s1; memset(&s1,0,sizeof(s1)); s1.op=IR_OP_SHL; s1.dst=val; s1.a=src; s1.b=sh; emit(c,s1);
                val2=new_temp(c); IRInst s2; memset(&s2,0,sizeof(s2)); s2.op=IR_OP_SHR; s2.dst=val2; s2.a=val; s2.b=sh; emit(c,s2);
            }
            int off=struct_field_offset(c->prog,sd,(size_t)ri);
            int delta=(top-off)*8;
            int addr=sret_ptr;
            if (delta!=0) addr=emit_add(c,sret_ptr,emit_imm(c,delta));
            emit_store_ptr(c,addr,val2);
        }
    }
    return ret3 ? 0 : ins.dst;
}

static void gen_call_into_sret(IRCtx *c, Expr *e, int sret_ptr) {
    FuncDecl *fd = NULL;
    if (e->as.call.callee && e->as.call.callee->kind == EXPR_IDENT)
        fd = find_func(c->prog, e->as.call.callee->as.ident.name, e->as.call.callee->as.ident.len);
    if (fd && fd->is_extern && (is_2eb_3or4xi32_agg(c->prog, fd->ret_type) || call_has_3xi32_param(c, fd))) {
        gen_call_3xi32(c, e, sret_ptr);
        return;
    }
    TypeKind ret_agg2[2];
    int ret_agg_rc = (fd && fd->is_extern) ? is_supported_agg_reg(c->prog, fd->ret_type, ret_agg2) : 0;
    bool use_agg2_ret = (ret_agg_rc > 0);
    TypeKind pkret[2];
    bool use_packed32_ret = (!use_agg2_ret && fd && fd->is_extern && is_packed_2x32_agg(c->prog, fd->ret_type, pkret));
    TypeKind p4ret[4];
    bool use_packed16_ret = (!use_agg2_ret && !use_packed32_ret && fd && fd->is_extern && is_packed_4x16_agg(c->prog, fd->ret_type, p4ret));
    TypeKind p8ret[8];
    bool use_packed8_ret = (!use_agg2_ret && !use_packed32_ret && !use_packed16_ret && fd && fd->is_extern && is_packed_8x8_agg(c->prog, fd->ret_type, p8ret));
    TypeKind gkret[8]; int gszret[8];
    int gnret = (!use_agg2_ret && !use_packed32_ret && !use_packed16_ret && !use_packed8_ret && fd && fd->is_extern) ? is_packed_int8byte_agg(c->prog, fd->ret_type, gkret, gszret) : 0;
    /* exclude pure-2xf32 SSE case (handled separately) */
    if (gnret == 2 && gkret[0] == TY_F32 && gkret[1] == TY_F32) gnret = 0;
    bool use_packed_gen_ret = (gnret > 0);
    bool use_packed_2xf32_ret = (!use_agg2_ret && !use_packed32_ret && !use_packed16_ret && !use_packed8_ret && !use_packed_gen_ret && fd && fd->is_extern && is_packed_2xf32_agg(c->prog, fd->ret_type));
    size_t n = e->as.call.args.count;

    if (use_packed32_ret) {
        /* extern SysV packed 2x32 in one INTEGER eightbyte (rax) */
        /* build args (simple: scalars + packed/memory aggs) */
        size_t n_exp = 0;
        for (size_t i=0;i<n;i++) { TypeKind ak[2]; int rc = (i < fd->params.count) ? is_supported_agg_reg(c->prog, fd->params.items[i].type, ak) : 0; if (rc>0) n_exp += (size_t)rc; else n_exp += 1; }
        int *args = n_exp ? (int*)arena_alloc(c->arena, n_exp*sizeof(int), sizeof(void*)) : NULL;
        TypeKind *arg_kinds = n_exp ? (TypeKind*)arena_alloc(c->arena, n_exp*sizeof(TypeKind), sizeof(void*)) : NULL;
        int *arg_mem = n_exp ? (int*)arena_alloc(c->arena, n_exp*sizeof(int), sizeof(void*)) : NULL;
        if (arg_mem) for (size_t zi=0; zi<n_exp; zi++) arg_mem[zi]=0;
        size_t outi=0;
        for (size_t i=0;i<n;i++) {
            Expr *a = e->as.call.args.items[i];
            TypeKind ak2[2]; int agg_rc = (fd && i < fd->params.count) ? is_supported_agg_reg(c->prog, fd->params.items[i].type, ak2) : 0;
            if (agg_rc > 0 && a->kind == EXPR_IDENT) {
                Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    if (sd2 && (int)sd2->fields.count == agg_rc) {
                        for (int fi2=0; fi2<agg_rc; fi2++) { args[outi]=emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, (size_t)fi2)); arg_kinds[outi]=ak2[fi2]; outi++; }
                        continue;
                    }
                }
            }
            TypeKind pk2[2];
            bool packed32 = (fd && i < fd->params.count && is_packed_2x32_agg(c->prog, fd->params.items[i].type, pk2));
            if (packed32 && a->kind == EXPR_IDENT) {
                Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    if (sd2 && sd2->fields.count == 2) {
                        int f0 = emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, 0));
                        int f1 = emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, 1));
                        int mask = emit_imm(c, 0xFFFFFFFFLL);
                        int lo = new_temp(c); IRInst i1; memset(&i1,0,sizeof(i1)); i1.op=IR_OP_AND; i1.dst=lo; i1.a=f0; i1.b=mask; emit(c,i1);
                        int hi = new_temp(c); IRInst i2; memset(&i2,0,sizeof(i2)); i2.op=IR_OP_AND; i2.dst=hi; i2.a=f1; i2.b=mask; emit(c,i2);
                        int sh = emit_imm(c, 32);
                        int hi_sh = new_temp(c); IRInst i3; memset(&i3,0,sizeof(i3)); i3.op=IR_OP_SHL; i3.dst=hi_sh; i3.a=hi; i3.b=sh; emit(c,i3);
                        int packed = new_temp(c); IRInst i4; memset(&i4,0,sizeof(i4)); i4.op=IR_OP_OR; i4.dst=packed; i4.a=lo; i4.b=hi_sh; emit(c,i4);
                        args[outi]=packed; arg_kinds[outi]=TY_I64; outi++; continue;
                    }
                }
            }
            args[outi]=gen_expr(c,a);
            TypeKind k=TY_UNKNOWN;
            if (fd && i < fd->params.count) { TypeRef tr = fd->params.items[i].type; if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f32",3)==0) k=TY_F32; else if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f64",3)==0) k=TY_F64; }
            arg_kinds[outi]=k; outi++;
        }
        int dst0 = new_temp(c);
        IRInst ins; memset(&ins,0,sizeof(ins));
        ins.op=IR_OP_CALL; ins.dst=dst0;
        ins.call_name = arena_strdup(c->arena, e->as.call.callee->as.ident.name, e->as.call.callee->as.ident.len);
        ins.args=args; ins.arg_count=outi; ins.arg_type_kinds=arg_kinds; ins.arg_mem_slots=arg_mem;
        ins.call_ret_kind = TY_I64;
        emit(c, ins);
        /* unpack into struct slots */
        StructDecl *sd = NULL;
        for (size_t si=0; si<c->prog->structs.count; si++) { StructDecl *sdd=c->prog->structs.items[si]; if (name_eq(sdd->name,sdd->name_len, fd->ret_type.name, fd->ret_type.name_len)) { sd=sdd; break; } }
        if (sd && sd->fields.count==2) {
            int total_slots = struct_slot_count(c->prog, sd);
            int top = total_slots - 1;
            int off0 = struct_field_offset(c->prog, sd, 0);
            int off1 = struct_field_offset(c->prog, sd, 1);
            int mask = emit_imm(c, 0xFFFFFFFFLL);
            int sh32 = emit_imm(c, 32);
            int lo_raw = new_temp(c); IRInst i1; memset(&i1,0,sizeof(i1)); i1.op=IR_OP_AND; i1.dst=lo_raw; i1.a=dst0; i1.b=mask; emit(c,i1);
            int hi_raw = new_temp(c); IRInst i2; memset(&i2,0,sizeof(i2)); i2.op=IR_OP_SHR; i2.dst=hi_raw; i2.a=dst0; i2.b=sh32; emit(c,i2);
            int hi_masked = new_temp(c); IRInst i3; memset(&i3,0,sizeof(i3)); i3.op=IR_OP_AND; i3.dst=hi_masked; i3.a=hi_raw; i3.b=mask; emit(c,i3);
            /* sign-extend i32 fields */
            int lo = lo_raw;
            int hi = hi_masked;
            if (pkret[0] == TY_I32) {
                int t1 = new_temp(c); IRInst s1; memset(&s1,0,sizeof(s1)); s1.op=IR_OP_SHL; s1.dst=t1; s1.a=lo_raw; s1.b=sh32; emit(c,s1);
                lo = new_temp(c); IRInst s2; memset(&s2,0,sizeof(s2)); s2.op=IR_OP_SHR; s2.dst=lo; s2.a=t1; s2.b=sh32; emit(c,s2);
            }
            if (pkret[1] == TY_I32) {
                int t1 = new_temp(c); IRInst s1; memset(&s1,0,sizeof(s1)); s1.op=IR_OP_SHL; s1.dst=t1; s1.a=hi_masked; s1.b=sh32; emit(c,s1);
                hi = new_temp(c); IRInst s2; memset(&s2,0,sizeof(s2)); s2.op=IR_OP_SHR; s2.dst=hi; s2.a=t1; s2.b=sh32; emit(c,s2);
            }
            int delta0 = (top - off0) * 8;
            int delta1 = (top - off1) * 8;
            int addr0 = sret_ptr; int addr1 = sret_ptr;
            if (delta0 != 0) { addr0 = emit_add(c, sret_ptr, emit_imm(c, delta0)); }
            if (delta1 != 0) { addr1 = emit_add(c, sret_ptr, emit_imm(c, delta1)); }
            emit_store_ptr(c, addr0, lo);
            emit_store_ptr(c, addr1, hi);
        }
        return;
    }




    if (use_packed_2xf32_ret) {
        /* extern SysV packed 2xf32 in one SSE eightbyte */
        size_t n_exp = 0;
        for (size_t i=0;i<n;i++) { TypeKind ak[2]; int rc = (i < fd->params.count) ? is_supported_agg_reg(c->prog, fd->params.items[i].type, ak) : 0; if (rc>0) n_exp += (size_t)rc; else n_exp += 1; }
        int *args = n_exp ? (int*)arena_alloc(c->arena, n_exp*sizeof(int), sizeof(void*)) : NULL;
        TypeKind *arg_kinds = n_exp ? (TypeKind*)arena_alloc(c->arena, n_exp*sizeof(TypeKind), sizeof(void*)) : NULL;
        int *arg_mem = n_exp ? (int*)arena_alloc(c->arena, n_exp*sizeof(int), sizeof(void*)) : NULL;
        if (arg_mem) for (size_t zi=0; zi<n_exp; zi++) arg_mem[zi]=0;
        size_t outi=0;
        for (size_t i=0;i<n;i++) {
            Expr *a = e->as.call.args.items[i];
            TypeKind ak2[2]; int agg_rc = (fd && i < fd->params.count) ? is_supported_agg_reg(c->prog, fd->params.items[i].type, ak2) : 0;
            if (agg_rc > 0 && a->kind == EXPR_IDENT) {
                Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    if (sd2 && (int)sd2->fields.count == agg_rc) {
                        for (int fi2=0; fi2<agg_rc; fi2++) { args[outi]=emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, (size_t)fi2)); arg_kinds[outi]=ak2[fi2]; outi++; }
                        continue;
                    }
                }
            }
            if (fd && i < fd->params.count && is_packed_2xf32_agg(c->prog, fd->params.items[i].type) && a->kind == EXPR_IDENT) {
                Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    if (sd2 && sd2->fields.count == 2) {
                        int f0 = emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, 0));
                        int f1 = emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, 1));
                        int b0 = new_temp(c); IRInst c0; memset(&c0,0,sizeof(c0)); c0.op=IR_OP_F64_TO_F32BITS; c0.dst=b0; c0.a=f0; emit(c,c0);
                        int b1 = new_temp(c); IRInst c1; memset(&c1,0,sizeof(c1)); c1.op=IR_OP_F64_TO_F32BITS; c1.dst=b1; c1.a=f1; emit(c,c1);
                        int sh = emit_imm(c, 32);
                        int hi = new_temp(c); IRInst sh1; memset(&sh1,0,sizeof(sh1)); sh1.op=IR_OP_SHL; sh1.dst=hi; sh1.a=b1; sh1.b=sh; emit(c,sh1);
                        int packed = new_temp(c); IRInst or1; memset(&or1,0,sizeof(or1)); or1.op=IR_OP_OR; or1.dst=packed; or1.a=b0; or1.b=hi; emit(c,or1);
                        args[outi]=packed; arg_kinds[outi]=TY_F64; outi++; continue;
                    }
                }
            }
            if (fd && i < fd->params.count && is_packed_2xf32_agg(c->prog, fd->params.items[i].type) && a->kind == EXPR_STRUCT_LIT) {
                StructDecl *sd = find_struct(c->prog, a->as.struct_lit.name, a->as.struct_lit.name_len);
                if (sd && sd->fields.count==2) {
                    int vals[2] = {0,0};
                    for (size_t si=0; si<2; si++) {
                        Expr *fv=NULL; for(size_t j=0;j<a->as.struct_lit.fields.count;j++){ if(name_eq(a->as.struct_lit.fields.items[j].name,a->as.struct_lit.fields.items[j].name_len,sd->fields.items[si].name,sd->fields.items[si].name_len)){ fv=a->as.struct_lit.fields.items[j].value; break; } }
                        vals[si] = fv ? gen_expr(c, fv) : emit_imm(c,0);
                    }
                    int b0 = new_temp(c); IRInst c0; memset(&c0,0,sizeof(c0)); c0.op=IR_OP_F64_TO_F32BITS; c0.dst=b0; c0.a=vals[0]; emit(c,c0);
                    int b1 = new_temp(c); IRInst c1; memset(&c1,0,sizeof(c1)); c1.op=IR_OP_F64_TO_F32BITS; c1.dst=b1; c1.a=vals[1]; emit(c,c1);
                    int sh = emit_imm(c, 32);
                    int hi = new_temp(c); IRInst sh1; memset(&sh1,0,sizeof(sh1)); sh1.op=IR_OP_SHL; sh1.dst=hi; sh1.a=b1; sh1.b=sh; emit(c,sh1);
                    int packed = new_temp(c); IRInst or1; memset(&or1,0,sizeof(or1)); or1.op=IR_OP_OR; or1.dst=packed; or1.a=b0; or1.b=hi; emit(c,or1);
                    args[outi]=packed; arg_kinds[outi]=TY_F64; outi++; continue;
                }
            }
            args[outi]=gen_expr(c,a);
            TypeKind k=TY_UNKNOWN;
            if (fd && i < fd->params.count) { TypeRef tr = fd->params.items[i].type; if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f32",3)==0) k=TY_F32; else if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f64",3)==0) k=TY_F64; }
            arg_kinds[outi]=k; outi++;
        }
        int dst0 = new_temp(c);
        IRInst ins; memset(&ins,0,sizeof(ins));
        ins.op=IR_OP_CALL; ins.dst=dst0;
        ins.call_name = arena_strdup(c->arena, e->as.call.callee->as.ident.name, e->as.call.callee->as.ident.len);
        ins.args=args; ins.arg_count=outi; ins.arg_type_kinds=arg_kinds; ins.arg_mem_slots=arg_mem;
        ins.call_ret_kind = TY_F64;
        emit(c, ins);
        StructDecl *sd = NULL;
        for (size_t si=0; si<c->prog->structs.count; si++) { StructDecl *sdd=c->prog->structs.items[si]; if (name_eq(sdd->name,sdd->name_len, fd->ret_type.name, fd->ret_type.name_len)) { sd=sdd; break; } }
        if (sd && sd->fields.count==2) {
            int total_slots = struct_slot_count(c->prog, sd);
            int top = total_slots - 1;
            int off0 = struct_field_offset(c->prog, sd, 0);
            int off1 = struct_field_offset(c->prog, sd, 1);
            int bits = new_temp(c); IRInst mv; memset(&mv,0,sizeof(mv)); mv.op=IR_OP_MOV; mv.dst=bits; mv.a=dst0; emit(c,mv);
            int mask32 = emit_imm(c, 0xFFFFFFFFLL);
            int lo = new_temp(c); IRInst a0; memset(&a0,0,sizeof(a0)); a0.op=IR_OP_AND; a0.dst=lo; a0.a=bits; a0.b=mask32; emit(c,a0);
            int sh32 = emit_imm(c, 32);
            int hi = new_temp(c); IRInst shr; memset(&shr,0,sizeof(shr)); shr.op=IR_OP_SHR; shr.dst=hi; shr.a=bits; shr.b=sh32; emit(c,shr);
            int hi32 = new_temp(c); IRInst a1; memset(&a1,0,sizeof(a1)); a1.op=IR_OP_AND; a1.dst=hi32; a1.a=hi; a1.b=mask32; emit(c,a1);
            int f0 = new_temp(c); IRInst r0; memset(&r0,0,sizeof(r0)); r0.op=IR_OP_F32BITS_TO_F64; r0.dst=f0; r0.a=lo; emit(c,r0);
            int f1 = new_temp(c); IRInst r1; memset(&r1,0,sizeof(r1)); r1.op=IR_OP_F32BITS_TO_F64; r1.dst=f1; r1.a=hi32; emit(c,r1);
            int delta0 = (top - off0) * 8; int delta1 = (top - off1) * 8;
            int addr0 = sret_ptr; int addr1 = sret_ptr;
            if (delta0 != 0) { addr0 = emit_add(c, sret_ptr, emit_imm(c, delta0)); }
            if (delta1 != 0) { addr1 = emit_add(c, sret_ptr, emit_imm(c, delta1)); }
            emit_store_ptr(c, addr0, f0);
            emit_store_ptr(c, addr1, f1);
        }
        return;
    }
    if (use_packed_gen_ret) {
        int *args = n ? (int*)arena_alloc(c->arena, n*sizeof(int), sizeof(void*)) : NULL;
        TypeKind *arg_kinds = n ? (TypeKind*)arena_alloc(c->arena, n*sizeof(TypeKind), sizeof(void*)) : NULL;
        int *arg_mem = n ? (int*)arena_alloc(c->arena, n*sizeof(int), sizeof(void*)) : NULL;
        if (arg_mem) for (size_t zi=0; zi<n; zi++) arg_mem[zi]=0;
        for (size_t i=0;i<n;i++) {
            args[i]=gen_expr(c, e->as.call.args.items[i]);
            TypeKind k=TY_UNKNOWN;
            if (fd && i < fd->params.count) { TypeRef tr = fd->params.items[i].type; if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f32",3)==0) k=TY_F32; else if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f64",3)==0) k=TY_F64; }
            arg_kinds[i]=k;
        }
        int dst0 = new_temp(c);
        IRInst ins; memset(&ins,0,sizeof(ins));
        ins.op=IR_OP_CALL; ins.dst=dst0;
        ins.call_name = arena_strdup(c->arena, e->as.call.callee->as.ident.name, e->as.call.callee->as.ident.len);
        ins.args=args; ins.arg_count=n; ins.arg_type_kinds=arg_kinds; ins.arg_mem_slots=arg_mem;
        ins.call_ret_kind = TY_I64;
        emit(c, ins);
        StructDecl *sd = NULL;
        for (size_t si=0; si<c->prog->structs.count; si++) { StructDecl *sdd=c->prog->structs.items[si]; if (name_eq(sdd->name,sdd->name_len, fd->ret_type.name, fd->ret_type.name_len)) { sd=sdd; break; } }
        if (sd && (int)sd->fields.count==gnret) {
            int total_slots = struct_slot_count(c->prog, sd);
            int top = total_slots - 1;
            int bitoff = 0;
            for (int fi2=0; fi2<gnret; fi2++) {
                int off = struct_field_offset(c->prog, sd, (size_t)fi2);
                int delta = (top - off) * 8;
                int addr = sret_ptr;
                if (delta != 0) { addr = emit_add(c, sret_ptr, emit_imm(c, delta)); }
                int shifted = dst0;
                if (bitoff > 0) { int sh = emit_imm(c, bitoff); shifted = new_temp(c); IRInst ish; memset(&ish,0,sizeof(ish)); ish.op=IR_OP_SHR; ish.dst=shifted; ish.a=dst0; ish.b=sh; emit(c,ish); }
                long long maskv = (gszret[fi2]==8)?0xFFLL:(gszret[fi2]==16)?0xFFFFLL:0xFFFFFFFFLL;
                int mask = emit_imm(c, maskv);
                int raw = new_temp(c); IRInst im; memset(&im,0,sizeof(im)); im.op=IR_OP_AND; im.dst=raw; im.a=shifted; im.b=mask; emit(c,im);
                int val = raw;
                if (gkret[fi2]==TY_F32) {
                    val = new_temp(c); IRInst cv; memset(&cv,0,sizeof(cv)); cv.op=IR_OP_F32BITS_TO_F64; cv.dst=val; cv.a=raw; emit(c,cv);
                } else if (gkret[fi2]==TY_I8 || gkret[fi2]==TY_I16 || gkret[fi2]==TY_I32) {
                    int shamt = 64 - gszret[fi2];
                    int t1 = new_temp(c); IRInst s1; memset(&s1,0,sizeof(s1)); s1.op=IR_OP_SHL; s1.dst=t1; s1.a=raw; s1.b=emit_imm(c, shamt); emit(c,s1);
                    val = new_temp(c); IRInst s2; memset(&s2,0,sizeof(s2)); s2.op=IR_OP_SHR; s2.dst=val; s2.a=t1; s2.b=emit_imm(c, shamt); emit(c,s2);
                }
                emit_store_ptr(c, addr, val);
                bitoff += gszret[fi2];
            }
        }
        return;
    }
    if (use_packed8_ret) {
        int *args = n ? (int*)arena_alloc(c->arena, n*sizeof(int), sizeof(void*)) : NULL;
        TypeKind *arg_kinds = n ? (TypeKind*)arena_alloc(c->arena, n*sizeof(TypeKind), sizeof(void*)) : NULL;
        int *arg_mem = n ? (int*)arena_alloc(c->arena, n*sizeof(int), sizeof(void*)) : NULL;
        if (arg_mem) for (size_t zi=0; zi<n; zi++) arg_mem[zi]=0;
        for (size_t i=0;i<n;i++) {
            args[i]=gen_expr(c, e->as.call.args.items[i]);
            TypeKind k=TY_UNKNOWN;
            if (fd && i < fd->params.count) { TypeRef tr = fd->params.items[i].type; if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f32",3)==0) k=TY_F32; else if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f64",3)==0) k=TY_F64; }
            arg_kinds[i]=k;
        }
        int dst0 = new_temp(c);
        IRInst ins; memset(&ins,0,sizeof(ins));
        ins.op=IR_OP_CALL; ins.dst=dst0;
        ins.call_name = arena_strdup(c->arena, e->as.call.callee->as.ident.name, e->as.call.callee->as.ident.len);
        ins.args=args; ins.arg_count=n; ins.arg_type_kinds=arg_kinds; ins.arg_mem_slots=arg_mem;
        ins.call_ret_kind = TY_I64;
        emit(c, ins);
        StructDecl *sd = NULL;
        for (size_t si=0; si<c->prog->structs.count; si++) { StructDecl *sdd=c->prog->structs.items[si]; if (name_eq(sdd->name,sdd->name_len, fd->ret_type.name, fd->ret_type.name_len)) { sd=sdd; break; } }
        if (sd && sd->fields.count==8) {
            int total_slots = struct_slot_count(c->prog, sd);
            int top = total_slots - 1;
            int mask8 = emit_imm(c, 0xFFLL);
            for (int fi2=0; fi2<8; fi2++) {
                int off = struct_field_offset(c->prog, sd, (size_t)fi2);
                int delta = (top - off) * 8;
                int addr = sret_ptr;
                if (delta != 0) { addr = emit_add(c, sret_ptr, emit_imm(c, delta)); }
                int shifted = dst0;
                if (fi2 > 0) { int sh = emit_imm(c, 8*fi2); shifted = new_temp(c); IRInst ish; memset(&ish,0,sizeof(ish)); ish.op=IR_OP_SHR; ish.dst=shifted; ish.a=dst0; ish.b=sh; emit(c,ish); }
                int raw = new_temp(c); IRInst im; memset(&im,0,sizeof(im)); im.op=IR_OP_AND; im.dst=raw; im.a=shifted; im.b=mask8; emit(c,im);
                int val = raw;
                if (p8ret[fi2] == TY_I8) {
                    int t1 = new_temp(c); IRInst s1; memset(&s1,0,sizeof(s1)); s1.op=IR_OP_SHL; s1.dst=t1; s1.a=raw; s1.b=emit_imm(c,56); emit(c,s1);
                    val = new_temp(c); IRInst s2; memset(&s2,0,sizeof(s2)); s2.op=IR_OP_SHR; s2.dst=val; s2.a=t1; s2.b=emit_imm(c,56); emit(c,s2);
                }
                emit_store_ptr(c, addr, val);
            }
        }
        return;
    }
    if (use_packed16_ret) {
        /* extern SysV packed 4x16 in one INTEGER eightbyte (rax) */
        size_t n_exp = 0;
        for (size_t i=0;i<n;i++) { TypeKind ak[2]; int rc = (i < fd->params.count) ? is_supported_agg_reg(c->prog, fd->params.items[i].type, ak) : 0; if (rc>0) n_exp += (size_t)rc; else n_exp += 1; }
        int *args = n_exp ? (int*)arena_alloc(c->arena, n_exp*sizeof(int), sizeof(void*)) : NULL;
        TypeKind *arg_kinds = n_exp ? (TypeKind*)arena_alloc(c->arena, n_exp*sizeof(TypeKind), sizeof(void*)) : NULL;
        int *arg_mem = n_exp ? (int*)arena_alloc(c->arena, n_exp*sizeof(int), sizeof(void*)) : NULL;
        if (arg_mem) for (size_t zi=0; zi<n_exp; zi++) arg_mem[zi]=0;
        size_t outi=0;
        for (size_t i=0;i<n;i++) {
            Expr *a = e->as.call.args.items[i];
            TypeKind p4[4];
            bool packed16 = (fd && i < fd->params.count && is_packed_4x16_agg(c->prog, fd->params.items[i].type, p4));
            if (packed16 && a->kind == EXPR_IDENT) {
                Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    if (sd2 && sd2->fields.count == 4) {
                        int mask = emit_imm(c, 0xFFFFLL);
                        int packed = emit_imm(c, 0);
                        for (int fi2=0; fi2<4; fi2++) {
                            int fv = emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, (size_t)fi2));
                            int fv16 = new_temp(c); IRInst im; memset(&im,0,sizeof(im)); im.op=IR_OP_AND; im.dst=fv16; im.a=fv; im.b=mask; emit(c,im);
                            int part = fv16;
                            if (fi2 > 0) { int sh = emit_imm(c, 16 * fi2); part = new_temp(c); IRInst ish; memset(&ish,0,sizeof(ish)); ish.op=IR_OP_SHL; ish.dst=part; ish.a=fv16; ish.b=sh; emit(c,ish); }
                            int np = new_temp(c); IRInst io; memset(&io,0,sizeof(io)); io.op=IR_OP_OR; io.dst=np; io.a=packed; io.b=part; emit(c,io);
                            packed = np;
                        }
                        args[outi]=packed; arg_kinds[outi]=TY_I64; outi++; continue;
                    }
                }
            }
            args[outi]=gen_expr(c,a);
            TypeKind k=TY_UNKNOWN;
            if (fd && i < fd->params.count) { TypeRef tr = fd->params.items[i].type; if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f32",3)==0) k=TY_F32; else if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f64",3)==0) k=TY_F64; }
            arg_kinds[outi]=k; outi++;
        }
        int dst0 = new_temp(c);
        IRInst ins; memset(&ins,0,sizeof(ins));
        ins.op=IR_OP_CALL; ins.dst=dst0;
        ins.call_name = arena_strdup(c->arena, e->as.call.callee->as.ident.name, e->as.call.callee->as.ident.len);
        ins.args=args; ins.arg_count=outi; ins.arg_type_kinds=arg_kinds; ins.arg_mem_slots=arg_mem;
        ins.call_ret_kind = TY_I64;
        emit(c, ins);
        StructDecl *sd = NULL;
        for (size_t si=0; si<c->prog->structs.count; si++) { StructDecl *sdd=c->prog->structs.items[si]; if (name_eq(sdd->name,sdd->name_len, fd->ret_type.name, fd->ret_type.name_len)) { sd=sdd; break; } }
        if (sd && sd->fields.count==4) {
            int total_slots = struct_slot_count(c->prog, sd);
            int top = total_slots - 1;
            int mask16 = emit_imm(c, 0xFFFFLL);
            int sh16 = emit_imm(c, 16);
            int sh32 = emit_imm(c, 32);
            for (int fi2=0; fi2<4; fi2++) {
                int off = struct_field_offset(c->prog, sd, (size_t)fi2);
                int delta = (top - off) * 8;
                int addr = sret_ptr;
                if (delta != 0) { addr = emit_add(c, sret_ptr, emit_imm(c, delta)); }
                int shifted = dst0;
                if (fi2 > 0) {
                    int sh = emit_imm(c, 16*fi2);
                    shifted = new_temp(c); IRInst ish; memset(&ish,0,sizeof(ish)); ish.op=IR_OP_SHR; ish.dst=shifted; ish.a=dst0; ish.b=sh; emit(c,ish);
                }
                int raw = new_temp(c); IRInst im; memset(&im,0,sizeof(im)); im.op=IR_OP_AND; im.dst=raw; im.a=shifted; im.b=mask16; emit(c,im);
                int val = raw;
                if (p4ret[fi2] == TY_I16) {
                    int t1 = new_temp(c); IRInst s1; memset(&s1,0,sizeof(s1)); s1.op=IR_OP_SHL; s1.dst=t1; s1.a=raw; s1.b=emit_imm(c,48); emit(c,s1);
                    val = new_temp(c); IRInst s2; memset(&s2,0,sizeof(s2)); s2.op=IR_OP_SHR; s2.dst=val; s2.a=t1; s2.b=emit_imm(c,48); emit(c,s2);
                }
                (void)sh16; (void)sh32;
                emit_store_ptr(c, addr, val);
            }
        }
        return;
    }

    if (use_agg2_ret) {
        /* extern SysV 1-2x8B aggregate return: no sret; receive in regs */
        /* build args (expand agg reg params same as gen_call) */
        size_t n_exp = 0;
        for (size_t i=0;i<n;i++) { TypeKind ak[2]; int rc = (i < fd->params.count) ? is_supported_agg_reg(c->prog, fd->params.items[i].type, ak) : 0; if (rc>0) n_exp += (size_t)rc; else n_exp += 1; }
        int *args = n_exp ? (int*)arena_alloc(c->arena, n_exp*sizeof(int), sizeof(void*)) : NULL;
        TypeKind *arg_kinds = n_exp ? (TypeKind*)arena_alloc(c->arena, n_exp*sizeof(TypeKind), sizeof(void*)) : NULL;
        int *arg_mem = n_exp ? (int*)arena_alloc(c->arena, n_exp*sizeof(int), sizeof(void*)) : NULL;
        if (arg_mem) for (size_t zi=0; zi<n_exp; zi++) arg_mem[zi]=0;
        size_t outi=0;
        for (size_t i=0;i<n;i++) {
            Expr *a = e->as.call.args.items[i];
            TypeKind ak2[2];
            int agg_rc = (fd && i < fd->params.count) ? is_supported_agg_reg(c->prog, fd->params.items[i].type, ak2) : 0;
            bool expand_agg2 = (agg_rc > 0);
            if (expand_agg2 && a->kind == EXPR_IDENT) {
                Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    if (sd2 && (int)sd2->fields.count == agg_rc) {
                        for (int fi2=0; fi2<agg_rc; fi2++) { args[outi]=emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, (size_t)fi2)); arg_kinds[outi]=ak2[fi2]; outi++; }
                        continue;
                    }
                }
            }
            /* MEMORY-class aggregate by value */
            if (fd && fd->is_extern && i < fd->params.count) {
                int ms = sysv_memory_agg_slots(c->prog, fd->params.items[i].type);
                if (ms > 0 && a->kind == EXPR_IDENT) {
                    Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                    if (loc && loc->is_struct) {
                        StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                        int base_slot = loc->slot;
                        if (sd2 && sd2->fields.count>0) base_slot = loc->slot + struct_slot_count(c->prog, sd2) - 1;
                        args[outi] = emit_addr_local(c, base_slot);
                        arg_kinds[outi] = TY_PTR;
                        arg_mem[outi] = ms;
                        outi++; continue;
                    }
                }
            }
            /* normal scalar arg */
            args[outi]=gen_expr(c,a);
            TypeKind k=TY_UNKNOWN;
            if (fd && i < fd->params.count) {
                TypeRef tr = fd->params.items[i].type;
                if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f32",3)==0) k=TY_F32;
                else if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f64",3)==0) k=TY_F64;
            } else if (a && a->kind==EXPR_IDENT) {
                Local *lc=find_local(c,a->as.ident.name,a->as.ident.len);
                if (lc && lc->type_name_len==3 && memcmp(lc->type_name,"f32",3)==0) k=TY_F32;
                else if (lc && lc->type_name_len==3 && memcmp(lc->type_name,"f64",3)==0) k=TY_F64;
            } else if (a && a->kind==EXPR_FLOAT) { k = a->as.float_lit.is_f32?TY_F32:TY_F64; }
            arg_kinds[outi]=k; outi++;
        }
        int dst0 = new_temp(c);
        int dst1 = new_temp(c);
        IRInst ins; memset(&ins,0,sizeof(ins));
        ins.op=IR_OP_CALL; ins.dst=dst0; ins.b=dst1;
        ins.call_name = arena_strdup(c->arena, e->as.call.callee->as.ident.name, e->as.call.callee->as.ident.len);
        ins.args=args; ins.arg_count=outi; ins.arg_type_kinds=arg_kinds; ins.arg_mem_slots=arg_mem;
        ins.call_ret_agg2 = ret_agg_rc;
        for (int ri=0; ri<ret_agg_rc && ri<2; ri++) ins.call_ret_agg2_kinds[ri]=ret_agg2[ri];
        emit(c, ins);
        /* store returned regs into sret_ptr's struct slots */
        StructDecl *sd = NULL;
        for (size_t si=0; si<c->prog->structs.count; si++) { StructDecl *sdd=c->prog->structs.items[si]; if (name_eq(sdd->name,sdd->name_len, fd->ret_type.name, fd->ret_type.name_len)) { sd=sdd; break; } }
        if (sd && (int)sd->fields.count==ret_agg_rc) {
            int total_slots = struct_slot_count(c->prog, sd);
            int top = total_slots - 1;
            int dsts[2] = { dst0, dst1 };
            for (int ri=0; ri<ret_agg_rc; ri++) {
                int off = struct_field_offset(c->prog, sd, (size_t)ri);
                int delta = (top - off) * 8;
                int addr = sret_ptr;
                if (delta != 0) { addr = emit_add(c, sret_ptr, emit_imm(c, delta)); }
                emit_store_ptr(c, addr, dsts[ri]);
            }
        }
        return;
    }

    int *args = (int *)arena_alloc(c->arena, (n+1) * sizeof(int), sizeof(void *));
    int *arg_mem = (int*)arena_alloc(c->arena, (n+1) * sizeof(int), sizeof(void*));
    for (size_t zi=0; zi<n+1; zi++) arg_mem[zi]=0;
    args[0] = sret_ptr;
    for (size_t i = 0; i < n; i++) {
        Expr *a = e->as.call.args.items[i];
        if (a->kind == EXPR_IDENT) {
            Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
            if (loc && loc->is_struct) {
                StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                int base_slot = loc->slot;
                if (sd2 && sd2->fields.count>0) base_slot = loc->slot + struct_slot_count(c->prog, sd2) - 1;
                args[i+1] = emit_addr_local(c, base_slot);
                if (fd && fd->is_extern && i < fd->params.count) arg_mem[i+1] = sysv_memory_agg_slots(c->prog, fd->params.items[i].type);
                continue;
            }
            if (loc && loc->type_name) {
                EnumDecl *ed2 = find_enum(c->prog, loc->type_name, loc->type_name_len);
                if (ed2 && enum_has_payload(ed2)) {
                    int ps = enum_payload_slots(c, ed2);
                    args[i+1] = emit_addr_local(c, loc->slot + ps); continue;
                }
            }
        }
        if (a->kind == EXPR_CALL && a->as.call.callee->kind == EXPR_IDENT) {
            FuncDecl *cfd = find_func(c->prog, a->as.call.callee->as.ident.name, a->as.call.callee->as.ident.len);
            TypeKind rk=TY_UNKNOWN; const char*rn=NULL; size_t rnl=0;
            if (cfd && is_aggregate_type(c->prog, cfd->ret_type, &rk, &rn, &rnl)) {
                if (rk == TY_STRUCT) {
                    StructDecl *sd = find_struct(c->prog, rn, rnl);
                    int total_slots = struct_slot_count(c->prog, sd);
                    int tmp_base = c->fn->local_count; for(int k=0;k<total_slots;k++) new_local(c);
                    int tmp_ptr = emit_addr_local(c, tmp_base + total_slots - 1);
                    gen_call_into_sret(c, a, tmp_ptr);
                    args[i+1] = tmp_ptr;
                    if (fd && fd->is_extern && i < fd->params.count) arg_mem[i+1] = sysv_memory_agg_slots(c->prog, fd->params.items[i].type);
                    continue;
                } else {
                    EnumDecl *ed = find_enum(c->prog, rn, rnl);
                    int ps = enum_payload_slots(c, ed);
                    int tmp_base = c->fn->local_count; for(int k=0;k<ps+1;k++) new_local(c);
                    int tmp_ptr = emit_addr_local(c, tmp_base + ps);
                    gen_call_into_sret(c, a, tmp_ptr);
                    args[i+1] = tmp_ptr; continue;
                }
            }
        }
        /* nested struct field passed as arg: b.p where p is struct type */
        if (a->kind == EXPR_FIELD && a->as.field.base->kind == EXPR_IDENT) {
            Local *bloc = find_local(c, a->as.field.base->as.ident.name, a->as.field.base->as.ident.len);
            if (bloc && bloc->is_struct) {
                StructDecl *bsd = find_struct(c->prog, bloc->type_name, bloc->type_name_len);
                if (bsd) {
                    bool done_nf = false;
                    for (size_t fi=0; fi<bsd->fields.count && !done_nf; fi++) {
                        if (name_eq(bsd->fields.items[fi].name, bsd->fields.items[fi].name_len, a->as.field.name, a->as.field.name_len)) {
                            TypeRef ftr = bsd->fields.items[fi].type;
                            if (!ftr.is_ptr && ftr.name) {
                                StructDecl *fsd = find_struct(c->prog, ftr.name, ftr.name_len);
                                if (fsd) {
                                    int foff = struct_field_offset(c->prog, bsd, fi);
                                    int fsz = struct_field_size(c->prog, bsd, fi);
                                    args[i+1] = emit_addr_local(c, bloc->slot + foff + fsz - 1);
                                    done_nf = true;
                                }
                            }
                        }
                    }
                    if (done_nf) continue;
                }
            }
        }
        if (a->kind == EXPR_STRUCT_LIT) {
            StructDecl *sd = find_struct(c->prog, a->as.struct_lit.name, a->as.struct_lit.name_len);
            if (sd) {
                int total_slots = struct_slot_count(c->prog, sd);
                int tmp_base = c->fn->local_count; for(int k=0;k<total_slots;k++) new_local(c);
                for (size_t si=0; si<sd->fields.count; si++) {
                    Expr *fv=NULL; for(size_t j=0;j<a->as.struct_lit.fields.count;j++){ if(name_eq(a->as.struct_lit.fields.items[j].name,a->as.struct_lit.fields.items[j].name_len,sd->fields.items[si].name,sd->fields.items[si].name_len)){ fv=a->as.struct_lit.fields.items[j].value; break; } }
                    int foff = struct_field_offset(c->prog, sd, si);
                    int fsz = struct_field_size(c->prog, sd, si);
                    TypeRef ftr = sd->fields.items[si].type;
                    StructDecl *fsd = (!ftr.is_ptr && ftr.name) ? find_struct(c->prog, ftr.name, ftr.name_len) : NULL;
                    if (fsd && fsz > 1 && fv && fv->kind == EXPR_STRUCT_LIT) {
                        for (size_t ni=0; ni<fsd->fields.count; ni++) {
                            Expr *nv=NULL; for(size_t nj=0; nj<fv->as.struct_lit.fields.count; nj++){ if(name_eq(fv->as.struct_lit.fields.items[nj].name,fv->as.struct_lit.fields.items[nj].name_len,fsd->fields.items[ni].name,fsd->fields.items[ni].name_len)){ nv=fv->as.struct_lit.fields.items[nj].value; break; } }
                            int v = nv ? gen_expr(c, nv) : emit_imm(c,0);
                            IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=tmp_base + foff + struct_field_offset(c->prog, fsd, ni); st.b=v; emit(c,st);
                        }
                    } else if (fsd && fsz > 1 && fv && fv->kind == EXPR_IDENT) {
                        Local *src = find_local(c, fv->as.ident.name, fv->as.ident.len);
                        if (src && src->is_struct) {
                            for (int k=0;k<fsz;k++){ IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=tmp_base+foff+k; st.b=emit_load_local(c, src->slot+k); emit(c,st); }
                        }
                    } else {
                        int v = fv ? gen_expr(c, fv) : emit_imm(c,0);
                        IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=tmp_base + foff; st.b=v; emit(c,st);
                    }
                }
                args[i+1] = emit_addr_local(c, tmp_base + total_slots - 1);
                continue;
            }
        }
        args[i+1] = gen_expr(c, a);
    }
    IRInst ins; memset(&ins, 0, sizeof(ins));
    ins.op = IR_OP_CALL;
    ins.dst = new_temp(c);
    ins.call_name = arena_strdup(c->arena, e->as.call.callee->as.ident.name, e->as.call.callee->as.ident.len);
    ins.args = args;
    ins.arg_count = n+1;
    if (fd && fd->is_variadic) ins.is_variadic_call = true;
    if (fd) {
        if (!fd->ret_type.is_ptr && fd->ret_type.name_len==3 && memcmp(fd->ret_type.name,"f32",3)==0) ins.call_ret_kind = TY_F32;
        else if (!fd->ret_type.is_ptr && fd->ret_type.name_len==3 && memcmp(fd->ret_type.name,"f64",3)==0) ins.call_ret_kind = TY_F64;
    }
    ins.arg_type_kinds = (TypeKind*)arena_alloc(c->arena, (n+1) * sizeof(TypeKind), sizeof(void*));
    ins.arg_type_kinds[0] = TY_PTR;
    for (size_t i=0;i<n;i++) {
        TypeKind k = TY_UNKNOWN;
        if (fd && i < fd->params.count) {
            TypeRef tr = fd->params.items[i].type;
            if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f32",3)==0) k = TY_F32;
            else if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f64",3)==0) k = TY_F64;
        }
        ins.arg_type_kinds[i+1] = k;
    }
    ins.arg_mem_slots = arg_mem;
    emit(c, ins);
}

static int gen_call(IRCtx *c, Expr *e) {
    // args
    size_t n = e->as.call.args.count;
    int *args = NULL;
    FuncDecl *fd = NULL;
    if (e->as.call.callee && e->as.call.callee->kind == EXPR_IDENT)
        fd = find_func(c->prog, e->as.call.callee->as.ident.name, e->as.call.callee->as.ident.len);
    if (fd && fd->is_extern && (is_2eb_3or4xi32_agg(c->prog, fd->ret_type) || call_has_3xi32_param(c, fd))) {
        return gen_call_3xi32(c, e, -1);
    }

    /* precompute expanded arg count for extern agg regpair params (1 or 2 eightbytes) */
    size_t n_exp = n;
    if (fd && fd->is_extern && n > 0) {
        n_exp = 0;
        for (size_t i=0;i<n;i++) {
            TypeKind ak[2];
            int rc = (i < fd->params.count) ? is_supported_agg_reg(c->prog, fd->params.items[i].type, ak) : 0;
            if (rc > 0) n_exp += (size_t)rc;
            else n_exp += 1;
        }
    }

    TypeKind *arg_kinds = NULL;
    int *arg_mem_slots = NULL;
    if (n_exp > 0) {
        args = (int *)arena_alloc(c->arena, n_exp * sizeof(int), sizeof(void *));
        arg_kinds = (TypeKind*)arena_alloc(c->arena, n_exp * sizeof(TypeKind), sizeof(void*));
        arg_mem_slots = (int*)arena_alloc(c->arena, n_exp * sizeof(int), sizeof(void*));
        for (size_t zi=0; zi<n_exp; zi++) arg_mem_slots[zi] = 0;
        size_t outi = 0;
        for (size_t i = 0; i < n; i++) {
            Expr *a = e->as.call.args.items[i];
            TypeKind ak2[2];
            int agg_rc = (fd && fd->is_extern && i < fd->params.count) ? is_supported_agg_reg(c->prog, fd->params.items[i].type, ak2) : 0;
            bool expand_agg2 = (agg_rc > 0);
            if (expand_agg2 && a->kind == EXPR_IDENT) {
                Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    if (sd2 && (int)sd2->fields.count == agg_rc) {
                        /* SysV: pass fields in order */
                        for (int fi2=0; fi2<agg_rc; fi2++) {
                            int off = struct_field_offset(c->prog, sd2, (size_t)fi2);
                            args[outi] = emit_load_local(c, loc->slot + off);
                            arg_kinds[outi] = ak2[fi2]; outi++;
                        }
                        continue;
                    }
                }
            }
            if (expand_agg2) {
                /* fallback for non-ident: materialize temp and load fields */
                if (a->kind == EXPR_STRUCT_LIT) {
                    StructDecl *sd = find_struct(c->prog, a->as.struct_lit.name, a->as.struct_lit.name_len);
                    if (sd && (int)sd->fields.count==agg_rc) {
                        int total_slots = struct_slot_count(c->prog, sd);
                        int tmp_base = c->fn->local_count; for(int k=0;k<total_slots;k++) new_local(c);
                        for (size_t si=0; si<sd->fields.count; si++) {
                            Expr *fv=NULL; for(size_t j=0;j<a->as.struct_lit.fields.count;j++){ if(name_eq(a->as.struct_lit.fields.items[j].name,a->as.struct_lit.fields.items[j].name_len,sd->fields.items[si].name,sd->fields.items[si].name_len)){ fv=a->as.struct_lit.fields.items[j].value; break; } }
                            int foff = struct_field_offset(c->prog, sd, si);
                            int v = fv ? gen_expr(c, fv) : emit_imm(c,0);
                            IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=tmp_base + foff; st.b=v; emit(c,st);
                        }
                        for (int fi2=0; fi2<agg_rc; fi2++) {
                            args[outi] = emit_load_local(c, tmp_base + struct_field_offset(c->prog, sd, (size_t)fi2));
                            arg_kinds[outi]=ak2[fi2]; outi++;
                        }
                        continue;
                    }
                }
                /* unsupported shape for this narrow path; fall back to old pointer behavior */
            }

            /* packed 2x32 (i32/u32) aggregate-by-value (1 eightbyte) */
            {
                TypeKind pk2[2];
                bool packed32 = (fd && fd->is_extern && i < fd->params.count && is_packed_2x32_agg(c->prog, fd->params.items[i].type, pk2));
                if (packed32 && a->kind == EXPR_IDENT) {
                    Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                    if (loc && loc->is_struct) {
                        StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                        if (sd2 && sd2->fields.count == 2) {
                            int f0 = emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, 0));
                            int f1 = emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, 1));
                            int mask = emit_imm(c, 0xFFFFFFFFLL);
                            int lo = new_temp(c); IRInst i1; memset(&i1,0,sizeof(i1)); i1.op=IR_OP_AND; i1.dst=lo; i1.a=f0; i1.b=mask; emit(c,i1);
                            int hi = new_temp(c); IRInst i2; memset(&i2,0,sizeof(i2)); i2.op=IR_OP_AND; i2.dst=hi; i2.a=f1; i2.b=mask; emit(c,i2);
                            int sh = emit_imm(c, 32);
                            int hi_sh = new_temp(c); IRInst i3; memset(&i3,0,sizeof(i3)); i3.op=IR_OP_SHL; i3.dst=hi_sh; i3.a=hi; i3.b=sh; emit(c,i3);
                            int packed = new_temp(c); IRInst i4; memset(&i4,0,sizeof(i4)); i4.op=IR_OP_OR; i4.dst=packed; i4.a=lo; i4.b=hi_sh; emit(c,i4);
                            args[outi] = packed; arg_kinds[outi] = TY_I64; outi++; continue;
                        }
                    }
                }
                if (packed32 && a->kind == EXPR_STRUCT_LIT) {
                    StructDecl *sd = find_struct(c->prog, a->as.struct_lit.name, a->as.struct_lit.name_len);
                    if (sd && sd->fields.count==2) {
                        int vals[2] = {0,0};
                        for (size_t si=0; si<2; si++) {
                            Expr *fv=NULL; for(size_t j=0;j<a->as.struct_lit.fields.count;j++){ if(name_eq(a->as.struct_lit.fields.items[j].name,a->as.struct_lit.fields.items[j].name_len,sd->fields.items[si].name,sd->fields.items[si].name_len)){ fv=a->as.struct_lit.fields.items[j].value; break; } }
                            vals[si] = fv ? gen_expr(c, fv) : emit_imm(c,0);
                        }
                        int mask = emit_imm(c, 0xFFFFFFFFLL);
                        int lo = new_temp(c); IRInst i1; memset(&i1,0,sizeof(i1)); i1.op=IR_OP_AND; i1.dst=lo; i1.a=vals[0]; i1.b=mask; emit(c,i1);
                        int hi = new_temp(c); IRInst i2; memset(&i2,0,sizeof(i2)); i2.op=IR_OP_AND; i2.dst=hi; i2.a=vals[1]; i2.b=mask; emit(c,i2);
                        int sh = emit_imm(c, 32);
                        int hi_sh = new_temp(c); IRInst i3; memset(&i3,0,sizeof(i3)); i3.op=IR_OP_SHL; i3.dst=hi_sh; i3.a=hi; i3.b=sh; emit(c,i3);
                        int packed = new_temp(c); IRInst i4; memset(&i4,0,sizeof(i4)); i4.op=IR_OP_OR; i4.dst=packed; i4.a=lo; i4.b=hi_sh; emit(c,i4);
                        args[outi] = packed; arg_kinds[outi] = TY_I64; outi++; continue;
                    }
                }
                /* if packed32 but unsupported shape, fall through to normal (will likely be guarded/mismatch) */
            }
            /* packed 4x16 (i16/u16) aggregate-by-value (1 eightbyte) */
            {
                TypeKind p4[4];
                bool packed16 = (fd && fd->is_extern && i < fd->params.count && is_packed_4x16_agg(c->prog, fd->params.items[i].type, p4));
                if (packed16 && a->kind == EXPR_IDENT) {
                    Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                    if (loc && loc->is_struct) {
                        StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                        if (sd2 && sd2->fields.count == 4) {
                            int mask = emit_imm(c, 0xFFFFLL);
                            int packed = emit_imm(c, 0);
                            for (int fi2=0; fi2<4; fi2++) {
                                int fv = emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, (size_t)fi2));
                                int fv16 = new_temp(c); IRInst im; memset(&im,0,sizeof(im)); im.op=IR_OP_AND; im.dst=fv16; im.a=fv; im.b=mask; emit(c,im);
                                int part = fv16;
                                if (fi2 > 0) {
                                    int sh = emit_imm(c, 16 * fi2);
                                    part = new_temp(c); IRInst ish; memset(&ish,0,sizeof(ish)); ish.op=IR_OP_SHL; ish.dst=part; ish.a=fv16; ish.b=sh; emit(c,ish);
                                }
                                int np = new_temp(c); IRInst io; memset(&io,0,sizeof(io)); io.op=IR_OP_OR; io.dst=np; io.a=packed; io.b=part; emit(c,io);
                                packed = np;
                            }
                            args[outi] = packed; arg_kinds[outi] = TY_I64; outi++; continue;
                        }
                    }
                }
            }
            /* packed 8x8 (i8/u8) aggregate-by-value (1 eightbyte) */
            {
                TypeKind p8[8];
                bool packed8 = (fd && fd->is_extern && i < fd->params.count && is_packed_8x8_agg(c->prog, fd->params.items[i].type, p8));
                if (packed8 && a->kind == EXPR_IDENT) {
                    Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                    if (loc && loc->is_struct) {
                        StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                        if (sd2 && sd2->fields.count == 8) {
                            int mask = emit_imm(c, 0xFFLL);
                            int packed = emit_imm(c, 0);
                            for (int fi2=0; fi2<8; fi2++) {
                                int fv = emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, (size_t)fi2));
                                int fv8 = new_temp(c); IRInst im; memset(&im,0,sizeof(im)); im.op=IR_OP_AND; im.dst=fv8; im.a=fv; im.b=mask; emit(c,im);
                                int part = fv8;
                                if (fi2 > 0) {
                                    int sh = emit_imm(c, 8 * fi2);
                                    part = new_temp(c); IRInst ish; memset(&ish,0,sizeof(ish)); ish.op=IR_OP_SHL; ish.dst=part; ish.a=fv8; ish.b=sh; emit(c,ish);
                                }
                                int np = new_temp(c); IRInst io; memset(&io,0,sizeof(io)); io.op=IR_OP_OR; io.dst=np; io.a=packed; io.b=part; emit(c,io);
                                packed = np;
                            }
                            args[outi] = packed; arg_kinds[outi] = TY_I64; outi++; continue;
                        }
                    }
                }
            }
            /* packed 2xf32 (one SSE eightbyte) */
            if (fd && fd->is_extern && i < fd->params.count && is_packed_2xf32_agg(c->prog, fd->params.items[i].type)) {
                if (a->kind == EXPR_IDENT) {
                    Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                    if (loc && loc->is_struct) {
                        StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                        if (sd2 && sd2->fields.count == 2) {
                            int f0 = emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, 0));
                            int f1 = emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, 1));
                            int b0 = new_temp(c); IRInst c0; memset(&c0,0,sizeof(c0)); c0.op=IR_OP_F64_TO_F32BITS; c0.dst=b0; c0.a=f0; emit(c,c0);
                            int b1 = new_temp(c); IRInst c1; memset(&c1,0,sizeof(c1)); c1.op=IR_OP_F64_TO_F32BITS; c1.dst=b1; c1.a=f1; emit(c,c1);
                            int sh = emit_imm(c, 32);
                            int hi = new_temp(c); IRInst sh1; memset(&sh1,0,sizeof(sh1)); sh1.op=IR_OP_SHL; sh1.dst=hi; sh1.a=b1; sh1.b=sh; emit(c,sh1);
                            int packed = new_temp(c); IRInst or1; memset(&or1,0,sizeof(or1)); or1.op=IR_OP_OR; or1.dst=packed; or1.a=b0; or1.b=hi; emit(c,or1);
                            args[outi] = packed; arg_kinds[outi] = TY_F64; outi++; continue;
                        }
                    }
                }
                if (a->kind == EXPR_STRUCT_LIT) {
                    StructDecl *sd = find_struct(c->prog, a->as.struct_lit.name, a->as.struct_lit.name_len);
                    if (sd && sd->fields.count==2) {
                        int vals[2] = {0,0};
                        for (size_t si=0; si<2; si++) {
                            Expr *fv=NULL; for(size_t j=0;j<a->as.struct_lit.fields.count;j++){ if(name_eq(a->as.struct_lit.fields.items[j].name,a->as.struct_lit.fields.items[j].name_len,sd->fields.items[si].name,sd->fields.items[si].name_len)){ fv=a->as.struct_lit.fields.items[j].value; break; } }
                            vals[si] = fv ? gen_expr(c, fv) : emit_imm(c,0);
                        }
                        int b0 = new_temp(c); IRInst c0; memset(&c0,0,sizeof(c0)); c0.op=IR_OP_F64_TO_F32BITS; c0.dst=b0; c0.a=vals[0]; emit(c,c0);
                        int b1 = new_temp(c); IRInst c1; memset(&c1,0,sizeof(c1)); c1.op=IR_OP_F64_TO_F32BITS; c1.dst=b1; c1.a=vals[1]; emit(c,c1);
                        int sh = emit_imm(c, 32);
                        int hi = new_temp(c); IRInst sh1; memset(&sh1,0,sizeof(sh1)); sh1.op=IR_OP_SHL; sh1.dst=hi; sh1.a=b1; sh1.b=sh; emit(c,sh1);
                        int packed = new_temp(c); IRInst or1; memset(&or1,0,sizeof(or1)); or1.op=IR_OP_OR; or1.dst=packed; or1.a=b0; or1.b=hi; emit(c,or1);
                        args[outi] = packed; arg_kinds[outi] = TY_F64; outi++; continue;
                    }
                }
            }
            /* general packed small-int 1-eightbyte (mixed sizes totaling 8 bytes) */
            {
                TypeKind gk[8]; int gsz[8];
                int gn = (fd && fd->is_extern && i < fd->params.count) ? is_packed_int8byte_agg(c->prog, fd->params.items[i].type, gk, gsz) : 0;
                /* skip cases already handled (2x32 int,4x16,8x8,2xf32 SSE) */
                bool already = false;
                if (gn == 2 && gsz[0]==32 && gsz[1]==32 && gk[0] != TY_F32 && gk[1] != TY_F32) already = true;
                if (gn == 2 && gk[0] == TY_F32 && gk[1] == TY_F32) already = true; /* 2xf32 SSE */
                if (gn == 4 && gsz[0]==16 && gsz[1]==16 && gsz[2]==16 && gsz[3]==16) already = true;
                if (gn == 8) already = true;
                if (gn > 0 && !already && a->kind == EXPR_IDENT) {
                    Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                    if (loc && loc->is_struct) {
                        StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                        if (sd2 && (int)sd2->fields.count == gn) {
                            int packed = emit_imm(c, 0);
                            int bitoff = 0;
                            for (int fi2=0; fi2<gn; fi2++) {
                                int fv = emit_load_local(c, loc->slot + struct_field_offset(c->prog, sd2, (size_t)fi2));
                                if (gk[fi2] == TY_F32) {
                                    int bits = new_temp(c); IRInst cb; memset(&cb,0,sizeof(cb)); cb.op=IR_OP_F64_TO_F32BITS; cb.dst=bits; cb.a=fv; emit(c,cb);
                                    fv = bits;
                                }
                                long long maskv = (gsz[fi2]==8)?0xFFLL:(gsz[fi2]==16)?0xFFFFLL:0xFFFFFFFFLL;
                                int mask = emit_imm(c, maskv);
                                int fvMasked = new_temp(c); IRInst im; memset(&im,0,sizeof(im)); im.op=IR_OP_AND; im.dst=fvMasked; im.a=fv; im.b=mask; emit(c,im);
                                int part = fvMasked;
                                if (bitoff > 0) {
                                    int sh = emit_imm(c, bitoff);
                                    part = new_temp(c); IRInst ish; memset(&ish,0,sizeof(ish)); ish.op=IR_OP_SHL; ish.dst=part; ish.a=fvMasked; ish.b=sh; emit(c,ish);
                                }
                                int np = new_temp(c); IRInst io; memset(&io,0,sizeof(io)); io.op=IR_OP_OR; io.dst=np; io.a=packed; io.b=part; emit(c,io);
                                packed = np;
                                bitoff += gsz[fi2];
                            }
                            args[outi] = packed; arg_kinds[outi] = TY_I64; outi++; continue;
                        }
                    }
                }
                if (gn > 0 && !already && a->kind == EXPR_STRUCT_LIT) {
                    StructDecl *sd = find_struct(c->prog, a->as.struct_lit.name, a->as.struct_lit.name_len);
                    if (sd && (int)sd->fields.count == gn) {
                        int vals[8];
                        for (int si=0; si<gn; si++) {
                            Expr *fv=NULL; for(size_t j=0;j<a->as.struct_lit.fields.count;j++){ if(name_eq(a->as.struct_lit.fields.items[j].name,a->as.struct_lit.fields.items[j].name_len,sd->fields.items[si].name,sd->fields.items[si].name_len)){ fv=a->as.struct_lit.fields.items[j].value; break; } }
                            vals[si] = fv ? gen_expr(c, fv) : emit_imm(c,0);
                        }
                        int packed = emit_imm(c, 0);
                        int bitoff = 0;
                        for (int fi2=0; fi2<gn; fi2++) {
                            int fv = vals[fi2];
                            if (gk[fi2] == TY_F32) {
                                int bits = new_temp(c); IRInst cb; memset(&cb,0,sizeof(cb)); cb.op=IR_OP_F64_TO_F32BITS; cb.dst=bits; cb.a=fv; emit(c,cb);
                                fv = bits;
                            }
                            long long maskv = (gsz[fi2]==8)?0xFFLL:(gsz[fi2]==16)?0xFFFFLL:0xFFFFFFFFLL;
                            int mask = emit_imm(c, maskv);
                            int fvMasked = new_temp(c); IRInst im; memset(&im,0,sizeof(im)); im.op=IR_OP_AND; im.dst=fvMasked; im.a=fv; im.b=mask; emit(c,im);
                            int part = fvMasked;
                            if (bitoff > 0) {
                                int sh = emit_imm(c, bitoff);
                                part = new_temp(c); IRInst ish; memset(&ish,0,sizeof(ish)); ish.op=IR_OP_SHL; ish.dst=part; ish.a=fvMasked; ish.b=sh; emit(c,ish);
                            }
                            int np = new_temp(c); IRInst io; memset(&io,0,sizeof(io)); io.op=IR_OP_OR; io.dst=np; io.a=packed; io.b=part; emit(c,io);
                            packed = np;
                            bitoff += gsz[fi2];
                        }
                        args[outi] = packed; arg_kinds[outi] = TY_I64; outi++; continue;
                    }
                }
            }

            /* normal arg lowering */
            if (a->kind == EXPR_IDENT) {
                Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    int base_slot = loc->slot;
                    if (sd2 && sd2->fields.count>0) base_slot = loc->slot + struct_slot_count(c->prog, sd2) - 1;
                    args[outi] = emit_addr_local(c, base_slot);
                    arg_kinds[outi] = TY_PTR;
                    if (arg_mem_slots && fd && fd->is_extern && i < fd->params.count) arg_mem_slots[outi] = sysv_memory_agg_slots(c->prog, fd->params.items[i].type);
                    outi++; continue;
                }
                if (loc && loc->type_name) {
                    EnumDecl *ed2 = find_enum(c->prog, loc->type_name, loc->type_name_len);
                    if (ed2 && enum_has_payload(ed2)) {
                        int payload_slots = enum_payload_slots(c, ed2);
                        args[outi] = emit_addr_local(c, loc->slot + payload_slots);
                        arg_kinds[outi] = TY_PTR; outi++; continue;
                    }
                }
            }
            if (a->kind == EXPR_CALL && a->as.call.callee->kind == EXPR_IDENT) {
                FuncDecl *cfd = find_func(c->prog, a->as.call.callee->as.ident.name, a->as.call.callee->as.ident.len);
                TypeKind rk=TY_UNKNOWN; const char*rn=NULL; size_t rnl=0;
                if (cfd && is_aggregate_type(c->prog, cfd->ret_type, &rk, &rn, &rnl)) {
                    if (rk == TY_STRUCT) {
                        StructDecl *sd = find_struct(c->prog, rn, rnl);
                        int total_slots = struct_slot_count(c->prog, sd);
                        int tmp_base = c->fn->local_count; for(int k=0;k<total_slots;k++) new_local(c);
                        int tmp_ptr = emit_addr_local(c, tmp_base + total_slots - 1);
                        gen_call_into_sret(c, a, tmp_ptr);
                        args[outi] = tmp_ptr; arg_kinds[outi]=TY_PTR;
                        if (arg_mem_slots && fd && fd->is_extern && i < fd->params.count) arg_mem_slots[outi] = sysv_memory_agg_slots(c->prog, fd->params.items[i].type);
                        outi++; continue;
                    } else {
                        EnumDecl *ed = find_enum(c->prog, rn, rnl);
                        int ps = enum_payload_slots(c, ed);
                        int tmp_base = c->fn->local_count; for(int k=0;k<ps+1;k++) new_local(c);
                        int tmp_ptr = emit_addr_local(c, tmp_base + ps);
                        gen_call_into_sret(c, a, tmp_ptr);
                        args[outi] = tmp_ptr; arg_kinds[outi]=TY_PTR; outi++; continue;
                    }
                }
            }
            if (a->kind == EXPR_FIELD && a->as.field.base->kind == EXPR_IDENT) {
                Local *bloc = find_local(c, a->as.field.base->as.ident.name, a->as.field.base->as.ident.len);
                if (bloc && bloc->is_struct) {
                    StructDecl *bsd = find_struct(c->prog, bloc->type_name, bloc->type_name_len);
                    if (bsd) {
                        bool done_nf = false;
                        for (size_t fi=0; fi<bsd->fields.count && !done_nf; fi++) {
                            if (name_eq(bsd->fields.items[fi].name, bsd->fields.items[fi].name_len, a->as.field.name, a->as.field.name_len)) {
                                TypeRef ftr = bsd->fields.items[fi].type;
                                if (!ftr.is_ptr && ftr.name) {
                                    StructDecl *fsd = find_struct(c->prog, ftr.name, ftr.name_len);
                                    if (fsd) {
                                        int foff = struct_field_offset(c->prog, bsd, fi);
                                        int fsz = struct_field_size(c->prog, bsd, fi);
                                        args[outi] = emit_addr_local(c, bloc->slot + foff + fsz - 1);
                                        arg_kinds[outi]=TY_PTR;
                                        if (arg_mem_slots && fd && fd->is_extern && i < fd->params.count) arg_mem_slots[outi] = sysv_memory_agg_slots(c->prog, fd->params.items[i].type);
                                        outi++; done_nf = true;
                                    }
                                }
                            }
                        }
                        if (done_nf) continue;
                    }
                }
            }
            if (a->kind == EXPR_STRUCT_LIT) {
                StructDecl *sd = find_struct(c->prog, a->as.struct_lit.name, a->as.struct_lit.name_len);
                if (sd) {
                    int total_slots = struct_slot_count(c->prog, sd);
                    int tmp_base = c->fn->local_count; for(int k=0;k<total_slots;k++) new_local(c);
                    for (size_t si=0; si<sd->fields.count; si++) {
                        Expr *fv=NULL; for(size_t j=0;j<a->as.struct_lit.fields.count;j++){ if(name_eq(a->as.struct_lit.fields.items[j].name,a->as.struct_lit.fields.items[j].name_len,sd->fields.items[si].name,sd->fields.items[si].name_len)){ fv=a->as.struct_lit.fields.items[j].value; break; } }
                        int foff = struct_field_offset(c->prog, sd, si);
                        int fsz = struct_field_size(c->prog, sd, si);
                        TypeRef ftr = sd->fields.items[si].type;
                        StructDecl *fsd = (!ftr.is_ptr && ftr.name) ? find_struct(c->prog, ftr.name, ftr.name_len) : NULL;
                        if (fsd && fsz > 1 && fv && fv->kind == EXPR_STRUCT_LIT) {
                            for (size_t ni=0; ni<fsd->fields.count; ni++) {
                                Expr *nv=NULL; for(size_t nj=0; nj<fv->as.struct_lit.fields.count; nj++){ if(name_eq(fv->as.struct_lit.fields.items[nj].name,fv->as.struct_lit.fields.items[nj].name_len,fsd->fields.items[ni].name,fsd->fields.items[ni].name_len)){ nv=fv->as.struct_lit.fields.items[nj].value; break; } }
                                int v = nv ? gen_expr(c, nv) : emit_imm(c,0);
                                IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=tmp_base + foff + struct_field_offset(c->prog, fsd, ni); st.b=v; emit(c,st);
                            }
                        } else if (fsd && fsz > 1 && fv && fv->kind == EXPR_IDENT) {
                            Local *src = find_local(c, fv->as.ident.name, fv->as.ident.len);
                            if (src && src->is_struct) {
                                for (int k=0;k<fsz;k++){ IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=tmp_base+foff+k; st.b=emit_load_local(c, src->slot+k); emit(c,st); }
                            }
                        } else {
                            int v = fv ? gen_expr(c, fv) : emit_imm(c,0);
                            IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=tmp_base + foff; st.b=v; emit(c,st);
                        }
                    }
                    args[outi] = emit_addr_local(c, tmp_base + total_slots - 1);
                    arg_kinds[outi]=TY_PTR;
                    if (arg_mem_slots && fd && fd->is_extern && i < fd->params.count) arg_mem_slots[outi] = sysv_memory_agg_slots(c->prog, fd->params.items[i].type);
                    outi++; continue;
                }
            }
            args[outi] = gen_expr(c, a);
            /* kind for normal arg */
            {
                TypeKind k = TY_UNKNOWN;
                if (fd && i < fd->params.count) {
                    TypeRef tr = fd->params.items[i].type;
                    if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f32",3)==0) k = TY_F32;
                    else if (!tr.is_ptr && tr.name_len==3 && memcmp(tr.name,"f64",3)==0) k = TY_F64;
                } else {
                    Expr *aa = a;
                    if (aa && aa->kind == EXPR_FLOAT) { k = aa->as.float_lit.is_f32 ? TY_F32 : TY_F64; }
                    else if (aa && aa->kind == EXPR_CALL && aa->as.call.callee && aa->as.call.callee->kind == EXPR_IDENT) {
                        FuncDecl *fd2 = find_func(c->prog, aa->as.call.callee->as.ident.name, aa->as.call.callee->as.ident.len);
                        if (fd2 && !fd2->ret_type.is_ptr && fd2->ret_type.name_len==3 && memcmp(fd2->ret_type.name,"f32",3)==0) k = TY_F32;
                        else if (fd2 && !fd2->ret_type.is_ptr && fd2->ret_type.name_len==3 && memcmp(fd2->ret_type.name,"f64",3)==0) k = TY_F64;
                    } else if (aa && aa->kind == EXPR_IDENT) {
                        Local *lc = find_local(c, aa->as.ident.name, aa->as.ident.len);
                        if (lc && lc->type_name_len==3 && memcmp(lc->type_name,"f32",3)==0) k = TY_F32;
                        else if (lc && lc->type_name_len==3 && memcmp(lc->type_name,"f64",3)==0) k = TY_F64;
                    } else if (expr_is_float(c, aa)) { k = TY_F64; }
                }
                arg_kinds[outi] = k;
            }
            outi++;
        }
        n_exp = outi;
    }
    int dst = new_temp(c);
    IRInst ins; memset(&ins, 0, sizeof(ins));
    ins.op = IR_OP_CALL;
    ins.dst = dst;
    ins.call_name = arena_strdup(c->arena, e->as.call.callee->as.ident.name, e->as.call.callee->as.ident.len);
    ins.args = args;
    ins.arg_count = n_exp;
    if (fd && fd->is_variadic) ins.is_variadic_call = true;
    if (fd) {
        if (!fd->ret_type.is_ptr && fd->ret_type.name_len==3 && memcmp(fd->ret_type.name,"f32",3)==0) ins.call_ret_kind = TY_F32;
        else if (!fd->ret_type.is_ptr && fd->ret_type.name_len==3 && memcmp(fd->ret_type.name,"f64",3)==0) ins.call_ret_kind = TY_F64;
    }
    ins.arg_type_kinds = arg_kinds;
    ins.arg_mem_slots = arg_mem_slots;
    emit(c, ins);
    return dst;
}

static int emit_imm(IRCtx *c, long long v) {
    int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_IMM; ins.dst=t; ins.imm=v; emit(c,ins); return t;
}
static int emit_add(IRCtx *c, int a, int b) {
    int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_ADD; ins.dst=t; ins.a=a; ins.b=b; emit(c,ins); return t;
}
static void emit_store_ptr(IRCtx *c, int addr, int val) {
    IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_PTR; ins.a=addr; ins.b=val; emit(c,ins);
}
static int emit_addr_local(IRCtx *c, int slot) {
    int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_ADDR_LOCAL; ins.dst=t; ins.a=slot; emit(c,ins); return t;
}
static int emit_load_local(IRCtx *c, int slot) {
    int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_LOAD_LOCAL; ins.dst=t; ins.a=slot; emit(c,ins); return t;
}

static int enum_payload_slots(IRCtx *c, EnumDecl *ed) {
    int payload_slots = 1;
    for (size_t vi=0; vi<ed->variants.count; vi++) { EnumVariant *vv=&ed->variants.items[vi]; if(vv->has_payload && vv->payload.count>0){ TypeRef tr=vv->payload.items[0]; StructDecl *psd=(!tr.is_ptr&&tr.name)?find_struct(c->prog,tr.name,tr.name_len):NULL; if(psd && (int)psd->fields.count>payload_slots) payload_slots=(int)psd->fields.count; } }
    return payload_slots;
}

static void gen_match_aggregate_to_ptr(IRCtx *c, Expr *e, int ptr_temp, Type agg_type) {
    /* lower match and store selected aggregate arm into ptr_temp */
    int mv = -1;
    Local *enum_local = NULL;
    EnumDecl *enum_local_ed = NULL;
    if (e->as.match.expr->kind == EXPR_IDENT) {
        enum_local = find_local(c, e->as.match.expr->as.ident.name, e->as.match.expr->as.ident.len);
        if (enum_local && enum_local->type_name) enum_local_ed = find_enum(c->prog, enum_local->type_name, enum_local->type_name_len);
        if (enum_local && enum_local_ed && enum_has_payload(enum_local_ed)) {
            int payload_slots = enum_payload_slots(c, enum_local_ed);
            mv = emit_load_local(c, enum_local->slot + payload_slots);
        } else { enum_local = NULL; enum_local_ed = NULL; }
    }
    if (mv < 0 && e->as.match.expr->kind == EXPR_CALL && e->as.match.expr->as.call.callee->kind == EXPR_IDENT) {
        FuncDecl *cfd = find_func(c->prog, e->as.match.expr->as.call.callee->as.ident.name, e->as.match.expr->as.call.callee->as.ident.len);
        TypeKind rk=TY_UNKNOWN; const char*rn=NULL; size_t rnl=0;
        if (cfd && is_aggregate_type(c->prog, cfd->ret_type, &rk, &rn, &rnl) && rk == TY_ENUM) {
            EnumDecl *edret = find_enum(c->prog, rn, rnl);
            if (edret && enum_has_payload(edret)) {
                int ps = enum_payload_slots(c, edret);
                int tmp_base = c->fn->local_count; for (int si=0; si<ps+1; si++) new_local(c);
                Local *tl = (Local*)arena_alloc(c->arena, sizeof(Local), sizeof(void*));
                tl->name = "__mret"; tl->name_len = 6; tl->slot = tmp_base; tl->type_name = edret->name; tl->type_name_len = edret->name_len; tl->is_struct=false; tl->next=NULL;
                enum_local = tl; enum_local_ed = edret;
                int sret_ptr = emit_addr_local(c, tmp_base + ps);
                gen_call_into_sret(c, e->as.match.expr, sret_ptr);
                mv = emit_load_local(c, tmp_base + ps);
            }
        }
    }
    if (mv < 0) mv = gen_expr(c, e->as.match.expr);
    char *endL = new_label(c, "match_end");
    for(size_t i=0;i<e->as.match.arms.count;i++) {
        MatchArm *a=&e->as.match.arms.items[i];
        char *nextL = new_label(c, "match_next");
        bool is_default = (a->pat.kind==PAT_WILDCARD) || (a->pat.kind==PAT_IDENT && !(a->pat.name_len==1 && a->pat.name[0]=='_'));
        if (!is_default) {
            int cond = new_temp(c);
            if (a->pat.kind==PAT_INT || (a->pat.kind==PAT_BOOL)) {
                int pv=emit_imm(c, (a->pat.kind==PAT_INT)?a->pat.int_value:(a->pat.bool_value?1:0));
                IRInst eq; memset(&eq,0,sizeof(eq)); eq.op=IR_OP_EQ; eq.dst=cond; eq.a=mv; eq.b=pv; emit(c,eq);
            } else if (a->pat.kind==PAT_ENUM_VARIANT) {
                long long idx=0;
                EnumDecl *ed=find_enum(c->prog, a->pat.name, a->pat.name_len);
                if (ed) { for(size_t k=0;k<ed->variants.count;k++) if(name_eq(ed->variants.items[k].name,ed->variants.items[k].name_len,a->pat.variant,a->pat.variant_len)) { idx=(long long)k; break; } }
                int pv=emit_imm(c, idx);
                IRInst eq; memset(&eq,0,sizeof(eq)); eq.op=IR_OP_EQ; eq.dst=cond; eq.a=mv; eq.b=pv; emit(c,eq);
            } else {
                IRInst pi; memset(&pi,0,sizeof(pi)); pi.op=IR_OP_IMM; pi.dst=cond; pi.imm=1; emit(c,pi);
            }
            IRInst brz; memset(&brz,0,sizeof(brz)); brz.op=IR_OP_BRZ; brz.a=cond; brz.label=nextL; emit(c,brz);
        }
        if (a->pat.kind==PAT_ENUM_VARIANT && a->pat.has_binding && enum_local && enum_local_ed && enum_has_payload(enum_local_ed)) {
            push_scope(c);
            EnumVariant *mvar=NULL; for(size_t vi2=0;vi2<enum_local_ed->variants.count;vi2++) if(name_eq(enum_local_ed->variants.items[vi2].name,enum_local_ed->variants.items[vi2].name_len,a->pat.variant,a->pat.variant_len)) { mvar=&enum_local_ed->variants.items[vi2]; break; }
            StructDecl *psd=NULL; int payload_slots = enum_payload_slots(c, enum_local_ed);
            if (mvar && mvar->has_payload && mvar->payload.count>0) { TypeRef tr=mvar->payload.items[0]; psd = (!tr.is_ptr && tr.name)?find_struct(c->prog,tr.name,tr.name_len):NULL; }
            if (psd) {
                int base2 = c->fn->local_count; for(size_t fi=0;fi<psd->fields.count;fi++) new_local(c);
                add_local(c, a->pat.binding, a->pat.binding_len, base2, psd->name, psd->name_len, true);
                for(size_t fi=0; fi<psd->fields.count; fi++) {
                    int src_slot = enum_local->slot + (payload_slots - 1 - (int)fi);
                    int dst_slot = base2 + (int)(psd->fields.count - 1 - fi);
                    IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=dst_slot; st.b=emit_load_local(c, src_slot); emit(c,st);
                }
            } else {
                int slot = new_local(c);
                add_local(c, a->pat.binding, a->pat.binding_len, slot, "i64", 3, false);
                int src_slot = enum_local->slot + (payload_slots - 1);
                IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=slot; st.b=emit_load_local(c, src_slot); emit(c,st);
            }
            gen_store_aggregate_to_ptr(c, a->value, ptr_temp, agg_type);
            pop_scope(c);
        } else if (a->pat.kind==PAT_IDENT && a->pat.name && !(a->pat.name_len==1 && a->pat.name[0]=='_')) {
            push_scope(c);
            int slot = new_local(c);
            add_local(c, a->pat.name, a->pat.name_len, slot, "i64", 3, false);
            IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=slot; st.b=mv; emit(c,st);
            gen_store_aggregate_to_ptr(c, a->value, ptr_temp, agg_type);
            pop_scope(c);
        } else {
            gen_store_aggregate_to_ptr(c, a->value, ptr_temp, agg_type);
        }
        IRInst jmp; memset(&jmp,0,sizeof(jmp)); jmp.op=IR_OP_JMP; jmp.label=endL; emit(c,jmp);
        IRInst labn; memset(&labn,0,sizeof(labn)); labn.op=IR_OP_LABEL; labn.label=nextL; emit(c,labn);
    }
    IRInst labe; memset(&labe,0,sizeof(labe)); labe.op=IR_OP_LABEL; labe.label=endL; emit(c,labe);
}

static void gen_store_aggregate_to_ptr(IRCtx *c, Expr *e, int ptr_temp, Type agg_type) {
    if (e->kind == EXPR_MATCH) {
        gen_match_aggregate_to_ptr(c, e, ptr_temp, agg_type);
        return;
    }
    if (agg_type.kind == TY_STRUCT) {
        StructDecl *sd = find_struct(c->prog, agg_type.name, agg_type.name_len);
        if (!sd) return;
        if (e->kind == EXPR_IDENT) {
            Local *loc = find_local(c, e->as.ident.name, e->as.ident.len);
            if (loc && loc->is_struct) {
                StructDecl *ssd = find_struct(c->prog, loc->type_name, loc->type_name_len);
                if (!ssd) ssd = sd;
                int total_slots = struct_slot_count(c->prog, ssd);
                for (int k=0;k<total_slots;k++) {
                    int src_slot = loc->slot + (total_slots - 1 - k);
                    int val = emit_load_local(c, src_slot);
                    int addr = ptr_temp;
                    if (k>0) { int off=emit_imm(c,(long long)(k*8)); addr = emit_add(c, ptr_temp, off); }
                    emit_store_ptr(c, addr, val);
                }
                return;
            }
        }
        if (e->kind == EXPR_STRUCT_LIT) {
            /* compute memory offset (flattened) for each field */
            int mem_off = 0;
            for (size_t i=0;i<sd->fields.count;i++) {
                Expr *fv = NULL;
                for (size_t j=0;j<e->as.struct_lit.fields.count;j++) {
                    if (name_eq(e->as.struct_lit.fields.items[j].name, e->as.struct_lit.fields.items[j].name_len, sd->fields.items[i].name, sd->fields.items[i].name_len)) { fv = e->as.struct_lit.fields.items[j].value; break; }
                }
                TypeRef ftr = sd->fields.items[i].type;
                StructDecl *fsd = (!ftr.is_ptr && ftr.name) ? find_struct(c->prog, ftr.name, ftr.name_len) : NULL;
                int fsz = struct_field_size(c->prog, sd, i);
                if (fsd && fsz > 1) {
                    if (fv && fv->kind == EXPR_STRUCT_LIT) {
                        /* store nested struct literal fields flattened */
                        int inner_off = 0;
                        for (size_t ni=0; ni<fsd->fields.count; ni++) {
                            Expr *nv = NULL;
                            for (size_t nj=0; nj<fv->as.struct_lit.fields.count; nj++) {
                                if (name_eq(fv->as.struct_lit.fields.items[nj].name, fv->as.struct_lit.fields.items[nj].name_len, fsd->fields.items[ni].name, fsd->fields.items[ni].name_len)) { nv = fv->as.struct_lit.fields.items[nj].value; break; }
                            }
                            int v = nv ? gen_expr(c, nv) : emit_imm(c,0);
                            int total_off = mem_off + inner_off;
                            int addr = ptr_temp;
                            if (total_off > 0) { int off = emit_imm(c, (long long)(total_off*8)); addr = emit_add(c, ptr_temp, off); }
                            emit_store_ptr(c, addr, v);
                            inner_off += struct_field_size(c->prog, fsd, ni);
                        }
                    } else if (fv && fv->kind == EXPR_IDENT) {
                        Local *src = find_local(c, fv->as.ident.name, fv->as.ident.len);
                        if (src && src->is_struct) {
                            StructDecl *ssd = find_struct(c->prog, src->type_name, src->type_name_len);
                            int src_total = ssd ? struct_slot_count(c->prog, ssd) : fsz;
                            for (int k=0;k<fsz && k<src_total;k++) {
                                int src_slot = src->slot + (src_total - 1 - k);
                                int v = emit_load_local(c, src_slot);
                                int total_off = mem_off + k;
                                int addr = ptr_temp;
                                if (total_off > 0) { int off = emit_imm(c, (long long)(total_off*8)); addr = emit_add(c, ptr_temp, off); }
                                emit_store_ptr(c, addr, v);
                            }
                        }
                    } else if (fv) {
                        int v = gen_expr(c, fv);
                        int addr = ptr_temp;
                        if (mem_off > 0) { int off = emit_imm(c, (long long)(mem_off*8)); addr = emit_add(c, ptr_temp, off); }
                        emit_store_ptr(c, addr, v);
                    }
                } else {
                    int v = fv ? gen_expr(c, fv) : emit_imm(c,0);
                    int addr = ptr_temp;
                    if (mem_off > 0) { int off = emit_imm(c, (long long)(mem_off*8)); addr = emit_add(c, ptr_temp, off); }
                    emit_store_ptr(c, addr, v);
                }
                mem_off += fsz;
            }
            return;
        }
        return;
    }
    if (agg_type.kind == TY_ENUM) {
        EnumDecl *ed = find_enum(c->prog, agg_type.name, agg_type.name_len);
        if (!ed) return;
        int payload_slots = enum_payload_slots(c, ed);
        if (e->kind == EXPR_IDENT) {
            Local *loc = find_local(c, e->as.ident.name, e->as.ident.len);
            if (loc && loc->type_name) {
                EnumDecl *sed = find_enum(c->prog, loc->type_name, loc->type_name_len);
                if (sed && enum_has_payload(sed)) {
                    int sp = enum_payload_slots(c, sed);
                    int tag = emit_load_local(c, loc->slot + sp);
                    emit_store_ptr(c, ptr_temp, tag);
                    for (int k=0;k<payload_slots && k<sp;k++) {
                        int val = emit_load_local(c, loc->slot + (sp - 1 - k));
                        int off = emit_imm(c, (long long)((k+1)*8));
                        int addr = emit_add(c, ptr_temp, off);
                        emit_store_ptr(c, addr, val);
                    }
                    return;
                }
            }
        }
        if (e->kind == EXPR_CALL && e->as.call.callee->kind == EXPR_FIELD && e->as.call.callee->as.field.base->kind == EXPR_IDENT) {
            const char *vn=e->as.call.callee->as.field.name; size_t vnl=e->as.call.callee->as.field.name_len;
            long long tag=0; EnumVariant *variant=NULL;
            for(size_t i=0;i<ed->variants.count;i++) if(name_eq(ed->variants.items[i].name,ed->variants.items[i].name_len,vn,vnl)){ tag=(long long)i; variant=&ed->variants.items[i]; break; }
            emit_store_ptr(c, ptr_temp, emit_imm(c, tag));
            if (variant && variant->has_payload && variant->payload.count>0 && e->as.call.args.count>0) {
                TypeRef tr = variant->payload.items[0];
                StructDecl *psd = (!tr.is_ptr && tr.name) ? find_struct(c->prog,tr.name,tr.name_len) : NULL;
                Expr *arg0 = e->as.call.args.items[0];
                if (psd && arg0->kind == EXPR_IDENT) {
                    Local *src = find_local(c, arg0->as.ident.name, arg0->as.ident.len);
                    if (src && src->is_struct) {
                        StructDecl *ssd = find_struct(c->prog, src->type_name, src->type_name_len);
                        if (ssd) {
                            for (size_t fi=0; fi<ssd->fields.count && fi<psd->fields.count; fi++) {
                                int src_slot = src->slot + (int)(ssd->fields.count - 1 - fi);
                                int val = emit_load_local(c, src_slot);
                                int off = emit_imm(c, (long long)((fi+1)*8));
                                int addr = emit_add(c, ptr_temp, off);
                                emit_store_ptr(c, addr, val);
                            }
                            return;
                        }
                    }
                }
                int pv = gen_expr(c, arg0);
                int off = emit_imm(c, 8);
                int addr = emit_add(c, ptr_temp, off);
                emit_store_ptr(c, addr, pv);
            }
            return;
        }
        if (e->kind == EXPR_FIELD && e->as.field.base->kind == EXPR_IDENT) {
            const char *vn=e->as.field.name; size_t vnl=e->as.field.name_len;
            long long tag=0; for(size_t i=0;i<ed->variants.count;i++) if(name_eq(ed->variants.items[i].name,ed->variants.items[i].name_len,vn,vnl)){ tag=(long long)i; break; }
            emit_store_ptr(c, ptr_temp, emit_imm(c, tag));
            return;
        }
        return;
    }
}

static int add_string(IRGen *g, const char *data, size_t len) {
    IRStringList *sl = &g->ir.strings;
    if (sl->count == sl->cap) {
        size_t ncap = sl->cap ? sl->cap * 2 : 8;
        char **n = (char**)realloc(sl->items, ncap * sizeof(char*));
        if (!n) return -1;
        sl->items = n; sl->cap = ncap;
    }
    /* lexer stores string token including quotes */
    if (len >= 2 && data[0] == '"' && data[len-1] == '"') { data++; len -= 2; }
    char *copy = (char*)arena_alloc(g->arena, len + 1, 1);
    memcpy(copy, data, len);
    copy[len] = 0;
    sl->items[sl->count] = copy;
    return (int)sl->count++;
}

static bool expr_is_float(IRCtx *c, Expr *e) {
    if (!e) return false;
    switch (e->kind) {
        case EXPR_FLOAT: return true;
        case EXPR_IDENT: {
            Local *loc = find_local(c, e->as.ident.name, e->as.ident.len);
            if (loc && loc->type_name_len==3 && memcmp(loc->type_name,"f32",3)==0) return true;
            if (loc && loc->type_name_len==3 && memcmp(loc->type_name,"f64",3)==0) return true;
            return false;
        }
        case EXPR_FIELD: {
            /* ident.field */
            if (e->as.field.base->kind == EXPR_IDENT) {
                Local *loc = find_local(c, e->as.field.base->as.ident.name, e->as.field.base->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    if (sd) {
                        for (size_t i=0;i<sd->fields.count;i++) {
                            if (name_eq(sd->fields.items[i].name, sd->fields.items[i].name_len, e->as.field.name, e->as.field.name_len)) {
                                TypeRef ftr = sd->fields.items[i].type;
                                if (!ftr.is_ptr && ftr.name_len==3 && (memcmp(ftr.name,"f64",3)==0 || memcmp(ftr.name,"f32",3)==0)) return true;
                                return false;
                            }
                        }
                    }
                }
            }
            /* nested: ident.field.field */
            if (e->as.field.base->kind == EXPR_FIELD && e->as.field.base->as.field.base->kind == EXPR_IDENT) {
                Expr *inner = e->as.field.base;
                Local *loc = find_local(c, inner->as.field.base->as.ident.name, inner->as.field.base->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    if (sd) {
                        for (size_t i=0;i<sd->fields.count;i++) {
                            if (name_eq(sd->fields.items[i].name, sd->fields.items[i].name_len, inner->as.field.name, inner->as.field.name_len)) {
                                TypeRef ftr = sd->fields.items[i].type;
                                if (!ftr.is_ptr && ftr.name) {
                                    StructDecl *nsd = find_struct(c->prog, ftr.name, ftr.name_len);
                                    if (nsd) {
                                        for (size_t j=0;j<nsd->fields.count;j++) {
                                            if (name_eq(nsd->fields.items[j].name, nsd->fields.items[j].name_len, e->as.field.name, e->as.field.name_len)) {
                                                TypeRef f2 = nsd->fields.items[j].type;
                                                if (!f2.is_ptr && f2.name_len==3 && (memcmp(f2.name,"f64",3)==0 || memcmp(f2.name,"f32",3)==0)) return true;
                                                return false;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            return false;
        }
        case EXPR_GROUP: return expr_is_float(c, e->as.group);
        case EXPR_UNARY: return expr_is_float(c, e->as.unary.right);
        case EXPR_BINARY: return expr_is_float(c, e->as.binary.left) || expr_is_float(c, e->as.binary.right);
        case EXPR_CALL:
            if (e->as.call.callee && e->as.call.callee->kind == EXPR_IDENT) {
                FuncDecl *fd = find_func(c->prog, e->as.call.callee->as.ident.name, e->as.call.callee->as.ident.len);
                if (fd && !fd->ret_type.is_ptr && fd->ret_type.name_len==3 && (memcmp(fd->ret_type.name,"f32",3)==0 || memcmp(fd->ret_type.name,"f64",3)==0)) return true;
            }
            return false;
        case EXPR_CAST:
            return (!e->as.cast.type.is_ptr && e->as.cast.type.name_len==3 && (memcmp(e->as.cast.type.name,"f32",3)==0 || memcmp(e->as.cast.type.name,"f64",3)==0));
        default: return false;
    }
}

static int gen_expr(IRCtx *c, Expr *e) {
    switch (e->kind) {
        case EXPR_INT: {
            int t = new_temp(c);
            IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_IMM; ins.dst=t; ins.imm=e->as.int_lit;
            emit(c, ins); return t;
        }
        case EXPR_FLOAT: {
            int t = new_temp(c);
            IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_FIMM; ins.dst=t;
            /* store f64 bits in imm; f32 literal normalized to float-precision double */
            union { double d; long long i; } u; u.i = 0;
            if (e->as.float_lit.is_f32) u.d = (double)((float)e->as.float_lit.value);
            else u.d = e->as.float_lit.value;
            ins.imm = u.i;
            emit(c, ins); return t;
        }
        case EXPR_BOOL: {
            int t = new_temp(c);
            IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_IMM; ins.dst=t; ins.imm=e->as.bool_lit ? 1 : 0;
            emit(c, ins); return t;
        }
        case EXPR_IDENT: {
            Local *loc = find_local(c, e->as.ident.name, e->as.ident.len);
            int t = new_temp(c);
            IRInst ins; memset(&ins,0,sizeof(ins));
            if (loc) { ins.op = IR_OP_LOAD_LOCAL; ins.dst = t; ins.a = loc->slot; }
            else { ins.op = IR_OP_IMM; ins.dst = t; ins.imm = 0; }
            emit(c, ins); return t;
        }
        case EXPR_GROUP:
            return gen_expr(c, e->as.group);
        case EXPR_UNARY: {
            if (e->as.unary.op.kind == TOK_MINUS && expr_is_float(c, e->as.unary.right)) {
                int r = gen_expr(c, e->as.unary.right);
                int z = new_temp(c);
                IRInst zi; memset(&zi,0,sizeof(zi)); zi.op=IR_OP_FIMM; zi.dst=z; zi.imm=0; emit(c,zi);
                int t = new_temp(c);
                IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_FSUB; ins.dst=t; ins.a=z; ins.b=r; emit(c,ins); return t;
            }
            int r = gen_expr(c, e->as.unary.right);
            int t = new_temp(c);
            IRInst ins; memset(&ins,0,sizeof(ins));
            ins.dst = t; ins.a = r;
            ins.op = (e->as.unary.op.kind == TOK_MINUS) ? IR_OP_NEG : IR_OP_NOT;
            emit(c, ins); return t;
        }
        case EXPR_BINARY: {
            TokenKind op = e->as.binary.op.kind;
            if (op == TOK_ANDAND) {
                // short-circuit: a && b
                int lhs = gen_expr(c, e->as.binary.left);
                int res = new_temp(c);
                // res = lhs
                IRInst mov; memset(&mov,0,sizeof(mov)); mov.op=IR_OP_MOV; mov.dst=res; mov.a=lhs; emit(c,mov);
                char *falseL = new_label(c, "and_false");
                char *endL = new_label(c, "and_end");
                IRInst brz; memset(&brz,0,sizeof(brz)); brz.op=IR_OP_BRZ; brz.a=lhs; brz.label=falseL; emit(c,brz);
                int rhs = gen_expr(c, e->as.binary.right);
                IRInst mov2; memset(&mov2,0,sizeof(mov2)); mov2.op=IR_OP_MOV; mov2.dst=res; mov2.a=rhs; emit(c,mov2);
                IRInst jmp; memset(&jmp,0,sizeof(jmp)); jmp.op=IR_OP_JMP; jmp.label=endL; emit(c,jmp);
                IRInst labf; memset(&labf,0,sizeof(labf)); labf.op=IR_OP_LABEL; labf.label=falseL; emit(c,labf);
                IRInst zero; memset(&zero,0,sizeof(zero)); zero.op=IR_OP_IMM; zero.dst=res; zero.imm=0; emit(c,zero);
                IRInst labe; memset(&labe,0,sizeof(labe)); labe.op=IR_OP_LABEL; labe.label=endL; emit(c,labe);
                return res;
            }
            if (op == TOK_OROR) {
                int lhs = gen_expr(c, e->as.binary.left);
                int res = new_temp(c);
                IRInst mov; memset(&mov,0,sizeof(mov)); mov.op=IR_OP_MOV; mov.dst=res; mov.a=lhs; emit(c,mov);
                char *trueL = new_label(c, "or_true");
                char *endL = new_label(c, "or_end");
                IRInst brnz; memset(&brnz,0,sizeof(brnz)); brnz.op=IR_OP_BRNZ; brnz.a=lhs; brnz.label=trueL; emit(c,brnz);
                int rhs = gen_expr(c, e->as.binary.right);
                IRInst mov2; memset(&mov2,0,sizeof(mov2)); mov2.op=IR_OP_MOV; mov2.dst=res; mov2.a=rhs; emit(c,mov2);
                IRInst jmp; memset(&jmp,0,sizeof(jmp)); jmp.op=IR_OP_JMP; jmp.label=endL; emit(c,jmp);
                IRInst labt; memset(&labt,0,sizeof(labt)); labt.op=IR_OP_LABEL; labt.label=trueL; emit(c,labt);
                IRInst one; memset(&one,0,sizeof(one)); one.op=IR_OP_IMM; one.dst=res; one.imm=1; emit(c,one);
                IRInst labe; memset(&labe,0,sizeof(labe)); labe.op=IR_OP_LABEL; labe.label=endL; emit(c,labe);
                return res;
            }
            if (expr_is_float(c, e->as.binary.left) || expr_is_float(c, e->as.binary.right)) {
                int l = gen_expr(c, e->as.binary.left);
                int r = gen_expr(c, e->as.binary.right);
                int t = new_temp(c);
                IRInst ins; memset(&ins,0,sizeof(ins)); ins.dst=t; ins.a=l; ins.b=r;
                switch (op) {
                    case TOK_PLUS: ins.op=IR_OP_FADD; break;
                    case TOK_MINUS: ins.op=IR_OP_FSUB; break;
                    case TOK_STAR: ins.op=IR_OP_FMUL; break;
                    case TOK_SLASH: ins.op=IR_OP_FDIV; break;
                    case TOK_EQ: ins.op=IR_OP_FEQ; break;
                    case TOK_NE: ins.op=IR_OP_FNE; break;
                    case TOK_LT: ins.op=IR_OP_FLT; break;
                    case TOK_GT: ins.op=IR_OP_FGT; break;
                    case TOK_LE: ins.op=IR_OP_FLE; break;
                    case TOK_GE: ins.op=IR_OP_FGE; break;
                    default: ins.op=IR_OP_FADD; break;
                }
                emit(c, ins); return t;
            }
            int l = gen_expr(c, e->as.binary.left);
            int r = gen_expr(c, e->as.binary.right);
            int t = new_temp(c);
            IRInst ins; memset(&ins,0,sizeof(ins)); ins.dst=t; ins.a=l; ins.b=r;
            switch (op) {
                case TOK_PLUS: ins.op=IR_OP_ADD; break;
                case TOK_MINUS: ins.op=IR_OP_SUB; break;
                case TOK_STAR: ins.op=IR_OP_MUL; break;
                case TOK_SLASH: ins.op=IR_OP_DIV; break;
                case TOK_PERCENT: ins.op=IR_OP_MOD; break;
                case TOK_EQ: ins.op=IR_OP_EQ; break;
                case TOK_NE: ins.op=IR_OP_NE; break;
                case TOK_LT: ins.op=IR_OP_LT; break;
                case TOK_GT: ins.op=IR_OP_GT; break;
                case TOK_LE: ins.op=IR_OP_LE; break;
                case TOK_GE: ins.op=IR_OP_GE; break;
                default: ins.op=IR_OP_ADD; break;
            }
            emit(c, ins); return t;
        }
        case EXPR_ASSIGN: {
            if (e->as.assign.left->kind == EXPR_IDENT) {
                Local *loc = find_local(c, e->as.assign.left->as.ident.name, e->as.assign.left->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    if (sd) {
                        /* aggregate struct assignment */
                        Expr *rv = e->as.assign.value;
                        if (rv->kind == EXPR_CALL && rv->as.call.callee->kind == EXPR_IDENT) {
                            FuncDecl *cfd = find_func(c->prog, rv->as.call.callee->as.ident.name, rv->as.call.callee->as.ident.len);
                            TypeKind rk=TY_UNKNOWN; const char*rn=NULL; size_t rnl=0;
                            if (cfd && is_aggregate_type(c->prog, cfd->ret_type, &rk, &rn, &rnl) && rk==TY_STRUCT) {
                                int total_slots = struct_slot_count(c->prog, sd);
                                int tmp_base = c->fn->local_count;
                                for (int i=0;i<total_slots;i++) new_local(c);
                                int sret_ptr = emit_addr_local(c, tmp_base + total_slots - 1);
                                gen_call_into_sret(c, rv, sret_ptr);
                                for (int k=0;k<total_slots;k++) {
                                    int v = emit_load_local(c, tmp_base + k);
                                    IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=loc->slot + k; st.b=v; emit(c,st);
                                }
                                return emit_imm(c,0);
                            }
                        }
                        if (rv->kind == EXPR_STRUCT_LIT) {
                            for (size_t i=0;i<sd->fields.count;i++) {
                                Expr *fv=NULL;
                                for (size_t j=0;j<rv->as.struct_lit.fields.count;j++) {
                                    if (name_eq(rv->as.struct_lit.fields.items[j].name, rv->as.struct_lit.fields.items[j].name_len, sd->fields.items[i].name, sd->fields.items[i].name_len)) { fv = rv->as.struct_lit.fields.items[j].value; break; }
                                }
                                int foff = struct_field_offset(c->prog, sd, i);
                                int fsz = struct_field_size(c->prog, sd, i);
                                TypeRef ftr = sd->fields.items[i].type;
                                StructDecl *fsd = (!ftr.is_ptr && ftr.name) ? find_struct(c->prog, ftr.name, ftr.name_len) : NULL;
                                if (fsd && fsz > 1) {
                                    if (fv && fv->kind == EXPR_STRUCT_LIT) {
                                        for (size_t ni=0; ni<fsd->fields.count; ni++) {
                                            Expr *nv=NULL; for (size_t nj=0; nj<fv->as.struct_lit.fields.count; nj++){ if(name_eq(fv->as.struct_lit.fields.items[nj].name,fv->as.struct_lit.fields.items[nj].name_len,fsd->fields.items[ni].name,fsd->fields.items[ni].name_len)){ nv=fv->as.struct_lit.fields.items[nj].value; break; } }
                                            int v = nv ? gen_expr(c, nv) : emit_imm(c,0);
                                            IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=loc->slot + foff + struct_field_offset(c->prog, fsd, ni); st.b=v; emit(c,st);
                                        }
                                    } else if (fv && fv->kind == EXPR_IDENT) {
                                        Local *src = find_local(c, fv->as.ident.name, fv->as.ident.len);
                                        if (src && src->is_struct) { for(int k=0;k<fsz;k++){ IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=loc->slot+foff+k; st.b=emit_load_local(c, src->slot+k); emit(c,st);} }
                                    } else if (fv) {
                                        int v = gen_expr(c, fv);
                                        IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=loc->slot+foff; st.b=v; emit(c,st);
                                    }
                                } else {
                                    int v = fv ? gen_expr(c, fv) : emit_imm(c,0);
                                    IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=loc->slot + foff; st.b=v; emit(c,st);
                                }
                            }
                            return emit_imm(c,0);
                        }
                        if (rv->kind == EXPR_IDENT) {
                            Local *src = find_local(c, rv->as.ident.name, rv->as.ident.len);
                            if (src && src->is_struct) {
                                StructDecl *ssd = find_struct(c->prog, src->type_name, src->type_name_len);
                                if (ssd) {
                                    int total_slots = struct_slot_count(c->prog, ssd);
                                    for (int k=0;k<total_slots;k++) {
                                        int v = emit_load_local(c, src->slot + k);
                                        IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=loc->slot + k; st.b=v; emit(c,st);
                                    }
                                    return emit_imm(c,0);
                                }
                            }
                        }
                        /* fallback scalar */
                    }
                }
                /* enum payload aggregate assignment */
                if (loc && loc->type_name) {
                    EnumDecl *ed = find_enum(c->prog, loc->type_name, loc->type_name_len);
                    if (ed && enum_has_payload(ed)) {
                        int ps = enum_payload_slots(c, ed);
                        Expr *rv = e->as.assign.value;
                        if (rv->kind == EXPR_CALL && rv->as.call.callee->kind == EXPR_IDENT) {
                            FuncDecl *cfd = find_func(c->prog, rv->as.call.callee->as.ident.name, rv->as.call.callee->as.ident.len);
                            TypeKind rk=TY_UNKNOWN; const char*rn=NULL; size_t rnl=0;
                            if (cfd && is_aggregate_type(c->prog, cfd->ret_type, &rk, &rn, &rnl) && rk==TY_ENUM) {
                                int tmp_base = c->fn->local_count;
                                for (int si=0; si<ps+1; si++) new_local(c);
                                int sret_ptr = emit_addr_local(c, tmp_base + ps);
                                gen_call_into_sret(c, rv, sret_ptr);
                                for (int k=0;k<ps+1;k++) {
                                    int v = emit_load_local(c, tmp_base + k);
                                    IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=loc->slot + k; st.b=v; emit(c,st);
                                }
                                return emit_imm(c,0);
                            }
                        }
                        /* constructor / ident copy */
                        if (rv->kind == EXPR_CALL && rv->as.call.callee->kind == EXPR_FIELD && rv->as.call.callee->as.field.base->kind == EXPR_IDENT) {
                            const char *vn=rv->as.call.callee->as.field.name; size_t vnl=rv->as.call.callee->as.field.name_len;
                            long long tag=0; EnumVariant *variant=NULL;
                            for(size_t i=0;i<ed->variants.count;i++) if(name_eq(ed->variants.items[i].name,ed->variants.items[i].name_len,vn,vnl)){ tag=(long long)i; variant=&ed->variants.items[i]; break; }
                            IRInst stt; memset(&stt,0,sizeof(stt)); stt.op=IR_OP_STORE_LOCAL; stt.a=loc->slot+ps; stt.b=emit_imm(c,tag); emit(c,stt);
                            if (variant && variant->has_payload && variant->payload.count>0 && rv->as.call.args.count>0) {
                                TypeRef tr = variant->payload.items[0];
                                StructDecl *psd = (!tr.is_ptr && tr.name) ? find_struct(c->prog,tr.name,tr.name_len) : NULL;
                                Expr *arg0 = rv->as.call.args.items[0];
                                if (psd && arg0->kind == EXPR_IDENT) {
                                    Local *src = find_local(c, arg0->as.ident.name, arg0->as.ident.len);
                                    if (src && src->is_struct) {
                                        StructDecl *ssd = find_struct(c->prog, src->type_name, src->type_name_len);
                                        if (ssd) {
                                            for (size_t fi=0; fi<ssd->fields.count && fi<psd->fields.count; fi++) {
                                                int src_slot = src->slot + (int)(ssd->fields.count - 1 - fi);
                                                int dst_slot = loc->slot + (int)(ps - 1 - (int)fi);
                                                int v = emit_load_local(c, src_slot);
                                                IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=dst_slot; st.b=v; emit(c,st);
                                            }
                                            return emit_imm(c,0);
                                        }
                                    }
                                }
                                int pv = gen_expr(c, arg0);
                                IRInst stp; memset(&stp,0,sizeof(stp)); stp.op=IR_OP_STORE_LOCAL; stp.a=loc->slot+ps-1; stp.b=pv; emit(c,stp);
                            }
                            return emit_imm(c,0);
                        }
                        if (rv->kind == EXPR_IDENT) {
                            Local *src = find_local(c, rv->as.ident.name, rv->as.ident.len);
                            if (src && src->type_name) {
                                EnumDecl *sed = find_enum(c->prog, src->type_name, src->type_name_len);
                                if (sed && enum_has_payload(sed)) {
                                    int sps = enum_payload_slots(c, sed);
                                    for (int k=0;k<ps+1 && k<sps+1;k++) {
                                        int v = emit_load_local(c, src->slot + k);
                                        IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=loc->slot + k; st.b=v; emit(c,st);
                                    }
                                    return emit_imm(c,0);
                                }
                            }
                        }
                        /* no-payload variant (Some/None) */
                        if (rv->kind == EXPR_FIELD && rv->as.field.base->kind == EXPR_IDENT) {
                            const char *vn=rv->as.field.name; size_t vnl=rv->as.field.name_len;
                            long long tag=0; for(size_t i=0;i<ed->variants.count;i++) if(name_eq(ed->variants.items[i].name,ed->variants.items[i].name_len,vn,vnl)){ tag=(long long)i; break; }
                            IRInst stt; memset(&stt,0,sizeof(stt)); stt.op=IR_OP_STORE_LOCAL; stt.a=loc->slot+ps; stt.b=emit_imm(c,tag); emit(c,stt);
                            return emit_imm(c,0);
                        }
                        /* fallback */
                    }
                }
                /* scalar ident assignment */
                {
                    int val = gen_expr(c, e->as.assign.value);
                    if (loc) {
                        IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_LOCAL; ins.a=loc->slot; ins.b=val; emit(c,ins);
                    }
                    return val;
                }
            }
            if (e->as.assign.left->kind == EXPR_DEREF) {
                int val = gen_expr(c, e->as.assign.value);
                int addr = gen_expr(c, e->as.assign.left->as.deref);
                IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_PTR; ins.a=addr; ins.b=val; emit(c,ins);
                return val;
            }
            if (e->as.assign.left->kind == EXPR_FIELD && e->as.assign.left->as.field.base->kind == EXPR_IDENT) {
                int val = gen_expr(c, e->as.assign.value);
                Local *loc = find_local(c, e->as.assign.left->as.field.base->as.ident.name, e->as.assign.left->as.field.base->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    if (sd) {
                        for (size_t i=0;i<sd->fields.count;i++) {
                            if (name_eq(sd->fields.items[i].name, sd->fields.items[i].name_len, e->as.assign.left->as.field.name, e->as.assign.left->as.field.name_len)) {
                                int slot = loc->slot + (int)(sd->fields.count - 1 - i);
                                IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_LOCAL; ins.a=slot; ins.b=val; emit(c,ins);
                                return val;
                            }
                        }
                    }
                }
                return val;
            }
            {
                int val = gen_expr(c, e->as.assign.value);
                return val;
            }
        }
        case EXPR_CALL:
            return gen_call(c, e);
        case EXPR_CHAR: {
            int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_IMM; ins.dst=t; ins.imm=e->as.int_lit; emit(c,ins); return t;
        }
        case EXPR_STRING: {
            int idx = add_string(c->g, e->as.str.value, e->as.str.len);
            int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STR; ins.dst=t; ins.imm=idx; emit(c,ins); return t;
        }
        case EXPR_ADDR: {
            if (e->as.addr.expr->kind == EXPR_IDENT) {
                Local *loc = find_local(c, e->as.addr.expr->as.ident.name, e->as.addr.expr->as.ident.len);
                int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins));
                if (loc) {
                    int slot = loc->slot;
                    if (loc->is_struct) {
                        StructDecl *sd = find_struct(c->prog, loc->type_name, loc->type_name_len);
                        if (sd && sd->fields.count>0) slot = loc->slot + struct_slot_count(c->prog, sd) - 1;
                    }
                    ins.op=IR_OP_ADDR_LOCAL; ins.dst=t; ins.a=slot;
                } else { ins.op=IR_OP_IMM; ins.dst=t; ins.imm=0; }
                emit(c,ins); return t;
            }
            /* fallback */
            return gen_expr(c, e->as.addr.expr);
        }
        case EXPR_DEREF: {
            int addr = gen_expr(c, e->as.deref);
            int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_LOAD_PTR; ins.dst=t; ins.a=addr; emit(c,ins); return t;
        }
        case EXPR_FIELD: {
            /* enum variant: Color.Red */
            if (e->as.field.base->kind == EXPR_IDENT) {
                const char *bn=e->as.field.base->as.ident.name; size_t bl=e->as.field.base->as.ident.len;
                EnumDecl *ed = find_enum(c->prog, bn, bl);
                if (ed) {
                    for (size_t i=0;i<ed->variants.count;i++) {
                        if (name_eq(ed->variants.items[i].name, ed->variants.items[i].name_len, e->as.field.name, e->as.field.name_len)) {
                            int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_IMM; ins.dst=t; ins.imm=(long long)i; emit(c,ins); return t;
                        }
                    }
                }
                Local *loc = find_local(c, e->as.field.base->as.ident.name, e->as.field.base->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    if (sd) {
                        for (size_t i=0;i<sd->fields.count;i++) {
                            if (name_eq(sd->fields.items[i].name, sd->fields.items[i].name_len, e->as.field.name, e->as.field.name_len)) {
                                int slot = loc->slot + struct_field_offset(c->prog, sd, i);
                                int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_LOAD_LOCAL; ins.dst=t; ins.a=slot; emit(c,ins); return t;
                            }
                        }
                    }
                }
            }
            /* nested field: base is EXPR_FIELD(IDENT, inner) */
            if (e->as.field.base->kind == EXPR_FIELD && e->as.field.base->as.field.base->kind == EXPR_IDENT) {
                Expr *inner = e->as.field.base;
                Local *loc = find_local(c, inner->as.field.base->as.ident.name, inner->as.field.base->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    if (sd) {
                        for (size_t i=0;i<sd->fields.count;i++) {
                            if (name_eq(sd->fields.items[i].name, sd->fields.items[i].name_len, inner->as.field.name, inner->as.field.name_len)) {
                                TypeRef ftr = sd->fields.items[i].type;
                                if (!ftr.is_ptr && ftr.name) {
                                    StructDecl *nsd = find_struct(c->prog, ftr.name, ftr.name_len);
                                    if (nsd) {
                                        int base0 = loc->slot + struct_field_offset(c->prog, sd, i);
                                        for (size_t j=0;j<nsd->fields.count;j++) {
                                            if (name_eq(nsd->fields.items[j].name, nsd->fields.items[j].name_len, e->as.field.name, e->as.field.name_len)) {
                                                int slot = base0 + struct_field_offset(c->prog, nsd, j);
                                                int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_LOAD_LOCAL; ins.dst=t; ins.a=slot; emit(c,ins); return t;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            /* fallback */
            return gen_expr(c, e->as.field.base);
        }
        case EXPR_INDEX: {
            gen_expr(c, e->as.index.index);
            return gen_expr(c, e->as.index.base);
        }
        case EXPR_STRUCT_LIT: {
            for(size_t i=0;i<e->as.struct_lit.fields.count;i++) gen_expr(c, e->as.struct_lit.fields.items[i].value);
            int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_IMM; ins.dst=t; ins.imm=0; emit(c,ins); return t;
        }
        case EXPR_CAST: {
            int v = gen_expr(c, e->as.cast.expr);
            bool to_f32 = (!e->as.cast.type.is_ptr && e->as.cast.type.name_len==3 && memcmp(e->as.cast.type.name,"f32",3)==0);
            bool to_f64 = (!e->as.cast.type.is_ptr && e->as.cast.type.name_len==3 && memcmp(e->as.cast.type.name,"f64",3)==0);
            bool to_float = to_f32 || to_f64;
            /* determine source float kind */
            bool from_f32 = false, from_f64 = false;
            if (expr_is_float(c, e->as.cast.expr)) {
                /* try to detect f32 specifically */
                Expr *ce = e->as.cast.expr;
                if (ce->kind == EXPR_IDENT) {
                    Local *lc = find_local(c, ce->as.ident.name, ce->as.ident.len);
                    if (lc && lc->type_name_len==3 && memcmp(lc->type_name,"f32",3)==0) from_f32 = true; else from_f64 = true;
                } else if (ce->kind == EXPR_CALL && ce->as.call.callee && ce->as.call.callee->kind == EXPR_IDENT) {
                    FuncDecl *fd2 = find_func(c->prog, ce->as.call.callee->as.ident.name, ce->as.call.callee->as.ident.len);
                    if (fd2 && !fd2->ret_type.is_ptr && fd2->ret_type.name_len==3 && memcmp(fd2->ret_type.name,"f32",3)==0) from_f32 = true; else from_f64 = true;
                } else {
                    from_f64 = true;
                }
            }
            bool from_float = from_f32 || from_f64;
            if (to_float && !from_float) {
                int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_I2F; ins.dst=t; ins.a=v; emit(c,ins);
                if (to_f32) { int t2=new_temp(c); IRInst ins2; memset(&ins2,0,sizeof(ins2)); ins2.op=IR_OP_F64_TO_F32; ins2.dst=t2; ins2.a=t; emit(c,ins2); return t2; }
                return t;
            }
            if (!to_float && from_float) {
                int src=v;
                if (from_f32) { int t2=new_temp(c); IRInst ins2; memset(&ins2,0,sizeof(ins2)); ins2.op=IR_OP_F32_TO_F64; ins2.dst=t2; ins2.a=src; emit(c,ins2); src=t2; }
                int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_F2I; ins.dst=t; ins.a=src; emit(c,ins); return t;
            }
            if (to_f32 && from_f64) { int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_F64_TO_F32; ins.dst=t; ins.a=v; emit(c,ins); return t; }
            if (to_f64 && from_f32) { int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_F32_TO_F64; ins.dst=t; ins.a=v; emit(c,ins); return t; }
            return v;
        }
        case EXPR_SIZEOF: {
            int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_IMM; ins.dst=t; ins.imm=8; emit(c,ins); return t;
        }
        case EXPR_MATCH: {
            /* support matching on enum local with payload (2 slots) */
            int mv = -1;
            Local *enum_local = NULL;
            EnumDecl *enum_local_ed = NULL;
            if (e->as.match.expr->kind == EXPR_IDENT) {
                enum_local = find_local(c, e->as.match.expr->as.ident.name, e->as.match.expr->as.ident.len);
                if (enum_local && enum_local->type_name) enum_local_ed = find_enum(c->prog, enum_local->type_name, enum_local->type_name_len);
                if (enum_local && enum_local_ed && enum_has_payload(enum_local_ed)) {
                    int payload_slots=1;
                    for(size_t vi=0;vi<enum_local_ed->variants.count;vi++){ EnumVariant *vv=&enum_local_ed->variants.items[vi]; if(vv->has_payload && vv->payload.count>0){ TypeRef tr=vv->payload.items[0]; StructDecl *psd=(!tr.is_ptr&&tr.name)?find_struct(c->prog,tr.name,tr.name_len):NULL; if(psd && (int)psd->fields.count>payload_slots) payload_slots=(int)psd->fields.count; } }
                    mv = new_temp(c); IRInst ld; memset(&ld,0,sizeof(ld)); ld.op=IR_OP_LOAD_LOCAL; ld.dst=mv; ld.a=enum_local->slot+payload_slots; emit(c,ld);
                } else {
                    enum_local = NULL; enum_local_ed = NULL;
                }
            }
            /* handle aggregate-returning call scrutinee (sret) */
            if (mv < 0 && e->as.match.expr->kind == EXPR_CALL && e->as.match.expr->as.call.callee->kind == EXPR_IDENT) {
                FuncDecl *cfd = find_func(c->prog, e->as.match.expr->as.call.callee->as.ident.name, e->as.match.expr->as.call.callee->as.ident.len);
                TypeKind rk=TY_UNKNOWN; const char*rn=NULL; size_t rnl=0;
                if (cfd && is_aggregate_type(c->prog, cfd->ret_type, &rk, &rn, &rnl) && rk == TY_ENUM) {
                    EnumDecl *edret = find_enum(c->prog, rn, rnl);
                    if (edret && enum_has_payload(edret)) {
                        int ps = enum_payload_slots(c, edret);
                        int tmp_base = c->fn->local_count;
                        for (int si=0; si<ps+1; si++) new_local(c);
                        /* store as a temp local so binding can read slots */
                        Local *tl = (Local*)arena_alloc(c->arena, sizeof(Local), sizeof(void*));
                        tl->name = "__mret"; tl->name_len = 6; tl->slot = tmp_base; tl->type_name = edret->name; tl->type_name_len = edret->name_len; tl->is_struct=false; tl->next=NULL;
                        enum_local = tl; enum_local_ed = edret;
                        int sret_ptr = emit_addr_local(c, tmp_base + ps);
                        gen_call_into_sret(c, e->as.match.expr, sret_ptr);
                        mv = new_temp(c); IRInst ld; memset(&ld,0,sizeof(ld)); ld.op=IR_OP_LOAD_LOCAL; ld.dst=mv; ld.a=tmp_base+ps; emit(c,ld);
                    }
                }
            }
            if (mv < 0) mv = gen_expr(c, e->as.match.expr);
            int res = new_temp(c);
            IRInst init; memset(&init,0,sizeof(init)); init.op=IR_OP_IMM; init.dst=res; init.imm=0; emit(c,init);
            char *endL = new_label(c, "match_end");
            for(size_t i=0;i<e->as.match.arms.count;i++) {
                MatchArm *a=&e->as.match.arms.items[i];
                char *nextL = new_label(c, "match_next");
                bool is_default = (a->pat.kind==PAT_WILDCARD) || (a->pat.kind==PAT_IDENT && !(a->pat.name_len==1 && a->pat.name[0]=='_'));
                if (!is_default) {
                    int cond = new_temp(c);
                    if (a->pat.kind==PAT_INT || (a->pat.kind==PAT_BOOL)) {
                        int pv=new_temp(c); IRInst pi; memset(&pi,0,sizeof(pi)); pi.op=IR_OP_IMM; pi.dst=pv; pi.imm = (a->pat.kind==PAT_INT)?a->pat.int_value:(a->pat.bool_value?1:0); emit(c,pi);
                        IRInst eq; memset(&eq,0,sizeof(eq)); eq.op=IR_OP_EQ; eq.dst=cond; eq.a=mv; eq.b=pv; emit(c,eq);
                    } else if (a->pat.kind==PAT_ENUM_VARIANT) {
                        long long idx=0;
                        EnumDecl *ed=find_enum(c->prog, a->pat.name, a->pat.name_len);
                        if (ed) {
                            for(size_t k=0;k<ed->variants.count;k++) if(name_eq(ed->variants.items[k].name,ed->variants.items[k].name_len,a->pat.variant,a->pat.variant_len)) { idx=(long long)k; break; }
                        }
                        int pv=new_temp(c); IRInst pi; memset(&pi,0,sizeof(pi)); pi.op=IR_OP_IMM; pi.dst=pv; pi.imm=idx; emit(c,pi);
                        IRInst eq; memset(&eq,0,sizeof(eq)); eq.op=IR_OP_EQ; eq.dst=cond; eq.a=mv; eq.b=pv; emit(c,eq);
                    } else {
                        IRInst pi; memset(&pi,0,sizeof(pi)); pi.op=IR_OP_IMM; pi.dst=cond; pi.imm=1; emit(c,pi);
                    }
                    IRInst brz; memset(&brz,0,sizeof(brz)); brz.op=IR_OP_BRZ; brz.a=cond; brz.label=nextL; emit(c,brz);
                }
                /* bind payload if needed */
                if (a->pat.kind==PAT_ENUM_VARIANT && a->pat.has_binding && enum_local && enum_local_ed && enum_has_payload(enum_local_ed)) {
                    push_scope(c);
                    /* find variant payload type */
                    EnumVariant *mvar=NULL; for(size_t vi2=0;vi2<enum_local_ed->variants.count;vi2++) if(name_eq(enum_local_ed->variants.items[vi2].name,enum_local_ed->variants.items[vi2].name_len,a->pat.variant,a->pat.variant_len)) { mvar=&enum_local_ed->variants.items[vi2]; break; }
                    StructDecl *psd=NULL; int payload_slots=1;
                    if (mvar && mvar->has_payload && mvar->payload.count>0) {
                        TypeRef tr=mvar->payload.items[0]; psd = (!tr.is_ptr && tr.name)?find_struct(c->prog,tr.name,tr.name_len):NULL;
                        /* compute max payload slots */
                        for(size_t vi3=0;vi3<enum_local_ed->variants.count;vi3++){ EnumVariant *vv=&enum_local_ed->variants.items[vi3]; if(vv->has_payload && vv->payload.count>0){ TypeRef tr2=vv->payload.items[0]; StructDecl *psd2=(!tr2.is_ptr&&tr2.name)?find_struct(c->prog,tr2.name,tr2.name_len):NULL; int n=psd2?(int)psd2->fields.count:1; if(n>payload_slots) payload_slots=n; } }
                    }
                    if (psd) {
                        /* bind as struct local pointing into enum payload slots */
                        int base2 = c->fn->local_count;
                        for(size_t fi=0;fi<psd->fields.count;fi++) new_local(c);
                        add_local(c, a->pat.binding, a->pat.binding_len, base2, psd->name, psd->name_len, true);
                        for(size_t fi=0; fi<psd->fields.count; fi++) {
                            int src_slot = enum_local->slot + (payload_slots - 1 - (int)fi);
                            int dst_slot = base2 + (int)(psd->fields.count - 1 - fi);
                            int pv = new_temp(c); IRInst ld; memset(&ld,0,sizeof(ld)); ld.op=IR_OP_LOAD_LOCAL; ld.dst=pv; ld.a=src_slot; emit(c,ld);
                            IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=dst_slot; st.b=pv; emit(c,st);
                        }
                    } else {
                        int slot = new_local(c);
                        add_local(c, a->pat.binding, a->pat.binding_len, slot, "i64", 3, false);
                        int src_slot = enum_local->slot + (payload_slots - 1);
                        int pv = new_temp(c); IRInst ld; memset(&ld,0,sizeof(ld)); ld.op=IR_OP_LOAD_LOCAL; ld.dst=pv; ld.a=src_slot; emit(c,ld);
                        IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=slot; st.b=pv; emit(c,st);
                    }
                    int av = gen_expr(c, a->value);
                    IRInst mvres; memset(&mvres,0,sizeof(mvres)); mvres.op=IR_OP_MOV; mvres.dst=res; mvres.a=av; emit(c,mvres);
                    pop_scope(c);
                } else if (a->pat.kind==PAT_IDENT && a->pat.name && !(a->pat.name_len==1 && a->pat.name[0]=='_')) {
                    push_scope(c);
                    int slot = new_local(c);
                    add_local(c, a->pat.name, a->pat.name_len, slot, "i64", 3, false);
                    IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=slot; st.b=mv; emit(c,st);
                    int av = gen_expr(c, a->value);
                    IRInst mvres; memset(&mvres,0,sizeof(mvres)); mvres.op=IR_OP_MOV; mvres.dst=res; mvres.a=av; emit(c,mvres);
                    pop_scope(c);
                } else {
                    int av = gen_expr(c, a->value);
                    IRInst mvres; memset(&mvres,0,sizeof(mvres)); mvres.op=IR_OP_MOV; mvres.dst=res; mvres.a=av; emit(c,mvres);
                }
                IRInst jmp; memset(&jmp,0,sizeof(jmp)); jmp.op=IR_OP_JMP; jmp.label=endL; emit(c,jmp);
                IRInst labn; memset(&labn,0,sizeof(labn)); labn.op=IR_OP_LABEL; labn.label=nextL; emit(c,labn);
            }
            IRInst labe; memset(&labe,0,sizeof(labe)); labe.op=IR_OP_LABEL; labe.label=endL; emit(c,labe);
            return res;
        }
        case EXPR_BLOCK: {
            /* evaluate block statements and tail */
            for(size_t i=0;i<e->as.block.count;i++) gen_stmt(c, e->as.block.items[i]);
            if (e->as.block.tail) return gen_expr(c, e->as.block.tail);
            int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_IMM; ins.dst=t; ins.imm=0; emit(c,ins); return t;
        }
        default:
            break;
    }
    int t = new_temp(c);
    IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_IMM; ins.dst=t; ins.imm=0; emit(c,ins); return t;
}

static void gen_stmt(IRCtx *c, Stmt *s);

static void gen_block(IRCtx *c, Block *b, bool is_func_body, Type ret_type) {
    push_scope(c);
    for (size_t i = 0; i < b->count; i++) gen_stmt(c, b->items[i]);
    if (b->tail) {
        int v = gen_expr(c, b->tail);
        if (is_func_body) {
            if (ret_type.kind == TY_VOID) {
                IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_RET; ins.a=-1; emit(c,ins);
            } else {
                IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_RET; ins.a=v; emit(c,ins);
            }
        } else {
            // tail in nested block (not used as value in MVP) - just evaluate
            (void)v;
        }
    }
    pop_scope(c);
}

static void gen_stmt(IRCtx *c, Stmt *s) {
    switch (s->kind) {
        case STMT_LET: {
            /* struct local? */
            if (s->as.let.has_type && !s->as.let.type.is_ptr && s->as.let.type.name) {
                EnumDecl *ed = find_enum(c->prog, s->as.let.type.name, s->as.let.type.name_len);
                if (ed && enum_has_payload(ed)) {
                    /* compute max payload slots (scalar=1, struct=field count) */
                    int payload_slots = 1;
                    for (size_t vi=0; vi<ed->variants.count; vi++) {
                        EnumVariant *vv=&ed->variants.items[vi];
                        if (vv->has_payload && vv->payload.count>0) {
                            TypeRef tr = vv->payload.items[0];
                            StructDecl *psd = (!tr.is_ptr && tr.name) ? find_struct(c->prog,tr.name,tr.name_len) : NULL;
                            if (psd && (int)psd->fields.count > payload_slots) payload_slots = (int)psd->fields.count;
                        }
                    }
                    int base = c->fn->local_count;
                    for (int si=0; si<payload_slots+1; si++) new_local(c); /* tag + payload slots */
                    add_local(c, s->as.let.name, s->as.let.name_len, base, s->as.let.type.name, s->as.let.type.name_len, false);
                    if (s->as.let.init) {
                        if (s->as.let.init->kind == EXPR_CALL && s->as.let.init->as.call.callee->kind == EXPR_FIELD && s->as.let.init->as.call.callee->as.field.base->kind == EXPR_IDENT) {
                            const char *vn=s->as.let.init->as.call.callee->as.field.name; size_t vnl=s->as.let.init->as.call.callee->as.field.name_len;
                            long long tag=0; EnumVariant *variant=NULL;
                            for(size_t i=0;i<ed->variants.count;i++) if(name_eq(ed->variants.items[i].name,ed->variants.items[i].name_len,vn,vnl)){ tag=(long long)i; variant=&ed->variants.items[i]; break; }
                            int tv=new_temp(c); IRInst ti; memset(&ti,0,sizeof(ti)); ti.op=IR_OP_IMM; ti.dst=tv; ti.imm=tag; emit(c,ti);
                            IRInst stt; memset(&stt,0,sizeof(stt)); stt.op=IR_OP_STORE_LOCAL; stt.a=base+payload_slots; stt.b=tv; emit(c,stt); /* tag at top slot */
                            /* payload */
                            if (variant && variant->has_payload && variant->payload.count>0 && s->as.let.init->as.call.args.count>0) {
                                TypeRef tr = variant->payload.items[0];
                                StructDecl *psd = (!tr.is_ptr && tr.name) ? find_struct(c->prog,tr.name,tr.name_len) : NULL;
                                Expr *arg0 = s->as.let.init->as.call.args.items[0];
                                if (psd && arg0->kind == EXPR_IDENT) {
                                    Local *src = find_local(c, arg0->as.ident.name, arg0->as.ident.len);
                                    if (src && src->is_struct) {
                                        StructDecl *ssd = find_struct(c->prog, src->type_name, src->type_name_len);
                                        if (ssd) {
                                            for (size_t fi=0; fi<ssd->fields.count && fi<psd->fields.count; fi++) {
                                                int src_slot = src->slot + (int)(ssd->fields.count - 1 - fi);
                                                int dst_slot = base + (int)(payload_slots - 1 - (int)fi);
                                                int vtmp=new_temp(c); IRInst ld; memset(&ld,0,sizeof(ld)); ld.op=IR_OP_LOAD_LOCAL; ld.dst=vtmp; ld.a=src_slot; emit(c,ld);
                                                IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=dst_slot; st.b=vtmp; emit(c,st);
                                            }
                                        }
                                    } else {
                                        int pv = gen_expr(c, arg0);
                                        IRInst stp; memset(&stp,0,sizeof(stp)); stp.op=IR_OP_STORE_LOCAL; stp.a=base+payload_slots-1; stp.b=pv; emit(c,stp);
                                    }
                                } else {
                                    int pv = gen_expr(c, arg0);
                                    IRInst stp; memset(&stp,0,sizeof(stp)); stp.op=IR_OP_STORE_LOCAL; stp.a=base+payload_slots-1; stp.b=pv; emit(c,stp);
                                }
                            }
                        } else if (s->as.let.init->kind == EXPR_FIELD && s->as.let.init->as.field.base->kind == EXPR_IDENT) {
                            const char *vn=s->as.let.init->as.field.name; size_t vnl=s->as.let.init->as.field.name_len;
                            long long tag=0; for(size_t i=0;i<ed->variants.count;i++) if(name_eq(ed->variants.items[i].name,ed->variants.items[i].name_len,vn,vnl)){ tag=(long long)i; break; }
                            int tv=new_temp(c); IRInst ti; memset(&ti,0,sizeof(ti)); ti.op=IR_OP_IMM; ti.dst=tv; ti.imm=tag; emit(c,ti);
                            IRInst stt; memset(&stt,0,sizeof(stt)); stt.op=IR_OP_STORE_LOCAL; stt.a=base+payload_slots; stt.b=tv; emit(c,stt);
                        } else if (s->as.let.init->kind == EXPR_CALL && s->as.let.init->as.call.callee->kind == EXPR_IDENT) {
                            FuncDecl *cfd = find_func(c->prog, s->as.let.init->as.call.callee->as.ident.name, s->as.let.init->as.call.callee->as.ident.len);
                            TypeKind rk=TY_UNKNOWN; const char*rn=NULL; size_t rnl=0;
                            if (cfd && is_aggregate_type(c->prog, cfd->ret_type, &rk, &rn, &rnl) && rk==TY_ENUM) {
                                int tmp_base = c->fn->local_count;
                                for (int si=0; si<payload_slots+1; si++) new_local(c);
                                int sret_ptr = emit_addr_local(c, tmp_base + payload_slots);
                                gen_call_into_sret(c, s->as.let.init, sret_ptr);
                                /* copy temp to local */
                                for (int k=0;k<payload_slots+1;k++) {
                                    int val = emit_load_local(c, tmp_base + k);
                                    IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=base + k; st.b=val; emit(c,st);
                                }
                            } else {
                                int v = gen_expr(c, s->as.let.init);
                                IRInst stt; memset(&stt,0,sizeof(stt)); stt.op=IR_OP_STORE_LOCAL; stt.a=base+payload_slots; stt.b=v; emit(c,stt);
                            }
                        } else if (s->as.let.init->kind == EXPR_IDENT) {
                            Local *src = find_local(c, s->as.let.init->as.ident.name, s->as.let.init->as.ident.len);
                            if (src && src->type_name) {
                                EnumDecl *sed = find_enum(c->prog, src->type_name, src->type_name_len);
                                if (sed && enum_has_payload(sed)) {
                                    int sps = enum_payload_slots(c, sed);
                                    for (int k=0;k<payload_slots+1 && k<sps+1;k++) {
                                        int v = emit_load_local(c, src->slot + k);
                                        IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=base + k; st.b=v; emit(c,st);
                                    }
                                } else {
                                    int v = gen_expr(c, s->as.let.init);
                                    IRInst stt; memset(&stt,0,sizeof(stt)); stt.op=IR_OP_STORE_LOCAL; stt.a=base+payload_slots; stt.b=v; emit(c,stt);
                                }
                            } else {
                                int v = gen_expr(c, s->as.let.init);
                                IRInst stt; memset(&stt,0,sizeof(stt)); stt.op=IR_OP_STORE_LOCAL; stt.a=base+payload_slots; stt.b=v; emit(c,stt);
                            }
                        } else if (s->as.let.init->kind == EXPR_MATCH) {
                            int sret_ptr = emit_addr_local(c, base + payload_slots);
                            gen_store_aggregate_to_ptr(c, s->as.let.init, sret_ptr, type_enum(ed->name, ed->name_len));
                        } else {
                            int v = gen_expr(c, s->as.let.init);
                            IRInst stt; memset(&stt,0,sizeof(stt)); stt.op=IR_OP_STORE_LOCAL; stt.a=base+payload_slots; stt.b=v; emit(c,stt);
                        }
                    }
                    break;
                }
                StructDecl *sd = find_struct(c->prog, s->as.let.type.name, s->as.let.type.name_len);
                if (sd && sd->fields.count > 0) {
                    int total_slots = struct_slot_count(c->prog, sd);
                    int base = c->fn->local_count;
                    for (int i=0;i<total_slots;i++) new_local(c);
                    add_local(c, s->as.let.name, s->as.let.name_len, base, s->as.let.type.name, s->as.let.type.name_len, true);
                    /* init */
                    if (s->as.let.init && s->as.let.init->kind == EXPR_CALL && s->as.let.init->as.call.callee->kind == EXPR_IDENT) {
                        FuncDecl *cfd = find_func(c->prog, s->as.let.init->as.call.callee->as.ident.name, s->as.let.init->as.call.callee->as.ident.len);
                        TypeKind rk=TY_UNKNOWN; const char*rn=NULL; size_t rnl=0;
                        if (cfd && is_aggregate_type(c->prog, cfd->ret_type, &rk, &rn, &rnl) && rk==TY_STRUCT) {
                            int tmp_base = c->fn->local_count;
                            for (int i=0;i<total_slots;i++) new_local(c);
                            int sret_ptr = emit_addr_local(c, tmp_base + total_slots - 1);
                            gen_call_into_sret(c, s->as.let.init, sret_ptr);
                            for (int k=0;k<total_slots;k++) {
                                int v = emit_load_local(c, tmp_base + k);
                                IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=base + k; st.b=v; emit(c,st);
                            }
                            break;
                        }
                    }
                    if (s->as.let.init && s->as.let.init->kind == EXPR_STRUCT_LIT) {
                        Expr *lit = s->as.let.init;
                        for (size_t i=0;i<sd->fields.count;i++) {
                            Expr *fv = NULL;
                            for (size_t j=0;j<lit->as.struct_lit.fields.count;j++) {
                                if (name_eq(lit->as.struct_lit.fields.items[j].name, lit->as.struct_lit.fields.items[j].name_len, sd->fields.items[i].name, sd->fields.items[i].name_len)) { fv = lit->as.struct_lit.fields.items[j].value; break; }
                            }
                            int foff = struct_field_offset(c->prog, sd, i);
                            int fsz = struct_field_size(c->prog, sd, i);
                            TypeRef ftr = sd->fields.items[i].type;
                            StructDecl *fsd = (!ftr.is_ptr && ftr.name) ? find_struct(c->prog, ftr.name, ftr.name_len) : NULL;
                            if (fsd && fsz > 1) {
                                /* nested struct field */
                                if (fv && fv->kind == EXPR_STRUCT_LIT) {
                                    for (size_t ni=0; ni<fsd->fields.count; ni++) {
                                        Expr *nv = NULL;
                                        for (size_t nj=0; nj<fv->as.struct_lit.fields.count; nj++) {
                                            if (name_eq(fv->as.struct_lit.fields.items[nj].name, fv->as.struct_lit.fields.items[nj].name_len, fsd->fields.items[ni].name, fsd->fields.items[ni].name_len)) { nv = fv->as.struct_lit.fields.items[nj].value; break; }
                                        }
                                        int v = nv ? gen_expr(c, nv) : emit_imm(c,0);
                                        int slot = base + foff + struct_field_offset(c->prog, fsd, ni);
                                        IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_LOCAL; ins.a=slot; ins.b=v; emit(c,ins);
                                    }
                                } else if (fv && fv->kind == EXPR_IDENT) {
                                    Local *src = find_local(c, fv->as.ident.name, fv->as.ident.len);
                                    if (src && src->is_struct) {
                                        for (int k=0;k<fsz;k++) {
                                            int v = emit_load_local(c, src->slot + k);
                                            IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=base + foff + k; st.b=v; emit(c,st);
                                        }
                                    }
                                } else if (fv) {
                                    /* try to eval as scalar */
                                    int v = gen_expr(c, fv);
                                    IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_LOCAL; ins.a=base+foff; ins.b=v; emit(c,ins);
                                }
                            } else {
                                int v = fv ? gen_expr(c, fv) : emit_imm(c,0);
                                int slot = base + foff;
                                IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_LOCAL; ins.a=slot; ins.b=v; emit(c,ins);
                            }
                        }
                    } else if (s->as.let.init) {
                        Expr *rv = s->as.let.init;
                        if (rv->kind == EXPR_IDENT) {
                            Local *src = find_local(c, rv->as.ident.name, rv->as.ident.len);
                            if (src && src->is_struct) {
                                int src_total = struct_slot_count(c->prog, sd);
                                for (int k=0;k<src_total;k++) {
                                    int v = emit_load_local(c, src->slot + k);
                                    IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=base + k; st.b=v; emit(c,st);
                                }
                            } else {
                                int v = gen_expr(c, rv);
                                IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_LOCAL; ins.a=base; ins.b=v; emit(c,ins);
                            }
                        } else if (rv->kind == EXPR_MATCH) {
                            int sret_ptr = emit_addr_local(c, base + total_slots - 1);
                            gen_store_aggregate_to_ptr(c, rv, sret_ptr, type_struct(sd->name, sd->name_len));
                        } else {
                            int v = gen_expr(c, rv);
                            IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_LOCAL; ins.a=base; ins.b=v; emit(c,ins);
                        }
                    }
                    break;
                }
            }
            int slot = new_local(c);
            add_local(c, s->as.let.name, s->as.let.name_len, slot, s->as.let.has_type ? s->as.let.type.name : NULL, s->as.let.has_type ? s->as.let.type.name_len : 0, false);
            if (s->as.let.init) {
                int v = gen_expr(c, s->as.let.init);
                IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_LOCAL; ins.a=slot; ins.b=v; emit(c,ins);
            }
            break;
        }
        case STMT_EXPR:
            gen_expr(c, s->as.expr);
            break;
        case STMT_RETURN: {
            if (c->has_sret && s->as.ret) {
                /* sret passthrough: return aggregate_call(...) */
                if (s->as.ret->kind == EXPR_CALL && s->as.ret->as.call.callee->kind == EXPR_IDENT) {
                    FuncDecl *cfd = find_func(c->prog, s->as.ret->as.call.callee->as.ident.name, s->as.ret->as.call.callee->as.ident.len);
                    TypeKind rk=TY_UNKNOWN; const char*rn=NULL; size_t rnl=0;
                    if (cfd && is_aggregate_type(c->prog, cfd->ret_type, &rk, &rn, &rnl)) {
                        int sretp = emit_load_local(c, c->sret_ptr_local);
                        gen_call_into_sret(c, s->as.ret, sretp);
                        IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_RET; ins.a=-1; emit(c,ins);
                        break;
                    }
                }
                int sretp = emit_load_local(c, c->sret_ptr_local);
                gen_store_aggregate_to_ptr(c, s->as.ret, sretp, c->ret_type);
                IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_RET; ins.a=-1; emit(c,ins);
            } else {
                IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_RET;
                if (s->as.ret) { ins.a = gen_expr(c, s->as.ret); }
                else { ins.a = -1; }
                emit(c, ins);
            }
            break;
        }
        case STMT_IF: {
            int cond = gen_expr(c, s->as.ifs.cond);
            char *elseL = new_label(c, "else");
            char *endL = new_label(c, "ifend");
            IRInst brz; memset(&brz,0,sizeof(brz)); brz.op=IR_OP_BRZ; brz.a=cond; brz.label=s->as.ifs.has_else?elseL:endL; emit(c,brz);
            // then
            push_scope(c);
            for (size_t i=0;i<s->as.ifs.then_block.count;i++) gen_stmt(c, s->as.ifs.then_block.items[i]);
            if (s->as.ifs.then_block.tail) { gen_expr(c, s->as.ifs.then_block.tail); }
            pop_scope(c);
            if (s->as.ifs.has_else) {
                IRInst jmp; memset(&jmp,0,sizeof(jmp)); jmp.op=IR_OP_JMP; jmp.label=endL; emit(c,jmp);
                IRInst lab; memset(&lab,0,sizeof(lab)); lab.op=IR_OP_LABEL; lab.label=elseL; emit(c,lab);
                push_scope(c);
                for (size_t i=0;i<s->as.ifs.else_block.count;i++) gen_stmt(c, s->as.ifs.else_block.items[i]);
                if (s->as.ifs.else_block.tail) { gen_expr(c, s->as.ifs.else_block.tail); }
                pop_scope(c);
            }
            IRInst end; memset(&end,0,sizeof(end)); end.op=IR_OP_LABEL; end.label=endL; emit(c,end);
            break;
        }
        case STMT_WHILE: {
            char *condL = new_label(c, "while_cond");
            char *endL = new_label(c, "while_end");
            IRInst labc; memset(&labc,0,sizeof(labc)); labc.op=IR_OP_LABEL; labc.label=condL; emit(c,labc);
            int cond = gen_expr(c, s->as.wh.cond);
            IRInst brz; memset(&brz,0,sizeof(brz)); brz.op=IR_OP_BRZ; brz.a=cond; brz.label=endL; emit(c,brz);
            push_scope(c);
            for (size_t i=0;i<s->as.wh.body.count;i++) gen_stmt(c, s->as.wh.body.items[i]);
            if (s->as.wh.body.tail) gen_expr(c, s->as.wh.body.tail);
            pop_scope(c);
            IRInst jmp; memset(&jmp,0,sizeof(jmp)); jmp.op=IR_OP_JMP; jmp.label=condL; emit(c,jmp);
            IRInst labe; memset(&labe,0,sizeof(labe)); labe.op=IR_OP_LABEL; labe.label=endL; emit(c,labe);
            break;
        }
        case STMT_BLOCK:
            gen_block(c, &s->as.block, false, type_void());
            break;
        case STMT_BREAK:
        case STMT_CONTINUE:
            break;
    }
}

static bool name_is3(const char *name,size_t len,const char*s){ return len==strlen(s)&&memcmp(name,s,len)==0; }
static Type resolve_type_simple(FuncDecl *decl, TypeRef ref, Type *type_args, size_t type_arg_count) {
    if (ref.is_ptr) { Type *inner=(Type*)0; (void)inner; return type_i64(); }
    if (decl && decl->generic_params.count > 0) {
        for (size_t i = 0; i < decl->generic_params.count; i++) {
            if (name_eq(decl->generic_params.items[i].name, decl->generic_params.items[i].name_len, ref.name, ref.name_len)) {
                if (type_args && i < type_arg_count) return type_args[i];
            }
        }
    }
    if (name_is3(ref.name,ref.name_len,"void")) return type_void();
    if (name_is3(ref.name,ref.name_len,"bool")) return type_bool();
    if (name_is3(ref.name,ref.name_len,"char")) return type_char();
    if (name_is3(ref.name,ref.name_len,"i8")) return type_int_signed(8);
    if (name_is3(ref.name,ref.name_len,"i16")) return type_int_signed(16);
    if (name_is3(ref.name,ref.name_len,"i32")) return type_int_signed(32);
    if (name_is3(ref.name,ref.name_len,"i64")) return type_int_signed(64);
    if (name_is3(ref.name,ref.name_len,"u8")) return type_int_unsigned(8);
    if (name_is3(ref.name,ref.name_len,"u16")) return type_int_unsigned(16);
    if (name_is3(ref.name,ref.name_len,"u32")) return type_int_unsigned(32);
    if (name_is3(ref.name,ref.name_len,"u64")) return type_int_unsigned(64);
    if (name_is3(ref.name,ref.name_len,"isize")) { Type t; memset(&t,0,sizeof(t)); t.kind=TY_ISIZE; t.name="isize"; t.name_len=5; return t; }
    if (name_is3(ref.name,ref.name_len,"usize")) { Type t; memset(&t,0,sizeof(t)); t.kind=TY_USIZE; t.name="usize"; t.name_len=5; return t; }
    if (name_is3(ref.name,ref.name_len,"f32")) return type_f32();
    if (name_is3(ref.name,ref.name_len,"f64")) return type_f64();
    return type_struct(ref.name, ref.name_len);
}

static void gen_func(IRGen *g, FuncInstance *inst) {
    IRFunc fn; memset(&fn,0,sizeof(fn));
    fn.name = inst->mangled;
    fn.decl = inst->decl;
    fn.inst = inst;
    fn.ret_type = resolve_type_simple(inst->decl, inst->decl->ret_type, inst->args, inst->arg_count);
    /* fix up named type kind */
    if (fn.ret_type.kind == TY_STRUCT && !inst->decl->ret_type.is_ptr) {
        EnumDecl *ed0 = find_enum(g->prog, fn.ret_type.name, fn.ret_type.name_len);
        if (ed0) fn.ret_type = type_enum(fn.ret_type.name, fn.ret_type.name_len);
    }

    // push
    if (g->ir.funcs.count + 1 > g->ir.funcs.cap) {
        size_t ncap = g->ir.funcs.cap ? g->ir.funcs.cap * 2 : 8;
        IRFunc *nf = (IRFunc *)arena_alloc(g->arena, ncap * sizeof(IRFunc), sizeof(void *));
        if (g->ir.funcs.items) memcpy(nf, g->ir.funcs.items, g->ir.funcs.count * sizeof(IRFunc));
        g->ir.funcs.items = nf; g->ir.funcs.cap = ncap;
    }
    g->ir.funcs.items[g->ir.funcs.count] = fn;
    IRFunc *fptr = &g->ir.funcs.items[g->ir.funcs.count++];

    IRCtx c; memset(&c,0,sizeof(c));
    c.arena = g->arena; c.diag = g->diag; c.prog = g->prog; c.sema = g->sema; c.g = g; c.fn = fptr; c.label_id = 0;
    c.ret_type = fptr->ret_type;
    c.has_sret = ((fptr->ret_type.kind == TY_STRUCT || fptr->ret_type.kind == TY_ENUM) && !inst->decl->ret_type.is_ptr);
    push_scope(&c);

    int param_offset = 0;
    if (c.has_sret) {
        /* hidden sret pointer param */
        c.sret_ptr_local = new_local(&c);
        int t = new_temp(&c);
        IRInst ip; memset(&ip,0,sizeof(ip)); ip.op=IR_OP_PARAM; ip.dst=t; ip.imm=0; emit(&c, ip);
        IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=c.sret_ptr_local; st.b=t; emit(&c, st);
        param_offset = 1;
    }

    // params -> locals
    for (size_t i = 0; i < inst->decl->params.count; i++) {
        Param *p = &inst->decl->params.items[i];
        size_t arg_index = i + (size_t)param_offset;
        EnumDecl *ped = (!p->type.is_ptr && p->type.name) ? find_enum(g->prog, p->type.name, p->type.name_len) : NULL;
        if (ped && enum_has_payload(ped)) {
            int payload_slots = 1;
            for (size_t vi=0; vi<ped->variants.count; vi++) { EnumVariant *vv=&ped->variants.items[vi]; if(vv->has_payload && vv->payload.count>0){ TypeRef tr=vv->payload.items[0]; StructDecl *psd=(!tr.is_ptr&&tr.name)?find_struct(g->prog,tr.name,tr.name_len):NULL; if(psd && (int)psd->fields.count>payload_slots) payload_slots=(int)psd->fields.count; } }
            int base = c.fn->local_count;
            for(int si=0; si<payload_slots+1; si++) new_local(&c);
            add_local(&c, p->name, p->name_len, base, p->type.name, p->type.name_len, false);
            int tptr = new_temp(&c);
            IRInst ip; memset(&ip,0,sizeof(ip)); ip.op=IR_OP_PARAM; ip.dst=tptr; ip.imm=(long long)arg_index; emit(&c, ip);
            /* layout in memory: [tag][payload0]...[payloadN-1] contiguous */
            /* load tag */
            int vtag = new_temp(&c); IRInst ld0; memset(&ld0,0,sizeof(ld0)); ld0.op=IR_OP_LOAD_PTR; ld0.dst=vtag; ld0.a=tptr; emit(&c, ld0);
            IRInst st0; memset(&st0,0,sizeof(st0)); st0.op=IR_OP_STORE_LOCAL; st0.a=base+payload_slots; st0.b=vtag; emit(&c, st0);
            for(int pi2=0; pi2<payload_slots; pi2++) {
                int off=new_temp(&c); IRInst io; memset(&io,0,sizeof(io)); io.op=IR_OP_IMM; io.dst=off; io.imm=(long long)((pi2+1)*8); emit(&c,io);
                int addr2=new_temp(&c); IRInst ad; memset(&ad,0,sizeof(ad)); ad.op=IR_OP_ADD; ad.dst=addr2; ad.a=tptr; ad.b=off; emit(&c,ad);
                int vpay=new_temp(&c); IRInst ld1; memset(&ld1,0,sizeof(ld1)); ld1.op=IR_OP_LOAD_PTR; ld1.dst=vpay; ld1.a=addr2; emit(&c,ld1);
                int slot = base + (payload_slots - 1 - pi2);
                IRInst st1; memset(&st1,0,sizeof(st1)); st1.op=IR_OP_STORE_LOCAL; st1.a=slot; st1.b=vpay; emit(&c,st1);
            }
        } else {
        StructDecl *sd = (!p->type.is_ptr && p->type.name) ? find_struct(g->prog, p->type.name, p->type.name_len) : NULL;
        if (sd && sd->fields.count > 0) {
            /* struct param passed as pointer to contiguous fields (simplified native ABI) */
            int total_slots = struct_slot_count(g->prog, sd);
            int base = c.fn->local_count;
            for (int k=0;k<total_slots;k++) new_local(&c);
            add_local(&c, p->name, p->name_len, base, p->type.name, p->type.name_len, true);
            int tptr = new_temp(&c);
            IRInst ip; memset(&ip,0,sizeof(ip)); ip.op=IR_OP_PARAM; ip.dst=tptr; ip.imm=(long long)arg_index; emit(&c, ip);
            /* load flattened slots from pointer (memory order slot0..slotN-1 maps to field0...) */
            /* memory order is field0,field1,... flattened. local slot index is reversed: slot = base + (total-1-k) */
            for (int k=0;k<total_slots;k++) {
                int addr = new_temp(&c);
                IRInst ai; memset(&ai,0,sizeof(ai)); ai.op=IR_OP_MOV; ai.dst=addr; ai.a=tptr; emit(&c, ai);
                if (k > 0) {
                    int off = new_temp(&c); IRInst io; memset(&io,0,sizeof(io)); io.op=IR_OP_IMM; io.dst=off; io.imm=(long long)(k*8); emit(&c, io);
                    int addv = new_temp(&c); IRInst ad; memset(&ad,0,sizeof(ad)); ad.op=IR_OP_ADD; ad.dst=addv; ad.a=tptr; ad.b=off; emit(&c, ad);
                    addr = addv;
                }
                int val = new_temp(&c); IRInst ld; memset(&ld,0,sizeof(ld)); ld.op=IR_OP_LOAD_PTR; ld.dst=val; ld.a=addr; emit(&c, ld);
                int slot = base + (total_slots - 1 - k);
                IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=slot; st.b=val; emit(&c, st);
            }
        } else {
            int slot = new_local(&c);
            add_local(&c, p->name, p->name_len, slot, p->type.name, p->type.name_len, false);
            int t = new_temp(&c);
            IRInst ip; memset(&ip,0,sizeof(ip)); ip.op=IR_OP_PARAM; ip.dst=t; ip.imm=(long long)arg_index; emit(&c, ip);
            IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=slot; st.b=t; emit(&c, st);
        }
        }
    }

    // body
    for (size_t i = 0; i < inst->decl->body.count; i++) gen_stmt(&c, inst->decl->body.items[i]);
    if (inst->decl->body.tail) {
        if (c.has_sret) {
            Expr *te = inst->decl->body.tail;
            if (te->kind == EXPR_CALL && te->as.call.callee->kind == EXPR_IDENT) {
                FuncDecl *cfd = find_func(c.prog, te->as.call.callee->as.ident.name, te->as.call.callee->as.ident.len);
                TypeKind rk=TY_UNKNOWN; const char*rn=NULL; size_t rnl=0;
                if (cfd && is_aggregate_type(c.prog, cfd->ret_type, &rk, &rn, &rnl)) {
                    int sretp = emit_load_local(&c, c.sret_ptr_local);
                    gen_call_into_sret(&c, te, sretp);
                    IRInst ret; memset(&ret,0,sizeof(ret)); ret.op=IR_OP_RET; ret.a = -1; emit(&c, ret);
                } else {
                    int sretp = emit_load_local(&c, c.sret_ptr_local);
                    gen_store_aggregate_to_ptr(&c, te, sretp, c.ret_type);
                    IRInst ret; memset(&ret,0,sizeof(ret)); ret.op=IR_OP_RET; ret.a = -1; emit(&c, ret);
                }
            } else {
                int sretp = emit_load_local(&c, c.sret_ptr_local);
                gen_store_aggregate_to_ptr(&c, te, sretp, c.ret_type);
                IRInst ret; memset(&ret,0,sizeof(ret)); ret.op=IR_OP_RET; ret.a = -1; emit(&c, ret);
            }
        } else {
            int v = gen_expr(&c, inst->decl->body.tail);
            IRInst ret; memset(&ret,0,sizeof(ret)); ret.op=IR_OP_RET; ret.a = (fptr->ret_type.kind==TY_VOID)?-1:v; emit(&c, ret);
        }
    } else {
        // ensure return
        bool ends_with_return = false;
        if (inst->decl->body.count > 0) ends_with_return = inst->decl->body.items[inst->decl->body.count-1]->kind == STMT_RETURN;
        if (!ends_with_return) {
            IRInst ret; memset(&ret,0,sizeof(ret)); ret.op=IR_OP_RET; ret.a = -1; emit(&c, ret);
        }
    }
}

void irgen_init(IRGen *g, Arena *arena, Diag *diag, Program *prog, Sema *sema) {
    memset(g,0,sizeof(*g)); g->arena=arena; g->diag=diag; g->prog=prog; g->sema=sema;
}

static bool ir_label_refd(IRFunc *f, const char *name) {
    if (!name) return false;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if ((ins->op==IR_OP_JMP || ins->op==IR_OP_BRZ || ins->op==IR_OP_BRNZ) && ins->label && strcmp(ins->label, name)==0) return true;
    }
    return false;
}

static const char *ir_label_final_target(IRFunc *f, const char *label, int depth) {
    if (!label || depth > 16) return label;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->op != IR_OP_LABEL || !ins->label || strcmp(ins->label, label) != 0) continue;
        /* look ahead: skip labels, if next is JMP -> thread; if next is LABEL -> alias */
        size_t j=i+1;
        while (j < f->code.count && f->code.items[j].op == IR_OP_LABEL) {
            /* label alias to next label */
            if (f->code.items[j].label) return ir_label_final_target(f, f->code.items[j].label, depth+1);
            j++;
        }
        if (j < f->code.count && f->code.items[j].op == IR_OP_JMP && f->code.items[j].label) {
            return ir_label_final_target(f, f->code.items[j].label, depth+1);
        }
        return label;
    }
    return label;
}

static void ir_thread_jumps(IRFunc *f) {
    if (f->code.count == 0) return;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if ((ins->op == IR_OP_JMP || ins->op == IR_OP_BRZ || ins->op == IR_OP_BRNZ) && ins->label) {
            const char *t = ir_label_final_target(f, ins->label, 0);
            if (t && t != ins->label && strcmp(t, ins->label) != 0) ins->label = t;
        }
    }
}

static void ir_drop_unused_labels(IRFunc *f) {
    if (f->code.count == 0) return;
    unsigned char *drop = (unsigned char*)calloc((size_t)f->code.count, 1);
    if (!drop) return;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->op != IR_OP_LABEL || !ins->label) continue;
        if (!ir_label_refd(f, ins->label)) drop[i] = 1;
    }
    size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
    f->code.count = w;
    free(drop);
}

static void ir_fold_trivial_jumps(IRFunc *f) {
    if (f->code.count == 0) return;
    unsigned char *drop = (unsigned char*)calloc((size_t)f->code.count, 1);
    if (!drop) return;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->op != IR_OP_JMP && ins->op != IR_OP_BRZ && ins->op != IR_OP_BRNZ) continue;
        /* find next non-dropped instruction */
        size_t j=i+1;
        while (j<f->code.count && drop[j]) j++;
        if (j<f->code.count && f->code.items[j].op==IR_OP_LABEL && ins->label && f->code.items[j].label && strcmp(ins->label, f->code.items[j].label)==0) {
            /* JMP to next label: drop jump. BRZ/BRNZ to next label: drop branch (fallthrough same). */
            drop[i] = 1;
            continue;
        }
        /* Invert branch over jump: BRZ/BRNZ cond,L1; JMP L2; L1: => BRNZ/BRZ cond,L2; L1: */
        if ((ins->op == IR_OP_BRZ || ins->op == IR_OP_BRNZ) && j < f->code.count && f->code.items[j].op == IR_OP_JMP) {
            size_t k = j + 1;
            while (k < f->code.count && drop[k]) k++;
            if (k < f->code.count && f->code.items[k].op == IR_OP_LABEL && ins->label && f->code.items[k].label &&
                strcmp(ins->label, f->code.items[k].label) == 0) {
                ins->op = (ins->op == IR_OP_BRZ) ? IR_OP_BRNZ : IR_OP_BRZ;
                ins->label = f->code.items[j].label;
                drop[j] = 1; /* drop jmp */
            }
        }
    }
    size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
    f->code.count = w;
    free(drop);
}

static void ir_drop_unreachable(IRFunc *f) {
    if (f->code.count == 0) return;
    for (int pass=0; pass<2; pass++) {
        unsigned char *drop = (unsigned char*)calloc((size_t)f->code.count, 1);
        if (!drop) return;
        bool dead = false;
        for (size_t i=0;i<f->code.count;i++) {
            IRInst *ins=&f->code.items[i];
            if (dead) {
                if (ins->op == IR_OP_LABEL) {
                    if (ir_label_refd(f, ins->label)) { dead = false; /* reachable label */ }
                    else { drop[i] = 1; continue; /* unreachable label */ }
                } else { drop[i] = 1; continue; }
            }
            if (ins->op == IR_OP_JMP || ins->op == IR_OP_RET) dead = true;
        }
        size_t w=0; size_t removed=0;
        for(size_t i=0;i<f->code.count;i++){ if(drop[i]) { removed++; continue; } if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
        f->code.count = w;
        free(drop);
        if (removed == 0) break;
    }
}

static void ir_forward_local_loads_blocks(IRFunc *f) {
    if (f->code.count == 0 || f->local_count <= 0) return;
    bool has_addr_local=false;
    for (size_t i=0;i<f->code.count;i++) if (f->code.items[i].op==IR_OP_ADDR_LOCAL) { has_addr_local=true; break; }
    int *slot_temp = (int*)malloc(sizeof(int) * (size_t)f->local_count);
    if (!slot_temp) return;
    for (int i=0;i<f->local_count;i++) slot_temp[i] = -1;

    /* collect labels and incoming edge states (only labels with no fallthrough predecessor) */
    size_t lcount=0; for(size_t i=0;i<f->code.count;i++) if(f->code.items[i].op==IR_OP_LABEL) lcount++;
    const char **lnames=(const char**)malloc(sizeof(char*)*(lcount?lcount:1));
    unsigned char *has_fallthrough=(unsigned char*)calloc(lcount?lcount:1,1);
    unsigned char *has_edge=(unsigned char*)calloc(lcount?lcount:1,1);
    unsigned char *edge_seen=(unsigned char*)calloc(lcount?lcount:1,1);
    unsigned char *edge_conflict=(unsigned char*)calloc(lcount?lcount:1,1);
    int *edge_state=(int*)malloc(sizeof(int)*(lcount?lcount:1)*(size_t)f->local_count);
    if(!lnames||!has_fallthrough||!has_edge||!edge_seen||!edge_conflict||!edge_state){
        free(slot_temp); free(lnames); free(has_fallthrough); free(has_edge); free(edge_seen); free(edge_conflict); free(edge_state); return;
    }
    size_t li=0; for(size_t i=0;i<f->code.count;i++) if(f->code.items[i].op==IR_OP_LABEL) lnames[li++]=f->code.items[i].label;
    for(size_t i=0;i<lcount*(size_t)f->local_count;i++) edge_state[i] = -2; /* -2 = unset */
    for(size_t i=0;i<f->code.count;i++){
        if(f->code.items[i].op!=IR_OP_LABEL) continue;
        bool fallthrough = (i>0 && f->code.items[i-1].op!=IR_OP_JMP && f->code.items[i-1].op!=IR_OP_RET);
        for(size_t k=0;k<lcount;k++) if(lnames[k] && f->code.items[i].label && strcmp(lnames[k], f->code.items[i].label)==0) has_fallthrough[k]=fallthrough?1:0;
    }
    /* precompute which labels are branch targets (including back-edges) */
    for(size_t i=0;i<f->code.count;i++){
        IRInst *ins=&f->code.items[i];
        if ((ins->op == IR_OP_JMP || ins->op == IR_OP_BRZ || ins->op == IR_OP_BRNZ) && ins->label) {
            for(size_t k=0;k<lcount;k++) if(lnames[k] && strcmp(lnames[k], ins->label)==0) { has_edge[k]=1; break; }
        }
    }

    /* simulate to capture edge states */
    for (int s=0;s<f->local_count;s++) slot_temp[s] = -1;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->op == IR_OP_LABEL) {
            /* preserve fallthrough state for labels not targeted by any branch */
            bool targeted=false;
            for(size_t k=0;k<lcount;k++) { if(lnames[k] && ins->label && strcmp(lnames[k],ins->label)==0) { targeted = has_edge[k]!=0; break; } }
            if (targeted) { for (int s=0;s<f->local_count;s++) slot_temp[s] = -1; }
            continue;
        }
        if (ins->op == IR_OP_STORE_LOCAL) { if (ins->a>=0 && ins->a<f->local_count) slot_temp[ins->a] = ins->b; continue; }
        if (ins->op == IR_OP_LOAD_LOCAL) { if (ins->a>=0 && ins->a<f->local_count) slot_temp[ins->a] = ins->dst; continue; }
        if (ins->op == IR_OP_JMP || ins->op == IR_OP_BRZ || ins->op == IR_OP_BRNZ) {
            /* record edge state */
            for(size_t k=0;k<lcount;k++) {
                if(!lnames[k] || !ins->label || strcmp(lnames[k],ins->label)!=0) continue;
                if(edge_conflict[k]) break;
                if(!edge_seen[k]) { edge_seen[k]=1; for(int s=0;s<f->local_count;s++) edge_state[k*(size_t)f->local_count + (size_t)s]=slot_temp[s]; }
                else { for(int s=0;s<f->local_count;s++) if(edge_state[k*(size_t)f->local_count + (size_t)s] != slot_temp[s]) edge_conflict[k]=1; }
                break;
            }
            if (ins->op == IR_OP_JMP) { for (int s=0;s<f->local_count;s++) slot_temp[s] = -1; }
            continue;
        }
        if (ins->op == IR_OP_CALL || ins->op == IR_OP_STORE_PTR || ins->op == IR_OP_RET) { for (int s=0;s<f->local_count;s++) slot_temp[s] = -1; continue; }
        if (ins->op == IR_OP_LOAD_PTR && has_addr_local) { for (int s=0;s<f->local_count;s++) slot_temp[s] = -1; continue; }
        if (ins->op == IR_OP_ADDR_LOCAL) { if (ins->a>=0 && ins->a<f->local_count) slot_temp[ins->a] = -1; continue; }
    }

    /* real pass with merge seeding */
    for (int s=0;s<f->local_count;s++) slot_temp[s] = -1;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->op == IR_OP_LABEL) {
            bool targeted=false; size_t kfound=lcount;
            for(size_t k=0;k<lcount;k++) { if(lnames[k] && ins->label && strcmp(lnames[k],ins->label)==0) { kfound=k; targeted = has_edge[k]!=0; break; } }
            if (targeted) {
                for (int s=0;s<f->local_count;s++) slot_temp[s] = -1;
                if (kfound < lcount && !has_fallthrough[kfound] && edge_seen[kfound] && !edge_conflict[kfound]) {
                    for(int s=0;s<f->local_count;s++) slot_temp[s] = edge_state[kfound*(size_t)f->local_count + (size_t)s];
                }
            }
            /* if not targeted: preserve fallthrough state */
            continue;
        }
        if (ins->op == IR_OP_STORE_LOCAL) {
            if (ins->a>=0 && ins->a<f->local_count) slot_temp[ins->a] = ins->b;
            continue;
        }
        if (ins->op == IR_OP_LOAD_LOCAL) {
            if (ins->a>=0 && ins->a<f->local_count && slot_temp[ins->a] >= 0) {
                ins->op = IR_OP_MOV;
                ins->b = 0;
                ins->a = slot_temp[ins->a];
            } else if (ins->a>=0 && ins->a<f->local_count) {
                slot_temp[ins->a] = ins->dst;
            }
            continue;
        }
        if (ins->op == IR_OP_CALL || ins->op == IR_OP_STORE_PTR || ins->op == IR_OP_JMP || ins->op == IR_OP_RET) {
            for (int s=0;s<f->local_count;s++) slot_temp[s] = -1;
            continue;
        }
        if (ins->op == IR_OP_BRZ || ins->op == IR_OP_BRNZ) {
            continue;
        }
        if (ins->op == IR_OP_LOAD_PTR && has_addr_local) { for (int s=0;s<f->local_count;s++) slot_temp[s] = -1; continue; }
        if (ins->op == IR_OP_ADDR_LOCAL) { if (ins->a>=0 && ins->a<f->local_count) slot_temp[ins->a] = -1; continue; }
    }
    free(slot_temp); free(lnames); free(has_fallthrough); free(has_edge); free(edge_seen); free(edge_conflict); free(edge_state);
}

static void ir_copyprop_movs(IRFunc *f) {
    if (f->code.count == 0 || f->temp_count <= 0) return;
    int n = f->temp_count;
    int *def_count = (int*)calloc((size_t)n, sizeof(int));
    int *rep = (int*)malloc(sizeof(int) * (size_t)n);
    if (!def_count || !rep) { free(def_count); free(rep); return; }
    for (int i=0;i<n;i++) rep[i]=i;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->dst < 0 || ins->dst >= n) continue;
        switch (ins->op) {
            case IR_OP_LABEL: case IR_OP_JMP: case IR_OP_BRZ: case IR_OP_BRNZ:
            case IR_OP_RET: case IR_OP_STORE_LOCAL: case IR_OP_STORE_PTR:
                break;
            default:
                def_count[ins->dst]++;
                break;
        }
    }
    /* build alias map from MOVs only for single-def dst and single-def src */
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->op == IR_OP_MOV && ins->dst >= 0 && ins->dst < n && ins->a >= 0 && ins->a < n) {
            if (def_count[ins->dst] != 1) continue;
            int src = ins->a;
            int guard = 0;
            while (src >= 0 && src < n && rep[src] != src && guard++ < 64) src = rep[src];
            if (src >= 0 && src < n && src != ins->dst && def_count[src] == 1) rep[ins->dst] = src;
        }
    }
    for (int i=0;i<n;i++) {
        int r=i, guard=0;
        while (r>=0 && r<n && rep[r]!=r && guard++<64) r=rep[r];
        if (r>=0 && r<n) rep[i]=r;
    }
    #define R(x) do { if ((x)>=0 && (x)<n && rep[(x)]>=0 && rep[(x)]!=(x)) (x)=rep[(x)]; } while(0)
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        switch (ins->op) {
            case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT:
            case IR_OP_LOAD_PTR:
            case IR_OP_F2I: case IR_OP_I2F:
            case IR_OP_F64_TO_F32: case IR_OP_F32_TO_F64: case IR_OP_F64_TO_F32BITS: case IR_OP_F32BITS_TO_F64:
                R(ins->a); break;
            case IR_OP_STORE_LOCAL:
                R(ins->b); break; /* a is local slot */
            case IR_OP_STORE_PTR:
                R(ins->a); R(ins->b); break;
            case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
            case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
            case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
            case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FGT: case IR_OP_FLE: case IR_OP_FGE:
                R(ins->a); R(ins->b); break;
            case IR_OP_BRZ: case IR_OP_BRNZ:
                R(ins->a); break;
            case IR_OP_RET:
                R(ins->a); break;
            case IR_OP_CALL:
                for (size_t k=0;k<ins->arg_count;k++) { R(ins->args[k]); }
                break;
            default: break; /* LOAD_LOCAL/ADDR_LOCAL use slot in a */
        }
    }
    #undef R
    /* drop self-moves */
    unsigned char *drop=(unsigned char*)calloc((size_t)f->code.count,1);
    if (drop) {
        for(size_t i=0;i<f->code.count;i++){ IRInst *ins=&f->code.items[i]; if(ins->op==IR_OP_MOV && ins->dst==ins->a) drop[i]=1; }
        size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
        f->code.count=w; free(drop);
    }
    free(def_count);
    free(rep);
}

static void ir_dce_dead_stores_global(IRFunc *f) {
    if (f->code.count == 0 || f->local_count <= 0) return;
    unsigned char *has_addr = (unsigned char*)calloc((size_t)f->local_count, 1);
    unsigned char *has_load = (unsigned char*)calloc((size_t)f->local_count, 1);
    if (!has_addr || !has_load) { free(has_addr); free(has_load); return; }
    bool any_addr = false;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->op == IR_OP_ADDR_LOCAL && ins->a >= 0 && ins->a < f->local_count) { has_addr[ins->a]=1; any_addr=true; }
        if (ins->op == IR_OP_LOAD_LOCAL && ins->a >= 0 && ins->a < f->local_count) has_load[ins->a]=1;
    }
    /* if any local is address-taken, be conservative and skip global removal
       (a pointer could read any local; keep it simple/safe) */
    if (any_addr) { free(has_addr); free(has_load); return; }
    unsigned char *drop=(unsigned char*)calloc((size_t)f->code.count,1);
    if (!drop) { free(has_addr); free(has_load); return; }
    size_t removed=0;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->op == IR_OP_STORE_LOCAL && ins->a >= 0 && ins->a < f->local_count && !has_load[ins->a]) {
            drop[i]=1; removed++;
        }
    }
    if (removed>0) {
        size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
        f->code.count=w;
    }
    free(drop); free(has_addr); free(has_load);
}

static void ir_hoist_common_diamond_store(IRFunc *f) {
    if (f->code.count < 5) return;
    unsigned char *drop = (unsigned char*)calloc((size_t)f->code.count, 1);
    if (!drop) return;
    bool changed=false;
    for (size_t i = 0; i + 4 < f->code.count; i++) {
        IRInst *br = &f->code.items[i];
        if (br->op != IR_OP_BRZ && br->op != IR_OP_BRNZ) continue;
        IRInst *s1 = &f->code.items[i+1];
        IRInst *jm = &f->code.items[i+2];
        IRInst *lel = &f->code.items[i+3];
        IRInst *s2 = &f->code.items[i+4];
        if (s1->op != IR_OP_STORE_LOCAL || s2->op != IR_OP_STORE_LOCAL) continue;
        if (jm->op != IR_OP_JMP) continue;
        if (lel->op != IR_OP_LABEL) continue;
        if (!br->label || !lel->label || strcmp(br->label, lel->label) != 0) continue;
        if (s1->a != s2->a || s1->b != s2->b) continue; /* same local, same temp */
        /* ensure else label only referenced by this branch */
        int refs=0; for(size_t k=0;k<f->code.count;k++){ IRInst *x=&f->code.items[k]; if((x->op==IR_OP_JMP||x->op==IR_OP_BRZ||x->op==IR_OP_BRNZ)&&x->label&&strcmp(x->label,lel->label)==0) refs++; }
        if (refs != 1) continue;
        /* hoist: keep s1, keep jmp, drop branch, drop lel, drop s2 */
        /* but s1 must execute unconditionally; branch was only selecting which path to store */
        /* replace br with NOP(drop), keep s1 at i+1, keep jmp at i+2, drop lel, drop s2 */
        drop[i] = 1; /* drop branch */
        drop[i+3] = 1; /* drop else label */
        drop[i+4] = 1; /* drop duplicate store */
        changed=true;
        i += 4;
    }
    if (changed) {
        size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
        f->code.count=w;
    }
    free(drop);
}

static void ir_fold_bool_if_store_ret(IRFunc *f) {
    if (f->code.count < 7 || f->temp_count <= 0) return;
    unsigned char *drop = (unsigned char*)calloc((size_t)f->code.count, 1);
    if (!drop) return;
    int ntemps = f->temp_count;
    int *def_idx = (int*)malloc(sizeof(int) * (size_t)ntemps);
    unsigned char *is_const = (unsigned char*)calloc((size_t)ntemps, 1);
    long long *ival = (long long*)malloc(sizeof(long long) * (size_t)ntemps);
    if (!def_idx || !is_const || !ival) { free(drop); free(def_idx); free(is_const); free(ival); return; }
    for (int t=0;t<ntemps;t++){ def_idx[t]=-1; is_const[t]=0; ival[t]=0; }
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        int dst=-1;
        switch(ins->op){
            case IR_OP_IMM: case IR_OP_STR: case IR_OP_FIMM: case IR_OP_PARAM: case IR_OP_LOAD_LOCAL: case IR_OP_ADDR_LOCAL:
            case IR_OP_LOAD_PTR: case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
            case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
            case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_LE: case IR_OP_GT: case IR_OP_GE:
            case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
            case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FLE: case IR_OP_FGT: case IR_OP_FGE:
            case IR_OP_CALL: dst=ins->dst; break;
            default: dst=-1; break;
        }
        if (dst>=0 && dst<ntemps) { def_idx[dst]=(int)i; if(ins->op==IR_OP_IMM){is_const[dst]=1; ival[dst]=ins->imm;} else {is_const[dst]=0;} }
    }
    bool changed=false;
    for (size_t i=0; i+5 < f->code.count; i++) {
        IRInst *br = &f->code.items[i];
        if (br->op != IR_OP_BRZ && br->op != IR_OP_BRNZ) continue;
        IRInst *im1 = &f->code.items[i+1];
        IRInst *st1 = &f->code.items[i+2];
        IRInst *lab = &f->code.items[i+3];
        IRInst *ld  = &f->code.items[i+4];
        IRInst *ret = &f->code.items[i+5];
        if (im1->op != IR_OP_IMM || (im1->imm != 0 && im1->imm != 1)) continue;
        if (st1->op != IR_OP_STORE_LOCAL || st1->b != im1->dst) continue;
        if (lab->op != IR_OP_LABEL || !lab->label || !br->label || strcmp(lab->label, br->label) != 0) continue;
        if (ld->op != IR_OP_LOAD_LOCAL || ld->a != st1->a) continue;
        if (ret->op != IR_OP_RET || ret->a != ld->dst) continue;
        /* find preceding store of 0/1 to same local */
        int prev_store = -1;
        for (int j=(int)i-1; j>=0; j--) {
            IRInst *pj = &f->code.items[j];
            if (pj->op == IR_OP_LABEL || pj->op == IR_OP_JMP || pj->op == IR_OP_BRZ || pj->op == IR_OP_BRNZ || pj->op == IR_OP_RET) break;
            if (pj->op == IR_OP_STORE_LOCAL && pj->a == st1->a) { prev_store = j; break; }
            if (pj->op == IR_OP_LOAD_LOCAL && pj->a == st1->a) break;
            if (pj->op == IR_OP_CALL) break; /* conservative */
        }
        if (prev_store < 0) continue;
        IRInst *ps = &f->code.items[prev_store];
        if (ps->b < 0 || ps->b >= ntemps || !is_const[ps->b]) continue;
        long long v0 = ival[ps->b];
        long long v1 = im1->imm;
        if (!((v0 == 0 && v1 == 1) || (v0 == 1 && v1 == 0))) continue;
        /* ensure local not used elsewhere */
        int local_uses = 0;
        for (size_t k=0;k<f->code.count;k++) {
            IRInst *x=&f->code.items[k];
            if (x->op == IR_OP_STORE_LOCAL && x->a == st1->a) local_uses++;
            if (x->op == IR_OP_LOAD_LOCAL && x->a == st1->a) local_uses++;
            if (x->op == IR_OP_ADDR_LOCAL && x->a == st1->a) { local_uses = 999; break; }
        }
        if (local_uses != 3) continue; /* prev store + this store + this load */
        /* ensure label only referenced by this branch */
        int refs=0; for(size_t k=0;k<f->code.count;k++){ IRInst *x=&f->code.items[k]; if((x->op==IR_OP_JMP||x->op==IR_OP_BRZ||x->op==IR_OP_BRNZ)&&x->label&&strcmp(x->label,lab->label)==0) refs++; }
        if (refs != 1) continue;
        /* cond must be bool 0/1 producer */
        if (br->a < 0 || br->a >= ntemps || def_idx[br->a] < 0) continue;
        IROp cop = f->code.items[(size_t)def_idx[br->a]].op;
        bool cond_is_bool = (cop==IR_OP_EQ||cop==IR_OP_NE||cop==IR_OP_LT||cop==IR_OP_LE||cop==IR_OP_GT||cop==IR_OP_GE||
                              cop==IR_OP_FEQ||cop==IR_OP_FNE||cop==IR_OP_FLT||cop==IR_OP_FLE||cop==IR_OP_FGT||cop==IR_OP_FGE||
                              cop==IR_OP_NOT);
        if (!cond_is_bool) continue;
        /* compute result: want 1 when condition is "taken to store 1" */
        bool take_when_true = (br->op == IR_OP_BRNZ) ? (v1 == 1) : (v1 == 0);
        /* brz cond skips when cond==0; brnz cond skips when cond!=0 */
        if (br->op == IR_OP_BRZ) take_when_true = (v1 == 1); /* if cond!=0 fallthrough stores v1 */
        else take_when_true = (v1 == 0); /* if cond!=0 fallthrough stores v1? brnz jumps when !=0 */
        /* Easier: derive by cases */
        bool result_is_cond = false;
        bool result_is_not_cond = false;
        if (br->op == IR_OP_BRZ) {
            /* cond==0 -> jump to end => result v0; cond!=0 -> fallthrough store v1 => result v1 */
            if (v0 == 0 && v1 == 1) result_is_cond = true;
            if (v0 == 1 && v1 == 0) result_is_not_cond = true;
        } else {
            /* brnz: cond!=0 -> jump to end => result v0; cond==0 -> fallthrough store v1 => result v1 */
            if (v0 == 0 && v1 == 1) result_is_not_cond = true;
            if (v0 == 1 && v1 == 0) result_is_cond = true;
        }
        IRInst repl; memset(&repl,0,sizeof(repl));
        if (result_is_cond) {
            repl.op = IR_OP_MOV; repl.dst = ret->a; repl.a = br->a;
        } else if (result_is_not_cond) {
            repl.op = IR_OP_NOT; repl.dst = ret->a; repl.a = br->a;
        } else {
            continue;
        }
        /* replace load with mov/not(cond), drop everything else in pattern including prev store */
        drop[prev_store] = 1;
        drop[i] = 1; /* br */
        drop[i+1] = 1; drop[i+2] = 1; drop[i+3] = 1; drop[i+4] = 1; /* imm,store,label,load */
        /* keep ret (i+5), but insert result before ret by replacing load slot */
        f->code.items[i+4] = repl; drop[i+4] = 0;
        /* also need to drop the imm that was prev store's value if it becomes dead? DCE will handle */
        changed=true;
    }
    if (changed) {
        size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
        f->code.count=w;
    }
    free(drop); free(def_idx); free(is_const); free(ival);
}

static void ir_fold_bool_diamond_store_ret(IRFunc *f) {
    if (f->code.count < 8 || f->temp_count <= 0) return;
    unsigned char *drop = (unsigned char*)calloc((size_t)f->code.count, 1);
    if (!drop) return;
    int ntemps = f->temp_count;
    int *def_idx = (int*)malloc(sizeof(int) * (size_t)ntemps);
    if (!def_idx) { free(drop); return; }
    for (int t=0;t<ntemps;t++) def_idx[t]=-1;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i]; int dst=-1;
        switch(ins->op){
            case IR_OP_IMM: case IR_OP_STR: case IR_OP_FIMM: case IR_OP_PARAM: case IR_OP_LOAD_LOCAL: case IR_OP_ADDR_LOCAL:
            case IR_OP_LOAD_PTR: case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
            case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
            case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_LE: case IR_OP_GT: case IR_OP_GE:
            case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
            case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FLE: case IR_OP_FGT: case IR_OP_FGE:
            case IR_OP_CALL: dst=ins->dst; break; default: dst=-1; break;
        }
        if (dst>=0 && dst<ntemps) def_idx[dst]=(int)i;
    }
    bool changed=false;
    for (size_t i=0; i+7 < f->code.count; i++) {
        IRInst *br=&f->code.items[i];
        if (br->op!=IR_OP_BRZ && br->op!=IR_OP_BRNZ) continue;
        IRInst *i1=&f->code.items[i+1]; /* imm */
        IRInst *s1=&f->code.items[i+2]; /* store then */
        IRInst *jm=&f->code.items[i+3]; /* jmp end */
        IRInst *le=&f->code.items[i+4]; /* else label */
        IRInst *i2=&f->code.items[i+5]; /* imm */
        IRInst *s2=&f->code.items[i+6]; /* store else */
        IRInst *lend=&f->code.items[i+7]; /* end label */
        if (i1->op!=IR_OP_IMM || i2->op!=IR_OP_IMM) continue;
        if (s1->op!=IR_OP_STORE_LOCAL || s2->op!=IR_OP_STORE_LOCAL) continue;
        if (jm->op!=IR_OP_JMP || le->op!=IR_OP_LABEL || lend->op!=IR_OP_LABEL) continue;
        if (!br->label || !le->label || strcmp(br->label, le->label)!=0) continue;
        if (!jm->label || !lend->label || strcmp(jm->label, lend->label)!=0) continue;
        if (s1->a!=s2->a || s1->b!=i1->dst || s2->b!=i2->dst) continue;
        long long v_then = i1->imm, v_else = i2->imm;
        if (!((v_then==1 && v_else==0) || (v_then==0 && v_else==1))) continue;
        /* must be followed by load same local + ret */
        if (i+9 >= f->code.count) continue;
        IRInst *ld=&f->code.items[i+8];
        IRInst *ret=&f->code.items[i+9];
        if (ld->op!=IR_OP_LOAD_LOCAL || ld->a!=s1->a) continue;
        if (ret->op!=IR_OP_RET || ret->a!=ld->dst) continue;
        /* local used only by these stores/load (+ maybe an initial dead store) */
        int stores=0, loads=0; bool bad=false;
        for (size_t k=0;k<f->code.count;k++) {
            IRInst *x=&f->code.items[k];
            if (x->op==IR_OP_ADDR_LOCAL && x->a==s1->a) { bad=true; break; }
            if (x->op==IR_OP_STORE_LOCAL && x->a==s1->a) stores++;
            if (x->op==IR_OP_LOAD_LOCAL && x->a==s1->a) loads++;
        }
        if (bad || loads!=1 || (stores!=2 && stores!=3)) continue;
        /* if 3 stores, the extra one must be an initial const store before i */
        int init_store = -1;
        if (stores==3) {
            for (int j=(int)i-1;j>=0;j--) {
                IRInst *pj=&f->code.items[j];
                if (pj->op==IR_OP_LABEL||pj->op==IR_OP_JMP||pj->op==IR_OP_BRZ||pj->op==IR_OP_BRNZ||pj->op==IR_OP_RET) break;
                if (pj->op==IR_OP_STORE_LOCAL && pj->a==s1->a) { init_store=j; break; }
                if (pj->op==IR_OP_LOAD_LOCAL && pj->a==s1->a) { bad=true; break; }
                if (pj->op==IR_OP_CALL) { bad=true; break; }
            }
            if (bad || init_store<0) continue;
            /* drop init store */
        }
        /* label refs: else only from br, end only from jmp */
        int refs_else=0, refs_end=0;
        for (size_t k=0;k<f->code.count;k++){ IRInst *x=&f->code.items[k]; if((x->op==IR_OP_JMP||x->op==IR_OP_BRZ||x->op==IR_OP_BRNZ)&&x->label){ if(strcmp(x->label,le->label)==0) refs_else++; if(strcmp(x->label,lend->label)==0) refs_end++; } }
        if (refs_else!=1 || refs_end!=1) continue;
        /* cond must be bool */
        if (br->a < 0 || br->a >= ntemps || def_idx[br->a] < 0) continue;
        IROp cop = f->code.items[(size_t)def_idx[br->a]].op;
        bool cond_is_bool = (cop==IR_OP_EQ||cop==IR_OP_NE||cop==IR_OP_LT||cop==IR_OP_LE||cop==IR_OP_GT||cop==IR_OP_GE||
                              cop==IR_OP_FEQ||cop==IR_OP_FNE||cop==IR_OP_FLT||cop==IR_OP_FLE||cop==IR_OP_FGT||cop==IR_OP_FGE||cop==IR_OP_NOT);
        if (!cond_is_bool) continue;
        bool result_is_cond=false, result_is_not_cond=false;
        if (br->op == IR_OP_BRZ) {
            /* cond!=0 => fallthrough => then value; cond==0 => else value */
            if (v_then==1 && v_else==0) { result_is_cond=true; result_is_not_cond=false; }
            else if (v_then==0 && v_else==1) { result_is_cond=false; result_is_not_cond=true; }
            else continue;
        } else {
            /* brnz: cond!=0 => else value; cond==0 => then value */
            if (v_then==1 && v_else==0) { result_is_cond=false; result_is_not_cond=true; }
            else if (v_then==0 && v_else==1) { result_is_cond=true; result_is_not_cond=false; }
            else continue;
        }
        IRInst repl; memset(&repl,0,sizeof(repl));
        if (result_is_cond) { repl.op=IR_OP_MOV; repl.dst=ld->dst; repl.a=br->a; }
        else { repl.op=IR_OP_NOT; repl.dst=ld->dst; repl.a=br->a; }
        if (init_store>=0) drop[init_store]=1;
        drop[i]=1; drop[i+1]=1; drop[i+2]=1; drop[i+3]=1; drop[i+4]=1; drop[i+5]=1; drop[i+6]=1; drop[i+7]=1; drop[i+8]=1;
        f->code.items[i+8]=repl; drop[i+8]=0; /* keep replacement */
        changed=true;
    }
    if (changed) {
        size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
        f->code.count=w;
    }
    free(drop); free(def_idx);
}

static void ir_fold_same_return_branch(IRFunc *f) {
    if (f->code.count < 4) return;
    unsigned char *drop = (unsigned char*)calloc((size_t)f->code.count, 1);
    if (!drop) return;
    bool changed=false;
    for (size_t i = 0; i + 3 < f->code.count; i++) {
        IRInst *b = &f->code.items[i];
        if (b->op != IR_OP_BRZ && b->op != IR_OP_BRNZ) continue;
        IRInst *r1 = &f->code.items[i+1];
        IRInst *lab = &f->code.items[i+2];
        IRInst *r2 = &f->code.items[i+3];
        if (!(r1->op == IR_OP_RET && lab->op == IR_OP_LABEL && r2->op == IR_OP_RET &&
              lab->label && b->label && strcmp(lab->label, b->label) == 0)) continue;
        int refs=0; for(size_t kk=0;kk<f->code.count;kk++){ IRInst *x2=&f->code.items[kk]; if((x2->op==IR_OP_JMP||x2->op==IR_OP_BRZ||x2->op==IR_OP_BRNZ)&&x2->label&&strcmp(x2->label,lab->label)==0) refs++; }
        if (refs!=1) continue;
        if (r1->a == r2->a) {
            IRInst reti; memset(&reti,0,sizeof(reti)); reti.op=IR_OP_RET; reti.a=r1->a; *b=reti; drop[i+1]=1; drop[i+2]=1; drop[i+3]=1; changed=true; i+=3; continue;
        }
    }
    if (changed) {
        size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
        f->code.count=w;
        memset(drop, 0, (size_t)f->code.count); /* reused below */
        changed=false;
    }
    /* brz/brnz cond,L; imm t1,c; ret t1; L: imm t2,c; ret t2  => imm t1,c; ret t1 */
    for (size_t i = 0; i + 5 < f->code.count; i++) {
        IRInst *b = &f->code.items[i];
        if (b->op != IR_OP_BRZ && b->op != IR_OP_BRNZ) continue;
        IRInst *i1 = &f->code.items[i+1];
        IRInst *r1 = &f->code.items[i+2];
        IRInst *lab = &f->code.items[i+3];
        IRInst *i2 = &f->code.items[i+4];
        IRInst *r2 = &f->code.items[i+5];
        if (i1->op!=IR_OP_IMM || r1->op!=IR_OP_RET || lab->op!=IR_OP_LABEL || i2->op!=IR_OP_IMM || r2->op!=IR_OP_RET) continue;
        if (!lab->label || !b->label || strcmp(lab->label,b->label)!=0) continue;
        if (r1->a != i1->dst || r2->a != i2->dst) continue;
        if (i1->imm != i2->imm) continue;
        int refs=0; for(size_t kk=0;kk<f->code.count;kk++){ IRInst *x2=&f->code.items[kk]; if((x2->op==IR_OP_JMP||x2->op==IR_OP_BRZ||x2->op==IR_OP_BRNZ)&&x2->label&&strcmp(x2->label,lab->label)==0) refs++; }
        if (refs!=1) continue;
        /* ensure the second imm temp is only used by its return */
        int uses2=0; for(size_t kk=0;kk<f->code.count;kk++){ IRInst *x=&f->code.items[kk]; if(x->a==i2->dst) uses2++; if(x->b==i2->dst) uses2++; if(x->op==IR_OP_CALL && x->args){ for(size_t ai=0;ai<x->arg_count;ai++) if(x->args[ai]==i2->dst) uses2++; } }
        if (uses2!=1) continue;
        /* replace branch with imm t1,c; keep ret t1; drop label, imm t2, ret t2 */
        IRInst imm; memset(&imm,0,sizeof(imm)); imm.op=IR_OP_IMM; imm.dst=i1->dst; imm.imm=i1->imm;
        *b = imm;
        IRInst reti; memset(&reti,0,sizeof(reti)); reti.op=IR_OP_RET; reti.a=i1->dst;
        f->code.items[i+1] = reti;
        drop[i+2]=1; drop[i+3]=1; drop[i+4]=1; drop[i+5]=1;
        changed=true; i+=5; continue;
    }
    if (changed) {
        size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
        f->code.count=w;
    }
    free(drop);
}

static void ir_fold_redundant_zero_return(IRFunc *f) {
    if (f->code.count < 4) return;
    unsigned char *drop = (unsigned char*)calloc((size_t)f->code.count, 1);
    if (!drop) return;
    int ntemps = f->temp_count;
    int *def_idx = (int*)malloc(sizeof(int) * (size_t)(ntemps > 0 ? ntemps : 1));
    unsigned char *is_const = (unsigned char*)malloc((size_t)(ntemps > 0 ? ntemps : 1));
    long long *ival = (long long*)malloc(sizeof(long long) * (size_t)(ntemps > 0 ? ntemps : 1));
    if (def_idx && is_const && ival) {
        for (int t=0;t<ntemps;t++){ def_idx[t]=-1; is_const[t]=0; ival[t]=0; }
        for (size_t k=0;k<f->code.count;k++) {
            IRInst *ins=&f->code.items[k]; int dst=-1;
            switch(ins->op){
                case IR_OP_IMM: case IR_OP_STR: case IR_OP_FIMM: case IR_OP_PARAM: case IR_OP_LOAD_LOCAL: case IR_OP_ADDR_LOCAL:
                case IR_OP_LOAD_PTR: case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
                case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
                case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
                case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_LE: case IR_OP_GT: case IR_OP_GE:
                case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
                case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FLE: case IR_OP_FGT: case IR_OP_FGE:
                case IR_OP_CALL: dst=ins->dst; break; default: dst=-1; break;
            }
            if (dst>=0 && dst<ntemps) { def_idx[dst]=(int)k; if(ins->op==IR_OP_IMM){is_const[dst]=1; ival[dst]=ins->imm;} else {is_const[dst]=0;} }
        }
    }
    bool changed=false;
    for (size_t i = 0; i + 4 < f->code.count; i++) {
        IRInst *b = &f->code.items[i];
        if (b->op == IR_OP_BRZ && def_idx && b->a >= 0 && b->a < ntemps && def_idx[b->a] >= 0) {
            IRInst *cmp = &f->code.items[(size_t)def_idx[b->a]];
            if (cmp->op == IR_OP_EQ) {
                /* brz eq(x,K), L; imm K; ret Ktmp; L; ret x */
                IRInst *imm = &f->code.items[i+1];
                IRInst *ret1 = &f->code.items[i+2];
                IRInst *lab = &f->code.items[i+3];
                IRInst *ret2 = &f->code.items[i+4];
                if (imm->op == IR_OP_IMM && ret1->op == IR_OP_RET && ret1->a == imm->dst &&
                    lab->op == IR_OP_LABEL && lab->label && b->label && strcmp(lab->label, b->label) == 0 &&
                    ret2->op == IR_OP_RET) {
                    int x = -1; bool ok=false;
                    if (cmp->b >=0 && cmp->b < ntemps && is_const[cmp->b] && ival[cmp->b]==imm->imm && ret2->a==cmp->a) { x=cmp->a; ok=true; }
                    else if (cmp->a >=0 && cmp->a < ntemps && is_const[cmp->a] && ival[cmp->a]==imm->imm && ret2->a==cmp->b) { x=cmp->b; ok=true; }
                    if (ok) {
                        int refs=0; for(size_t kk=0;kk<f->code.count;kk++){ IRInst *x2=&f->code.items[kk]; if((x2->op==IR_OP_JMP||x2->op==IR_OP_BRZ||x2->op==IR_OP_BRNZ)&&x2->label&&strcmp(x2->label,lab->label)==0) refs++; }
                        if (refs==1) { IRInst reti; memset(&reti,0,sizeof(reti)); reti.op=IR_OP_RET; reti.a=x; *b=reti; drop[i+1]=1; drop[i+2]=1; drop[i+3]=1; drop[i+4]=1; changed=true; i+=4; continue; }
                    }
                }
            }
            if (cmp->op == IR_OP_NE) {
                /* brz ne(x,K), L; ret x; L; imm K; ret Ktmp */
                IRInst *ret1 = &f->code.items[i+1];
                IRInst *lab = &f->code.items[i+2];
                IRInst *imm = &f->code.items[i+3];
                IRInst *ret2 = &f->code.items[i+4];
                if (ret1->op == IR_OP_RET && lab->op == IR_OP_LABEL && lab->label && b->label && strcmp(lab->label,b->label)==0 &&
                    imm->op == IR_OP_IMM && ret2->op == IR_OP_RET && ret2->a == imm->dst) {
                    int x=-1; bool ok=false;
                    if (cmp->b >=0 && cmp->b < ntemps && is_const[cmp->b] && ival[cmp->b]==imm->imm && ret1->a==cmp->a) { x=cmp->a; ok=true; }
                    else if (cmp->a >=0 && cmp->a < ntemps && is_const[cmp->a] && ival[cmp->a]==imm->imm && ret1->a==cmp->b) { x=cmp->b; ok=true; }
                    if (ok) {
                        int refs=0; for(size_t kk=0;kk<f->code.count;kk++){ IRInst *x2=&f->code.items[kk]; if((x2->op==IR_OP_JMP||x2->op==IR_OP_BRZ||x2->op==IR_OP_BRNZ)&&x2->label&&strcmp(x2->label,lab->label)==0) refs++; }
                        if (refs==1) { IRInst reti; memset(&reti,0,sizeof(reti)); reti.op=IR_OP_RET; reti.a=x; *b=reti; drop[i+1]=1; drop[i+2]=1; drop[i+3]=1; drop[i+4]=1; changed=true; i+=4; continue; }
                    }
                }
            }
        }
        /* Pattern A: brnz cond,L; imm 0; ret imm; L; ret cond */
        if (b->op == IR_OP_BRNZ) {
            IRInst *imm = &f->code.items[i+1];
            IRInst *ret1 = &f->code.items[i+2];
            IRInst *lab = &f->code.items[i+3];
            IRInst *ret2 = &f->code.items[i+4];
            if (imm->op == IR_OP_IMM && imm->imm == 0 && ret1->op == IR_OP_RET && ret1->a == imm->dst &&
                lab->op == IR_OP_LABEL && lab->label && b->label && strcmp(lab->label, b->label) == 0 &&
                ret2->op == IR_OP_RET && ret2->a == b->a) {
                int refs = 0;
                for (size_t k=0;k<f->code.count;k++) {
                    IRInst *x=&f->code.items[k];
                    if ((x->op==IR_OP_JMP||x->op==IR_OP_BRZ||x->op==IR_OP_BRNZ) && x->label && strcmp(x->label, lab->label)==0) refs++;
                }
                if (refs == 1) {
                    IRInst reti; memset(&reti,0,sizeof(reti)); reti.op=IR_OP_RET; reti.a=b->a;
                    *b = reti;
                    drop[i+1]=1; drop[i+2]=1; drop[i+3]=1; drop[i+4]=1;
                    changed=true; i += 4; continue;
                }
            }
        }
        /* Pattern B: brz cond,L; ret cond; L; imm 0; ret imm */
        if (b->op == IR_OP_BRZ) {
            IRInst *ret1 = &f->code.items[i+1];
            IRInst *lab = &f->code.items[i+2];
            IRInst *imm = &f->code.items[i+3];
            IRInst *ret2 = &f->code.items[i+4];
            if (ret1->op == IR_OP_RET && ret1->a == b->a &&
                lab->op == IR_OP_LABEL && lab->label && b->label && strcmp(lab->label, b->label) == 0 &&
                imm->op == IR_OP_IMM && imm->imm == 0 && ret2->op == IR_OP_RET && ret2->a == imm->dst) {
                int refs = 0;
                for (size_t k=0;k<f->code.count;k++) {
                    IRInst *x=&f->code.items[k];
                    if ((x->op==IR_OP_JMP||x->op==IR_OP_BRZ||x->op==IR_OP_BRNZ) && x->label && strcmp(x->label, lab->label)==0) refs++;
                }
                if (refs == 1) {
                    IRInst reti; memset(&reti,0,sizeof(reti)); reti.op=IR_OP_RET; reti.a=b->a;
                    *b = reti;
                    drop[i+1]=1; drop[i+2]=1; drop[i+3]=1; drop[i+4]=1;
                    changed=true; i += 4; continue;
                }
            }
        }
    }
    if (changed) {
        size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
        f->code.count=w;
    }
    free(def_idx); free(is_const); free(ival);
    free(drop);
}

static void ir_fold_bool_return_branch(IRFunc *f) {
    if (f->code.count < 6) return;
    unsigned char *drop = (unsigned char*)calloc((size_t)f->code.count, 1);
    if (!drop) return;
    bool changed=false;
    for (size_t i = 0; i + 6 <= f->code.count; i++) {
        IRInst *b = &f->code.items[i];
        if (b->op != IR_OP_BRZ && b->op != IR_OP_BRNZ) continue;
        IRInst *imm1 = &f->code.items[i+1];
        IRInst *ret1 = &f->code.items[i+2];
        IRInst *lab  = &f->code.items[i+3];
        IRInst *imm2 = &f->code.items[i+4];
        IRInst *ret2 = &f->code.items[i+5];
        if (imm1->op != IR_OP_IMM || ret1->op != IR_OP_RET) continue;
        if (lab->op  != IR_OP_LABEL) continue;
        if (imm2->op != IR_OP_IMM || ret2->op != IR_OP_RET) continue;
        if (!lab->label || !b->label || strcmp(lab->label, b->label) != 0) continue;
        if (ret1->a != imm1->dst || ret2->a != imm2->dst) continue;
        long long v1 = imm1->imm;
        long long v2 = imm2->imm;
        bool ret1_is_one = (v1 == 1);
        bool ret1_is_zero = (v1 == 0);
        bool ret2_is_one = (v2 == 1);
        bool ret2_is_zero = (v2 == 0);
        if (!((ret1_is_one && ret2_is_zero) || (ret1_is_zero && ret2_is_one))) continue;
        /* ensure label only referenced by this branch */
        int refs = 0;
        for (size_t k=0;k<f->code.count;k++) {
            IRInst *x=&f->code.items[k];
            if ((x->op==IR_OP_JMP||x->op==IR_OP_BRZ||x->op==IR_OP_BRNZ) && x->label && strcmp(x->label, lab->label)==0) refs++;
        }
        if (refs != 1) continue;
        bool want_cond_true = ret1_is_one; /* value returned on fallthrough */
        bool cond_is_truthy;
        if (b->op == IR_OP_BRZ) {
            cond_is_truthy = want_cond_true; /* fallthrough when cond != 0 */
        } else {
            cond_is_truthy = !want_cond_true; /* fallthrough when cond == 0 */
        }
        int cond = b->a;
        int zero_tmp = imm2->dst; /* reuse dead temp */
        int res_tmp = imm1->dst;  /* reuse */
        IRInst imm0; memset(&imm0,0,sizeof(imm0)); imm0.op=IR_OP_IMM; imm0.dst=zero_tmp; imm0.imm=0;
        IRInst cmpi; memset(&cmpi,0,sizeof(cmpi)); cmpi.op=cond_is_truthy?IR_OP_NE:IR_OP_EQ; cmpi.dst=res_tmp; cmpi.a=cond; cmpi.b=zero_tmp;
        IRInst reti; memset(&reti,0,sizeof(reti)); reti.op=IR_OP_RET; reti.a=res_tmp;
        *b = imm0; *imm1 = cmpi; *ret1 = reti;
        drop[i+3]=1; drop[i+4]=1; drop[i+5]=1;
        changed=true;
        i += 5;
    }
    if (changed) {
        size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
        f->code.count=w;
    }
    free(drop);
}

static void ir_fold_addsub_cancel(IRFunc *f) {
    if (f->code.count == 0 || f->temp_count <= 0) return;
    int n = f->temp_count;
    int *def_idx = (int*)malloc(sizeof(int) * (size_t)n);
    unsigned char *is_const = (unsigned char*)malloc((size_t)n);
    long long *ival = (long long*)malloc(sizeof(long long) * (size_t)n);
    int *use_count = (int*)calloc((size_t)n, sizeof(int));
    if (!def_idx || !is_const || !ival || !use_count) { free(def_idx); free(is_const); free(ival); free(use_count); return; }
    for (int i=0;i<n;i++){ def_idx[i]=-1; is_const[i]=0; ival[i]=0; }
    #define UC(t) do { if ((t)>=0 && (t)<n) use_count[t]++; } while(0)
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins = &f->code.items[i];
        int dst = -1;
        switch (ins->op) {
            case IR_OP_IMM: case IR_OP_STR: case IR_OP_FIMM: case IR_OP_PARAM: case IR_OP_LOAD_LOCAL: case IR_OP_ADDR_LOCAL:
            case IR_OP_LOAD_PTR: case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
            case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
            case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_LE: case IR_OP_GT: case IR_OP_GE:
            case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
            case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FLE: case IR_OP_FGT: case IR_OP_FGE:
            case IR_OP_CALL:
                dst = ins->dst; break;
            default: dst = -1; break;
        }
        if (dst >= 0 && dst < n) {
            def_idx[dst] = (int)i;
            if (ins->op == IR_OP_IMM) { is_const[dst] = 1; ival[dst] = ins->imm; }
            else { is_const[dst] = 0; ival[dst] = 0; }
        }
        /* uses */
        switch (ins->op) {
            case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
            case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_LE: case IR_OP_GT: case IR_OP_GE:
            case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
            case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FLE: case IR_OP_FGT: case IR_OP_FGE:
            case IR_OP_STORE_PTR:
                UC(ins->a); UC(ins->b); break;
            case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I: case IR_OP_LOAD_PTR:
            case IR_OP_BRZ: case IR_OP_BRNZ: case IR_OP_RET:
                UC(ins->a); break;
            case IR_OP_STORE_LOCAL:
                UC(ins->b); break;
            case IR_OP_CALL:
                for (size_t k=0;k<ins->arg_count;k++) UC(ins->args[k]);
                break;
            default: break;
        }
    }
    #undef UC
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins = &f->code.items[i];
        /* (x + y) - y => x, (y + x) - y => x  |  x - (x - y) => y  |  (x - y) - x => -y */
        if (ins->op == IR_OP_SUB && ins->b >= 0 && ins->b < n && !is_const[ins->b]) {
            int di = (ins->a >= 0 && ins->a < n) ? def_idx[ins->a] : -1;
            if (di >= 0) {
                IRInst *def = &f->code.items[(size_t)di];
                if (def->op == IR_OP_ADD) {
                    if (def->b == ins->b) { ins->op = IR_OP_MOV; ins->a = def->a; ins->b = 0; continue; }
                    if (def->a == ins->b) { ins->op = IR_OP_MOV; ins->a = def->b; ins->b = 0; continue; }
                }
                if (def->op == IR_OP_SUB && def->a == ins->b) {
                    /* (a-b)-a => -b */
                    ins->op = IR_OP_NEG; ins->a = def->b; ins->b = 0; continue;
                }
            }
            int di2 = def_idx[ins->b];
            if (di2 >= 0) {
                IRInst *def2 = &f->code.items[(size_t)di2];
                if (def2->op == IR_OP_SUB && def2->a == ins->a) {
                    /* a - (a - b) => b */
                    ins->op = IR_OP_MOV; ins->a = def2->b; ins->b = 0; continue;
                }
            }
        }
        /* neg(a-b) => b-a */
        if (ins->op == IR_OP_NEG && ins->a >= 0 && ins->a < n) {
            int di = def_idx[ins->a];
            if (di >= 0) {
                IRInst *def = &f->code.items[(size_t)di];
                if (def->op == IR_OP_SUB) {
                    ins->op = IR_OP_SUB;
                    ins->a = def->b;
                    ins->b = def->a;
                    continue;
                }
            }
        }
        /* a + neg(b) => a-b ; neg(b) + a => a-b */
        if (ins->op == IR_OP_ADD) {
            if (ins->b >= 0 && ins->b < n) {
                int di = def_idx[ins->b];
                if (di >= 0 && f->code.items[(size_t)di].op == IR_OP_NEG) {
                    ins->op = IR_OP_SUB; ins->b = f->code.items[(size_t)di].a; continue;
                }
            }
            if (ins->a >= 0 && ins->a < n) {
                int di = def_idx[ins->a];
                if (di >= 0 && f->code.items[(size_t)di].op == IR_OP_NEG) {
                    ins->op = IR_OP_SUB; ins->a = ins->b; ins->b = f->code.items[(size_t)di].a; continue;
                }
            }
        }
        /* a - neg(b) => a+b */
        if (ins->op == IR_OP_SUB && ins->b >= 0 && ins->b < n) {
            int di = def_idx[ins->b];
            if (di >= 0 && f->code.items[(size_t)di].op == IR_OP_NEG) {
                ins->op = IR_OP_ADD; ins->b = f->code.items[(size_t)di].a; continue;
            }
        }
        /* (x - y) + y => x, y + (x - y) => x */
        if (ins->op == IR_OP_ADD) {
            if (ins->a >= 0 && ins->a < n) {
                int di = def_idx[ins->a];
                if (di >= 0) {
                    IRInst *def = &f->code.items[(size_t)di];
                    if (def->op == IR_OP_SUB && def->b == ins->b) { ins->op = IR_OP_MOV; ins->a = def->a; ins->b = 0; continue; }
                }
            }
            if (ins->b >= 0 && ins->b < n) {
                int di = def_idx[ins->b];
                if (di >= 0) {
                    IRInst *def = &f->code.items[(size_t)di];
                    if (def->op == IR_OP_SUB && def->b == ins->a) { ins->op = IR_OP_MOV; ins->a = def->a; ins->b = 0; continue; }
                }
            }
        }
        /* (x + c) - c  => x   and  (c + x) - c => x */
        if (ins->op == IR_OP_SUB && ins->b >= 0 && ins->b < n && is_const[ins->b]) {
            long long c = ival[ins->b];
            int di = (ins->a >= 0 && ins->a < n) ? def_idx[ins->a] : -1;
            if (di >= 0) {
                IRInst *def = &f->code.items[(size_t)di];
                if (def->op == IR_OP_ADD) {
                    if (def->b >= 0 && def->b < n && is_const[def->b] && ival[def->b] == c) {
                        ins->op = IR_OP_MOV; ins->a = def->a; ins->b = 0; continue;
                    }
                    if (def->a >= 0 && def->a < n && is_const[def->a] && ival[def->a] == c) {
                        ins->op = IR_OP_MOV; ins->a = def->b; ins->b = 0; continue;
                    }
                }
                /* (x - c1) - c2 => x - (c1+c2) when c2 temp single-use */
                if (def->op == IR_OP_SUB && def->b >= 0 && def->b < n && is_const[def->b] && use_count[ins->b] == 1 && use_count[def->b] == 1) {
                    long long c1 = ival[def->b];
                    long long sum = c1 + c;
                    /* rewrite: make def->b const become sum, and make this ins MOV of def result? no */
                    /* better: change this to SUB x, c2temp and set c2 imm to sum; make def dead by turning def into MOV x? */
                    /* safe: ins becomes MOV def->a? no, not same. */
                    /* do: ins->op=SUB; ins->a=def->a; ins->b=ins->b; update imm const of ins->b to sum */
                    /* but need to update is_const/ival/imm instruction */
                    int ctemp = ins->b;
                    int cdef = def_idx[ctemp];
                    if (cdef >= 0 && f->code.items[(size_t)cdef].op == IR_OP_IMM) {
                        f->code.items[(size_t)cdef].imm = sum;
                        ival[ctemp] = sum;
                        ins->a = def->a; /* b stays ctemp */
                        /* def (inner sub) may become dead; leave for DCE */
                        continue;
                    }
                }
                /* (x + c1) - c2 => x + (c1-c2) or x - (c2-c1) */
                if (def->op == IR_OP_ADD && use_count[ins->b] == 1) {
                    int c1t = -1; int xt = -1;
                    if (def->b >= 0 && def->b < n && is_const[def->b]) { c1t = def->b; xt = def->a; }
                    else if (def->a >= 0 && def->a < n && is_const[def->a]) { c1t = def->a; xt = def->b; }
                    if (c1t >= 0 && xt >= 0 && use_count[c1t] == 1) {
                        long long c1 = ival[c1t];
                        long long diff = c1 - c; /* x + c1 - c2 */
                        int cdef = def_idx[ins->b];
                        if (cdef >= 0 && f->code.items[(size_t)cdef].op == IR_OP_IMM) {
                            if (diff == 0) { ins->op = IR_OP_MOV; ins->a = xt; ins->b = 0; continue; }
                            /* represent as ADD x, diff */
                            f->code.items[(size_t)cdef].imm = diff;
                            ival[ins->b] = diff;
                            ins->op = IR_OP_ADD; ins->a = xt; /* b stays */
                            continue;
                        }
                    }
                }
            }
        }
        /* (x - c) + c => x  and  c + (x - c) => x */
        if (ins->op == IR_OP_ADD) {
            int add_const = -1; int other = -1;
            if (ins->b >= 0 && ins->b < n && is_const[ins->b]) { add_const = ins->b; other = ins->a; }
            else if (ins->a >= 0 && ins->a < n && is_const[ins->a]) { add_const = ins->a; other = ins->b; }
            if (add_const >= 0 && other >= 0 && other < n) {
                long long c = ival[add_const];
                int di = def_idx[other];
                if (di >= 0) {
                    IRInst *def = &f->code.items[(size_t)di];
                    if (def->op == IR_OP_SUB && def->b >= 0 && def->b < n && is_const[def->b] && ival[def->b] == c) {
                        ins->op = IR_OP_MOV; ins->a = def->a; ins->b = 0; continue;
                    }
                    /* (x + c1) + c2 => x + (c1+c2) */
                    if (def->op == IR_OP_ADD && use_count[add_const] == 1) {
                        int c1t = -1; int xt = -1;
                        if (def->b >= 0 && def->b < n && is_const[def->b]) { c1t = def->b; xt = def->a; }
                        else if (def->a >= 0 && def->a < n && is_const[def->a]) { c1t = def->a; xt = def->b; }
                        if (c1t >= 0 && xt >= 0 && use_count[c1t] == 1) {
                            long long c1 = ival[c1t];
                            long long sum = c1 + c;
                            int cdef = def_idx[add_const];
                            if (cdef >= 0 && f->code.items[(size_t)cdef].op == IR_OP_IMM) {
                                f->code.items[(size_t)cdef].imm = sum;
                                ival[add_const] = sum;
                                ins->op = IR_OP_ADD; ins->a = xt; ins->b = add_const;
                                continue;
                            }
                        }
                    }
                    /* (x - c1) + c2 => x + (c2-c1) */
                    if (def->op == IR_OP_SUB && def->b >= 0 && def->b < n && is_const[def->b] && use_count[add_const] == 1 && use_count[def->b] == 1) {
                        long long c1 = ival[def->b];
                        long long diff = c - c1;
                        int cdef = def_idx[add_const];
                        if (cdef >= 0 && f->code.items[(size_t)cdef].op == IR_OP_IMM) {
                            if (diff == 0) { ins->op = IR_OP_MOV; ins->a = def->a; ins->b = 0; continue; }
                            f->code.items[(size_t)cdef].imm = diff;
                            ival[add_const] = diff;
                            ins->op = IR_OP_ADD; ins->a = def->a; ins->b = add_const;
                            continue;
                        }
                    }
                }
            }
        }
        /* (x * c1) * c2 => x * (c1*c2) */
        if (ins->op == IR_OP_MUL) {
            int c2t = -1; int other = -1;
            if (ins->b >= 0 && ins->b < n && is_const[ins->b]) { c2t = ins->b; other = ins->a; }
            else if (ins->a >= 0 && ins->a < n && is_const[ins->a]) { c2t = ins->a; other = ins->b; }
            if (c2t >= 0 && other >= 0 && other < n && use_count[c2t] == 1) {
                int di = def_idx[other];
                if (di >= 0) {
                    IRInst *def = &f->code.items[(size_t)di];
                    if (def->op == IR_OP_MUL) {
                        int c1t = -1; int xt = -1;
                        if (def->b >= 0 && def->b < n && is_const[def->b]) { c1t = def->b; xt = def->a; }
                        else if (def->a >= 0 && def->a < n && is_const[def->a]) { c1t = def->a; xt = def->b; }
                        if (c1t >= 0 && xt >= 0 && use_count[c1t] == 1) {
                            long long prod = ival[c1t] * ival[c2t];
                            int cdef = def_idx[c2t];
                            if (cdef >= 0 && f->code.items[(size_t)cdef].op == IR_OP_IMM) {
                                if (prod == 0) { ins->op = IR_OP_IMM; ins->imm = 0; ins->a = 0; ins->b = 0; continue; }
                                if (prod == 1) { ins->op = IR_OP_MOV; ins->a = xt; ins->b = 0; continue; }
                                if (prod == -1) { ins->op = IR_OP_NEG; ins->a = xt; ins->b = 0; continue; }
                                f->code.items[(size_t)cdef].imm = prod;
                                ival[c2t] = prod;
                                ins->op = IR_OP_MUL; ins->a = xt; ins->b = c2t;
                                continue;
                            }
                        }
                    }
                }
            }
        }
    }
    free(def_idx); free(is_const); free(ival); free(use_count);
}

static void ir_fold_bool_ne_zero(IRFunc *f) {
    if (f->code.count == 0 || f->temp_count <= 0) return;
    int n = f->temp_count;
    int *def_idx = (int*)malloc(sizeof(int) * (size_t)n);
    unsigned char *is_const = (unsigned char*)malloc((size_t)n);
    long long *ival = (long long*)malloc(sizeof(long long) * (size_t)n);
    if (!def_idx || !is_const || !ival) { free(def_idx); free(is_const); free(ival); return; }
    for (int i=0;i<n;i++){ def_idx[i]=-1; is_const[i]=0; ival[i]=0; }
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins = &f->code.items[i];
        int dst = -1;
        switch (ins->op) {
            case IR_OP_IMM: case IR_OP_STR: case IR_OP_FIMM: case IR_OP_PARAM: case IR_OP_LOAD_LOCAL: case IR_OP_ADDR_LOCAL:
            case IR_OP_LOAD_PTR: case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
            case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
            case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_LE: case IR_OP_GT: case IR_OP_GE:
            case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
            case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FLE: case IR_OP_FGT: case IR_OP_FGE:
            case IR_OP_CALL:
                dst = ins->dst; break;
            default: dst = -1; break;
        }
        if (dst >= 0 && dst < n) {
            def_idx[dst] = (int)i;
            if (ins->op == IR_OP_IMM) { is_const[dst] = 1; ival[dst] = ins->imm; }
            else { is_const[dst] = 0; ival[dst] = 0; }
        }
    }
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins = &f->code.items[i];
        if (ins->op != IR_OP_NE && ins->op != IR_OP_EQ) continue;
        int other = -1; long long cv = 0; bool hasc = false;
        if (ins->b >= 0 && ins->b < n && is_const[ins->b]) { other = ins->a; cv = ival[ins->b]; hasc = true; }
        else if (ins->a >= 0 && ins->a < n && is_const[ins->a]) { other = ins->b; cv = ival[ins->a]; hasc = true; }
        if (!hasc || (cv != 0 && cv != 1) || other < 0 || other >= n) continue;
        int di = def_idx[other];
        if (di < 0) continue;
        IROp dop = f->code.items[(size_t)di].op;
        bool bool_producer = (dop==IR_OP_EQ||dop==IR_OP_NE||dop==IR_OP_LT||dop==IR_OP_LE||dop==IR_OP_GT||dop==IR_OP_GE||
                              dop==IR_OP_FEQ||dop==IR_OP_FNE||dop==IR_OP_FLT||dop==IR_OP_FLE||dop==IR_OP_FGT||dop==IR_OP_FGE||
                              dop==IR_OP_NOT);
        if (!bool_producer) continue;
        bool want_true = ((ins->op == IR_OP_NE && cv == 0) || (ins->op == IR_OP_EQ && cv == 1));
        if (want_true) {
            /* bool != 0 / bool == 1 => bool */
            ins->op = IR_OP_MOV; ins->a = other; ins->b = 0;
        } else {
            /* bool == 0 / bool != 1 => !bool */
            ins->op = IR_OP_NOT; ins->a = other; ins->b = 0;
        }
    }
    free(def_idx); free(is_const); free(ival);
}

static void ir_fold_not_branch(IRFunc *f) {
    if (f->code.count < 2 || f->temp_count <= 0) return;
    int n=f->temp_count;
    int *def_idx=(int*)malloc(sizeof(int)*(size_t)n);
    if(!def_idx) return;
    for(int i=0;i<n;i++) def_idx[i]=-1;
    for(size_t i=0;i<f->code.count;i++){ IRInst *ins=&f->code.items[i]; int dst=-1; switch(ins->op){
        case IR_OP_IMM: case IR_OP_STR: case IR_OP_FIMM: case IR_OP_PARAM: case IR_OP_LOAD_LOCAL: case IR_OP_ADDR_LOCAL:
        case IR_OP_LOAD_PTR: case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
        case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
        case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
        case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_LE: case IR_OP_GT: case IR_OP_GE:
        case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
        case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FLE: case IR_OP_FGT: case IR_OP_FGE:
        case IR_OP_CALL: dst=ins->dst; break; default: dst=-1; break; } if(dst>=0&&dst<n) def_idx[dst]=(int)i; }
    for(size_t i=0;i<f->code.count;i++){
        IRInst *ins=&f->code.items[i];
        if(ins->op!=IR_OP_BRZ && ins->op!=IR_OP_BRNZ) continue;
        if(ins->a<0||ins->a>=n) continue;
        int di=def_idx[ins->a]; if(di<0) continue;
        IRInst *def=&f->code.items[(size_t)di];
        if(def->op!=IR_OP_NOT) continue;
        ins->op = (ins->op==IR_OP_BRZ)?IR_OP_BRNZ:IR_OP_BRZ;
        ins->a = def->a;
    }
    free(def_idx);
}

static void ir_fold_not_cmp(IRFunc *f) {
    if (f->code.count == 0 || f->temp_count <= 0) return;
    int n = f->temp_count;
    int *def_idx = (int*)malloc(sizeof(int) * (size_t)n);
    if (!def_idx) return;
    for (int i=0;i<n;i++) def_idx[i] = -1;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins = &f->code.items[i];
        int dst = -1;
        switch (ins->op) {
            case IR_OP_IMM: case IR_OP_STR: case IR_OP_FIMM: case IR_OP_PARAM: case IR_OP_LOAD_LOCAL: case IR_OP_ADDR_LOCAL:
            case IR_OP_LOAD_PTR: case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
            case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
            case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_LE: case IR_OP_GT: case IR_OP_GE:
            case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
            case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FLE: case IR_OP_FGT: case IR_OP_FGE:
            case IR_OP_CALL:
                dst = ins->dst; break;
            default: dst = -1; break;
        }
        if (dst >= 0 && dst < n) def_idx[dst] = (int)i;
    }
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins = &f->code.items[i];
        if (ins->op != IR_OP_NOT) continue;
        if (ins->a < 0 || ins->a >= n) continue;
        int di = def_idx[ins->a];
        if (di < 0) continue;
        IRInst *def = &f->code.items[(size_t)di];
        /* only invert integer comparisons (float comparisons have NaN semantics) */
        IROp inv;
        bool has_inv = true;
        switch (def->op) {
            case IR_OP_EQ: inv = IR_OP_NE; break;
            case IR_OP_NE: inv = IR_OP_EQ; break;
            case IR_OP_LT: inv = IR_OP_GE; break;
            case IR_OP_LE: inv = IR_OP_GT; break;
            case IR_OP_GT: inv = IR_OP_LE; break;
            case IR_OP_GE: inv = IR_OP_LT; break;
            default: has_inv = false; inv = def->op; break;
        }
        if (!has_inv) continue;
        /* replace NOT(cmp) with inverted cmp directly */
        ins->op = inv;
        ins->a = def->a;
        ins->b = def->b;
    }
    free(def_idx);
}

static void ir_fold_double_neg(IRFunc *f) {
    if (f->code.count == 0 || f->temp_count <= 0) return;
    int n = f->temp_count;
    int *neg_src = (int*)malloc(sizeof(int) * (size_t)n);
    if (!neg_src) return;
    for (int i=0;i<n;i++) neg_src[i] = -1;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins = &f->code.items[i];
        if (ins->op == IR_OP_LABEL || ins->op == IR_OP_JMP || ins->op == IR_OP_RET) {
            for (int k=0;k<n;k++) neg_src[k] = -1;
            continue;
        }
        if (ins->op == IR_OP_NEG) {
            if (ins->a >= 0 && ins->a < n && neg_src[ins->a] >= 0) {
                ins->op = IR_OP_MOV;
                ins->a = neg_src[ins->a];
                ins->b = 0;
                if (ins->dst >= 0 && ins->dst < n) neg_src[ins->dst] = -1;
                continue;
            }
            if (ins->dst >= 0 && ins->dst < n) neg_src[ins->dst] = ins->a;
            continue;
        }
        /* any other def kills neg_src for dst */
        int dst = -1;
        switch (ins->op) {
            case IR_OP_IMM: case IR_OP_STR: case IR_OP_FIMM: case IR_OP_PARAM: case IR_OP_LOAD_LOCAL: case IR_OP_ADDR_LOCAL:
            case IR_OP_LOAD_PTR: case IR_OP_MOV: case IR_OP_I2F: case IR_OP_F2I:
            case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
            case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_LE: case IR_OP_GT: case IR_OP_GE:
            case IR_OP_NOT:
            case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
            case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FLE: case IR_OP_FGT: case IR_OP_FGE:
            case IR_OP_CALL:
                dst = ins->dst; break;
            default: dst = -1; break;
        }
        if (dst >= 0 && dst < n) neg_src[dst] = -1;
        if (ins->op == IR_OP_BRZ || ins->op == IR_OP_BRNZ) { /* fallthrough keeps state */ }
    }
    free(neg_src);
}

static void ir_dce_redundant_store_local(IRFunc *f) {
    if (f->code.count == 0 || f->local_count <= 0) return;
    for (size_t i=0;i<f->code.count;i++) if (f->code.items[i].op == IR_OP_ADDR_LOCAL) return;
    int *last_temp = (int*)malloc(sizeof(int) * (size_t)f->local_count);
    unsigned char *drop = (unsigned char*)calloc((size_t)f->code.count, 1);
    if (!last_temp || !drop) { free(last_temp); free(drop); return; }
    for (int i=0;i<f->local_count;i++) last_temp[i] = -1;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins = &f->code.items[i];
        if (ins->op == IR_OP_LABEL || ins->op == IR_OP_JMP || ins->op == IR_OP_RET) {
            for (int k=0;k<f->local_count;k++) last_temp[k] = -1;
            continue;
        }
        /* BRZ/BRNZ fall through; taken edge is handled when we reach its LABEL */
        if (ins->op == IR_OP_STORE_LOCAL) {
            int slot = ins->a;
            int v = ins->b;
            if (slot >= 0 && slot < f->local_count) {
                if (v >= 0 && last_temp[slot] == v) { drop[i] = 1; continue; }
                last_temp[slot] = v;
            } else {
                for (int k=0;k<f->local_count;k++) last_temp[k] = -1;
            }
            continue;
        }
        /* other ops do not mutate locals when no ADDR_LOCAL exists */
    }
    size_t removed=0; for(size_t i=0;i<f->code.count;i++) if(drop[i]) removed++;
    if (removed>0) {
        size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
        f->code.count=w;
    }
    free(last_temp); free(drop);
}

static void ir_dce_dead_store_local_block(IRFunc *f) {
    if (f->code.count == 0 || f->local_count <= 0) return;
    /* conservative: skip if any ADDR_LOCAL exists */
    for (size_t i=0;i<f->code.count;i++) if (f->code.items[i].op == IR_OP_ADDR_LOCAL) return;
    unsigned char *drop = (unsigned char*)calloc((size_t)f->code.count, 1);
    if (!drop) return;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->op != IR_OP_STORE_LOCAL) continue;
        int slot = ins->a;
        if (slot < 0 || slot >= f->local_count) continue;
        bool used=false;
        for (size_t j=i+1;j<f->code.count;j++) {
            IRInst *n2=&f->code.items[j];
            if (n2->op == IR_OP_LABEL) break; /* end of basic block */
            if ((n2->op == IR_OP_LOAD_LOCAL || n2->op == IR_OP_ADDR_LOCAL) && n2->a == slot) { used=true; break; }
            if (n2->op == IR_OP_STORE_LOCAL && n2->a == slot) { used=false; break; } /* overwritten */
            if (n2->op == IR_OP_CALL || n2->op == IR_OP_STORE_PTR || n2->op == IR_OP_LOAD_PTR) { /* conservative */ used=true; break; }
            if (n2->op == IR_OP_JMP || n2->op == IR_OP_BRZ || n2->op == IR_OP_BRNZ || n2->op == IR_OP_RET) break;
        }
        if (!used) {
            /* only safe if we actually proved overwrite or block end without use; we marked used on uncertainty */
            /* but if we broke on label/term without finding use/overwrite, used is false => dead store */
            /* verify there was an overwrite or no read possible in block */
            bool overwritten=false; bool uncertain=false;
            for (size_t j=i+1;j<f->code.count;j++) {
                IRInst *n2=&f->code.items[j];
                if (n2->op == IR_OP_LABEL || n2->op == IR_OP_JMP || n2->op == IR_OP_BRZ || n2->op == IR_OP_BRNZ || n2->op == IR_OP_RET) break;
                if ((n2->op == IR_OP_LOAD_LOCAL) && n2->a == slot) { uncertain=true; break; }
                if (n2->op == IR_OP_STORE_LOCAL && n2->a == slot) { overwritten=true; break; }
                if (n2->op == IR_OP_CALL || n2->op == IR_OP_STORE_PTR || n2->op == IR_OP_LOAD_PTR) { uncertain=true; break; }
            }
            if (overwritten && !uncertain) drop[i]=1;
        }
    }
    size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
    f->code.count=w;
    free(drop);
}

static void ir_dce_dead_pure(IRFunc *f) {
    if (f->temp_count <= 0 || f->code.count == 0) return;
    int n = f->temp_count;
    for (;;) {
        int *use = (int*)calloc((size_t)n, sizeof(int));
        unsigned char *drop = (unsigned char*)calloc((size_t)(f->code.count > 0 ? f->code.count : 1), 1);
        if (!use || !drop) { free(use); free(drop); return; }
        for (size_t i=0;i<f->code.count;i++) {
            IRInst *ins=&f->code.items[i];
            #define U(T) do{ if((T)>=0 && (T)<n) use[T]++; }while(0)
            switch(ins->op){
                case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
                case IR_OP_F64_TO_F32: case IR_OP_F32_TO_F64: case IR_OP_F64_TO_F32BITS: case IR_OP_F32BITS_TO_F64:
                case IR_OP_LOAD_PTR:
                    U(ins->a); break;
                case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
                case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
                case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
                case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
                case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FGT: case IR_OP_FLE: case IR_OP_FGE:
                case IR_OP_STORE_PTR:
                    U(ins->a); U(ins->b); break;
                case IR_OP_BRZ: case IR_OP_BRNZ: U(ins->a); break;
                case IR_OP_CALL:
                    for(size_t k=0;k<ins->arg_count;k++) U(ins->args[k]);
                    break;
                case IR_OP_RET: U(ins->a); break;
                case IR_OP_STORE_LOCAL: U(ins->b); break;
                default: break;
            }
            #undef U
        }
        size_t removed=0;
        for (size_t i=0;i<f->code.count;i++) {
            IRInst *ins=&f->code.items[i];
            if (ins->dst < 0 || ins->dst >= n) continue;
            if (use[ins->dst] != 0) continue;
            switch(ins->op){
                case IR_OP_MOV: case IR_OP_IMM: case IR_OP_FIMM: case IR_OP_STR:
                case IR_OP_ADDR_LOCAL: case IR_OP_PARAM:
                case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
                case IR_OP_F64_TO_F32: case IR_OP_F32_TO_F64: case IR_OP_F64_TO_F32BITS: case IR_OP_F32BITS_TO_F64:
                case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
                case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
                case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
                case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
                case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FGT: case IR_OP_FLE: case IR_OP_FGE:
                    drop[i]=1; removed++; break;
                default: break;
            }
        }
        if (removed==0) { free(use); free(drop); break; }
        size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
        f->code.count = w;
        free(use); free(drop);
    }
}

static void ir_local_cse(IRFunc *f) {
    if (f->code.count == 0) return;
    typedef struct { int op; int a; int b; long long imm; int dst; int valid; } CSEEntry;
    size_t cap = 32, n = 0;
    CSEEntry *tab = (CSEEntry*)malloc(sizeof(CSEEntry)*cap);
    if (!tab) return;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins = &f->code.items[i];
        if (ins->op == IR_OP_LABEL || ins->op == IR_OP_JMP || ins->op == IR_OP_BRZ || ins->op == IR_OP_BRNZ ||
            ins->op == IR_OP_RET || ins->op == IR_OP_CALL || ins->op == IR_OP_STORE_LOCAL || ins->op == IR_OP_STORE_PTR) {
            n = 0; continue;
        }
        bool pure_bin = false, pure_un = false, pure_imm = false;
        switch (ins->op) {
            case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL:
            case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
                pure_bin = true; break;
            case IR_OP_NEG: case IR_OP_NOT:
                pure_un = true; break;
            case IR_OP_IMM:
                pure_imm = true; break;
            default: break;
        }
        if (pure_bin || pure_un || pure_imm) {
            int a = pure_imm ? 0 : ins->a;
            int b = pure_bin ? ins->b : 0;
            long long immv = pure_imm ? ins->imm : 0;
            int key_a = a, key_b = b;
            if (pure_bin) {
                switch (ins->op) {
                    case IR_OP_ADD: case IR_OP_MUL:
                    case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR:
                    case IR_OP_EQ: case IR_OP_NE:
                        if (key_a > key_b) { int tmp = key_a; key_a = key_b; key_b = tmp; }
                        break;
                    default: break;
                }
            }
            int found_dst = -1;
            for (size_t k=0;k<n;k++) {
                CSEEntry *e=&tab[k]; if (!e->valid) continue;
                if (e->op == (int)ins->op && e->a == key_a && e->b == key_b && e->imm == immv) { found_dst = e->dst; break; }
            }
            if (found_dst >= 0 && ins->dst >= 0 && found_dst != ins->dst) {
                int old_dst = ins->dst;
                ins->op = IR_OP_MOV; ins->a = found_dst; ins->b = 0; ins->imm = 0;
                ins->label = NULL; ins->call_name = NULL; ins->args = NULL; ins->arg_count = 0;
                for (size_t k=0;k<n;k++) { CSEEntry *e=&tab[k]; if (!e->valid) continue; if (e->a==old_dst || e->b==old_dst || e->dst==old_dst) e->valid = 0; }
                continue;
            } else {
                if (ins->dst >= 0) {
                    for (size_t k=0;k<n;k++) { CSEEntry *e=&tab[k]; if (!e->valid) continue; if (e->a==ins->dst || e->b==ins->dst || e->dst==ins->dst) e->valid = 0; }
                }
                if (n == cap) { size_t nc = cap*2; CSEEntry *nt = (CSEEntry*)realloc(tab, sizeof(CSEEntry)*nc); if (!nt) { free(tab); return; } tab=nt; cap=nc; }
                tab[n].op = (int)ins->op; tab[n].a = key_a; tab[n].b = key_b; tab[n].imm = immv; tab[n].dst = ins->dst; tab[n].valid = 1; n++;
                continue;
            }
        }
        if (ins->dst >= 0) {
            for (size_t k=0;k<n;k++) { CSEEntry *e=&tab[k]; if (!e->valid) continue; if (e->a==ins->dst || e->b==ins->dst || e->dst==ins->dst) e->valid = 0; }
        }
    }
    free(tab);
}

static void ir_const_fold_simple(IRFunc *f) {
    if (f->temp_count <= 0) return;
    long long *ival=(long long*)malloc(sizeof(long long)*(size_t)f->temp_count);
    unsigned char *is_i=(unsigned char*)calloc((size_t)f->temp_count,1);
    long long *fval=(long long*)malloc(sizeof(long long)*(size_t)f->temp_count);
    unsigned char *is_f=(unsigned char*)calloc((size_t)f->temp_count,1);
    if(!ival||!is_i||!fval||!is_f){ free(ival); free(is_i); free(fval); free(is_f); return; }
    /* collect const defs */
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->op==IR_OP_IMM && ins->dst>=0 && ins->dst<f->temp_count) { is_i[ins->dst]=1; ival[ins->dst]=ins->imm; }
        if (ins->op==IR_OP_FIMM && ins->dst>=0 && ins->dst<f->temp_count) { is_f[ins->dst]=1; fval[ins->dst]=ins->imm; }
    }
    unsigned char *is_bool_temp=(unsigned char*)calloc((size_t)f->temp_count,1);
    if (is_bool_temp && f->decl) {
        for (size_t i=0;i<f->code.count;i++) {
            IRInst *ins=&f->code.items[i];
            if (ins->op==IR_OP_PARAM && ins->dst>=0 && ins->dst<f->temp_count) {
                int pidx = (int)ins->imm;
                if (pidx >= 0 && (size_t)pidx < f->decl->params.count) {
                    TypeRef tr = f->decl->params.items[pidx].type;
                    if (!tr.is_ptr && tr.name_len==4 && memcmp(tr.name,"bool",4)==0) is_bool_temp[ins->dst]=1;
                }
            }
            /* compare results are bool 0/1 */
            if (ins->dst>=0 && ins->dst<f->temp_count) {
                switch(ins->op){
                    case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
                    case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FGT: case IR_OP_FLE: case IR_OP_FGE:
                    case IR_OP_NOT:
                        is_bool_temp[ins->dst]=1; break;
                    default: break;
                }
            }
        }
    }
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        int dst=ins->dst; if(dst<0||dst>=f->temp_count) continue;
        /* self-fold (integer) */
        if (ins->a >= 0 && ins->a == ins->b) {
            long long cr = -1; bool is_mov = false;
            switch (ins->op) {
                case IR_OP_EQ: case IR_OP_LE: case IR_OP_GE: cr = 1; break;
                case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: cr = 0; break;
                case IR_OP_SUB: case IR_OP_XOR: cr = 0; break;
                case IR_OP_AND: case IR_OP_OR: is_mov = true; break;
                default: break;
            }
            if (cr >= 0) { ins->op=IR_OP_IMM; ins->imm=cr; ins->a=0; ins->b=0; is_i[dst]=1; ival[dst]=cr; continue; }
            if (is_mov) { ins->op=IR_OP_MOV; ins->b=0; /* keep a */ continue; }
        }
        /* unary int fold */
        if (ins->a>=0&&ins->a<f->temp_count&&is_i[ins->a]) {
            if (ins->op==IR_OP_NOT) { ins->op=IR_OP_IMM; ins->imm=(ival[ins->a]==0)?1:0; ins->a=0; ins->b=0; is_i[dst]=1; ival[dst]=ins->imm; continue; }
            if (ins->op==IR_OP_NEG) { ins->op=IR_OP_IMM; ins->imm=-ival[ins->a]; ins->a=0; ins->b=0; is_i[dst]=1; ival[dst]=ins->imm; continue; }
        }
        /* bool identity/negation fold: eq/ne with const on bool temp */
        if (is_bool_temp && (ins->op == IR_OP_EQ || ins->op == IR_OP_NE)) {
            int btmp = -1; long long cval = 0;
            if (ins->a>=0 && ins->a<f->temp_count && is_bool_temp[ins->a] && ins->b>=0 && ins->b<f->temp_count && is_i[ins->b]) { btmp = ins->a; cval = ival[ins->b]; }
            else if (ins->b>=0 && ins->b<f->temp_count && is_bool_temp[ins->b] && ins->a>=0 && ins->a<f->temp_count && is_i[ins->a]) { btmp = ins->b; cval = ival[ins->a]; }
            if (btmp >= 0) {
                if (cval == 0 || cval == 1) {
                    bool want_not = (ins->op == IR_OP_EQ) ? (cval == 0) : (cval == 1);
                    if (want_not) { ins->op = IR_OP_NOT; ins->a = btmp; ins->b = 0; }
                    else { ins->op = IR_OP_MOV; ins->a = btmp; ins->b = 0; }
                    continue;
                } else {
                    /* bool is 0/1, so eq/ne with other const is always false/true */
                    long long cr = (ins->op == IR_OP_EQ) ? 0 : 1;
                    ins->op = IR_OP_IMM; ins->imm = cr; ins->a = 0; ins->b = 0; is_i[dst]=1; ival[dst]=cr; continue;
                }
            }
        }
        /* int fold */
        if (ins->a>=0&&ins->a<f->temp_count&&ins->b>=0&&ins->b<f->temp_count&&is_i[ins->a]&&is_i[ins->b]) {
            long long a=ival[ins->a], b=ival[ins->b], r=0; bool ok=true, cmp=false; long long cr=0;
            switch(ins->op){
                case IR_OP_ADD:r=a+b;break; case IR_OP_SUB:r=a-b;break; case IR_OP_MUL:r=a*b;break;
                case IR_OP_DIV: if(b==0) ok=false; else r=a/b; break;
                case IR_OP_MOD: if(b==0) ok=false; else r=a%b; break;
                case IR_OP_AND:r=a&b;break; case IR_OP_OR:r=a|b;break; case IR_OP_XOR:r=a^b;break;
                case IR_OP_SHL: ok=(b>=0&&b<64); if(ok) r=a<<b; break;
                case IR_OP_SHR: ok=(b>=0&&b<64); if(ok) r=a>>b; break;
                case IR_OP_EQ: cmp=true;cr=(a==b);break; case IR_OP_NE:cmp=true;cr=(a!=b);break;
                case IR_OP_LT: cmp=true;cr=(a<b);break; case IR_OP_GT:cmp=true;cr=(a>b);break;
                case IR_OP_LE: cmp=true;cr=(a<=b);break; case IR_OP_GE:cmp=true;cr=(a>=b);break;
                default: ok=false; break;
            }
            if(ok){ ins->op=IR_OP_IMM; ins->imm=cmp?cr:r; ins->a=0; ins->b=0; is_i[dst]=1; ival[dst]=ins->imm; continue; }
        }
        /* float fold */
        if (ins->a>=0&&ins->a<f->temp_count&&ins->b>=0&&ins->b<f->temp_count&&is_f[ins->a]&&is_f[ins->b]) {
            double da,db,dr=0.0; memcpy(&da,&fval[ins->a],sizeof(double)); memcpy(&db,&fval[ins->b],sizeof(double));
            bool ok=true, cmp=false; long long cr=0;
            switch(ins->op){
                case IR_OP_FADD:dr=da+db;break; case IR_OP_FSUB:dr=da-db;break; case IR_OP_FMUL:dr=da*db;break; case IR_OP_FDIV:dr=da/db;break;
                case IR_OP_FEQ:cmp=true;cr=(da==db);break; case IR_OP_FNE:cmp=true;cr=(da!=db);break;
                case IR_OP_FLT:cmp=true;cr=(da<db);break; case IR_OP_FGT:cmp=true;cr=(da>db);break;
                case IR_OP_FLE:cmp=true;cr=(da<=db);break; case IR_OP_FGE:cmp=true;cr=(da>=db);break;
                default: ok=false; break;
            }
            if(ok && cmp){ ins->op=IR_OP_IMM; ins->imm=cr; ins->a=0; ins->b=0; is_i[dst]=1; ival[dst]=cr; continue; }
            if(ok){ long long bits=0; memcpy(&bits,&dr,sizeof(double)); ins->op=IR_OP_FIMM; ins->imm=bits; ins->a=0; ins->b=0; is_f[dst]=1; fval[dst]=bits; continue; }
        }
        /* unary int */
        if (ins->a>=0&&ins->a<f->temp_count&&is_i[ins->a]) {
            if(ins->op==IR_OP_NEG){ ins->op=IR_OP_IMM; ins->imm=-ival[ins->a]; ins->a=0; is_i[dst]=1; ival[dst]=ins->imm; continue; }
            if(ins->op==IR_OP_NOT){ ins->op=IR_OP_IMM; ins->imm=~ival[ins->a]; ins->a=0; is_i[dst]=1; ival[dst]=ins->imm; continue; }
        }
    }
    /* fold double-not on bool: not(not(x)) -> mov x */
    if (is_bool_temp) {
        for (size_t i=0;i<f->code.count;i++) {
            IRInst *ins=&f->code.items[i];
            if (ins->op != IR_OP_NOT) continue;
            int src = ins->a;
            if (src < 0 || src >= f->temp_count) continue;
            int def_op = -1; int def_a = -1; int def_count = 0;
            for (size_t j=0;j<f->code.count;j++) { if (f->code.items[j].dst == src) { def_op = (int)f->code.items[j].op; def_a = f->code.items[j].a; def_count++; } }
            if (def_count == 1 && def_op == IR_OP_NOT && def_a >= 0 && def_a < f->temp_count && is_bool_temp[def_a]) {
                ins->op = IR_OP_MOV; ins->a = def_a; ins->b = 0;
            }
        }
    }
    /* fold neg(x) * neg(y) -> x * y, neg(x) / neg(y) -> x / y */
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->op != IR_OP_MUL && ins->op != IR_OP_DIV) continue;
        int a=ins->a, b=ins->b;
        if (a<0||a>=f->temp_count||b<0||b>=f->temp_count) continue;
        int def_op_a=-1, def_a_a=-1, def_cnt_a=0;
        int def_op_b=-1, def_a_b=-1, def_cnt_b=0;
        for (size_t j=0;j<f->code.count;j++) {
            IRInst *d=&f->code.items[j];
            if (d->dst==a){def_op_a=(int)d->op; def_a_a=d->a; def_cnt_a++;}
            if (d->dst==b){def_op_b=(int)d->op; def_a_b=d->a; def_cnt_b++;}
        }
        if (def_cnt_a==1 && def_cnt_b==1 && def_op_a==IR_OP_NEG && def_op_b==IR_OP_NEG && def_a_a>=0 && def_a_b>=0) {
            ins->a = def_a_a; ins->b = def_a_b;
        }
    }
    /* fold neg(x) ==/!= neg(y) -> x ==/!= y */
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->op != IR_OP_EQ && ins->op != IR_OP_NE) continue;
        int a=ins->a, b=ins->b;
        if (a<0||a>=f->temp_count||b<0||b>=f->temp_count) continue;
        int def_op_a=-1, def_a_a=-1, def_cnt_a=0;
        int def_op_b=-1, def_a_b=-1, def_cnt_b=0;
        for (size_t j=0;j<f->code.count;j++) {
            IRInst *d=&f->code.items[j];
            if (d->dst==a){def_op_a=(int)d->op; def_a_a=d->a; def_cnt_a++;}
            if (d->dst==b){def_op_b=(int)d->op; def_a_b=d->a; def_cnt_b++;}
        }
        if (def_cnt_a==1 && def_cnt_b==1 && def_op_a==IR_OP_NEG && def_op_b==IR_OP_NEG && def_a_a>=0 && def_a_b>=0) {
            ins->a = def_a_a; ins->b = def_a_b;
        }
    }
    free(is_bool_temp);
    free(ival); free(is_i); free(fval); free(is_f);
}

static void ir_fold_cmp_zero_branches(IRFunc *f) {
    if (f->code.count < 2 || f->temp_count <= 0) return;
    /* build use counts and const-zero set */
    int *use = (int*)calloc((size_t)f->temp_count, sizeof(int));
    unsigned char *is_zero = (unsigned char*)calloc((size_t)f->temp_count, 1);
    if (!use || !is_zero) { free(use); free(is_zero); return; }
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->op == IR_OP_IMM && ins->dst >= 0 && ins->dst < f->temp_count && ins->imm == 0) is_zero[ins->dst]=1;
        #define U(T) do{ if((T)>=0 && (T)<f->temp_count) use[T]++; }while(0)
        switch(ins->op){
            case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
            case IR_OP_F64_TO_F32: case IR_OP_F32_TO_F64: case IR_OP_F64_TO_F32BITS: case IR_OP_F32BITS_TO_F64:
            case IR_OP_LOAD_PTR:
                U(ins->a); break;
            case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
            case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
            case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
            case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FGT: case IR_OP_FLE: case IR_OP_FGE:
            case IR_OP_STORE_PTR:
                U(ins->a); U(ins->b); break;
            case IR_OP_BRZ: case IR_OP_BRNZ: U(ins->a); break;
            case IR_OP_CALL:
                for(size_t k=0;k<ins->arg_count;k++) U(ins->args[k]);
                break;
            case IR_OP_RET: U(ins->a); break;
            case IR_OP_STORE_LOCAL: U(ins->b); break;
            default: break;
        }
        #undef U
    }
    for (size_t i=0;i+1<f->code.count;i++) {
        IRInst *cmp=&f->code.items[i];
        IRInst *br=&f->code.items[i+1];
        if (!(br->op == IR_OP_BRZ || br->op == IR_OP_BRNZ)) continue;
        if (cmp->dst < 0 || cmp->dst >= f->temp_count) continue;
        if (br->a != cmp->dst) continue;
        if (use[cmp->dst] != 1) continue;
        int other = -1;
        if (cmp->op == IR_OP_EQ || cmp->op == IR_OP_NE) {
            if (cmp->b >= 0 && cmp->b < f->temp_count && is_zero[cmp->b]) other = cmp->a;
            else if (cmp->a >= 0 && cmp->a < f->temp_count && is_zero[cmp->a]) other = cmp->b;
        } else continue;
        if (other < 0) continue;
        /* eq(x,0) means (x==0). brz(eq) => jump when x!=0 => brnz x. brnz(eq)=> brz x.
           ne(x,0) means (x!=0). brz(ne) => jump when x==0 => brz x. brnz(ne)=> brnz x. */
        bool is_eq = (cmp->op == IR_OP_EQ);
        bool brz = (br->op == IR_OP_BRZ);
        IROp newop = IR_OP_BRZ;
        if (is_eq) newop = brz ? IR_OP_BRNZ : IR_OP_BRZ;
        else       newop = brz ? IR_OP_BRZ  : IR_OP_BRNZ;
        br->op = newop;
        br->a = other;
        /* leave cmp/imm dead for DCE */
    }
    free(use); free(is_zero);
}

static void ir_fold_const_branches(IRFunc *f) {
    if (f->temp_count <= 0 || f->code.count == 0) return;
    long long *ival = (long long*)malloc(sizeof(long long) * (size_t)f->temp_count);
    unsigned char *is_const = (unsigned char*)calloc((size_t)f->temp_count, 1);
    unsigned char *drop = (unsigned char*)calloc((size_t)(f->code.count > 0 ? f->code.count : 1), 1);
    if (!ival || !is_const || !drop) { free(ival); free(is_const); free(drop); return; }
    /* collect IMM const defs (assume single-def temps) */
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if (ins->op == IR_OP_IMM && ins->dst >= 0 && ins->dst < f->temp_count) { is_const[ins->dst]=1; ival[ins->dst]=ins->imm; }
    }
    bool changed = false;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        if ((ins->op == IR_OP_BRZ || ins->op == IR_OP_BRNZ) && ins->a >= 0 && ins->a < f->temp_count && is_const[ins->a]) {
            long long v = ival[ins->a];
            bool take = (ins->op == IR_OP_BRZ) ? (v == 0) : (v != 0);
            if (take) { ins->op = IR_OP_JMP; ins->a = -1; ins->b = -1; }
            else { drop[i] = 1; }
            changed = true;
        }
    }
    if (changed) {
        size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
        f->code.count = w;
    }
    free(ival); free(is_const); free(drop);
}


static void ir_constfold_algebraic_func(IRFunc *f) {
    if (f->temp_count <= 0 || f->code.count == 0) return;
    int n = f->temp_count;
    /* constant folding for pure integer/float ops with known IMM/FIMM operands (straight-line) */
    {
        long long *ival = (long long*)malloc(sizeof(long long) * (size_t)n);
        unsigned char *is_const = (unsigned char*)calloc((size_t)n, 1);
        long long *fval = (long long*)malloc(sizeof(long long) * (size_t)n);
        unsigned char *is_fconst = (unsigned char*)calloc((size_t)n, 1);
        if (ival && is_const && fval && is_fconst) {
            for (size_t i=0;i<f->code.count;i++) {
                IRInst *ins = &f->code.items[i];
                /* clear dst const by default when defined */
                int dst = ins->dst;
                bool defines = false;
                switch(ins->op){
                    case IR_OP_IMM: case IR_OP_STR: case IR_OP_FIMM: case IR_OP_PARAM: case IR_OP_LOAD_LOCAL: case IR_OP_ADDR_LOCAL:
                    case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
                    case IR_OP_F64_TO_F32: case IR_OP_F32_TO_F64: case IR_OP_F64_TO_F32BITS: case IR_OP_F32BITS_TO_F64:
                    case IR_OP_LOAD_PTR:
                    case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
                    case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
                    case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
                    case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
                    case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FGT: case IR_OP_FLE: case IR_OP_FGE:
                        defines = (dst >= 0 && dst < n); break;
                    case IR_OP_CALL:
                        if (dst >= 0 && dst < n) { is_const[dst]=0; }
                        if (ins->call_ret_agg2 > 1 && ins->b >= 0 && ins->b < n) { is_const[ins->b]=0; }
                        defines = false;
                        break;
                    default: break;
                }
                if (defines) { is_const[dst] = 0; is_fconst[dst] = 0; }

                if (ins->op == IR_OP_IMM) {
                    if (dst>=0 && dst<n) { is_const[dst]=1; ival[dst]=ins->imm; }
                    continue;
                }
                if (ins->op == IR_OP_FIMM) {
                    if (dst>=0 && dst<n) { is_fconst[dst]=1; fval[dst]=ins->imm; }
                    continue;
                }
                if (ins->op == IR_OP_MOV && ins->a>=0 && ins->a<n && is_const[ins->a]) {
                    if (dst>=0 && dst<n) { is_const[dst]=1; ival[dst]=ival[ins->a]; ins->op=IR_OP_IMM; ins->imm=ival[ins->a]; ins->a=0; }
                    continue;
                }
                if (ins->op == IR_OP_MOV && ins->a>=0 && ins->a<n && is_fconst[ins->a]) {
                    if (dst>=0 && dst<n) { is_fconst[dst]=1; fval[dst]=fval[ins->a]; ins->op=IR_OP_FIMM; ins->imm=fval[ins->a]; ins->a=0; }
                    continue;
                }
                if (ins->op == IR_OP_NEG && ins->a>=0 && ins->a<n && is_const[ins->a]) {
                    if (dst>=0 && dst<n) { is_const[dst]=1; ival[dst]=-ival[ins->a]; ins->op=IR_OP_IMM; ins->imm=ival[dst]; ins->a=0; }
                    continue;
                }
                if (ins->op == IR_OP_NOT && ins->a>=0 && ins->a<n && is_const[ins->a]) {
                    if (dst>=0 && dst<n) { is_const[dst]=1; ival[dst]=~ival[ins->a]; ins->op=IR_OP_IMM; ins->imm=ival[dst]; ins->a=0; }
                    continue;
                }
                /* same-temp identities (integer) */
                if (dst>=0 && dst<n && ins->a>=0 && ins->a==ins->b) {
                    switch(ins->op){
                        case IR_OP_SUB: case IR_OP_XOR:
                            ins->op=IR_OP_IMM; ins->imm=0; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=0; continue;
                        case IR_OP_AND: case IR_OP_OR:
                            ins->op=IR_OP_MOV; ins->b=0; continue;
                        case IR_OP_EQ: case IR_OP_LE: case IR_OP_GE:
                            ins->op=IR_OP_IMM; ins->imm=1; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=1; continue;
                        case IR_OP_NE: case IR_OP_LT: case IR_OP_GT:
                            ins->op=IR_OP_IMM; ins->imm=0; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=0; continue;
                        default: break;
                    }
                }
                /* algebraic simplifications with known-const operands */
                if (dst>=0 && dst<n) {
                    bool a_const = (ins->a>=0 && ins->a<n && is_const[ins->a]);
                    bool b_const = (ins->b>=0 && ins->b<n && is_const[ins->b]);
                    long long av = a_const ? ival[ins->a] : 0;
                    long long bv = b_const ? ival[ins->b] : 0;
                    if (ins->op == IR_OP_ADD && b_const && bv == 0) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_ADD && a_const && av == 0) { ins->op=IR_OP_MOV; ins->a=ins->b; ins->b=0; continue; }
                    if (ins->op == IR_OP_SUB && b_const && bv == 0) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_SUB && a_const && av == 0) { ins->op=IR_OP_NEG; ins->a=ins->b; ins->b=0; continue; }
                    if (ins->op == IR_OP_MUL && ((a_const && av == 0) || (b_const && bv == 0))) { ins->op=IR_OP_IMM; ins->imm=0; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=0; continue; }
                    if (ins->op == IR_OP_MUL && b_const && bv == 1) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_MUL && a_const && av == 1) { ins->op=IR_OP_MOV; ins->a=ins->b; ins->b=0; continue; }
                    if (ins->op == IR_OP_MUL && b_const && bv == -1) { ins->op=IR_OP_NEG; ins->a=ins->a; ins->b=0; continue; }
                    if (ins->op == IR_OP_MUL && a_const && av == -1) { ins->op=IR_OP_NEG; ins->a=ins->b; ins->b=0; continue; }
                    if (ins->op == IR_OP_AND && ((a_const && av == 0) || (b_const && bv == 0))) { ins->op=IR_OP_IMM; ins->imm=0; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=0; continue; }
                    if (ins->op == IR_OP_OR && b_const && bv == 0) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_OR && a_const && av == 0) { ins->op=IR_OP_MOV; ins->a=ins->b; ins->b=0; continue; }
                    if (ins->op == IR_OP_XOR && b_const && bv == 0) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_XOR && a_const && av == 0) { ins->op=IR_OP_MOV; ins->a=ins->b; ins->b=0; continue; }
                    if ((ins->op == IR_OP_SHL || ins->op == IR_OP_SHR) && b_const && bv == 0) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_DIV && b_const && bv == 1) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_MOD && b_const && (bv == 1 || bv == -1)) { ins->op=IR_OP_IMM; ins->imm=0; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=0; continue; }
                    if (ins->op == IR_OP_AND && b_const && bv == -1) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_AND && a_const && av == -1) { ins->op=IR_OP_MOV; ins->a=ins->b; ins->b=0; continue; }
                    if (ins->op == IR_OP_OR && b_const && bv == -1) { ins->op=IR_OP_IMM; ins->imm=-1; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=-1; continue; }
                    if (ins->op == IR_OP_OR && a_const && av == -1) { ins->op=IR_OP_IMM; ins->imm=-1; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=-1; continue; }
                }
                /* binary int ops */
                if (ins->a>=0 && ins->a<n && ins->b>=0 && ins->b<n && is_const[ins->a] && is_const[ins->b] && dst>=0 && dst<n) {
                    long long a=ival[ins->a], b=ival[ins->b], r=0; bool ok=true;
                    switch(ins->op){
                        case IR_OP_ADD: r=a+b; break;
                        case IR_OP_SUB: r=a-b; break;
                        case IR_OP_MUL: r=a*b; break;
                        case IR_OP_DIV: if(b==0) ok=false; else r=a/b; break;
                        case IR_OP_MOD: if(b==0) ok=false; else r=a%b; break;
                        case IR_OP_AND: r=a&b; break;
                        case IR_OP_OR:  r=a|b; break;
                        case IR_OP_XOR: r=a^b; break;
                        case IR_OP_SHL: r=(b>=0 && b<64)?(a<<b):0; ok=(b>=0 && b<64); break;
                        case IR_OP_SHR: r=(b>=0 && b<64)?(a>>b):0; ok=(b>=0 && b<64); break;
                        case IR_OP_EQ: r=(a==b); break;
                        case IR_OP_NE: r=(a!=b); break;
                        case IR_OP_LT: r=(a<b); break;
                        case IR_OP_GT: r=(a>b); break;
                        case IR_OP_LE: r=(a<=b); break;
                        case IR_OP_GE: r=(a>=b); break;
                        default: ok=false; break;
                    }
                    if (ok) { ins->op=IR_OP_IMM; ins->imm=r; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=r; }
                }
                /* float const ops */
                if (ins->a>=0 && ins->a<n && ins->b>=0 && ins->b<n && is_fconst[ins->a] && is_fconst[ins->b] && dst>=0 && dst<n) {
                    double da, db, dr=0.0; memcpy(&da, &fval[ins->a], sizeof(double)); memcpy(&db, &fval[ins->b], sizeof(double));
                    bool ok=true; bool cmp=false; long long cr=0;
                    switch(ins->op){
                        case IR_OP_FADD: dr=da+db; break;
                        case IR_OP_FSUB: dr=da-db; break;
                        case IR_OP_FMUL: dr=da*db; break;
                        case IR_OP_FDIV: dr=da/db; break;
                        case IR_OP_FEQ: cmp=true; cr=(da==db); break;
                        case IR_OP_FNE: cmp=true; cr=(da!=db); break;
                        case IR_OP_FLT: cmp=true; cr=(da<db); break;
                        case IR_OP_FGT: cmp=true; cr=(da>db); break;
                        case IR_OP_FLE: cmp=true; cr=(da<=db); break;
                        case IR_OP_FGE: cmp=true; cr=(da>=db); break;
                        default: ok=false; break;
                    }
                    if (ok && cmp) { ins->op=IR_OP_IMM; ins->imm=cr; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=cr; }
                    else if (ok) { long long bits=0; memcpy(&bits, &dr, sizeof(double)); ins->op=IR_OP_FIMM; ins->imm=bits; ins->a=0; ins->b=0; is_fconst[dst]=1; fval[dst]=bits; }
                }
            }
            free(ival); free(is_const); free(fval); free(is_fconst);
        } else { free(ival); free(is_const); free(fval); free(is_fconst); }
    }
    /* propagate single-use MOV temps: replace uses of dst with src */

}
static void ir_peephole_func(IRFunc *f) {
    if (f->temp_count <= 0 || f->code.count == 0) return;
    /* only straight-line */
    for (size_t i=0;i<f->code.count;i++) {
        IROp op=f->code.items[i].op;
        if (op==IR_OP_JMP||op==IR_OP_BRZ||op==IR_OP_BRNZ||op==IR_OP_LABEL) return;
    }
    for (int pass=0; pass<2; pass++) {
    /* forward local loads after stores (straight-line, conservative around memory ops) */
    {
        int *slot_temp = (int*)malloc(sizeof(int) * (size_t)(f->local_count > 0 ? f->local_count : 1));
        if (slot_temp) {
            for (int i=0;i<f->local_count;i++) slot_temp[i] = -1;
            bool has_addr_local = false;
            for (size_t i=0;i<f->code.count;i++) if (f->code.items[i].op == IR_OP_ADDR_LOCAL) { has_addr_local = true; break; }
            for (size_t i=0;i<f->code.count;i++) {
                IRInst *ins = &f->code.items[i];
                if (ins->op == IR_OP_STORE_LOCAL) {
                    if (ins->a >= 0 && ins->a < f->local_count) slot_temp[ins->a] = ins->b;
                } else if (ins->op == IR_OP_LOAD_LOCAL) {
                    if (ins->a >= 0 && ins->a < f->local_count && slot_temp[ins->a] >= 0) {
                        /* replace load with mov from known temp */
                        ins->op = IR_OP_MOV;
                        ins->b = 0;
                        ins->a = slot_temp[ins->a];
                        /* dst stays same */
                    } else if (ins->a >= 0 && ins->a < f->local_count) {
                        slot_temp[ins->a] = ins->dst;
                    }
                } else if (ins->op == IR_OP_CALL || ins->op == IR_OP_STORE_PTR || ins->op == IR_OP_LOAD_PTR) {
                    /* conservative: calls/pointer stores may affect locals (if addressed); pointer loads don't but keep simple */
                    if (ins->op == IR_OP_CALL || ins->op == IR_OP_STORE_PTR || (has_addr_local && ins->op == IR_OP_LOAD_PTR)) {
                        for (int s=0;s<f->local_count;s++) slot_temp[s] = -1;
                    }
                } else if (ins->op == IR_OP_ADDR_LOCAL) {
                    /* address taken - invalidate that slot */
                    if (ins->a >= 0 && ins->a < f->local_count) slot_temp[ins->a] = -1;
                }
            }
            free(slot_temp);
        }
    }
    /* dead store-local elimination for non-addressed locals (straight-line) */
    {
        bool has_addr_local_any = false;
        for (size_t i=0;i<f->code.count;i++) if (f->code.items[i].op == IR_OP_ADDR_LOCAL) { has_addr_local_any = true; break; }
        if (!has_addr_local_any) {
            unsigned char *drop = (unsigned char*)calloc((size_t)(f->code.count > 0 ? f->code.count : 1), 1);
            if (drop) {
                for (size_t i=0;i<f->code.count;i++) {
                    IRInst *ins = &f->code.items[i];
                    if (ins->op != IR_OP_STORE_LOCAL) continue;
                    int slot = ins->a;
                    if (slot < 0 || slot >= f->local_count) continue;
                    bool used = false;
                    for (size_t j=i+1;j<f->code.count;j++) {
                        IRInst *n2 = &f->code.items[j];
                        if (n2->op == IR_OP_LOAD_LOCAL && n2->a == slot) { used = true; break; }
                        if (n2->op == IR_OP_STORE_LOCAL && n2->a == slot) { break; /* overwritten before use */ }
                    }
                    if (!used) drop[i] = 1;
                }
                size_t w = 0;
                for (size_t i=0;i<f->code.count;i++) {
                    if (drop[i]) continue;
                    if (w != i) f->code.items[w] = f->code.items[i];
                    w++;
                }
                f->code.count = w;
                free(drop);
            }
        }
    }
    int n=f->temp_count;
    int *def_count=(int*)calloc((size_t)n,sizeof(int));
    int *use_count=(int*)calloc((size_t)n,sizeof(int));
    int *def_idx=(int*)malloc(sizeof(int)*(size_t)n);
    int *mov_src=(int*)malloc(sizeof(int)*(size_t)n);
    if(!def_count||!use_count||!def_idx||!mov_src){ free(def_count); free(use_count); free(def_idx); free(mov_src); return; }
    for(int t=0;t<n;t++){ def_idx[t]=-1; mov_src[t]=-1; }
    #define DEF(T) do{ if((T)>=0 && (T)<n){ def_count[T]++; def_idx[T]=(int)i; } }while(0)
    #define USE(T) do{ if((T)>=0 && (T)<n){ use_count[T]++; } }while(0)
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        switch(ins->op){
            case IR_OP_IMM: case IR_OP_STR: case IR_OP_FIMM: case IR_OP_PARAM: case IR_OP_LOAD_LOCAL: case IR_OP_ADDR_LOCAL:
                DEF(ins->dst); break;
            case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
            case IR_OP_F64_TO_F32: case IR_OP_F32_TO_F64: case IR_OP_F64_TO_F32BITS: case IR_OP_F32BITS_TO_F64:
            case IR_OP_LOAD_PTR:
                DEF(ins->dst); USE(ins->a); if(ins->op==IR_OP_MOV) mov_src[ins->dst]=ins->a; break;
            case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
            case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
            case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
            case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FGT: case IR_OP_FLE: case IR_OP_FGE:
                DEF(ins->dst); USE(ins->a); USE(ins->b); break;
            case IR_OP_STORE_PTR: USE(ins->a); USE(ins->b); break;
            case IR_OP_BRZ: case IR_OP_BRNZ: USE(ins->a); break;
            case IR_OP_CALL:
                if(ins->dst>=0) DEF(ins->dst);
                if(ins->call_ret_agg2>1 && ins->b>=0) DEF(ins->b);
                for(size_t k=0;k<ins->arg_count;k++) USE(ins->args[k]);
                break;
            case IR_OP_RET: USE(ins->a); break;
            case IR_OP_STORE_LOCAL: USE(ins->b); break;
            default: break;
        }
    }
    #undef DEF
    #undef USE
    /* constant folding for pure integer/float ops with known IMM/FIMM operands (straight-line) */
    {
        long long *ival = (long long*)malloc(sizeof(long long) * (size_t)n);
        unsigned char *is_const = (unsigned char*)calloc((size_t)n, 1);
        long long *fval = (long long*)malloc(sizeof(long long) * (size_t)n);
        unsigned char *is_fconst = (unsigned char*)calloc((size_t)n, 1);
        if (ival && is_const && fval && is_fconst) {
            for (size_t i=0;i<f->code.count;i++) {
                IRInst *ins = &f->code.items[i];
                /* clear dst const by default when defined */
                int dst = ins->dst;
                bool defines = false;
                switch(ins->op){
                    case IR_OP_IMM: case IR_OP_STR: case IR_OP_FIMM: case IR_OP_PARAM: case IR_OP_LOAD_LOCAL: case IR_OP_ADDR_LOCAL:
                    case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
                    case IR_OP_F64_TO_F32: case IR_OP_F32_TO_F64: case IR_OP_F64_TO_F32BITS: case IR_OP_F32BITS_TO_F64:
                    case IR_OP_LOAD_PTR:
                    case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
                    case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
                    case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
                    case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
                    case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FGT: case IR_OP_FLE: case IR_OP_FGE:
                        defines = (dst >= 0 && dst < n); break;
                    case IR_OP_CALL:
                        if (dst >= 0 && dst < n) { is_const[dst]=0; }
                        if (ins->call_ret_agg2 > 1 && ins->b >= 0 && ins->b < n) { is_const[ins->b]=0; }
                        defines = false;
                        break;
                    default: break;
                }
                if (defines) { is_const[dst] = 0; is_fconst[dst] = 0; }

                if (ins->op == IR_OP_IMM) {
                    if (dst>=0 && dst<n) { is_const[dst]=1; ival[dst]=ins->imm; }
                    continue;
                }
                if (ins->op == IR_OP_FIMM) {
                    if (dst>=0 && dst<n) { is_fconst[dst]=1; fval[dst]=ins->imm; }
                    continue;
                }
                if (ins->op == IR_OP_MOV && ins->a>=0 && ins->a<n && is_const[ins->a]) {
                    if (dst>=0 && dst<n) { is_const[dst]=1; ival[dst]=ival[ins->a]; ins->op=IR_OP_IMM; ins->imm=ival[ins->a]; ins->a=0; }
                    continue;
                }
                if (ins->op == IR_OP_MOV && ins->a>=0 && ins->a<n && is_fconst[ins->a]) {
                    if (dst>=0 && dst<n) { is_fconst[dst]=1; fval[dst]=fval[ins->a]; ins->op=IR_OP_FIMM; ins->imm=fval[ins->a]; ins->a=0; }
                    continue;
                }
                if (ins->op == IR_OP_NEG && ins->a>=0 && ins->a<n && is_const[ins->a]) {
                    if (dst>=0 && dst<n) { is_const[dst]=1; ival[dst]=-ival[ins->a]; ins->op=IR_OP_IMM; ins->imm=ival[dst]; ins->a=0; }
                    continue;
                }
                if (ins->op == IR_OP_NOT && ins->a>=0 && ins->a<n && is_const[ins->a]) {
                    if (dst>=0 && dst<n) { is_const[dst]=1; ival[dst]=~ival[ins->a]; ins->op=IR_OP_IMM; ins->imm=ival[dst]; ins->a=0; }
                    continue;
                }
                /* same-temp identities (integer) */
                if (dst>=0 && dst<n && ins->a>=0 && ins->a==ins->b) {
                    switch(ins->op){
                        case IR_OP_SUB: case IR_OP_XOR:
                            ins->op=IR_OP_IMM; ins->imm=0; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=0; continue;
                        case IR_OP_AND: case IR_OP_OR:
                            ins->op=IR_OP_MOV; ins->b=0; continue;
                        case IR_OP_EQ: case IR_OP_LE: case IR_OP_GE:
                            ins->op=IR_OP_IMM; ins->imm=1; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=1; continue;
                        case IR_OP_NE: case IR_OP_LT: case IR_OP_GT:
                            ins->op=IR_OP_IMM; ins->imm=0; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=0; continue;
                        default: break;
                    }
                }
                /* algebraic simplifications with known-const operands */
                if (dst>=0 && dst<n) {
                    bool a_const = (ins->a>=0 && ins->a<n && is_const[ins->a]);
                    bool b_const = (ins->b>=0 && ins->b<n && is_const[ins->b]);
                    long long av = a_const ? ival[ins->a] : 0;
                    long long bv = b_const ? ival[ins->b] : 0;
                    if (ins->op == IR_OP_ADD && b_const && bv == 0) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_ADD && a_const && av == 0) { ins->op=IR_OP_MOV; ins->a=ins->b; ins->b=0; continue; }
                    if (ins->op == IR_OP_SUB && b_const && bv == 0) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_SUB && a_const && av == 0) { ins->op=IR_OP_NEG; ins->a=ins->b; ins->b=0; continue; }
                    if (ins->op == IR_OP_MUL && ((a_const && av == 0) || (b_const && bv == 0))) { ins->op=IR_OP_IMM; ins->imm=0; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=0; continue; }
                    if (ins->op == IR_OP_MUL && b_const && bv == 1) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_MUL && a_const && av == 1) { ins->op=IR_OP_MOV; ins->a=ins->b; ins->b=0; continue; }
                    if (ins->op == IR_OP_MUL && b_const && bv == -1) { ins->op=IR_OP_NEG; ins->a=ins->a; ins->b=0; continue; }
                    if (ins->op == IR_OP_MUL && a_const && av == -1) { ins->op=IR_OP_NEG; ins->a=ins->b; ins->b=0; continue; }
                    if (ins->op == IR_OP_AND && ((a_const && av == 0) || (b_const && bv == 0))) { ins->op=IR_OP_IMM; ins->imm=0; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=0; continue; }
                    if (ins->op == IR_OP_OR && b_const && bv == 0) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_OR && a_const && av == 0) { ins->op=IR_OP_MOV; ins->a=ins->b; ins->b=0; continue; }
                    if (ins->op == IR_OP_XOR && b_const && bv == 0) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_XOR && a_const && av == 0) { ins->op=IR_OP_MOV; ins->a=ins->b; ins->b=0; continue; }
                    if ((ins->op == IR_OP_SHL || ins->op == IR_OP_SHR) && b_const && bv == 0) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_DIV && b_const && bv == 1) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_MOD && b_const && (bv == 1 || bv == -1)) { ins->op=IR_OP_IMM; ins->imm=0; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=0; continue; }
                    if (ins->op == IR_OP_AND && b_const && bv == -1) { ins->op=IR_OP_MOV; ins->b=0; continue; }
                    if (ins->op == IR_OP_AND && a_const && av == -1) { ins->op=IR_OP_MOV; ins->a=ins->b; ins->b=0; continue; }
                    if (ins->op == IR_OP_OR && b_const && bv == -1) { ins->op=IR_OP_IMM; ins->imm=-1; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=-1; continue; }
                    if (ins->op == IR_OP_OR && a_const && av == -1) { ins->op=IR_OP_IMM; ins->imm=-1; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=-1; continue; }
                }
                /* binary int ops */
                if (ins->a>=0 && ins->a<n && ins->b>=0 && ins->b<n && is_const[ins->a] && is_const[ins->b] && dst>=0 && dst<n) {
                    long long a=ival[ins->a], b=ival[ins->b], r=0; bool ok=true;
                    switch(ins->op){
                        case IR_OP_ADD: r=a+b; break;
                        case IR_OP_SUB: r=a-b; break;
                        case IR_OP_MUL: r=a*b; break;
                        case IR_OP_DIV: if(b==0) ok=false; else r=a/b; break;
                        case IR_OP_MOD: if(b==0) ok=false; else r=a%b; break;
                        case IR_OP_AND: r=a&b; break;
                        case IR_OP_OR:  r=a|b; break;
                        case IR_OP_XOR: r=a^b; break;
                        case IR_OP_SHL: r=(b>=0 && b<64)?(a<<b):0; ok=(b>=0 && b<64); break;
                        case IR_OP_SHR: r=(b>=0 && b<64)?(a>>b):0; ok=(b>=0 && b<64); break;
                        case IR_OP_EQ: r=(a==b); break;
                        case IR_OP_NE: r=(a!=b); break;
                        case IR_OP_LT: r=(a<b); break;
                        case IR_OP_GT: r=(a>b); break;
                        case IR_OP_LE: r=(a<=b); break;
                        case IR_OP_GE: r=(a>=b); break;
                        default: ok=false; break;
                    }
                    if (ok) { ins->op=IR_OP_IMM; ins->imm=r; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=r; }
                }
                /* float const ops */
                if (ins->a>=0 && ins->a<n && ins->b>=0 && ins->b<n && is_fconst[ins->a] && is_fconst[ins->b] && dst>=0 && dst<n) {
                    double da, db, dr=0.0; memcpy(&da, &fval[ins->a], sizeof(double)); memcpy(&db, &fval[ins->b], sizeof(double));
                    bool ok=true; bool cmp=false; long long cr=0;
                    switch(ins->op){
                        case IR_OP_FADD: dr=da+db; break;
                        case IR_OP_FSUB: dr=da-db; break;
                        case IR_OP_FMUL: dr=da*db; break;
                        case IR_OP_FDIV: dr=da/db; break;
                        case IR_OP_FEQ: cmp=true; cr=(da==db); break;
                        case IR_OP_FNE: cmp=true; cr=(da!=db); break;
                        case IR_OP_FLT: cmp=true; cr=(da<db); break;
                        case IR_OP_FGT: cmp=true; cr=(da>db); break;
                        case IR_OP_FLE: cmp=true; cr=(da<=db); break;
                        case IR_OP_FGE: cmp=true; cr=(da>=db); break;
                        default: ok=false; break;
                    }
                    if (ok && cmp) { ins->op=IR_OP_IMM; ins->imm=cr; ins->a=0; ins->b=0; is_const[dst]=1; ival[dst]=cr; }
                    else if (ok) { long long bits=0; memcpy(&bits, &dr, sizeof(double)); ins->op=IR_OP_FIMM; ins->imm=bits; ins->a=0; ins->b=0; is_fconst[dst]=1; fval[dst]=bits; }
                }
            }
            free(ival); free(is_const); free(fval); free(is_fconst);
        } else { free(ival); free(is_const); free(fval); free(is_fconst); }
    }
    /* propagate single-use MOV temps: replace uses of dst with src */
    /* build replacement map */
    int *rep=(int*)malloc(sizeof(int)*(size_t)n);
    if(!rep){ free(def_count); free(use_count); free(def_idx); free(mov_src); free(rep); return; }
    for(int t=0;t<n;t++) rep[t]=t;
    for(int t=0;t<n;t++){
        if(def_count[t]==1 && mov_src[t]>=0 && mov_src[t]<n && def_count[mov_src[t]]==1) {
            /* only propagate if src is not redefined after its def (single-def guarantees) */
            rep[t]=mov_src[t];
        }
    }
    /* flatten */
    for(int t=0;t<n;t++){
        int r=rep[t]; int guard=0;
        while(r>=0 && r<n && rep[r]!=r && guard++<16){ r=rep[r]; }
        rep[t]=r;
    }
    /* apply replacements to uses */
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        #define R(x) do{ if((x)>=0 && (x)<n && rep[x]>=0 && rep[x]!= (x)) (x)=rep[x]; }while(0)
        switch(ins->op){
            case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
            case IR_OP_F64_TO_F32: case IR_OP_F32_TO_F64: case IR_OP_F64_TO_F32BITS: case IR_OP_F32BITS_TO_F64:
            case IR_OP_LOAD_PTR:
                R(ins->a); break;
            case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
            case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
            case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
            case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FGT: case IR_OP_FLE: case IR_OP_FGE:
            case IR_OP_STORE_PTR:
                R(ins->a); R(ins->b); break;
            case IR_OP_BRZ: case IR_OP_BRNZ: R(ins->a); break;
            case IR_OP_CALL:
                for(size_t k=0;k<ins->arg_count;k++){ if(ins->args[k]>=0 && ins->args[k]<n && rep[ins->args[k]]>=0) ins->args[k]=rep[ins->args[k]]; }
                break;
            case IR_OP_RET: R(ins->a); break;
            case IR_OP_STORE_LOCAL: R(ins->b); break;
            default: break;
        }
        #undef R
    }
    /* dead pure-temp elimination (straight-line, cascading): drop unused pure defs until fixpoint */
    free(def_count); free(use_count); free(def_idx); free(mov_src); free(rep);
    {
        for (;;) {
            int *use2 = (int*)calloc((size_t)n, sizeof(int));
            unsigned char *drop = (unsigned char*)calloc((size_t)(f->code.count > 0 ? f->code.count : 1), 1);
            if (!use2 || !drop) { free(use2); free(drop); break; }
            for (size_t i=0;i<f->code.count;i++) {
                IRInst *ins=&f->code.items[i];
                #define U(T) do{ if((T)>=0 && (T)<n) use2[T]++; }while(0)
                switch(ins->op){
                    case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
                    case IR_OP_F64_TO_F32: case IR_OP_F32_TO_F64: case IR_OP_F64_TO_F32BITS: case IR_OP_F32BITS_TO_F64:
                    case IR_OP_LOAD_PTR:
                        U(ins->a); break;
                    case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
                    case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
                    case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
                    case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
                    case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FGT: case IR_OP_FLE: case IR_OP_FGE:
                    case IR_OP_STORE_PTR:
                        U(ins->a); U(ins->b); break;
                    case IR_OP_BRZ: case IR_OP_BRNZ: U(ins->a); break;
                    case IR_OP_CALL:
                        for(size_t k=0;k<ins->arg_count;k++) U(ins->args[k]);
                        break;
                    case IR_OP_RET: U(ins->a); break;
                    case IR_OP_STORE_LOCAL: U(ins->b); break;
                    default: break;
                }
                #undef U
            }
            size_t removed = 0;
            for (size_t i=0;i<f->code.count;i++) {
                IRInst *ins=&f->code.items[i];
                if (ins->dst < 0 || ins->dst >= n) continue;
                if (use2[ins->dst] != 0) continue;
                switch(ins->op){
                    case IR_OP_MOV: case IR_OP_IMM: case IR_OP_FIMM: case IR_OP_STR:
                    case IR_OP_ADDR_LOCAL: case IR_OP_PARAM:
                    case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
                    case IR_OP_F64_TO_F32: case IR_OP_F32_TO_F64: case IR_OP_F64_TO_F32BITS: case IR_OP_F32BITS_TO_F64:
                    case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
                    case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
                    case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
                    case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
                    case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FGT: case IR_OP_FLE: case IR_OP_FGE:
                        drop[i] = 1; removed++; break;
                    default: break; /* keep LOAD_PTR/CALL etc (side effects / special) */
                }
            }
            if (removed == 0) { free(use2); free(drop); break; }
            size_t w=0; for(size_t i=0;i<f->code.count;i++){ if(drop[i]) continue; if(w!=i) f->code.items[w]=f->code.items[i]; w++; }
            f->code.count = w;
            free(use2); free(drop);
        }
    }
    } /* pass */
}

bool irgen_build(IRGen *g) {
    for (size_t i = 0; i < g->sema->instances.count; i++) {
        gen_func(g, &g->sema->instances.items[i]);
    }
    for (size_t i = 0; i < g->ir.funcs.count; i++) {
        ir_peephole_func(&g->ir.funcs.items[i]);
        ir_constfold_algebraic_func(&g->ir.funcs.items[i]);
        ir_fold_bool_ne_zero(&g->ir.funcs.items[i]);
        ir_fold_not_cmp(&g->ir.funcs.items[i]);
        ir_fold_addsub_cancel(&g->ir.funcs.items[i]);
        ir_fold_double_neg(&g->ir.funcs.items[i]);
        ir_local_cse(&g->ir.funcs.items[i]);
        ir_copyprop_movs(&g->ir.funcs.items[i]);
        ir_dce_dead_pure(&g->ir.funcs.items[i]);
        ir_const_fold_simple(&g->ir.funcs.items[i]);
        ir_fold_redundant_zero_return(&g->ir.funcs.items[i]);
        ir_fold_bool_if_store_ret(&g->ir.funcs.items[i]);
        ir_fold_bool_diamond_store_ret(&g->ir.funcs.items[i]);
        ir_copyprop_movs(&g->ir.funcs.items[i]);
        ir_dce_dead_stores_global(&g->ir.funcs.items[i]);
        ir_dce_dead_pure(&g->ir.funcs.items[i]);
        ir_fold_bool_return_branch(&g->ir.funcs.items[i]);
        ir_fold_bool_ne_zero(&g->ir.funcs.items[i]);
        ir_fold_not_cmp(&g->ir.funcs.items[i]);
        ir_fold_not_branch(&g->ir.funcs.items[i]);
        ir_copyprop_movs(&g->ir.funcs.items[i]);
        ir_dce_dead_pure(&g->ir.funcs.items[i]);
        ir_fold_cmp_zero_branches(&g->ir.funcs.items[i]);
        ir_fold_const_branches(&g->ir.funcs.items[i]);
        ir_fold_trivial_jumps(&g->ir.funcs.items[i]);
        ir_thread_jumps(&g->ir.funcs.items[i]);
        ir_forward_local_loads_blocks(&g->ir.funcs.items[i]);
        ir_copyprop_movs(&g->ir.funcs.items[i]);
        ir_dce_redundant_store_local(&g->ir.funcs.items[i]);
        ir_dce_dead_store_local_block(&g->ir.funcs.items[i]);
        ir_dce_dead_stores_global(&g->ir.funcs.items[i]);
        ir_dce_dead_pure(&g->ir.funcs.items[i]);
        ir_drop_unreachable(&g->ir.funcs.items[i]);
        ir_fold_trivial_jumps(&g->ir.funcs.items[i]);
        ir_thread_jumps(&g->ir.funcs.items[i]);
        ir_drop_unused_labels(&g->ir.funcs.items[i]);
        ir_copyprop_movs(&g->ir.funcs.items[i]);
        ir_dce_dead_stores_global(&g->ir.funcs.items[i]);
        ir_dce_dead_pure(&g->ir.funcs.items[i]);
        ir_hoist_common_diamond_store(&g->ir.funcs.items[i]);
        ir_forward_local_loads_blocks(&g->ir.funcs.items[i]);
        ir_copyprop_movs(&g->ir.funcs.items[i]);
        ir_dce_dead_stores_global(&g->ir.funcs.items[i]);
        ir_dce_dead_store_local_block(&g->ir.funcs.items[i]);
        ir_dce_redundant_store_local(&g->ir.funcs.items[i]);
        ir_fold_trivial_jumps(&g->ir.funcs.items[i]);
        ir_drop_unused_labels(&g->ir.funcs.items[i]);
        ir_copyprop_movs(&g->ir.funcs.items[i]);
        ir_dce_dead_pure(&g->ir.funcs.items[i]);
        ir_fold_bool_ne_zero(&g->ir.funcs.items[i]);
        ir_fold_not_cmp(&g->ir.funcs.items[i]);
        ir_fold_not_branch(&g->ir.funcs.items[i]);
        ir_local_cse(&g->ir.funcs.items[i]);
        ir_copyprop_movs(&g->ir.funcs.items[i]);
        ir_const_fold_simple(&g->ir.funcs.items[i]);
        ir_copyprop_movs(&g->ir.funcs.items[i]);
        ir_dce_dead_pure(&g->ir.funcs.items[i]);
        ir_fold_redundant_zero_return(&g->ir.funcs.items[i]);
        ir_drop_unreachable(&g->ir.funcs.items[i]);
        ir_drop_unused_labels(&g->ir.funcs.items[i]);
        ir_dce_dead_pure(&g->ir.funcs.items[i]);
        ir_fold_same_return_branch(&g->ir.funcs.items[i]);
        ir_drop_unused_labels(&g->ir.funcs.items[i]);
        ir_dce_dead_pure(&g->ir.funcs.items[i]);
    }
    if (!diag_has_errors(g->diag)) {
        ir_verify(&g->ir, g->diag);
    }
    return !diag_has_errors(g->diag);
}

static const char *op_name(IROp op);
static bool ir_temp_ok(const IRFunc *f, int t, bool allow_none) {
    if (t < 0) return allow_none;
    return t < f->temp_count;
}

static bool ir_label_defined(const IRFunc *f, const char *label) {
    if (!label) return false;
    for (size_t i = 0; i < f->code.count; i++) {
        if (f->code.items[i].op == IR_OP_LABEL && f->code.items[i].label && strcmp(f->code.items[i].label, label) == 0) return true;
    }
    return false;
}

bool ir_verify(IRProgram *p, Diag *diag) {
    bool ok = true;
    SrcLoc loc = {NULL, 0, 0};
    for (size_t i = 0; i < p->funcs.count; i++) {
        IRFunc *f = &p->funcs.items[i];
        bool seen_term = false;
        for (size_t j = 0; j < f->code.count; j++) {
            IRInst *ins = &f->code.items[j];
            switch (ins->op) {
                case IR_OP_IMM:
                case IR_OP_STR:
                case IR_OP_FIMM:
                case IR_OP_PARAM:
                    if (!ir_temp_ok(f, ins->dst, false)) { diag_error(diag, loc, "ir verify: %s dst out of range in %s", op_name(ins->op), f->name); ok=false; }
                    if (ins->op == IR_OP_STR && (ins->imm < 0 || (size_t)ins->imm >= p->strings.count)) { diag_error(diag, loc, "ir verify: str index out of range in %s", f->name); ok=false; }
                    break;
                case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
                case IR_OP_F64_TO_F32: case IR_OP_F32_TO_F64: case IR_OP_F64_TO_F32BITS: case IR_OP_F32BITS_TO_F64:
                    if (!ir_temp_ok(f, ins->dst, false) || !ir_temp_ok(f, ins->a, false)) { diag_error(diag, loc, "ir verify: %s temp out of range in %s", op_name(ins->op), f->name); ok=false; }
                    break;
                case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
                case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
                case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
                case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
                case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FGT: case IR_OP_FLE: case IR_OP_FGE:
                    if (!ir_temp_ok(f, ins->dst, false) || !ir_temp_ok(f, ins->a, false) || !ir_temp_ok(f, ins->b, false)) { diag_error(diag, loc, "ir verify: %s temp out of range in %s", op_name(ins->op), f->name); ok=false; }
                    break;
                case IR_OP_JMP:
                    if (!ins->label || !ir_label_defined(f, ins->label)) { diag_error(diag, loc, "ir verify: jmp target missing in %s", f->name); ok=false; }
                    break;
                case IR_OP_BRZ: case IR_OP_BRNZ:
                    if (!ins->label || !ir_label_defined(f, ins->label) || !ir_temp_ok(f, ins->a, false)) { diag_error(diag, loc, "ir verify: %s invalid in %s", op_name(ins->op), f->name); ok=false; }
                    break;
                case IR_OP_CALL:
                    if (!ins->call_name) { diag_error(diag, loc, "ir verify: call missing name in %s", f->name); ok=false; }
                    if (!ir_temp_ok(f, ins->dst, true)) { diag_error(diag, loc, "ir verify: call dst out of range in %s", f->name); ok=false; }
                    if (ins->arg_count > 0 && !ins->args) { diag_error(diag, loc, "ir verify: call args missing in %s", f->name); ok=false; }
                    for (size_t k = 0; k < ins->arg_count; k++) {
                        if (!ir_temp_ok(f, ins->args[k], false)) { diag_error(diag, loc, "ir verify: call arg temp out of range in %s", f->name); ok=false; break; }
                    }
                    break;
                case IR_OP_RET:
                    if (!ir_temp_ok(f, ins->a, true)) { diag_error(diag, loc, "ir verify: ret value out of range in %s", f->name); ok=false; }
                    break;
                case IR_OP_STORE_LOCAL:
                    if (ins->a < 0 || ins->a >= f->local_count || !ir_temp_ok(f, ins->b, false)) { diag_error(diag, loc, "ir verify: store local invalid in %s", f->name); ok=false; }
                    break;
                case IR_OP_LOAD_LOCAL:
                case IR_OP_ADDR_LOCAL:
                    if (!ir_temp_ok(f, ins->dst, false) || ins->a < 0 || ins->a >= f->local_count) { diag_error(diag, loc, "ir verify: local load/addr invalid in %s", f->name); ok=false; }
                    break;
                case IR_OP_LOAD_PTR:
                    if (!ir_temp_ok(f, ins->dst, false) || !ir_temp_ok(f, ins->a, false)) { diag_error(diag, loc, "ir verify: loadp invalid in %s", f->name); ok=false; }
                    break;
                case IR_OP_STORE_PTR:
                    if (!ir_temp_ok(f, ins->a, false) || !ir_temp_ok(f, ins->b, false)) { diag_error(diag, loc, "ir verify: storep invalid in %s", f->name); ok=false; }
                    break;
                case IR_OP_LABEL:
                    if (!ins->label) { diag_error(diag, loc, "ir verify: label missing name in %s", f->name); ok=false; }
                    break;
                default:
                    break;
            }
        }
        if (f->code.count > 0) {
            IRInst *last = &f->code.items[f->code.count - 1];
            if (last->op != IR_OP_RET && last->op != IR_OP_JMP) {
                /* non-fatal for now; could be unreachable block end */
            }
        }
        (void)seen_term;
    }
    return ok;
}

static const char *op_name(IROp op) {
    switch(op){
        case IR_OP_IMM: return "imm";
        case IR_OP_MOV: return "mov";
        case IR_OP_NEG: return "neg";
        case IR_OP_NOT: return "not";
        case IR_OP_ADD: return "add";
        case IR_OP_SUB: return "sub";
        case IR_OP_MUL: return "mul";
        case IR_OP_DIV: return "div";
        case IR_OP_MOD: return "mod";
        case IR_OP_AND: return "and";
        case IR_OP_OR: return "or";
        case IR_OP_XOR: return "xor";
        case IR_OP_SHL: return "shl";
        case IR_OP_SHR: return "shr";
        case IR_OP_EQ: return "eq";
        case IR_OP_NE: return "ne";
        case IR_OP_LT: return "lt";
        case IR_OP_GT: return "gt";
        case IR_OP_LE: return "le";
        case IR_OP_GE: return "ge";
        case IR_OP_LABEL: return "label";
        case IR_OP_JMP: return "jmp";
        case IR_OP_BRZ: return "brz";
        case IR_OP_BRNZ: return "brnz";
        case IR_OP_PARAM: return "param";
        case IR_OP_CALL: return "call";
        case IR_OP_RET: return "ret";
        case IR_OP_STORE_LOCAL: return "store";
        case IR_OP_LOAD_LOCAL: return "load";
        case IR_OP_ADDR_LOCAL: return "addr";
        case IR_OP_LOAD_PTR: return "loadp";
        case IR_OP_STORE_PTR: return "storep";
        case IR_OP_STR: return "str";
        case IR_OP_FIMM: return "fimm";
        case IR_OP_FADD: return "fadd";
        case IR_OP_FSUB: return "fsub";
        case IR_OP_FMUL: return "fmul";
        case IR_OP_FDIV: return "fdiv";
        case IR_OP_FEQ: return "feq";
        case IR_OP_FNE: return "fne";
        case IR_OP_FLT: return "flt";
        case IR_OP_FGT: return "fgt";
        case IR_OP_FLE: return "fle";
        case IR_OP_FGE: return "fge";
        case IR_OP_I2F: return "i2f";
        case IR_OP_F2I: return "f2i";
        case IR_OP_F64_TO_F32: return "f64tof32";
        case IR_OP_F32_TO_F64: return "f32tof64";
    }
    return "?";
}

void ir_print(FILE *out, IRProgram *p) {
    for (size_t i = 0; i < p->funcs.count; i++) {
        IRFunc *f = &p->funcs.items[i];
        fprintf(out, "func %s(temps=%d locals=%d):\n", f->name, f->temp_count, f->local_count);
        for (size_t j = 0; j < f->code.count; j++) {
            IRInst *ins = &f->code.items[j];
            if (ins->op == IR_OP_LABEL) {
                fprintf(out, "%s:\n", ins->label);
                continue;
            }
            fprintf(out, "  %-6s", op_name(ins->op));
            switch (ins->op) {
                case IR_OP_IMM: fprintf(out, " t%d, %lld", ins->dst, ins->imm); break;
                case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: fprintf(out, " t%d, t%d", ins->dst, ins->a); break;
                case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
                case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
                    fprintf(out, " t%d, t%d, t%d", ins->dst, ins->a, ins->b); break;
                case IR_OP_JMP: fprintf(out, " %s", ins->label); break;
                case IR_OP_BRZ: case IR_OP_BRNZ: fprintf(out, " t%d, %s", ins->a, ins->label); break;
                case IR_OP_PARAM: fprintf(out, " t%d, %lld", ins->dst, ins->imm); break;
                case IR_OP_CALL:
                    fprintf(out, " t%d, %s(", ins->dst, ins->call_name);
                    for (size_t k=0;k<ins->arg_count;k++) { if(k) fprintf(out,", "); fprintf(out,"t%d", ins->args[k]); }
                    fprintf(out, ")");
                    break;
                case IR_OP_RET:
                    if (ins->a >= 0) fprintf(out, " t%d", ins->a); else fprintf(out, " void");
                    break;
                case IR_OP_STORE_LOCAL: fprintf(out, " local[%d], t%d", ins->a, ins->b); break;
                case IR_OP_LOAD_LOCAL: fprintf(out, " t%d, local[%d]", ins->dst, ins->a); break;
                case IR_OP_ADDR_LOCAL: fprintf(out, " t%d, &local[%d]", ins->dst, ins->a); break;
                case IR_OP_LOAD_PTR: fprintf(out, " t%d, [t%d]", ins->dst, ins->a); break;
                case IR_OP_STORE_PTR: fprintf(out, " [t%d], t%d", ins->a, ins->b); break;
                case IR_OP_STR: fprintf(out, " t%d, str[%lld]", ins->dst, ins->imm); break;
                default: break;
            }
            fprintf(out, "\n");
        }
    }
}
