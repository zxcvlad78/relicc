#include "sema.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    const char *name;
    size_t name_len;
    Type type;
    bool is_mut;
    bool used;
} VarSym;

typedef struct Scope {
    struct Scope *parent;
    VarSym *vars;
    size_t count;
    size_t cap;
} Scope;

typedef struct {
    Arena *arena;
    Diag *diag;
    Sema *sema;
    Scope *scope;
    FuncDecl *cur_func;
    FuncInstance *cur_inst;
    Type *type_args;
    size_t type_arg_count;
} Ctx;

static void push_scope(Ctx *c) {
    Scope *s = (Scope *)arena_alloc(c->arena, sizeof(Scope), sizeof(void *));
    s->parent = c->scope;
    c->scope = s;
}

static void pop_scope(Ctx *c) {
    if (c->scope) c->scope = c->scope->parent;
}

static bool name_eq(const char *a, size_t al, const char *b, size_t bl) {
    return al == bl && memcmp(a, b, al) == 0;
}

static VarSym *scope_find(Scope *s, const char *name, size_t len) {
    for (Scope *sc = s; sc; sc = sc->parent) {
        for (size_t i = 0; i < sc->count; i++) {
            if (name_eq(sc->vars[i].name, sc->vars[i].name_len, name, len)) return &sc->vars[i];
        }
    }
    return NULL;
}

static void scope_add(Ctx *c, const char *name, size_t len, Type type, bool is_mut, SrcLoc loc) {
    Scope *s = c->scope;
    for (size_t i = 0; i < s->count; i++) {
        if (name_eq(s->vars[i].name, s->vars[i].name_len, name, len)) {
            diag_error(c->diag, loc, "redefinition of '%.*s'", (int)len, name);
            return;
        }
    }
    if (s->count + 1 > s->cap) {
        size_t ncap = s->cap ? s->cap * 2 : 8;
        VarSym *nv = (VarSym *)arena_alloc(c->arena, ncap * sizeof(VarSym), sizeof(void *));
        if (s->vars) memcpy(nv, s->vars, s->count * sizeof(VarSym));
        s->vars = nv;
        s->cap = ncap;
    }
    s->vars[s->count].name = name;
    s->vars[s->count].name_len = len;
    s->vars[s->count].type = type;
    s->vars[s->count].is_mut = is_mut;
    s->vars[s->count].used = false;
    s->count++;
}

static bool name_is2(const char *name,size_t len,const char*s){ return len==strlen(s)&&memcmp(name,s,len)==0; }
static Type resolve_type(Ctx *c, TypeRef ref) {
    if (ref.is_ptr) {
        Type *inner = (Type*)arena_alloc(c->arena, sizeof(Type), sizeof(void*));
        *inner = resolve_type(c, *ref.inner);
        return type_ptr(inner, ref.ptr_mut);
    }
    if (c->cur_func && c->cur_func->generic_params.count > 0) {
        for (size_t i = 0; i < c->cur_func->generic_params.count; i++) {
            GenericParam *gp = &c->cur_func->generic_params.items[i];
            if (name_eq(gp->name, gp->name_len, ref.name, ref.name_len)) {
                if (c->type_args && i < c->type_arg_count) return c->type_args[i];
                return type_param(ref.name, ref.name_len);
            }
        }
    }
    if (name_is2(ref.name,ref.name_len,"void")) return type_void();
    if (name_is2(ref.name,ref.name_len,"bool")) return type_bool();
    if (name_is2(ref.name,ref.name_len,"char")) return type_char();
    if (name_is2(ref.name,ref.name_len,"f32")) return type_f32();
    if (name_is2(ref.name,ref.name_len,"f64")) return type_f64();
    if (name_is2(ref.name,ref.name_len,"i8")) return type_int_signed(8);
    if (name_is2(ref.name,ref.name_len,"i16")) return type_int_signed(16);
    if (name_is2(ref.name,ref.name_len,"i32")) return type_int_signed(32);
    if (name_is2(ref.name,ref.name_len,"i64")) return type_int_signed(64);
    if (name_is2(ref.name,ref.name_len,"u8")) return type_int_unsigned(8);
    if (name_is2(ref.name,ref.name_len,"u16")) return type_int_unsigned(16);
    if (name_is2(ref.name,ref.name_len,"u32")) return type_int_unsigned(32);
    if (name_is2(ref.name,ref.name_len,"u64")) return type_int_unsigned(64);
    if (name_is2(ref.name,ref.name_len,"isize")) { Type t; memset(&t,0,sizeof(t)); t.kind=TY_ISIZE; t.name="isize"; t.name_len=5; return t; }
    if (name_is2(ref.name,ref.name_len,"usize")) { Type t; memset(&t,0,sizeof(t)); t.kind=TY_USIZE; t.name="usize"; t.name_len=5; return t; }
    /* struct/enum lookup */
    const char *curmod = (c && c->cur_func && c->cur_func->module) ? c->cur_func->module : "";
    size_t curmod_len = (c && c->cur_func) ? c->cur_func->module_len : 0;
    for (size_t i=0;i<c->sema->prog->structs.count;i++) {
        StructDecl *sd=c->sema->prog->structs.items[i];
        if (!name_eq(sd->name, sd->name_len, ref.name, ref.name_len)) continue;
        if (ref.ns_len > 0) {
            if (!(sd->module_len==ref.ns_len && memcmp(sd->module?sd->module:"", ref.ns, ref.ns_len)==0)) continue;
            if (!sd->is_pub) { diag_error(c->diag, ref.loc, "type '%.*s::%.*s' is private", (int)ref.ns_len, ref.ns, (int)ref.name_len, ref.name); return type_unknown(); }
        } else {
            if (!(sd->module_len==0 || (sd->module_len==curmod_len && (curmod_len==0 || memcmp(sd->module,curmod,curmod_len)==0)))) continue;
        }
        return type_struct(ref.name, ref.name_len);
    }
    for (size_t i=0;i<c->sema->prog->enums.count;i++) {
        EnumDecl *ed=c->sema->prog->enums.items[i];
        if (!name_eq(ed->name, ed->name_len, ref.name, ref.name_len)) continue;
        if (ref.ns_len > 0) {
            if (!(ed->module_len==ref.ns_len && memcmp(ed->module?ed->module:"", ref.ns, ref.ns_len)==0)) continue;
            if (!ed->is_pub) { diag_error(c->diag, ref.loc, "type '%.*s::%.*s' is private", (int)ref.ns_len, ref.ns, (int)ref.name_len, ref.name); return type_unknown(); }
        } else {
            if (!(ed->module_len==0 || (ed->module_len==curmod_len && (curmod_len==0 || memcmp(ed->module,curmod,curmod_len)==0)))) continue;
        }
        return type_enum(ref.name, ref.name_len);
    }
    return type_struct(ref.name, ref.name_len); /* unknown named */
}

static char *mangle_name(Arena *a, const char *name, size_t name_len, Type *args, size_t arg_count) {
    // name$$i32$bool
    size_t cap = name_len + 1;
    for (size_t i = 0; i < arg_count; i++) cap += 8;
    char *buf = (char *)arena_alloc(a, cap, 1);
    size_t pos = 0;
    memcpy(buf + pos, name, name_len); pos += name_len;
    for (size_t i = 0; i < arg_count; i++) {
        buf[pos++] = '$'; buf[pos++] = '$';
        const char *tn = "T";
        switch (args[i].kind) {
            case TY_I8: tn="i8"; break; case TY_I16: tn="i16"; break; case TY_I32: tn="i32"; break; case TY_I64: tn="i64"; break;
            case TY_U8: tn="u8"; break; case TY_U16: tn="u16"; break; case TY_U32: tn="u32"; break; case TY_U64: tn="u64"; break;
            case TY_ISIZE: tn="isize"; break; case TY_USIZE: tn="usize"; break;
            case TY_BOOL: tn="bool"; break; case TY_CHAR: tn="char"; break; case TY_VOID: tn="void"; break;
            case TY_PTR: tn="ptr"; break; case TY_STRUCT: tn="struct"; break; case TY_ENUM: tn="enum"; break;
            case TY_F32: tn="f32"; break; case TY_F64: tn="f64"; break;
            case TY_PARAM: tn="param"; break; case TY_UNKNOWN: tn="unknown"; break;
        }
        size_t l = strlen(tn);
        memcpy(buf + pos, tn, l); pos += l;
    }
    buf[pos] = '\0';
    return buf;
}

static FuncDecl *find_func_decl(Sema *s, const char *name, size_t len, const char *ns, size_t ns_len, const char *curmod, size_t curmod_len, bool *out_private) {
    if (out_private) *out_private = false;
    for (size_t i = 0; i < s->prog->funcs.count; i++) {
        FuncDecl *f = s->prog->funcs.items[i];
        if (!name_eq(f->name, f->name_len, name, len)) continue;
        if (ns_len > 0) {
            if (!(f->module_len==ns_len && memcmp(f->module?f->module:"", ns, ns_len)==0)) continue;
            if (!f->is_pub && !(f->module_len==curmod_len && (curmod_len==0 || memcmp(f->module?f->module:"",curmod,curmod_len)==0))) { if (out_private) *out_private=true; continue; }
        } else {
            if (!(f->module_len==0 || (f->module_len==curmod_len && (curmod_len==0 || memcmp(f->module,curmod,curmod_len)==0)))) continue;
        }
        return f;
    }
    return NULL;
}

static FuncInstance *add_instance(Sema *s, FuncDecl *decl, Type *args, size_t arg_count, char *mangled) {
    if (s->instances.count + 1 > s->instances.cap) {
        size_t ncap = s->instances.cap ? s->instances.cap * 2 : 8;
        FuncInstance *ni = (FuncInstance *)arena_alloc(s->arena, ncap * sizeof(FuncInstance), sizeof(void *));
        if (s->instances.items) memcpy(ni, s->instances.items, s->instances.count * sizeof(FuncInstance));
        s->instances.items = ni;
        s->instances.cap = ncap;
    }
    FuncInstance *inst = &s->instances.items[s->instances.count++];
    memset(inst, 0, sizeof(*inst));
    inst->name = decl->name;
    inst->name_len = decl->name_len;
    inst->args = args;
    inst->arg_count = arg_count;
    inst->decl = decl;
    inst->mangled = mangled;
    inst->is_generic_inst = decl->is_generic;
    return inst;
}

FuncInstance *sema_find_instance(Sema *s, const char *name, size_t name_len, Type *args, size_t arg_count) {
    for (size_t i = 0; i < s->instances.count; i++) {
        FuncInstance *it = &s->instances.items[i];
        if (!name_eq(it->name, it->name_len, name, name_len)) continue;
        if (it->arg_count != arg_count) continue;
        bool ok = true;
        for (size_t j = 0; j < arg_count; j++) { if (!type_eq(it->args[j], args[j])) { ok = false; break; } }
        if (ok) return it;
    }
    return NULL;
}

static Type check_expr(Ctx *c, Expr *e);
static void check_stmt(Ctx *c, Stmt *s);

static bool is_mutable_lvalue(Ctx *c, Expr *e) {
    if (!e) return false;
    switch (e->kind) {
        case EXPR_IDENT: {
            VarSym *v = scope_find(c->scope, e->as.ident.name, e->as.ident.len);
            return v && v->is_mut;
        }
        case EXPR_FIELD:
            return is_mutable_lvalue(c, e->as.field.base);
        case EXPR_DEREF: {
            /* mutability depends on pointer type; check without emitting duplicate diags by inspecting ident */
            Expr *p = e->as.deref;
            if (p->kind == EXPR_IDENT) {
                VarSym *v = scope_find(c->scope, p->as.ident.name, p->as.ident.len);
                if (v) return v->type.kind == TY_PTR && v->type.ptr_mut;
            }
            /* conservative: allow (type-checked elsewhere) */
            return true;
        }
        case EXPR_INDEX: {
            Expr *b = e->as.index.base;
            if (b->kind == EXPR_IDENT) {
                VarSym *v = scope_find(c->scope, b->as.ident.name, b->as.ident.len);
                if (v) return v->type.kind == TY_PTR && v->type.ptr_mut;
            }
            return true;
        }
        default:
            return false;
    }
}

static Type check_call(Ctx *c, Expr *e) {
    /* enum variant constructor: Option.Some(x) or ns::Option.Some(x) */
    if (e->as.call.callee->kind == EXPR_FIELD && e->as.call.callee->as.field.base->kind == EXPR_IDENT) {
        const char *en = e->as.call.callee->as.field.base->as.ident.name;
        size_t enl = e->as.call.callee->as.field.base->as.ident.len;
        const char *ens = e->as.call.callee->as.field.base->as.ident.ns;
        size_t ensl = e->as.call.callee->as.field.base->as.ident.ns_len;
        const char *curmod2 = (c->cur_func && c->cur_func->module) ? c->cur_func->module : "";
        size_t curmod2_len = c->cur_func ? c->cur_func->module_len : 0;
        for (size_t i=0;i<c->sema->prog->enums.count;i++) {
            EnumDecl *ed=c->sema->prog->enums.items[i];
            bool name_ok = name_eq(ed->name, ed->name_len, en, enl);
            bool mod_ok = false;
            if (ensl > 0) mod_ok = (ed->module_len==ensl && memcmp(ed->module?ed->module:"",ens,ensl)==0);
            else mod_ok = (ed->module_len==0 || (ed->module_len==curmod2_len && (curmod2_len==0 || memcmp(ed->module,curmod2,curmod2_len)==0)));
            if (name_ok && mod_ok) {
                if (ensl > 0 && !ed->is_pub) { diag_error(c->diag, e->loc, "enum '%.*s::%.*s' is private", (int)ensl, ens, (int)enl, en); return type_unknown(); }
                const char *vn=e->as.call.callee->as.field.name; size_t vnl=e->as.call.callee->as.field.name_len;
                for (size_t j=0;j<ed->variants.count;j++) {
                    EnumVariant *v=&ed->variants.items[j];
                    if (name_eq(v->name,v->name_len,vn,vnl)) {
                        if (v->has_payload) {
                            if (e->as.call.args.count != v->payload.count) {
                                diag_error(c->diag, e->loc, "variant '%.*s.%.*s' expects %zu payload value(s), got %zu", (int)enl,en,(int)vnl,vn,v->payload.count,e->as.call.args.count);
                            }
                            size_t n = e->as.call.args.count < v->payload.count ? e->as.call.args.count : v->payload.count;
                            for (size_t k=0;k<n;k++) {
                                Type at=check_expr(c,e->as.call.args.items[k]);
                                Type pt=resolve_type(c,v->payload.items[k]);
                                if(!type_eq(at,pt)) {
                                    char ab[64],pb[64]; diag_error(c->diag, e->as.call.args.items[k]->loc, "payload type mismatch: expected %s, got %s", type_name(pt,pb,sizeof(pb)), type_name(at,ab,sizeof(ab)));
                                }
                            }
                        } else {
                            if (e->as.call.args.count != 0) diag_error(c->diag, e->loc, "variant '%.*s.%.*s' has no payload", (int)enl,en,(int)vnl,vn);
                        }
                        return type_enum(ed->name, ed->name_len);
                    }
                }
                diag_error(c->diag, e->loc, "unknown enum variant '%.*s'", (int)vnl, vn);
                return type_enum(ed->name, ed->name_len);
            }
        }
    }
    if (e->as.call.callee->kind != EXPR_IDENT) {
        diag_error(c->diag, e->loc, "callee must be a function name");
        return type_i32();
    }
    const char *name = e->as.call.callee->as.ident.name;
    size_t name_len = e->as.call.callee->as.ident.len;
    const char *ns = e->as.call.callee->as.ident.ns;
    size_t ns_len = e->as.call.callee->as.ident.ns_len;
    const char *curmod = (c->cur_func && c->cur_func->module) ? c->cur_func->module : "";
    size_t curmod_len = c->cur_func ? c->cur_func->module_len : 0;
    bool priv=false;
    FuncDecl *decl = find_func_decl(c->sema, name, name_len, ns, ns_len, curmod, curmod_len, &priv);
    if (!decl) {
        if (priv) {
            if (ns_len>0) diag_error(c->diag, e->loc, "function '%.*s::%.*s' is private", (int)ns_len, ns, (int)name_len, name);
            else diag_error(c->diag, e->loc, "function '%.*s' is private", (int)name_len, name);
        } else if (ns_len>0) {
            diag_error(c->diag, e->loc, "unknown function '%.*s::%.*s'", (int)ns_len, ns, (int)name_len, name);
        } else {
            diag_error(c->diag, e->loc, "unknown function '%.*s'", (int)name_len, name);
        }
        // still check args
        for (size_t i = 0; i < e->as.call.args.count; i++) check_expr(c, e->as.call.args.items[i]);
        return type_i32();
    }

    Type type_args_buf[8];
    Type *type_args = NULL;
    size_t type_arg_count = 0;

    if (decl->is_generic) {
        if (e->as.call.type_args.count != decl->generic_params.count) {
            diag_error(c->diag, e->loc, "generic function '%.*s' expects %zu type arguments, got %zu",
                (int)name_len, name, decl->generic_params.count, e->as.call.type_args.count);
        }
        type_arg_count = e->as.call.type_args.count;
        if (type_arg_count > 8) type_arg_count = 8;
        for (size_t i = 0; i < type_arg_count; i++) {
            type_args_buf[i] = resolve_type(c, e->as.call.type_args.items[i]);
            if (type_args_buf[i].kind == TY_PARAM) {
                // may be unresolved actual param; allow only concrete builtins
                diag_error(c->diag, e->as.call.type_args.items[i].loc, "unknown concrete type '%.*s'",
                    (int)e->as.call.type_args.items[i].name_len, e->as.call.type_args.items[i].name);
                type_args_buf[i] = type_i32();
            }
        }
        type_args = type_args_buf;
    } else {
        if (e->as.call.type_args.count > 0) {
            diag_error(c->diag, e->loc, "function '%.*s' is not generic", (int)name_len, name);
        }
    }

    // check args
    if (decl->is_variadic) {
        if (e->as.call.args.count < decl->params.count) {
            diag_error(c->diag, e->loc, "variadic function '%.*s' expects at least %zu arguments, got %zu",
                (int)name_len, name, decl->params.count, e->as.call.args.count);
        }
    } else if (e->as.call.args.count != decl->params.count) {
        diag_error(c->diag, e->loc, "function '%.*s' expects %zu arguments, got %zu",
            (int)name_len, name, decl->params.count, e->as.call.args.count);
    }
    size_t fixed_n = decl->params.count;
    size_t n = e->as.call.args.count < fixed_n ? e->as.call.args.count : fixed_n;
    // build temp ctx for param type resolution
    Ctx tmp = *c;
    tmp.cur_func = decl;
    tmp.type_args = type_args;
    tmp.type_arg_count = type_arg_count;
    for (size_t i = 0; i < n; i++) {
        Type at = check_expr(c, e->as.call.args.items[i]);
        Type pt = resolve_type(&tmp, decl->params.items[i].type);
        if (!type_eq(at, pt)) {
            char ab[64], pb[64];
            diag_error(c->diag, e->as.call.args.items[i]->loc, "argument %zu type mismatch: expected %s, got %s",
                i + 1, type_name(pt, pb, sizeof(pb)), type_name(at, ab, sizeof(ab)));
        }
    }
    /* variadic extra args: type-check expressions but do not enforce target type */
    for (size_t i = fixed_n; i < e->as.call.args.count; i++) {
        (void)check_expr(c, e->as.call.args.items[i]);
    }
    for (size_t i = n; i < e->as.call.args.count; i++) check_expr(c, e->as.call.args.items[i]);

    // ensure instance exists
    if (decl->is_generic) {
        Type *stored_args = (Type *)arena_alloc(c->arena, type_arg_count * sizeof(Type), sizeof(void *));
        memcpy(stored_args, type_args, type_arg_count * sizeof(Type));
        FuncInstance *inst = sema_find_instance(c->sema, name, name_len, stored_args, type_arg_count);
        if (!inst) {
            char *mangled = mangle_name(c->arena, name, name_len, stored_args, type_arg_count);
            inst = add_instance(c->sema, decl, stored_args, type_arg_count, mangled);
        }
        e->as.call.callee->as.ident.name = inst->mangled; // rewrite to mangled name for IR/codegen
        e->as.call.callee->as.ident.len = strlen(inst->mangled);
        // return resolved ret type
        Ctx rctx = *c; rctx.cur_func = decl; rctx.type_args = stored_args; rctx.type_arg_count = type_arg_count;
        return resolve_type(&rctx, decl->ret_type);
    } else {
        return resolve_type(&tmp, decl->ret_type);
    }
}

static Type check_expr(Ctx *c, Expr *e) {
    switch (e->kind) {
        case EXPR_INT: return type_i32();
        case EXPR_FLOAT: return e->as.float_lit.is_f32 ? type_f32() : type_f64();
        case EXPR_BOOL: return type_bool();
        case EXPR_IDENT: {
            VarSym *v = scope_find(c->scope, e->as.ident.name, e->as.ident.len);
            if (!v) {
                diag_error(c->diag, e->loc, "undefined variable '%.*s'", (int)e->as.ident.len, e->as.ident.name);
                return type_i32();
            }
            return v->type;
        }
        case EXPR_GROUP: return check_expr(c, e->as.group);
        case EXPR_UNARY: {
            Type rt = check_expr(c, e->as.unary.right);
            if (e->as.unary.op.kind == TOK_BANG) {
                if (rt.kind != TY_BOOL) diag_error(c->diag, e->loc, "logical '!' expects bool");
                return type_bool();
            }
            if (e->as.unary.op.kind == TOK_MINUS) {
                if (!type_is_numeric(rt)) diag_error(c->diag, e->loc, "unary '-' expects numeric type");
                return rt;
            }
            return rt;
        }
        case EXPR_BINARY: {
            Type lt = check_expr(c, e->as.binary.left);
            Type rt = check_expr(c, e->as.binary.right);
            TokenKind op = e->as.binary.op.kind;
            if (op == TOK_PLUS || op == TOK_MINUS || op == TOK_STAR || op == TOK_SLASH || op == TOK_PERCENT) {
                if (type_is_float(lt) && type_is_float(rt) && type_eq(lt, rt)) {
                    if (op == TOK_PERCENT) diag_error(c->diag, e->loc, "modulo is not supported for floats");
                    return lt;
                }
                if (!type_is_int(lt) || !type_is_int(rt) || !type_eq(lt, rt))
                    diag_error(c->diag, e->loc, "arithmetic operands must be same numeric types");
                return lt;
            }
            if (op == TOK_LT || op == TOK_GT || op == TOK_LE || op == TOK_GE) {
                if (type_is_float(lt) && type_is_float(rt) && type_eq(lt, rt)) return type_bool();
                if (!type_is_int(lt) || !type_is_int(rt) || !type_eq(lt, rt))
                    diag_error(c->diag, e->loc, "comparison operands must be same numeric types");
                return type_bool();
            }
            if (op == TOK_EQ || op == TOK_NE) {
                if (!type_eq(lt, rt)) diag_error(c->diag, e->loc, "equality operands must have same type");
                return type_bool();
            }
            if (op == TOK_ANDAND || op == TOK_OROR) {
                if (lt.kind != TY_BOOL || rt.kind != TY_BOOL) diag_error(c->diag, e->loc, "logical operators expect bool");
                return type_bool();
            }
            return lt;
        }
        case EXPR_ASSIGN: {
            if (e->as.assign.left->kind == EXPR_IDENT) {
                VarSym *v = scope_find(c->scope, e->as.assign.left->as.ident.name, e->as.assign.left->as.ident.len);
                if (!v) { diag_error(c->diag, e->loc, "assignment to undeclared variable"); return type_i64(); }
                if (!v->is_mut) { diag_error(c->diag, e->loc, "assignment to immutable variable"); }
                Type vt = check_expr(c, e->as.assign.value);
                if (!type_eq(v->type, vt) && !(v->type.kind==TY_I64 && vt.kind==TY_I64)) {
                    char eb[64], vb[64];
                    diag_error(c->diag, e->loc, "assignment type mismatch: expected %s, got %s",
                        type_name(v->type, vb, sizeof(vb)), type_name(vt, eb, sizeof(eb)));
                }
                return v->type;
            } else if (e->as.assign.left->kind == EXPR_DEREF) {
                Type pt = check_expr(c, e->as.assign.left->as.deref);
                Type vt = check_expr(c, e->as.assign.value);
                if (pt.kind != TY_PTR || !pt.inner) {
                    diag_error(c->diag, e->loc, "assignment through deref requires pointer type");
                } else {
                    if (!pt.ptr_mut) diag_error(c->diag, e->loc, "cannot assign through immutable pointer");
                    if (!type_eq(*pt.inner, vt)) {
                        char eb[64], vb[64];
                        diag_error(c->diag, e->loc, "assignment type mismatch: expected %s, got %s",
                            type_name(*pt.inner, vb, sizeof(vb)), type_name(vt, eb, sizeof(eb)));
                    }
                    return *pt.inner;
                }
                return type_i64();
            } else if (e->as.assign.left->kind == EXPR_INDEX) {
                Type pt = check_expr(c, e->as.assign.left->as.index.base);
                check_expr(c, e->as.assign.left->as.index.index);
                Type vt = check_expr(c, e->as.assign.value);
                if (pt.kind != TY_PTR || !pt.inner) {
                    diag_error(c->diag, e->loc, "index assignment requires pointer type");
                } else {
                    if (!pt.ptr_mut) diag_error(c->diag, e->loc, "cannot assign through immutable pointer");
                    if (!type_eq(*pt.inner, vt)) {
                        char eb[64], vb[64];
                        diag_error(c->diag, e->loc, "assignment type mismatch: expected %s, got %s",
                            type_name(*pt.inner, vb, sizeof(vb)), type_name(vt, eb, sizeof(eb)));
                    }
                    return *pt.inner;
                }
                return type_i64();
            } else if (e->as.assign.left->kind == EXPR_FIELD) {
                Type lt = check_expr(c, e->as.assign.left);
                if (!is_mutable_lvalue(c, e->as.assign.left)) {
                    diag_error(c->diag, e->loc, "cannot assign to field of immutable value");
                }
                Type vt = check_expr(c, e->as.assign.value);
                if (!type_eq(lt, vt)) {
                    char eb[64], vb[64];
                    diag_error(c->diag, e->loc, "assignment type mismatch: expected %s, got %s",
                        type_name(lt, vb, sizeof(vb)), type_name(vt, eb, sizeof(eb)));
                }
                return lt;
            } else {
                diag_error(c->diag, e->loc, "left side of assignment must be identifier");
                check_expr(c, e->as.assign.value);
                return type_i32();
            }
        }
        case EXPR_CALL:
            return check_call(c, e);
        case EXPR_CHAR:
            return type_char();
        case EXPR_STRING: {
            Type *inner = (Type*)arena_alloc(c->arena, sizeof(Type), sizeof(void*));
            *inner = type_char();
            return type_ptr(inner, false);
        }
        case EXPR_ADDR: {
            if (e->as.addr.is_mut) {
                if (!is_mutable_lvalue(c, e->as.addr.expr)) {
                    /* allow only explicit lvalue forms we can prove mutable; reject ident/field/index/deref immutable */
                    if (e->as.addr.expr->kind == EXPR_IDENT || e->as.addr.expr->kind == EXPR_FIELD || e->as.addr.expr->kind == EXPR_INDEX || e->as.addr.expr->kind == EXPR_DEREF)
                        diag_error(c->diag, e->loc, "cannot take mutable reference to immutable value");
                }
            }
            Type inner = check_expr(c, e->as.addr.expr);
            Type *copy = (Type*)arena_alloc(c->arena, sizeof(Type), sizeof(void*));
            *copy = inner;
            return type_ptr(copy, e->as.addr.is_mut);
        }
        case EXPR_DEREF: {
            Type pt = check_expr(c, e->as.deref);
            if (pt.kind == TY_PTR && pt.inner) return *pt.inner;
            diag_error(c->diag, e->loc, "cannot dereference non-pointer type");
            return type_i64();
        }
        case EXPR_FIELD: {
            /* enum variant construction: Color.Red */
            if (e->as.field.base->kind == EXPR_IDENT) {
                const char *bn=e->as.field.base->as.ident.name; size_t bl=e->as.field.base->as.ident.len;
                for (size_t i=0;i<c->sema->prog->enums.count;i++) {
                    EnumDecl *ed=c->sema->prog->enums.items[i];
                    if (name_eq(ed->name, ed->name_len, bn, bl)) {
                        /* verify variant exists */
                        for (size_t j=0;j<ed->variants.count;j++) {
                            if (name_eq(ed->variants.items[j].name, ed->variants.items[j].name_len, e->as.field.name, e->as.field.name_len)) {
                                return type_enum(ed->name, ed->name_len);
                            }
                        }
                        diag_error(c->diag, e->loc, "unknown enum variant '%.*s'", (int)e->as.field.name_len, e->as.field.name);
                        return type_enum(ed->name, ed->name_len);
                    }
                }
            }
            Type bt = check_expr(c, e->as.field.base);
            if (bt.kind == TY_STRUCT) {
                for (size_t i=0;i<c->sema->prog->structs.count;i++) {
                    StructDecl *sd=c->sema->prog->structs.items[i];
                    if (name_eq(sd->name, sd->name_len, bt.name, bt.name_len)) {
                        for (size_t j=0;j<sd->fields.count;j++) {
                            if (name_eq(sd->fields.items[j].name, sd->fields.items[j].name_len, e->as.field.name, e->as.field.name_len)) {
                                return resolve_type(c, sd->fields.items[j].type);
                            }
                        }
                        diag_error(c->diag, e->loc, "unknown field '%.*s'", (int)e->as.field.name_len, e->as.field.name);
                        return type_i32();
                    }
                }
            }
            return type_i64();
        }
        case EXPR_INDEX: {
            Type bt = check_expr(c, e->as.index.base);
            check_expr(c, e->as.index.index);
            if (bt.kind == TY_PTR && bt.inner) return *bt.inner;
            diag_error(c->diag, e->loc, "indexing requires pointer type");
            return type_i64();
        }
        case EXPR_STRUCT_LIT: {
            /* resolve struct type */
            Type st = type_struct(e->as.struct_lit.name, e->as.struct_lit.name_len);
            bool found=false;
            for (size_t i=0;i<c->sema->prog->structs.count;i++) {
                StructDecl *sd=c->sema->prog->structs.items[i];
                if (!name_eq(sd->name, sd->name_len, e->as.struct_lit.name, e->as.struct_lit.name_len)) continue;
                if (e->as.struct_lit.ns_len > 0) {
                    if (!(sd->module_len==e->as.struct_lit.ns_len && memcmp(sd->module?sd->module:"", e->as.struct_lit.ns, e->as.struct_lit.ns_len)==0)) continue;
                    if (!sd->is_pub) { diag_error(c->diag, e->loc, "struct '%.*s::%.*s' is private", (int)e->as.struct_lit.ns_len, e->as.struct_lit.ns, (int)e->as.struct_lit.name_len, e->as.struct_lit.name); return type_unknown(); }
                } else {
                    const char *curmod = (c->cur_func && c->cur_func->module) ? c->cur_func->module : "";
                    size_t curmod_len = c->cur_func ? c->cur_func->module_len : 0;
                    if (!(sd->module_len==0 || (sd->module_len==curmod_len && (curmod_len==0 || memcmp(sd->module,curmod,curmod_len)==0)))) continue;
                }
                st = type_struct(sd->name, sd->name_len); found=true; break;
            }
            if (!found && e->as.struct_lit.ns_len>0) {
                diag_error(c->diag, e->loc, "unknown struct '%.*s::%.*s'", (int)e->as.struct_lit.ns_len, e->as.struct_lit.ns, (int)e->as.struct_lit.name_len, e->as.struct_lit.name);
            }
            for (size_t i=0;i<e->as.struct_lit.fields.count;i++) {
                FieldInit *fi=&e->as.struct_lit.fields.items[i];
                Type vt = check_expr(c, fi->value);
                (void)vt;
            }
            return st;
        }
        case EXPR_CAST: {
            check_expr(c, e->as.cast.expr);
            Type t = resolve_type(c, e->as.cast.type);
            return t;
        }
        case EXPR_SIZEOF:
            return type_i64();
        case EXPR_MATCH: {
            Type mt = check_expr(c, e->as.match.expr);
            Type rt = type_void();
            bool saw_default = false;
            size_t covered = 0;
            for (size_t i=0;i<e->as.match.arms.count;i++) {
                MatchArm *a = &e->as.match.arms.items[i];
                if (a->pat.kind == PAT_IDENT && a->pat.name && (a->pat.name_len==1 && a->pat.name[0]=='_')) saw_default = true;
                if (a->pat.kind == PAT_IDENT && a->pat.name && !(a->pat.name_len==1 && a->pat.name[0]=='_')) {
                    saw_default = true;
                    push_scope(c);
                    scope_add(c, a->pat.name, a->pat.name_len, mt, false, a->pat.loc);
                    rt = check_expr(c, a->value);
                    pop_scope(c);
                } else if (a->pat.kind == PAT_ENUM_VARIANT) {
                    covered++;
                    EnumDecl *ed = NULL;
                    for (size_t ei=0; ei<c->sema->prog->enums.count; ei++) {
                        EnumDecl *cand = c->sema->prog->enums.items[ei];
                        if (!name_eq(cand->name, cand->name_len, a->pat.name, a->pat.name_len)) continue;
                        if (a->pat.ns_len > 0) {
                            if (!(cand->module_len==a->pat.ns_len && memcmp(cand->module?cand->module:"", a->pat.ns, a->pat.ns_len)==0)) continue;
                            if (!cand->is_pub) { diag_error(c->diag, a->pat.loc, "enum '%.*s::%.*s' is private", (int)a->pat.ns_len, a->pat.ns, (int)a->pat.name_len, a->pat.name); }
                        } else {
                            const char *curmod = (c->cur_func && c->cur_func->module) ? c->cur_func->module : "";
                            size_t curmod_len = c->cur_func ? c->cur_func->module_len : 0;
                            if (!(cand->module_len==0 || (cand->module_len==curmod_len && (curmod_len==0 || memcmp(cand->module,curmod,curmod_len)==0)))) continue;
                        }
                        ed=cand; break;
                    }
                    Type bind_t = type_i64();
                    if (ed) {
                        for (size_t vi=0; vi<ed->variants.count; vi++) {
                            EnumVariant *v=&ed->variants.items[vi];
                            if (name_eq(v->name,v->name_len,a->pat.variant,a->pat.variant_len)) {
                                if (v->has_payload && v->payload.count>0) bind_t = resolve_type(c, v->payload.items[0]);
                                break;
                            }
                        }
                    }
                    push_scope(c);
                    if (a->pat.has_binding) scope_add(c, a->pat.binding, a->pat.binding_len, bind_t, false, a->pat.loc);
                    rt = check_expr(c, a->value);
                    pop_scope(c);
                } else {
                    if (a->pat.kind == PAT_WILDCARD) saw_default = true;
                    rt = check_expr(c, a->value);
                }
            }
            /* basic exhaustiveness for enums */
            if (mt.kind == TY_ENUM && !saw_default) {
                EnumDecl *ed=NULL;
                for (size_t ei=0; ei<c->sema->prog->enums.count; ei++) {
                    if (name_eq(c->sema->prog->enums.items[ei]->name, c->sema->prog->enums.items[ei]->name_len, mt.name, mt.name_len)) { ed=c->sema->prog->enums.items[ei]; break; }
                }
                if (ed && covered < ed->variants.count) {
                    diag_error(c->diag, e->loc, "non-exhaustive match: %zu/%zu variants covered (add '_' arm)", covered, ed->variants.count);
                }
            }
            return rt;
        }
        case EXPR_BLOCK: {
            // block expression
            for(size_t i=0;i<e->as.block.count;i++) check_stmt(c, e->as.block.items[i]);
            if (e->as.block.tail) return check_expr(c, e->as.block.tail);
            return type_void();
        }
        default:
            return type_i32();
    }
    return type_i32();
}

static void check_stmt(Ctx *c, Stmt *s);

static Type check_block(Ctx *c, Block *b, Type expected_tail) {
    push_scope(c);
    for (size_t i = 0; i < b->count; i++) check_stmt(c, b->items[i]);
    Type tail_t = type_void();
    if (b->tail) {
        tail_t = check_expr(c, b->tail);
        if (expected_tail.kind != TY_VOID && !type_eq(tail_t, expected_tail)) {
            char eb[64], gb[64];
            diag_error(c->diag, b->tail->loc, "tail expression type mismatch: expected %s, got %s",
                type_name(expected_tail, eb, sizeof(eb)), type_name(tail_t, gb, sizeof(gb)));
        }
    }
    pop_scope(c);
    return tail_t;
}

static void check_stmt(Ctx *c, Stmt *s) {
    switch (s->kind) {
        case STMT_LET: {
            Type decl_t = resolve_type(c, s->as.let.type);
            if (decl_t.kind == TY_VOID) diag_error(c->diag, s->loc, "variable cannot have void type");
            if (s->as.let.init) {
                Type it = check_expr(c, s->as.let.init);
                if (!type_eq(decl_t, it)) {
                    char db[64], ib[64];
                    diag_error(c->diag, s->loc, "initializer type mismatch: expected %s, got %s",
                        type_name(decl_t, db, sizeof(db)), type_name(it, ib, sizeof(ib)));
                }
            } else {
                diag_error(c->diag, s->loc, "variable '%.*s' must be initialized", (int)s->as.let.name_len, s->as.let.name);
            }
            scope_add(c, s->as.let.name, s->as.let.name_len, decl_t, s->as.let.is_mut, s->loc);
            break;
        }
        case STMT_EXPR:
            check_expr(c, s->as.expr);
            break;
        case STMT_RETURN: {
            Type rt = type_void();
            if (s->as.ret) rt = check_expr(c, s->as.ret);
            Type expected = resolve_type(c, c->cur_func->ret_type);
            if (!type_eq(rt, expected)) {
                char eb[64], gb[64];
                diag_error(c->diag, s->loc, "return type mismatch: expected %s, got %s",
                    type_name(expected, eb, sizeof(eb)), type_name(rt, gb, sizeof(gb)));
            }
            break;
        }
        case STMT_IF: {
            Type ct = check_expr(c, s->as.ifs.cond);
            if (ct.kind != TY_BOOL) diag_error(c->diag, s->as.ifs.cond->loc, "if condition must be bool");
            push_scope(c);
            for (size_t i = 0; i < s->as.ifs.then_block.count; i++) check_stmt(c, s->as.ifs.then_block.items[i]);
            if (s->as.ifs.then_block.tail) {
                // tail in if-statement block is not allowed as value; treat as error for MVP
                diag_error(c->diag, s->as.ifs.then_block.tail->loc, "tail expression is not allowed in if statement block (use return or assignment)");
            }
            pop_scope(c);
            if (s->as.ifs.has_else) {
                push_scope(c);
                for (size_t i = 0; i < s->as.ifs.else_block.count; i++) check_stmt(c, s->as.ifs.else_block.items[i]);
                if (s->as.ifs.else_block.tail) {
                    diag_error(c->diag, s->as.ifs.else_block.tail->loc, "tail expression is not allowed in if statement block (use return or assignment)");
                }
                pop_scope(c);
            }
            break;
        }
        case STMT_WHILE: {
            Type ct = check_expr(c, s->as.wh.cond);
            if (ct.kind != TY_BOOL) diag_error(c->diag, s->as.wh.cond->loc, "while condition must be bool");
            push_scope(c);
            for (size_t i = 0; i < s->as.wh.body.count; i++) check_stmt(c, s->as.wh.body.items[i]);
            if (s->as.wh.body.tail) {
                diag_error(c->diag, s->as.wh.body.tail->loc, "tail expression is not allowed in while body (use return or assignment)");
            }
            pop_scope(c);
            break;
        }
        case STMT_BLOCK: {
            check_block(c, &s->as.block, type_void());
            break;
        }
        case STMT_BREAK:
        case STMT_CONTINUE:
            break;
    }
}

static void check_func_instance(Sema *s, FuncInstance *inst) {
    if (inst->decl->is_extern || !inst->decl->has_body) return;
    Ctx c;
    memset(&c, 0, sizeof(c));
    c.arena = s->arena;
    c.diag = s->diag;
    c.sema = s;
    c.cur_func = inst->decl;
    c.cur_inst = inst;
    c.type_args = inst->args;
    c.type_arg_count = inst->arg_count;
    push_scope(&c);

    // params
    for (size_t i = 0; i < inst->decl->params.count; i++) {
        Param *p = &inst->decl->params.items[i];
        Type pt = resolve_type(&c, p->type);
        if (pt.kind == TY_VOID) diag_error(c.diag, p->loc, "parameter '%.*s' cannot be void", (int)p->name_len, p->name);
        scope_add(&c, p->name, p->name_len, pt, false, p->loc); // params immutable in MVP
    }

    Type ret_t = resolve_type(&c, inst->decl->ret_type);

    // body
    for (size_t i = 0; i < inst->decl->body.count; i++) check_stmt(&c, inst->decl->body.items[i]);
    if (inst->decl->body.tail) {
        Type tt = check_expr(&c, inst->decl->body.tail);
        if (ret_t.kind == TY_VOID) {
            if (tt.kind != TY_VOID) diag_error(c.diag, inst->decl->body.tail->loc, "void function cannot return a value");
        } else if (!type_eq(tt, ret_t)) {
            char eb[64], gb[64];
            diag_error(c.diag, inst->decl->body.tail->loc, "tail expression type mismatch: expected %s, got %s",
                type_name(ret_t, eb, sizeof(eb)), type_name(tt, gb, sizeof(gb)));
        }
    } else {
        // no tail: for non-void function, require returns (simple check: allow if void)
        if (ret_t.kind != TY_VOID) {
            // basic check: see if last stmt is return
            bool ends_with_return = false;
            if (inst->decl->body.count > 0) {
                Stmt *last = inst->decl->body.items[inst->decl->body.count - 1];
                ends_with_return = (last->kind == STMT_RETURN);
            }
            if (!ends_with_return) {
                diag_error(c.diag, inst->decl->loc, "non-void function '%.*s' must end with a tail expression or return",
                    (int)inst->decl->name_len, inst->decl->name);
            }
        }
    }

    pop_scope(&c);
}

void sema_init(Sema *s, Arena *arena, Diag *diag, Program *prog) {
    memset(s, 0, sizeof(*s));
    s->arena = arena;
    s->diag = diag;
    s->prog = prog;
}

bool sema_analyze(Sema *s) {
    // collect non-generic functions as instances
    bool has_main = false;
    for (size_t i = 0; i < s->prog->funcs.count; i++) {
        FuncDecl *f = s->prog->funcs.items[i];
        // check duplicate names (simple)
        for (size_t j = 0; j < i; j++) {
            FuncDecl *o = s->prog->funcs.items[j];
            if (name_eq(f->name, f->name_len, o->name, o->name_len)) {
                diag_error(s->diag, f->loc, "duplicate function '%.*s'", (int)f->name_len, f->name);
            }
        }
        if (name_eq(f->name, f->name_len, "main", 4)) has_main = true;
        if (!f->is_generic && !f->is_extern) {
            char *mangled = arena_strdup(s->arena, f->name, f->name_len);
            add_instance(s, f, NULL, 0, mangled);
        }
    }
    if (!has_main) {
        diag_errorf(s->diag, "no 'main' function found");
    }

    // check instances; generic instantiations may be appended while checking
    for (size_t i = 0; i < s->instances.count; i++) {
        check_func_instance(s, &s->instances.items[i]);
    }

    // basic main signature check
    for (size_t i = 0; i < s->instances.count; i++) {
        FuncInstance *it = &s->instances.items[i];
        if (name_eq(it->name, it->name_len, "main", 4) && !it->is_generic_inst) {
            if (it->decl->params.count != 0) diag_error(s->diag, it->decl->loc, "'main' must take no parameters");
            // allow i32 or void
            Ctx tmp; memset(&tmp,0,sizeof(tmp)); tmp.arena=s->arena; tmp.diag=s->diag; tmp.sema=s; tmp.cur_func=it->decl;
            Type rt = resolve_type(&tmp, it->decl->ret_type);
            if (!(rt.kind == TY_I32 || rt.kind == TY_VOID || rt.kind == TY_I64)) {
                diag_error(s->diag, it->decl->loc, "'main' must return i32 or void");
            }
        }
    }

    return !diag_has_errors(s->diag);
}
