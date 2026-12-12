#include "ir.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef struct Local {
    const char *name;
    size_t name_len;
    int slot;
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
    char buf[64];
    snprintf(buf, sizeof(buf), ".L%s_%d", prefix, c->label_id++);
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

static void add_local(IRCtx *c, const char *name, size_t len, int slot) {
    Local *l = (Local *)arena_alloc(c->arena, sizeof(Local), sizeof(void *));
    l->name = name; l->name_len = len; l->slot = slot; l->next = c->scope->locals;
    c->scope->locals = l;
}

static int find_local(IRCtx *c, const char *name, size_t len) {
    for (LocalScope *s = c->scope; s; s = s->parent) {
        for (Local *l = s->locals; l; l = l->next) {
            if (name_eq(l->name, l->name_len, name, len)) return l->slot;
        }
    }
    return -1;
}

static int gen_expr(IRCtx *c, Expr *e);

static int gen_call(IRCtx *c, Expr *e) {
    // args
    size_t n = e->as.call.args.count;
    int *args = NULL;
    if (n > 0) {
        args = (int *)arena_alloc(c->arena, n * sizeof(int), sizeof(void *));
        for (size_t i = 0; i < n; i++) args[i] = gen_expr(c, e->as.call.args.items[i]);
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
            int slot = find_local(c, e->as.ident.name, e->as.ident.len);
            int t = new_temp(c);
            IRInst ins; memset(&ins,0,sizeof(ins));
            if (slot >= 0) { ins.op = IR_OP_LOAD_LOCAL; ins.dst = t; ins.a = slot; }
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
            int slot = find_local(c, e->as.assign.left->as.ident.name, e->as.assign.left->as.ident.len);
            if (slot >= 0) {
                IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_STORE_LOCAL; ins.a=slot; ins.b=val; emit(c,ins);
            }
            return val;
        }
        case EXPR_CALL:
            return gen_call(c, e);
        case EXPR_CHAR: {
            int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_IMM; ins.dst=t; ins.imm=e->as.int_lit; emit(c,ins); return t;
        }
        case EXPR_STRING: {
            int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_IMM; ins.dst=t; ins.imm=0; emit(c,ins); return t; /* stub */
        }
        case EXPR_ADDR:
            return gen_expr(c, e->as.addr); /* stub */
        case EXPR_DEREF:
            return gen_expr(c, e->as.deref); /* stub */
        case EXPR_FIELD:
            return gen_expr(c, e->as.field.base); /* stub */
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
            /* minimal: evaluate expr and return 0 */
            gen_expr(c, e->as.match.expr);
            for(size_t i=0;i<e->as.match.arms.count;i++) gen_expr(c, e->as.match.arms.items[i].value);
            int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_IMM; ins.dst=t; ins.imm=0; emit(c,ins); return t;
        }
        case EXPR_BLOCK: {
            /* evaluate block statements and tail */
            for(size_t i=0;i<e->as.block.count;i++) gen_stmt(c, e->as.block.items[i]);
            if (e->as.block.tail) return gen_expr(c, e->as.block.tail);
            int t=new_temp(c); IRInst ins; memset(&ins,0,sizeof(ins)); ins.op=IR_OP_IMM; ins.dst=t; ins.imm=0; emit(c,ins); return t;
        }
        case EXPR_IF:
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
            int slot = new_local(c);
            add_local(c, s->as.let.name, s->as.let.name_len, slot);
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

static Type resolve_type_simple(FuncDecl *decl, TypeRef ref, Type *type_args, size_t type_arg_count) {
    if (decl && decl->generic_params.count > 0) {
        for (size_t i = 0; i < decl->generic_params.count; i++) {
            if (name_eq(decl->generic_params.items[i].name, decl->generic_params.items[i].name_len, ref.name, ref.name_len)) {
                if (type_args && i < type_arg_count) return type_args[i];
            }
        }
    }
    if (ref.name_len == 4 && memcmp(ref.name, "void", 4) == 0) return type_void();
    if (ref.name_len == 4 && memcmp(ref.name, "bool", 4) == 0) return type_bool();
    if (ref.name_len == 3 && memcmp(ref.name, "i32", 3) == 0) return type_i32();
    if (ref.name_len == 3 && memcmp(ref.name, "i64", 3) == 0) return type_i64();
    return type_i32();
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
    c.arena = g->arena; c.diag = g->diag; c.prog = g->prog; c.sema = g->sema; c.fn = fptr; c.label_id = 0;
    push_scope(&c);

    // params -> locals
    for (size_t i = 0; i < inst->decl->params.count; i++) {
        Param *p = &inst->decl->params.items[i];
        int slot = new_local(&c);
        add_local(&c, p->name, p->name_len, slot);
        int t = new_temp(&c);
        IRInst ip; memset(&ip,0,sizeof(ip)); ip.op=IR_OP_PARAM; ip.dst=t; ip.imm=(long long)i; emit(&c, ip);
        IRInst st; memset(&st,0,sizeof(st)); st.op=IR_OP_STORE_LOCAL; st.a=slot; st.b=t; emit(&c, st);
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
                default: break;
            }
            fprintf(out, "\n");
        }
    }
}
