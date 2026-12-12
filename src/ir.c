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

static int gen_call(IRCtx *c, Expr *e) {
    // args
    size_t n = e->as.call.args.count;
    int *args = NULL;
    if (n > 0) {
        args = (int *)arena_alloc(c->arena, n * sizeof(int), sizeof(void *));
        for (size_t i = 0; i < n; i++) {
            Expr *a = e->as.call.args.items[i];
            if (a->kind == EXPR_IDENT) {
                Local *loc = find_local(c, a->as.ident.name, a->as.ident.len);
                if (loc && loc->is_struct) {
                    StructDecl *sd2 = find_struct(c->prog, loc->type_name, loc->type_name_len);
                    int base_slot = loc->slot;
                    if (sd2 && sd2->fields.count>0) base_slot = loc->slot + (int)(sd2->fields.count - 1);
                    int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_ADDR_LOCAL; ins.dst=t; ins.a=base_slot; emit(c,ins);
                    args[i]=t; continue;
                }
                if (loc && loc->type_name) {
                    EnumDecl *ed2 = find_enum(c->prog, loc->type_name, loc->type_name_len);
                    if (ed2 && enum_has_payload(ed2)) {
                        int payload_slots=1;
                        for(size_t vi=0;vi<ed2->variants.count;vi++){ EnumVariant *vv=&ed2->variants.items[vi]; if(vv->has_payload && vv->payload.count>0){ TypeRef tr=vv->payload.items[0]; StructDecl *psd=(!tr.is_ptr&&tr.name)?find_struct(c->prog,tr.name,tr.name_len):NULL; if(psd && (int)psd->fields.count>payload_slots) payload_slots=(int)psd->fields.count; } }
                        int base_slot = loc->slot + payload_slots;
                        int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_ADDR_LOCAL; ins.dst=t; ins.a=base_slot; emit(c,ins);
                        args[i]=t; continue;
                    }
                }
            }
            args[i] = gen_expr(c, a);
        }
    }
    int dst = new_temp(c);
    IRInst ins; memset(&ins, 0, sizeof(ins));
    ins.op = IR_OP_CALL;
    ins.dst = dst;
    ins.call_name = arena_strdup(c->arena, e->as.call.callee->as.ident.name, e->as.call.callee->as.ident.len);
    ins.args = args;
    ins.arg_count = n;
    emit(c, ins);
    return dst;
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

static int gen_expr(IRCtx *c, Expr *e) {
    switch (e->kind) {
        case EXPR_INT: {
            int t = new_temp(c);
            IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_IMM; ins.dst=t; ins.imm=e->as.int_lit;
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
            int val = gen_expr(c, e->as.assign.value);
            if (e->as.assign.left->kind == EXPR_IDENT) {
                Local *loc = find_local(c, e->as.assign.left->as.ident.name, e->as.assign.left->as.ident.len);
                if (loc) {
                    IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_LOCAL; ins.a=loc->slot; ins.b=val; emit(c,ins);
                }
                return val;
            }
            if (e->as.assign.left->kind == EXPR_DEREF) {
                int addr = gen_expr(c, e->as.assign.left->as.deref);
                IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_PTR; ins.a=addr; ins.b=val; emit(c,ins);
                return val;
            }
            if (e->as.assign.left->kind == EXPR_FIELD && e->as.assign.left->as.field.base->kind == EXPR_IDENT) {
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
            }
            return val;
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
            if (e->as.addr->kind == EXPR_IDENT) {
                Local *loc = find_local(c, e->as.addr->as.ident.name, e->as.addr->as.ident.len);
                int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins));
                if (loc) {
                    int slot = loc->slot;
                    if (loc->is_struct) {
                        StructDecl *sd = find_struct(c->prog, loc->type_name, loc->type_name_len);
                        if (sd && sd->fields.count>0) slot = loc->slot + (int)(sd->fields.count - 1);
                    }
                    ins.op=IR_OP_ADDR_LOCAL; ins.dst=t; ins.a=slot;
                } else { ins.op=IR_OP_IMM; ins.dst=t; ins.imm=0; }
                emit(c,ins); return t;
            }
            /* fallback */
            return gen_expr(c, e->as.addr);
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
                                int slot = loc->slot + (int)(sd->fields.count - 1 - i);
                                int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_LOAD_LOCAL; ins.dst=t; ins.a=slot; emit(c,ins); return t;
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
            return gen_expr(c, e->as.cast.expr);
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
                        } else {
                            int v = gen_expr(c, s->as.let.init);
                            IRInst stt; memset(&stt,0,sizeof(stt)); stt.op=IR_OP_STORE_LOCAL; stt.a=base+payload_slots; stt.b=v; emit(c,stt);
                        }
                    }
                    break;
                }
                StructDecl *sd = find_struct(c->prog, s->as.let.type.name, s->as.let.type.name_len);
                if (sd && sd->fields.count > 0) {
                    int base = c->fn->local_count;
                    for (size_t i=0;i<sd->fields.count;i++) new_local(c);
                    add_local(c, s->as.let.name, s->as.let.name_len, base, s->as.let.type.name, s->as.let.type.name_len, true);
                    /* init */
                    if (s->as.let.init && s->as.let.init->kind == EXPR_STRUCT_LIT) {
                        Expr *lit = s->as.let.init;
                        for (size_t i=0;i<sd->fields.count;i++) {
                            /* find init value for this field */
                            int v = -1;
                            for (size_t j=0;j<lit->as.struct_lit.fields.count;j++) {
                                if (name_eq(lit->as.struct_lit.fields.items[j].name, lit->as.struct_lit.fields.items[j].name_len, sd->fields.items[i].name, sd->fields.items[i].name_len)) {
                                    v = gen_expr(c, lit->as.struct_lit.fields.items[j].value);
                                    break;
                                }
                            }
                            if (v < 0) { v = new_temp(c); IRInst imm; memset(&imm,0,sizeof(imm)); imm.op=IR_OP_IMM; imm.dst=v; imm.imm=0; emit(c, imm); }
                            int slot = base + (int)(sd->fields.count - 1 - i);
                            IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_LOCAL; ins.a=slot; ins.b=v; emit(c,ins);
                        }
                    } else if (s->as.let.init) {
                        /* fallback: single value */
                        int v = gen_expr(c, s->as.let.init);
                        IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_LOCAL; ins.a=base; ins.b=v; emit(c,ins);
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
            IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_RET;
            if (s->as.ret) { ins.a = gen_expr(c, s->as.ret); }
            else { ins.a = -1; }
            emit(c, ins);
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
    return type_struct(ref.name, ref.name_len);
}

static void gen_func(IRGen *g, FuncInstance *inst) {
    IRFunc fn; memset(&fn,0,sizeof(fn));
    fn.name = inst->mangled;
    fn.decl = inst->decl;
    fn.inst = inst;
    fn.ret_type = resolve_type_simple(inst->decl, inst->decl->ret_type, inst->args, inst->arg_count);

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
    push_scope(&c);

    // params -> locals
    for (size_t i = 0; i < inst->decl->params.count; i++) {
        Param *p = &inst->decl->params.items[i];
        EnumDecl *ped = (!p->type.is_ptr && p->type.name) ? find_enum(g->prog, p->type.name, p->type.name_len) : NULL;
        if (ped && enum_has_payload(ped)) {
            int payload_slots = 1;
            for (size_t vi=0; vi<ped->variants.count; vi++) { EnumVariant *vv=&ped->variants.items[vi]; if(vv->has_payload && vv->payload.count>0){ TypeRef tr=vv->payload.items[0]; StructDecl *psd=(!tr.is_ptr&&tr.name)?find_struct(g->prog,tr.name,tr.name_len):NULL; if(psd && (int)psd->fields.count>payload_slots) payload_slots=(int)psd->fields.count; } }
            int base = c.fn->local_count;
            for(int si=0; si<payload_slots+1; si++) new_local(&c);
            add_local(&c, p->name, p->name_len, base, p->type.name, p->type.name_len, false);
            int tptr = new_temp(&c);
            IRInst ip; memset(&ip,0,sizeof(ip)); ip.op=IR_OP_PARAM; ip.dst=tptr; ip.imm=(long long)i; emit(&c, ip);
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
            int base = c.fn->local_count;
            for (size_t k=0;k<sd->fields.count;k++) new_local(&c);
            add_local(&c, p->name, p->name_len, base, p->type.name, p->type.name_len, true);
            int tptr = new_temp(&c);
            IRInst ip; memset(&ip,0,sizeof(ip)); ip.op=IR_OP_PARAM; ip.dst=tptr; ip.imm=(long long)i; emit(&c, ip);
            /* load fields from pointer (memory order field0..fieldN) */
            for (size_t k=0;k<sd->fields.count;k++) {
                int addr = new_temp(&c);
                IRInst ai; memset(&ai,0,sizeof(ai)); ai.op=IR_OP_MOV; ai.dst=addr; ai.a=tptr; emit(&c, ai);
                if (k > 0) {
                    int off = new_temp(&c); IRInst io; memset(&io,0,sizeof(io)); io.op=IR_OP_IMM; io.dst=off; io.imm=(long long)(k*8); emit(&c, io);
                    int addv = new_temp(&c); IRInst ad; memset(&ad,0,sizeof(ad)); ad.op=IR_OP_ADD; ad.dst=addv; ad.a=tptr; ad.b=off; emit(&c, ad);
                    addr = addv;
                }
                int val = new_temp(&c); IRInst ld; memset(&ld,0,sizeof(ld)); ld.op=IR_OP_LOAD_PTR; ld.dst=val; ld.a=addr; emit(&c, ld);
                int slot = base + (int)(sd->fields.count - 1 - k);
                IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=slot; st.b=val; emit(&c, st);
            }
        } else {
            int slot = new_local(&c);
            add_local(&c, p->name, p->name_len, slot, p->type.name, p->type.name_len, false);
            int t = new_temp(&c);
            IRInst ip; memset(&ip,0,sizeof(ip)); ip.op=IR_OP_PARAM; ip.dst=t; ip.imm=(long long)i; emit(&c, ip);
            IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=slot; st.b=t; emit(&c, st);
        }
        }
    }

    // body
    for (size_t i = 0; i < inst->decl->body.count; i++) gen_stmt(&c, inst->decl->body.items[i]);
    if (inst->decl->body.tail) {
        int v = gen_expr(&c, inst->decl->body.tail);
        IRInst ret; memset(&ret,0,sizeof(ret)); ret.op=IR_OP_RET; ret.a = (fptr->ret_type.kind==TY_VOID)?-1:v; emit(&c, ret);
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

bool irgen_build(IRGen *g) {
    for (size_t i = 0; i < g->sema->instances.count; i++) {
        gen_func(g, &g->sema->instances.items[i]);
    }
    return !diag_has_errors(g->diag);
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
