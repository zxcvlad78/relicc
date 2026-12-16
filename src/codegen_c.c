#include "codegen_c.h"
#include <string.h>
#include <ctype.h>

static const FuncDecl *g_cur_decl = NULL;
static Type *g_type_args = NULL;
static size_t g_type_arg_count = 0;

static bool c_name_eq(const char *a, size_t al, const char *b, size_t bl) {
    return al == bl && (al == 0 || memcmp(a, b, al) == 0);
}

static void emit_resolved_name_type(FILE *out, Type t) {
    switch (t.kind) {
        case TY_I8: fprintf(out, "int8_t"); return;
        case TY_I16: fprintf(out, "int16_t"); return;
        case TY_I32: fprintf(out, "int32_t"); return;
        case TY_I64: fprintf(out, "int64_t"); return;
        case TY_U8: fprintf(out, "uint8_t"); return;
        case TY_U16: fprintf(out, "uint16_t"); return;
        case TY_U32: fprintf(out, "uint32_t"); return;
        case TY_U64: fprintf(out, "uint64_t"); return;
        case TY_ISIZE: fprintf(out, "intptr_t"); return;
        case TY_USIZE: fprintf(out, "uintptr_t"); return;
        case TY_BOOL: fprintf(out, "bool"); return;
        case TY_CHAR: fprintf(out, "char"); return;
        case TY_VOID: fprintf(out, "void"); return;
        case TY_F32: fprintf(out, "float"); return;
        case TY_F64: fprintf(out, "double"); return;
        case TY_STRUCT:
        case TY_ENUM:
            fprintf(out, "%.*s", (int)t.name_len, t.name ? t.name : "");
            return;
        case TY_PTR:
            if (t.inner) { emit_resolved_name_type(out, *t.inner); fprintf(out, "*"); }
            else fprintf(out, "void*");
            return;
        default:
            fprintf(out, "int32_t"); return;
    }
}

static void emit_type(FILE *out, TypeRef t) {
    if (t.is_ptr) {
        /* map void* (represented as *mut u8) to C void* for better FFI compat */
        if (t.inner && !t.inner->is_ptr && t.inner->name_len == 2 && memcmp(t.inner->name, "u8", 2) == 0) {
            fprintf(out, "void*");
            return;
        }
        emit_type(out, *t.inner);
        fprintf(out, "*");
        return;
    }
    /* generic param substitution */
    if (g_cur_decl && g_cur_decl->is_generic && g_type_args) {
        for (size_t i = 0; i < g_cur_decl->generic_params.count && i < g_type_arg_count; i++) {
            GenericParam *gp = &g_cur_decl->generic_params.items[i];
            if (c_name_eq(t.name, t.name_len, gp->name, gp->name_len)) {
                emit_resolved_name_type(out, g_type_args[i]);
                return;
            }
        }
    }
    if (t.name_len == 3 && memcmp(t.name, "i32", 3) == 0) { fprintf(out, "int32_t"); return; }
    if (t.name_len == 3 && memcmp(t.name, "i64", 3) == 0) { fprintf(out, "int64_t"); return; }
    if (t.name_len == 2 && memcmp(t.name, "i8", 2) == 0) { fprintf(out, "int8_t"); return; }
    if (t.name_len == 3 && memcmp(t.name, "i16", 3) == 0) { fprintf(out, "int16_t"); return; }
    if (t.name_len == 2 && memcmp(t.name, "u8", 2) == 0) { fprintf(out, "uint8_t"); return; }
    if (t.name_len == 3 && memcmp(t.name, "u16", 3) == 0) { fprintf(out, "uint16_t"); return; }
    if (t.name_len == 3 && memcmp(t.name, "u32", 3) == 0) { fprintf(out, "uint32_t"); return; }
    if (t.name_len == 3 && memcmp(t.name, "u64", 3) == 0) { fprintf(out, "uint64_t"); return; }
    if (t.name_len == 5 && memcmp(t.name, "isize", 5) == 0) { fprintf(out, "intptr_t"); return; }
    if (t.name_len == 5 && memcmp(t.name, "usize", 5) == 0) { fprintf(out, "uintptr_t"); return; }
    if (t.name_len == 4 && memcmp(t.name, "bool", 4) == 0) { fprintf(out, "bool"); return; }
    if (t.name_len == 4 && memcmp(t.name, "char", 4) == 0) { fprintf(out, "char"); return; }
    if (t.name_len == 4 && memcmp(t.name, "void", 4) == 0) { fprintf(out, "void"); return; }
    if (t.name_len == 3 && memcmp(t.name, "f32", 3) == 0) { fprintf(out, "float"); return; }
    if (t.name_len == 3 && memcmp(t.name, "f64", 3) == 0) { fprintf(out, "double"); return; }
    fprintf(out, "%.*s", (int)t.name_len, t.name);
}

static void emit_expr(FILE *out, Expr *e);

static void emit_block(FILE *out, Block *b, int ind, bool as_func_body, TypeRef *ret_type) {
    (void)ret_type;
    fprintf(out, "{\n");
    for (size_t i = 0; i < b->count; i++) {
        Stmt *s = b->items[i];
        for (int k=0;k<ind+1;k++) fprintf(out, "  ");
        switch (s->kind) {
            case STMT_LET:
                if (s->as.let.is_mut) {
                    emit_type(out, s->as.let.type);
                    fprintf(out, " %.*s", (int)s->as.let.name_len, s->as.let.name);
                } else {
                    /* const in C sense not necessary; just emit normal var */
                    emit_type(out, s->as.let.type);
                    fprintf(out, " %.*s", (int)s->as.let.name_len, s->as.let.name);
                }
                if (s->as.let.init) { fprintf(out, " = "); emit_expr(out, s->as.let.init); }
                fprintf(out, ";\n");
                break;
            case STMT_EXPR:
                emit_expr(out, s->as.expr); fprintf(out, ";\n"); break;
            case STMT_RETURN:
                if (s->as.ret) { fprintf(out, "return "); emit_expr(out, s->as.ret); fprintf(out, ";\n"); }
                else fprintf(out, "return;\n");
                break;
            case STMT_IF:
                fprintf(out, "if ("); emit_expr(out, s->as.ifs.cond); fprintf(out, ") ");
                emit_block(out, &s->as.ifs.then_block, ind+1, false, NULL);
                if (s->as.ifs.has_else) {
                    for (int k=0;k<ind+1;k++) fprintf(out, "  ");
                    fprintf(out, "else ");
                    /* if else block contains a single if stmt, emit nicely */
                    if (s->as.ifs.else_block.count == 1 && s->as.ifs.else_block.items[0]->kind == STMT_IF) {
                        /* emit as else if */
                        Stmt *inner = s->as.ifs.else_block.items[0];
                        fprintf(out, "if ("); emit_expr(out, inner->as.ifs.cond); fprintf(out, ") ");
                        emit_block(out, &inner->as.ifs.then_block, ind+1, false, NULL);
                        if (inner->as.ifs.has_else) {
                            for (int k=0;k<ind+1;k++) fprintf(out, "  ");
                            fprintf(out, "else ");
                            emit_block(out, &inner->as.ifs.else_block, ind+1, false, NULL);
                        }
                    } else {
                        emit_block(out, &s->as.ifs.else_block, ind+1, false, NULL);
                    }
                }
                break;
            case STMT_WHILE:
                fprintf(out, "while ("); emit_expr(out, s->as.wh.cond); fprintf(out, ") ");
                emit_block(out, &s->as.wh.body, ind+1, false, NULL);
                break;
            case STMT_BLOCK:
                emit_block(out, &s->as.block, ind+1, false, NULL);
                break;
            case STMT_BREAK:
                fprintf(out, "break;\n"); break;
            case STMT_CONTINUE:
                fprintf(out, "continue;\n"); break;
        }
    }
    if (b->tail) {
        for (int k=0;k<ind+1;k++) fprintf(out, "  ");
        if (as_func_body) {
            /* if void return type, just expr; else return expr */
            /* we don't know type here easily; check ret_type */
            bool is_void = ret_type && ret_type->name_len==4 && memcmp(ret_type->name,"void",4)==0 && !ret_type->is_ptr;
            if (is_void) { emit_expr(out, b->tail); fprintf(out, ";\n"); }
            else { fprintf(out, "return "); emit_expr(out, b->tail); fprintf(out, ";\n"); }
        } else {
            emit_expr(out, b->tail); fprintf(out, ";\n");
        }
    }
    for (int k=0;k<ind;k++) fprintf(out, "  ");
    fprintf(out, "}\n");
}

static void emit_match_expr(FILE *out, Expr *e) {
    /* GNU statement expression (works with gcc/clang) */
    /* pick a type exemplar arm value that doesn't reference pattern bindings */
    size_t type_arm = (size_t)-1;
    for (size_t i=0;i<e->as.match.arms.count;i++) {
        MatchArm *ta=&e->as.match.arms.items[i];
        bool uses_binding = false;
        if (ta->pat.kind==PAT_ENUM_VARIANT && ta->pat.has_binding) {
            Expr *v = ta->value;
            if (v->kind == EXPR_IDENT && v->as.ident.len==ta->pat.binding_len && memcmp(v->as.ident.name, ta->pat.binding, ta->pat.binding_len)==0) uses_binding = true;
            if (v->kind == EXPR_FIELD && v->as.field.base->kind == EXPR_IDENT) {
                Expr *b = v->as.field.base;
                if (b->as.ident.len==ta->pat.binding_len && memcmp(b->as.ident.name, ta->pat.binding, ta->pat.binding_len)==0) uses_binding = true;
            }
            /* also handle call/match etc. that may reference binding: be conservative */
            if (v->kind == EXPR_CALL || v->kind == EXPR_MATCH || v->kind == EXPR_BLOCK || v->kind == EXPR_BINARY || v->kind == EXPR_UNARY) uses_binding = true;
        }
        if (uses_binding) continue;
        type_arm = i; break;
    }
    fprintf(out, "({ __typeof__(");
    if (type_arm != (size_t)-1) emit_expr(out, e->as.match.arms.items[type_arm].value);
    else if (e->as.match.arms.count > 0) emit_expr(out, e->as.match.arms.items[0].value);
    else fprintf(out, "0");
    fprintf(out, ") __relic_match_res = {0}; ");
    fprintf(out, "/* match */ ");
    /* We need to bind the matched expression */
    /* Simple lowering: compare against patterns */
    for (size_t i=0;i<e->as.match.arms.count;i++) {
        MatchArm *a=&e->as.match.arms.items[i];
        if (i==0) {
            if (a->pat.kind==PAT_WILDCARD || (a->pat.kind==PAT_IDENT && !(a->pat.name_len==1 && a->pat.name[0]=='_'))) { /* default */ }
            else fprintf(out, "if (");
        } else {
            if (a->pat.kind==PAT_WILDCARD || (a->pat.kind==PAT_IDENT && !(a->pat.name_len==1 && a->pat.name[0]=='_'))) fprintf(out, "else { ");
            else fprintf(out, "else if (");
        }
        if (a->pat.kind==PAT_WILDCARD) {
            if (i==0) { /* unreachable default-first */ }
            fprintf(out, "__relic_match_res = "); emit_expr(out, a->value); fprintf(out, "; ");
            fprintf(out, "} ");
            continue;
        }
        if (a->pat.kind==PAT_INT) {
            emit_expr(out, e->as.match.expr); fprintf(out, " == %lld) { __relic_match_res = ", a->pat.int_value);
            emit_expr(out, a->value); fprintf(out, "; } ");
            continue;
        }
        if (a->pat.kind==PAT_BOOL) {
            emit_expr(out, e->as.match.expr); fprintf(out, " == %s) { __relic_match_res = ", a->pat.bool_value?"true":"false");
            emit_expr(out, a->value); fprintf(out, "; } ");
            continue;
        }
        if (a->pat.kind==PAT_ENUM_VARIANT) {
            fprintf(out, "("); emit_expr(out, e->as.match.expr); fprintf(out, ").tag == %.*s_%.*s_TAG) { ", (int)a->pat.name_len,a->pat.name,(int)a->pat.variant_len,a->pat.variant);
            if (a->pat.has_binding) {
                /* bind payload _0 */
                fprintf(out, "__auto_type %.*s = (", (int)a->pat.binding_len, a->pat.binding);
                emit_expr(out, e->as.match.expr);
                fprintf(out, ").data.%.*s._0; ", (int)a->pat.variant_len, a->pat.variant);
            }
            fprintf(out, "__relic_match_res = "); emit_expr(out, a->value); fprintf(out, "; } ");
            continue;
        }
        if (a->pat.kind==PAT_IDENT) {
            /* bind name (catch-all) */
            if (i==0) fprintf(out, "{ ");
            fprintf(out, "__relic_match_res = "); emit_expr(out, a->value); fprintf(out, "; ");
            fprintf(out, "} ");
            continue;
        }
    }
    fprintf(out, "__relic_match_res; })");
}

static void emit_expr(FILE *out, Expr *e) {
    switch (e->kind) {
        case EXPR_INT: fprintf(out, "%lld", e->as.int_lit); break;
        case EXPR_FLOAT: {
            char buf[64]; snprintf(buf, sizeof(buf), "%.17g", e->as.float_lit.value);
            /* ensure it's a float literal in C (not integer) */
            if (!strchr(buf,'.') && !strchr(buf,'e') && !strchr(buf,'E')) { fprintf(out, "%s.0%s", buf, e->as.float_lit.is_f32?"f":""); }
            else fprintf(out, "%s%s", buf, e->as.float_lit.is_f32?"f":"");
            break;
        }
        case EXPR_BOOL: fprintf(out, "%s", e->as.bool_lit ? "true" : "false"); break;
        case EXPR_CHAR: fprintf(out, "'%c'", (char)e->as.int_lit); break;
        case EXPR_STRING: fprintf(out, "%.*s", (int)e->as.str.len, e->as.str.value); break;
        case EXPR_IDENT: fprintf(out, "%.*s", (int)e->as.ident.len, e->as.ident.name); break;
        case EXPR_GROUP: fprintf(out, "("); emit_expr(out, e->as.group); fprintf(out, ")"); break;
        case EXPR_UNARY:
            if (e->as.unary.op.kind == TOK_MINUS) { fprintf(out, "-("); emit_expr(out, e->as.unary.right); fprintf(out, ")"); }
            else if (e->as.unary.op.kind == TOK_BANG) { fprintf(out, "!("); emit_expr(out, e->as.unary.right); fprintf(out, ")"); }
            else { emit_expr(out, e->as.unary.right); }
            break;
        case EXPR_BINARY:
            fprintf(out, "("); emit_expr(out, e->as.binary.left);
            switch (e->as.binary.op.kind) {
                case TOK_PLUS: fprintf(out, " + "); break; case TOK_MINUS: fprintf(out, " - "); break;
                case TOK_STAR: fprintf(out, " * "); break; case TOK_SLASH: fprintf(out, " / "); break;
                case TOK_PERCENT: fprintf(out, " %% "); break;
                case TOK_EQ: fprintf(out, " == "); break; case TOK_NE: fprintf(out, " != "); break;
                case TOK_LT: fprintf(out, " < "); break; case TOK_GT: fprintf(out, " > "); break;
                case TOK_LE: fprintf(out, " <= "); break; case TOK_GE: fprintf(out, " >= "); break;
                case TOK_ANDAND: fprintf(out, " && "); break; case TOK_OROR: fprintf(out, " || "); break;
                default: fprintf(out, " ? "); break;
            }
            emit_expr(out, e->as.binary.right); fprintf(out, ")"); break;
        case EXPR_ASSIGN:
            emit_expr(out, e->as.assign.left); fprintf(out, " = "); emit_expr(out, e->as.assign.value); break;
        case EXPR_CALL:
            if (e->as.call.callee->kind == EXPR_FIELD && e->as.call.callee->as.field.base->kind == EXPR_IDENT) {
                /* enum variant constructor: Option.Some(x) */
                const char *en = e->as.call.callee->as.field.base->as.ident.name;
                int enl = (int)e->as.call.callee->as.field.base->as.ident.len;
                const char *vn = e->as.call.callee->as.field.name;
                int vnl = (int)e->as.call.callee->as.field.name_len;
                fprintf(out, "(%.*s){.tag=%.*s_%.*s_TAG, .data.%.*s={", enl,en, enl,en, vnl,vn, vnl,vn);
                for (size_t i=0;i<e->as.call.args.count;i++){ if(i) fprintf(out,", "); fprintf(out,"._%zu=",i); emit_expr(out, e->as.call.args.items[i]); }
                fprintf(out, "}}");
            } else {
                fprintf(out, "%.*s(", (int)e->as.call.callee->as.ident.len, e->as.call.callee->as.ident.name);
                for (size_t i=0;i<e->as.call.args.count;i++){ if(i) fprintf(out,", "); emit_expr(out, e->as.call.args.items[i]); }
                fprintf(out, ")");
            }
            break;
        case EXPR_FIELD:
            if (e->as.field.base->kind == EXPR_IDENT) {
                char c0 = e->as.field.base->as.ident.name[0];
                if (c0 >= 'A' && c0 <= 'Z') {
                    /* enum variant no-payload constructor */
                    fprintf(out, "(%.*s){.tag=%.*s_%.*s_TAG}", (int)e->as.field.base->as.ident.len, e->as.field.base->as.ident.name,
                        (int)e->as.field.base->as.ident.len, e->as.field.base->as.ident.name,
                        (int)e->as.field.name_len, e->as.field.name);
                } else {
                    emit_expr(out, e->as.field.base); fprintf(out, ".%.*s", (int)e->as.field.name_len, e->as.field.name);
                }
            } else {
                emit_expr(out, e->as.field.base); fprintf(out, ".%.*s", (int)e->as.field.name_len, e->as.field.name);
            }
            break;
        case EXPR_DEREF:
            fprintf(out, "(*"); emit_expr(out, e->as.deref); fprintf(out, ")"); break;
        case EXPR_ADDR:
            fprintf(out, "(&"); emit_expr(out, e->as.addr.expr); fprintf(out, ")"); break;
        case EXPR_INDEX:
            emit_expr(out, e->as.index.base); fprintf(out, "["); emit_expr(out, e->as.index.index); fprintf(out, "]"); break;
        case EXPR_CAST:
            fprintf(out, "(("); emit_type(out, e->as.cast.type); fprintf(out, ")"); emit_expr(out, e->as.cast.expr); fprintf(out, ")"); break;
        case EXPR_SIZEOF:
            fprintf(out, "sizeof("); emit_type(out, e->as.sizeof_type); fprintf(out, ")"); break;
        case EXPR_STRUCT_LIT: {
            fprintf(out, "(%.*s){ ", (int)e->as.struct_lit.name_len, e->as.struct_lit.name);
            for (size_t i=0;i<e->as.struct_lit.fields.count;i++) {
                if(i) fprintf(out,", ");
                fprintf(out, ".%.*s = ", (int)e->as.struct_lit.fields.items[i].name_len, e->as.struct_lit.fields.items[i].name);
                emit_expr(out, e->as.struct_lit.fields.items[i].value);
            }
            fprintf(out, " }"); break;
        }
        case EXPR_MATCH:
            emit_match_expr(out, e); break;
        case EXPR_BLOCK: {
            fprintf(out, "({ ");
            for (size_t i=0;i<e->as.block.count;i++) {
                Stmt *s=e->as.block.items[i];
                switch(s->kind){
                    case STMT_LET: emit_type(out,s->as.let.type); fprintf(out," %.*s",(int)s->as.let.name_len,s->as.let.name); if(s->as.let.init){fprintf(out," = "); emit_expr(out,s->as.let.init);} fprintf(out,"; "); break;
                    case STMT_EXPR: emit_expr(out,s->as.expr); fprintf(out,"; "); break;
                    case STMT_RETURN: if(s->as.ret){fprintf(out,"__relic_match_res = "); emit_expr(out,s->as.ret); fprintf(out,"; ");} fprintf(out,"/*return*/; "); break;
                    default: break;
                }
            }
            if (e->as.block.tail) { emit_expr(out, e->as.block.tail); fprintf(out, "; "); }
            else fprintf(out, "0; ");
            fprintf(out, "})"); break;
        }
        default:
            fprintf(out, "0"); break;
    }
}

bool codegen_c_emit(FILE *out, Program *prog, Sema *sema) {
    (void)sema;
    fprintf(out, "#include <stdint.h>\n#include <stdbool.h>\n#include <stddef.h>\n\n");

    /* structs */
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *s = prog->structs.items[i];
        fprintf(out, "typedef struct %.*s %.*s;\n", (int)s->name_len, s->name, (int)s->name_len, s->name);
    }
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *s = prog->structs.items[i];
        fprintf(out, "struct %.*s {\n", (int)s->name_len, s->name);
        for (size_t j=0;j<s->fields.count;j++) {
            fprintf(out, "  "); emit_type(out, s->fields.items[j].type);
            fprintf(out, " %.*s;\n", (int)s->fields.items[j].name_len, s->fields.items[j].name);
        }
        fprintf(out, "};\n\n");
    }

    /* enums - always tagged struct for uniform match/codegen */
    for (size_t i=0;i<prog->enums.count;i++) {
        EnumDecl *e = prog->enums.items[i];
        fprintf(out, "typedef struct %.*s { int tag; union { int _dummy; ", (int)e->name_len, e->name);
        for(size_t j=0;j<e->variants.count;j++){
            EnumVariant *v=&e->variants.items[j];
            if (v->has_payload && v->payload.count>0) {
                fprintf(out, "struct { ");
                for(size_t k=0;k<v->payload.count;k++){ emit_type(out, v->payload.items[k]); fprintf(out, " _%zu; ", k); }
                fprintf(out, "} %.*s; ", (int)v->name_len, v->name);
            }
        }
        fprintf(out, "} data; } %.*s;\n", (int)e->name_len, e->name);
        fprintf(out, "enum {\n");
        for(size_t j=0;j<e->variants.count;j++) fprintf(out, "  %.*s_%.*s_TAG%s\n", (int)e->name_len,e->name,(int)e->variants.items[j].name_len,e->variants.items[j].name,(j+1<e->variants.count)?",":"");
        fprintf(out, "};\n\n");
    }

    /* function prototypes */
    for (size_t i=0;i<prog->funcs.count;i++) {
        FuncDecl *f = prog->funcs.items[i];
        if (f->is_generic) continue;
        if (f->is_extern) continue; /* extern decls: emit as extern */
    }
    for (size_t i=0;i<prog->funcs.count;i++) {
        FuncDecl *f = prog->funcs.items[i];
        if (f->is_generic) continue;
        if (f->is_extern) {
            fprintf(out, "extern "); emit_type(out, f->ret_type); fprintf(out, " %.*s(", (int)f->name_len, f->name);
            for (size_t j=0;j<f->params.count;j++){ if(j) fprintf(out,", "); emit_type(out,f->params.items[j].type); fprintf(out," %.*s",(int)f->params.items[j].name_len,f->params.items[j].name); }
            if (f->is_variadic) { fprintf(out, "%s...", f->params.count ? ", " : ""); }
            fprintf(out, ");\n");
        }
    }
    for (size_t i=0;i<prog->funcs.count;i++) {
        FuncDecl *f = prog->funcs.items[i];
        if (f->is_generic) continue;
        if (f->is_extern) continue;
        emit_type(out, f->ret_type); fprintf(out, " %.*s(", (int)f->name_len, f->name);
        for (size_t j=0;j<f->params.count;j++){ if(j) fprintf(out,", "); emit_type(out,f->params.items[j].type); fprintf(out," %.*s",(int)f->params.items[j].name_len,f->params.items[j].name); }
        fprintf(out, ");\n");
    }
    /* generic instantiation prototypes */
    for (size_t i=0; sema && i<sema->instances.count; i++) {
        FuncInstance *inst = &sema->instances.items[i];
        if (!inst->is_generic_inst) continue;
        if (!inst->decl || inst->decl->is_extern) continue;
        g_cur_decl = inst->decl; g_type_args = inst->args; g_type_arg_count = inst->arg_count;
        emit_type(out, inst->decl->ret_type); fprintf(out, " %s(", inst->mangled ? inst->mangled : "");
        for (size_t j=0;j<inst->decl->params.count;j++){ if(j) fprintf(out,", "); emit_type(out,inst->decl->params.items[j].type); fprintf(out," %.*s",(int)inst->decl->params.items[j].name_len,inst->decl->params.items[j].name); }
        fprintf(out, ");\n");
        g_cur_decl = NULL; g_type_args = NULL; g_type_arg_count = 0;
    }
    fprintf(out, "\n");

    /* function bodies */
    for (size_t i=0;i<prog->funcs.count;i++) {
        FuncDecl *f = prog->funcs.items[i];
        if (f->is_generic || f->is_extern || !f->has_body) continue;
        g_cur_decl = NULL; g_type_args = NULL; g_type_arg_count = 0;
        emit_type(out, f->ret_type); fprintf(out, " %.*s(", (int)f->name_len, f->name);
        for (size_t j=0;j<f->params.count;j++){ if(j) fprintf(out,", "); emit_type(out,f->params.items[j].type); fprintf(out," %.*s",(int)f->params.items[j].name_len,f->params.items[j].name); }
        fprintf(out, ") ");
        emit_block(out, &f->body, 0, true, &f->ret_type);
        fprintf(out, "\n");
    }
    /* generic instantiation bodies */
    for (size_t i=0; sema && i<sema->instances.count; i++) {
        FuncInstance *inst = &sema->instances.items[i];
        if (!inst->is_generic_inst) continue;
        if (!inst->decl || inst->decl->is_extern || !inst->decl->has_body) continue;
        g_cur_decl = inst->decl; g_type_args = inst->args; g_type_arg_count = inst->arg_count;
        emit_type(out, inst->decl->ret_type); fprintf(out, " %s(", inst->mangled ? inst->mangled : "");
        for (size_t j=0;j<inst->decl->params.count;j++){ if(j) fprintf(out,", "); emit_type(out,inst->decl->params.items[j].type); fprintf(out," %.*s",(int)inst->decl->params.items[j].name_len,inst->decl->params.items[j].name); }
        fprintf(out, ") ");
        emit_block(out, &inst->decl->body, 0, true, &inst->decl->ret_type);
        fprintf(out, "\n");
        g_cur_decl = NULL; g_type_args = NULL; g_type_arg_count = 0;
    }

    return true;
}
