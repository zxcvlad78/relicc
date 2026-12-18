#include "codegen_x64.h"
#include <string.h>
#include <stdlib.h>

static const char *arg_regs[] = {"%rdi", "%rsi", "%rdx", "%rcx", "%r8", "%r9"};

static int slot_offset(int slot_index, int total_slots) {
    // slots are below rbp: -8*(slot_index+1)
    (void)total_slots;
    return -8 * (slot_index + 1);
}

static int temp_slot_mapped(const int *temp_slot_map, int local_count, int temp) {
    if (temp_slot_map && temp >= 0 && temp_slot_map[temp] >= 0) return local_count + temp_slot_map[temp];
    if (temp_slot_map && temp >= 0) return local_count + 65536 + temp; /* no-slot sentinel fallback */
    return local_count + temp;
}

static void emit_load_slot(FILE *out, int slot_index, const char *reg) {
    fprintf(out, "    movq %d(%%rbp), %s\n", slot_offset(slot_index, 0), reg);
}

static void emit_store_slot(FILE *out, const char *reg, int slot_index) {
    fprintf(out, "    movq %s, %d(%%rbp)\n", reg, slot_offset(slot_index, 0));
}

static void emit_load_temp(FILE *out, IRFunc *f, int temp, const char *reg, int *rax_temp, int *rax_local, const int *temp_use_count, const int *temp_slot_map, size_t cur_i, int effective_local_count, const int *temp_alias_local,
    const bool *gp_live, const int *param_gp, size_t pc) {
    (void)f;
    (void)cur_i;
    (void)temp_use_count;
    if (rax_temp && strcmp(reg, "%rax") == 0 && *rax_temp == temp) return;
    if (rax_temp && strcmp(reg, "%rcx") == 0 && *rax_temp == temp) {
        fprintf(out, "    movq %%rax, %%rcx\n");
        return;
    }
    int alias_local = (temp_alias_local && temp >= 0 && temp < f->temp_count) ? temp_alias_local[temp] : -1;
    if (alias_local >= 0) {
        emit_load_slot(out, alias_local, reg);
        if (rax_temp && strcmp(reg, "%rax") == 0) { *rax_temp = temp; if (rax_local) *rax_local = alias_local; }
    } else {
        int preg = -1;
        if (gp_live && param_gp) {
            for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==temp) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) preg=gpi; break; } }
        }
        if (preg >= 0 && (strcmp(reg, "%rax")==0 || strcmp(reg, "%rcx")==0)) {
            const char *r = arg_regs[preg];
            if (strcmp(reg, "%rax")==0) fprintf(out, "    movq %s, %%rax\n", r);
            else fprintf(out, "    movq %s, %%rcx\n", r);
            if (rax_temp && strcmp(reg, "%rax") == 0) { *rax_temp = temp; if (rax_local) *rax_local = -1; }
        } else {
            emit_load_slot(out, temp_slot_mapped(temp_slot_map, effective_local_count, temp), reg);
            if (rax_temp && strcmp(reg, "%rax") == 0) { *rax_temp = temp; if (rax_local) *rax_local = -1; }
        }
    }
}

static bool imm_is_deferred(const IRFunc *f, size_t i, const int *temp_use_count) {
    if (!temp_use_count || i >= f->code.count) return false;
    const IRInst *ins = &f->code.items[i];
    if (ins->op != IR_OP_IMM) return false;
    if (ins->dst < 0 || ins->dst >= f->temp_count || temp_use_count[ins->dst] != 1) return false;
    if (i + 1 >= f->code.count) return false;
    const IRInst *n = &f->code.items[i + 1];
    if (!(ins->imm >= (long long)-2147483648LL && ins->imm <= 2147483647LL)) return false;
    /* store_local fusion also means IMM won't touch rax */
    if (n->op == IR_OP_STORE_LOCAL && n->b == ins->dst) return true;
    bool can_imm = false;
    if (n->op == IR_OP_ADD || n->op == IR_OP_MUL || n->op == IR_OP_AND || n->op == IR_OP_OR || n->op == IR_OP_XOR ||
        n->op == IR_OP_EQ || n->op == IR_OP_NE || n->op == IR_OP_LT || n->op == IR_OP_GT || n->op == IR_OP_LE || n->op == IR_OP_GE) {
        if (n->a == ins->dst || n->b == ins->dst) can_imm = true;
    } else if (n->op == IR_OP_SUB) {
        if (n->b == ins->dst) can_imm = true; /* a - imm */
    }
    return can_imm;
}

static bool is_float_kind(TypeKind k) { return k == TY_F32 || k == TY_F64; }

static int ir_inst_temp_refs(const IRInst *ins, int temp) {
    int refs = 0;
    if (!ins) return 0;
    switch (ins->op) {
        case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
        case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
        case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_LE: case IR_OP_GT: case IR_OP_GE:
        case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
        case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FLE: case IR_OP_FGT: case IR_OP_FGE:
        case IR_OP_STORE_PTR:
            if (ins->a == temp) refs++; if (ins->b == temp) refs++; return refs;
        case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
        case IR_OP_F64_TO_F32: case IR_OP_F32_TO_F64: case IR_OP_F64_TO_F32BITS: case IR_OP_F32BITS_TO_F64:
        case IR_OP_LOAD_PTR:
        case IR_OP_BRZ: case IR_OP_BRNZ: case IR_OP_RET:
            if (ins->a == temp) refs++; return refs;
        case IR_OP_STORE_LOCAL:
            if (ins->b == temp) refs++; return refs;
        case IR_OP_CALL:
            for (size_t k=0;k<ins->arg_count;k++) if (ins->args[k]==temp) refs++;
            return refs;
        default:
            return 0;
    }
}

static bool next_consumes_temp_rax(IRFunc *f, size_t i, int temp, const int *temp_use_count) {
    if (!temp_use_count || temp < 0 || temp >= f->temp_count) return false;
    if (temp_use_count[temp] < 1) return false;
    if (i + 1 >= f->code.count) return false;
    size_t ni = i + 1;
    /* look through a deferred IMM (IMM won't clobber rax) */
    if (imm_is_deferred(f, ni, temp_use_count) && f->code.items[ni].dst != temp) {
        ni = i + 2;
        if (ni >= f->code.count) return false;
    }
    IRInst *next = &f->code.items[ni];
    int refs = ir_inst_temp_refs(next, temp);
    if (refs <= 0) return false;
    /* STORE_LOCAL then RET of same temp: keep in rax through both */
    if (next->op == IR_OP_STORE_LOCAL && next->b == temp && refs == 1 && temp_use_count[temp] == 2 && ni + 1 < f->code.count) {
        IRInst *n2 = &f->code.items[ni + 1];
        if (n2->op == IR_OP_RET && n2->a == temp) return true;
    }
    if (refs != temp_use_count[temp]) {
        /* special: cmp fused with brz/brnz keeps lhs in rax and seeds target; allow if only other use is RET temp at target */
        bool is_cmp = (next->op == IR_OP_EQ || next->op == IR_OP_NE || next->op == IR_OP_LT || next->op == IR_OP_GT || next->op == IR_OP_LE || next->op == IR_OP_GE);
        if (is_cmp && refs == 1 && temp_use_count[temp] == 2 && ni + 1 < f->code.count) {
            IRInst *br = &f->code.items[ni + 1];
            bool br_uses_cmp = ((br->op == IR_OP_BRZ || br->op == IR_OP_BRNZ) && br->a == next->dst && temp_use_count[next->dst] == 1);
            if (br_uses_cmp && br->label) {
                int lhs = next->a, rhs = next->b;
                if (rhs == temp && lhs != temp) { lhs = next->b; rhs = next->a; }
                if (lhs == temp) {
                    /* require single-predecessor target so codegen seeds rax_temp */
                    int ec=0; for(size_t k=0;k<f->code.count;k++){ IROp kop=f->code.items[k].op; if ((kop==IR_OP_JMP||kop==IR_OP_BRZ||kop==IR_OP_BRNZ) && f->code.items[k].label && strcmp(f->code.items[k].label, br->label)==0) ec++; }
                    if (ec == 1) {
                        bool ok = false;
                        for (size_t k=0;k<f->code.count;k++) {
                            if (f->code.items[k].op == IR_OP_LABEL && f->code.items[k].label && strcmp(f->code.items[k].label, br->label)==0) {
                                size_t j=k+1;
                                while (j < f->code.count && f->code.items[j].op == IR_OP_LABEL) j++;
                                if (j < f->code.count && f->code.items[j].op == IR_OP_RET && f->code.items[j].a == temp) {
                                    bool is_fret = (f->decl && !f->decl->ret_type.is_ptr && f->decl->ret_type.name &&
                                        f->decl->ret_type.name_len==3 && (memcmp(f->decl->ret_type.name,"f32",3)==0 || memcmp(f->decl->ret_type.name,"f64",3)==0));
                                    if (!is_fret) ok = true;
                                }
                                break;
                            }
                        }
                        if (ok) return true;
                    }
                }
            }
        }
        return false; /* all remaining uses must be in this instruction */
    }
    if (next->op == IR_OP_RET && next->a == temp) {
        if (f->decl && !f->decl->ret_type.is_ptr && f->decl->ret_type.name &&
            f->decl->ret_type.name_len==3 && (memcmp(f->decl->ret_type.name,"f32",3)==0 || memcmp(f->decl->ret_type.name,"f64",3)==0))
            return false;
        return true;
    }
    if ((next->op == IR_OP_BRZ || next->op == IR_OP_BRNZ) && next->a == temp) return true;
    if (next->op == IR_OP_STORE_LOCAL && next->b == temp) return true;
    /* binary/unary ops that will load/keep this temp in rax immediately */
    switch (next->op) {
        case IR_OP_ADD: case IR_OP_MUL: case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR:
        case IR_OP_EQ: case IR_OP_NE:
            /* commutative: codegen swaps if rhs is already in rax */
            if (next->a == temp || next->b == temp) return true;
            return false;
        case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
            /* compare: codegen swaps operands/condition when rhs is already in rax */
            if (next->a == temp || next->b == temp) return true;
            return false;
        case IR_OP_SUB: case IR_OP_DIV: case IR_OP_MOD: case IR_OP_SHL: case IR_OP_SHR:
        case IR_OP_I2F:
        case IR_OP_NEG: case IR_OP_NOT:
        case IR_OP_LOAD_PTR:
            if (next->a == temp) return true;
            return false;
        case IR_OP_STORE_PTR:
            /* addr (a) is loaded into rax first */
            if (next->a == temp && next->b != temp) return true;
            return false;
        case IR_OP_CALL: {
            /* safe when temp is the first GP reg arg and no stack args are pushed before reg loads */
            size_t n = next->arg_count;
            int stack_count = 0;
            int gp_c=0, fp_c=0;
            for (size_t k=0;k<n;k++){
                int ms = (next->arg_mem_slots ? next->arg_mem_slots[k] : 0);
                if (ms > 0) { stack_count++; continue; }
                bool isf = next->arg_type_kinds && is_float_kind(next->arg_type_kinds[k]);
                if (isf) { if (fp_c >= 8) stack_count++; fp_c++; }
                else { if (gp_c >= 6) stack_count++; gp_c++; }
            }
            if (stack_count != 0) return false;
            int gp_n2 = 0;
            for (size_t k=0;k<n;k++){
                int ms = (next->arg_mem_slots ? next->arg_mem_slots[k] : 0);
                if (ms > 0) continue;
                bool isf = next->arg_type_kinds && is_float_kind(next->arg_type_kinds[k]);
                if (isf) continue;
                if (gp_n2 == 0) {
                    return next->args[k] == temp;
                }
                gp_n2++;
            }
            return false;
        }
        default:
            return false;
    }
}

static bool temp_rax_only(IRFunc *f, int t, const int *temp_use_count) {
    if (!temp_use_count || t<0 || t>=f->temp_count || temp_use_count[t]<1) return false;
    int def_i = -1; int defs=0;
    for (size_t i=0;i<f->code.count;i++) {
        IRInst *ins=&f->code.items[i];
        int dst = -999;
        switch(ins->op){
            case IR_OP_IMM: case IR_OP_STR: case IR_OP_FIMM: case IR_OP_PARAM: case IR_OP_LOAD_LOCAL: case IR_OP_ADDR_LOCAL:
            case IR_OP_LOAD_PTR: case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
            case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
            case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_LE: case IR_OP_GT: case IR_OP_GE:
            case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
            case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FLE: case IR_OP_FGT: case IR_OP_FGE:
            case IR_OP_CALL: dst=ins->dst; break;
            default: dst=-999; break;
        }
        if (dst == t) { def_i = (int)i; defs++; if (defs>1) return false; }
    }
    if (defs!=1 || def_i<0) return false;
    /* IMM that is fused into next STORE_LOCAL / deferred into next ALU/CMP needs no slot */
    if (f->code.items[def_i].op == IR_OP_IMM && temp_use_count[t] == 1 && (size_t)def_i + 1 < f->code.count) {
        IRInst *def = &f->code.items[def_i];
        IRInst *n = &f->code.items[def_i + 1];
        if (n->op == IR_OP_STORE_LOCAL && n->b == t && def->imm >= (long long)-2147483648LL && def->imm <= 2147483647LL) return true;
        bool can_imm = false;
        if (n->op == IR_OP_ADD || n->op == IR_OP_MUL || n->op == IR_OP_AND || n->op == IR_OP_OR || n->op == IR_OP_XOR ||
            n->op == IR_OP_EQ || n->op == IR_OP_NE || n->op == IR_OP_LT || n->op == IR_OP_GT || n->op == IR_OP_LE || n->op == IR_OP_GE) {
            if (n->a == t || n->b == t) can_imm = true;
        } else if (n->op == IR_OP_SUB) {
            if (n->b == t) can_imm = true;
        }
        if (can_imm && def->imm >= (long long)-2147483648LL && def->imm <= 2147483647LL) return true;
    }
    /* single-use IMM passed directly as CALL arg (materialized at call site) */
    if (f->code.items[def_i].op == IR_OP_IMM && temp_use_count[t] == 1) {
        IRInst *def = &f->code.items[def_i];
        if (def->imm >= (long long)-2147483648LL && def->imm <= 2147483647LL) {
            bool only_call_arg = false;
            for (size_t ci=(size_t)def_i+1; ci<f->code.count; ci++) {
                IRInst *c=&f->code.items[ci];
                if (c->op == IR_OP_CALL) {
                    for (size_t ak=0; ak<c->arg_count; ak++) { if (c->args[ak] == t) { only_call_arg = true; break; } }
                }
                int refs = ir_inst_temp_refs(c, t);
                if (refs > 0) { if (!only_call_arg) only_call_arg = false; break; }
            }
            if (only_call_arg) return true;
        }
    }
    return next_consumes_temp_rax(f, (size_t)def_i, t, temp_use_count);
}

static void emit_store_temp(FILE *out, IRFunc *f, const char *reg, int temp, int *rax_temp, int *rax_local, const int *temp_use_count, const int *temp_slot_map, size_t cur_i, int effective_local_count) {
    (void)f;
    if (temp_use_count && temp >= 0 && temp < f->temp_count && temp_use_count[temp] == 0) {
        /* dead temp: keep value in rax cache but skip stack store */
        if (rax_temp && strcmp(reg, "%rax") == 0) { *rax_temp = temp; if (rax_local) *rax_local = -1; }
        else if (rax_temp && *rax_temp == temp) *rax_temp = -1;
        return;
    }
    if (strcmp(reg, "%rax") == 0 && next_consumes_temp_rax(f, cur_i, temp, temp_use_count)) {
        /* single-use temp consumed immediately by RET/BRZ/BRNZ: keep in rax, skip spill */
        if (rax_temp) *rax_temp = temp;
        if (rax_local) *rax_local = -1;
        return;
    }
    emit_store_slot(out, reg, temp_slot_mapped(temp_slot_map, effective_local_count, temp));
    if (rax_temp && strcmp(reg, "%rax") == 0) { *rax_temp = temp; if (rax_local) *rax_local = -1; }
    else if (rax_temp && *rax_temp == temp) *rax_temp = -1;
}

static void emit_asm_string(FILE *out, const char *s) {
    fputc('"', out);
    for (const unsigned char *p = (const unsigned char*)s; *p; p++) {
        if (*p == '\\') { fputs("\\\\", out); }
        else if (*p == '"') { fputs("\\\"", out); }
        else if (*p == '\n') { fputs("\\n", out); }
        else if (*p == '\t') { fputs("\\t", out); }
        else if (*p >= 32 && *p < 127) { fputc(*p, out); }
        else { fprintf(out, "\\%03o", *p); }
    }
    fputc('"', out);
}

static TypeKind param_kind(IRFunc *f, size_t i) {
    if (!f->decl || i >= f->decl->params.count) return TY_UNKNOWN;
    TypeRef tr = f->decl->params.items[i].type;
    if (tr.is_ptr || !tr.name) return TY_UNKNOWN;
    if (tr.name_len==3 && memcmp(tr.name,"f32",3)==0) return TY_F32;
    if (tr.name_len==3 && memcmp(tr.name,"f64",3)==0) return TY_F64;
    return TY_UNKNOWN;
}
static TypeKind ret_kind(IRFunc *f) {
    if (!f->decl) return TY_UNKNOWN;
    TypeRef tr = f->decl->ret_type;
    if (tr.is_ptr || !tr.name) return TY_UNKNOWN;
    if (tr.name_len==3 && memcmp(tr.name,"f32",3)==0) return TY_F32;
    if (tr.name_len==3 && memcmp(tr.name,"f64",3)==0) return TY_F64;
    return TY_UNKNOWN;
}

static void emit_func(FILE *out, IRFunc *f) {
    int *temp_use_count = (int*)calloc((size_t)(f->temp_count > 0 ? f->temp_count : 1), sizeof(int));
    int *temp_slot_map = (int*)malloc(sizeof(int) * (size_t)(f->temp_count > 0 ? f->temp_count : 1));
    int *last_use = (int*)malloc(sizeof(int) * (size_t)(f->temp_count > 0 ? f->temp_count : 1));
    int *first_def = (int*)malloc(sizeof(int) * (size_t)(f->temp_count > 0 ? f->temp_count : 1));
    int *temp_alias_local = (int*)malloc(sizeof(int) * (size_t)(f->temp_count > 0 ? f->temp_count : 1));
    if (!temp_use_count || !temp_slot_map || !last_use || !first_def || !temp_alias_local) { free(temp_use_count); free(temp_slot_map); free(last_use); free(first_def); free(temp_alias_local); return; }
    for (int t=0;t<f->temp_count;t++){ temp_use_count[t]=0; temp_slot_map[t]=t; last_use[t]=-1; first_def[t]=1000000000; temp_alias_local[t]=-1; }
    for (size_t i = 0; i < f->code.count; i++) {
        IRInst *ins = &f->code.items[i];
        /* mark defs */
        #define DEF_T(t) do { if ((t)>=0 && (t)<f->temp_count && (int)i < first_def[t]) first_def[t]=(int)i; } while(0)
        #define USE_T(t) do { if ((t)>=0 && (t)<f->temp_count) { temp_use_count[t]++; last_use[t]=(int)i; } } while(0)
        switch (ins->op) {
            case IR_OP_IMM: case IR_OP_STR: case IR_OP_FIMM: case IR_OP_PARAM: case IR_OP_LOAD_LOCAL: case IR_OP_ADDR_LOCAL:
                DEF_T(ins->dst); break;
            case IR_OP_MOV: case IR_OP_NEG: case IR_OP_NOT: case IR_OP_I2F: case IR_OP_F2I:
            case IR_OP_F64_TO_F32: case IR_OP_F32_TO_F64: case IR_OP_F64_TO_F32BITS: case IR_OP_F32BITS_TO_F64:
            case IR_OP_LOAD_PTR:
                DEF_T(ins->dst); USE_T(ins->a); break;
            case IR_OP_ADD: case IR_OP_SUB: case IR_OP_MUL: case IR_OP_DIV: case IR_OP_MOD:
            case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR: case IR_OP_SHL: case IR_OP_SHR:
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
            case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV:
            case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FGT: case IR_OP_FLE: case IR_OP_FGE:
                DEF_T(ins->dst); USE_T(ins->a); USE_T(ins->b); break;
            case IR_OP_STORE_PTR:
                USE_T(ins->a); USE_T(ins->b); break;
            case IR_OP_BRZ: case IR_OP_BRNZ:
                USE_T(ins->a); break;
            case IR_OP_CALL:
                if (ins->dst >= 0) DEF_T(ins->dst);
                if (ins->call_ret_agg2 > 1 && ins->b >= 0) DEF_T(ins->b);
                for (size_t k=0;k<ins->arg_count;k++) USE_T(ins->args[k]);
                break;
            case IR_OP_RET:
                USE_T(ins->a); break;
            case IR_OP_STORE_LOCAL:
                USE_T(ins->b); break;
            default: break;
        }
        #undef DEF_T
        #undef USE_T
    }
    /* compact stack slots: drop dead temps and rax-only single-use temps (safe) */
    int slot_count = 0;
    for (int t=0;t<f->temp_count;t++) {
        if (temp_use_count[t] == 0) { temp_slot_map[t] = -1; continue; }
        if (temp_rax_only(f, t, temp_use_count)) { temp_slot_map[t] = -1; continue; }
        /* f32/f64 param in xmmN returned directly or forwarded to call arg reg: no slot */
        {
            bool fp_no_slot = false;
            for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==t) {
                int pidx = (int)p->imm;
                size_t pcx = f->decl ? f->decl->params.count : 0;
                if (pidx >= 0 && (size_t)pidx < pcx) {
                    TypeKind pk = param_kind(f,(size_t)pidx);
                    if ((pk==TY_F64 || pk==TY_F32) && temp_use_count[t]==1) {
                        size_t ni = pi+1; while (ni < f->code.count && f->code.items[ni].op==IR_OP_PARAM) ni++;
                        if (ni < f->code.count) {
                            IRInst *n=&f->code.items[ni];
                            if (n->op==IR_OP_RET && n->a==t && ret_kind(f)==pk) fp_no_slot = true;
                            if (!fp_no_slot && n->op==IR_OP_CALL) {
                                int fpcount=0; for (size_t qi=0; qi<(size_t)pidx && qi<pcx; qi++){ TypeKind k2=param_kind(f,qi); if(is_float_kind(k2)) fpcount++; }
                                int fp_n2=0; for(size_t k2=0;k2<n->arg_count;k2++){ int ms2=(n->arg_mem_slots?n->arg_mem_slots[k2]:0); if(ms2>0) continue; bool isf2=n->arg_type_kinds && is_float_kind(n->arg_type_kinds[k2]); if(isf2){ if(n->args[k2]==t && fp_n2 < 8 && n->arg_type_kinds[k2]==pk) {
                                    bool same = (fp_n2 == fpcount);
                                    bool ok = same;
                                    if (!ok) {
                                        int saves = 0; int fn=0;
                                        for (size_t a=0;a<n->arg_count;a++){ int ms3=(n->arg_mem_slots?n->arg_mem_slots[a]:0); if(ms3>0) continue; bool af=n->arg_type_kinds && is_float_kind(n->arg_type_kinds[a]); if(!af) continue; if(fn<8){ bool same2=false; int src2=-1; if(n->args[a]>=0&&n->args[a]<f->temp_count&&temp_use_count&&temp_use_count[n->args[a]]==1){ IRInst *pp2=NULL; for(int bi=(int)ni-1;bi>=0;bi--){ IRInst *ppx=&f->code.items[bi]; if(ppx->op==IR_OP_PARAM){ if(ppx->dst==n->args[a]){ pp2=ppx; break; } continue; } break; } if(pp2&&pp2->imm>=0&&(size_t)pp2->imm<pcx){ int pfp2=0; for(size_t qi2=0;qi2<(size_t)pp2->imm&&qi2<pcx;qi2++){ if(is_float_kind(param_kind(f,qi2))) pfp2++; } TypeKind pk2b=param_kind(f,(size_t)pp2->imm); bool isf32b=n->arg_type_kinds[a]==TY_F32; if(pfp2>=0&&pfp2<8&&pk2b==(isf32b?TY_F32:TY_F64)){ if(pfp2==fn) same2=true; else src2=pfp2; } } } if(!same2 && src2>=0){ int fn3=fn+1; for(size_t b=a+1;b<n->arg_count;b++){ int ms4=(n->arg_mem_slots?n->arg_mem_slots[b]:0); if(ms4>0) continue; bool bf=n->arg_type_kinds&&is_float_kind(n->arg_type_kinds[b]); if(!bf) continue; if(fn3<8 && n->args[b]>=0&&n->args[b]<f->temp_count&&temp_use_count&&temp_use_count[n->args[b]]==1){ IRInst *pp3=NULL; for(int bi2=(int)ni-1;bi2>=0;bi2--){ IRInst *ppz=&f->code.items[bi2]; if(ppz->op==IR_OP_PARAM){ if(ppz->dst==n->args[b]){ pp3=ppz; break; } continue; } break; } if(pp3&&pp3->imm>=0&&(size_t)pp3->imm<pcx){ int pfp3=0; for(size_t qi3=0;qi3<(size_t)pp3->imm&&qi3<pcx;qi3++){ if(is_float_kind(param_kind(f,qi3))) pfp3++; } if(pfp3==fn) saves++; } } fn3++; } } } fn++; }
                                        ok = (saves <= 1);
                                    }
                                    if (ok) fp_no_slot=true;
                                } fp_n2++; } }
                            }
                        }
                    }
                }
                break;
            }}
            if (fp_no_slot) { temp_slot_map[t] = -1; continue; }
        }
        /* float call result returned directly: no slot (matches codegen keep_xmm) */
        {
            bool fcall_direct_ret = false;
            for (size_t ci2=0; ci2<f->code.count; ci2++) { IRInst *c2=&f->code.items[ci2]; if (c2->op==IR_OP_CALL && c2->dst==t) {
                TypeKind rk = ret_kind(f);
                if ((c2->call_ret_kind==TY_F64 || c2->call_ret_kind==TY_F32) && c2->call_ret_kind==rk && temp_use_count[t]==1 && ci2+1 < f->code.count) {
                    IRInst *n=&f->code.items[ci2+1];
                    if (n->op==IR_OP_RET && n->a==t) fcall_direct_ret = true;
                }
                break;
            }}
            if (fcall_direct_ret) { temp_slot_map[t] = -1; continue; }
        }
        /* reg-only GP param temp: no slot needed if all uses are reg-direct and reg stays live */
        {
            bool reg_only_param = false;
            int pidx = -1; int gpidx = -1;
            for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==t) { pidx = (int)p->imm; break; } }
            if (pidx >= 0) {
                size_t pc2 = f->decl ? f->decl->params.count : 0;
                if ((size_t)pidx < pc2) {
                    TypeKind k = param_kind(f, (size_t)pidx);
                    if (!is_float_kind(k)) {
                        /* compute gp index */
                        int gpcount=0; for (size_t qi=0; qi<(size_t)pidx && qi<pc2; qi++){ TypeKind k2=param_kind(f,qi); if(!is_float_kind(k2)) gpcount++; }
                        gpidx = gpcount;
                    }
                }
            }
            if (gpidx >= 0 && gpidx < 6) {
                reg_only_param = (temp_use_count[t] > 0);
                bool live = true;
                for (size_t j=0;j<f->code.count;j++) {
                    IRInst *x=&f->code.items[j];
                    if (x->op==IR_OP_CALL) {
                        int refs = ir_inst_temp_refs(x, t);
                        if (refs>0) {
                            if (!live) { reg_only_param=false; break; }
                            bool call_ok = true;
                            int gp_c2=0; size_t n2=x->arg_count;
                            int refs_bad = 0;
                            int needs_save = 0;
                            for (size_t k2=0;k2<n2;k2++){
                                int ms2 = (x->arg_mem_slots ? x->arg_mem_slots[k2] : 0);
                                bool isf2 = x->arg_type_kinds && is_float_kind(x->arg_type_kinds[k2]);
                                if (ms2>0) { if (x->args[k2]==t) refs_bad++; continue; }
                                if (isf2) { continue; }
                                if (gp_c2 < 6) { if (x->args[k2] == t) { if (gpidx < gp_c2) needs_save++; } gp_c2++; }
                                else { if (x->args[k2]==t) refs_bad++; }
                            }
                            if (needs_save > 1) refs_bad++;
                            if (needs_save > 0) {
                                int global_saves = 0;
                                int gp_c3=0;
                                for (size_t k3=0;k3<n2;k3++){
                                    int ms3 = (x->arg_mem_slots ? x->arg_mem_slots[k3] : 0);
                                    bool isf3 = x->arg_type_kinds && is_float_kind(x->arg_type_kinds[k3]);
                                    if (ms3>0) continue;
                                    if (isf3) continue;
                                    if (gp_c3 < 6) {
                                        int at = x->args[k3];
                                        if (at >= 0 && at < f->temp_count) {
                                            for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==at) { int gpi2=-1; size_t pcx = f->decl ? f->decl->params.count : 0; if (p->imm>=0 && (size_t)p->imm<pcx) { int gpc=0; for(size_t qi=0; qi<(size_t)p->imm && qi<pcx; qi++){ TypeKind k2=param_kind(f,qi); if(!is_float_kind(k2)) gpc++; } TypeKind k2=param_kind(f,(size_t)p->imm); if(!is_float_kind(k2)) gpi2=gpc; } if (gpi2>=0 && gpi2<6 && gpidx!=gpi2 && gpi2 < gp_c3) { global_saves++; } break; } }
                                        }
                                        gp_c3++;
                                    }
                                }
                                if (global_saves > 0) refs_bad++;
                            }
                            if (refs_bad != 0) call_ok = false;
                            if (!call_ok) { reg_only_param=false; break; }
                        }
                        live = false;
                        continue;
                    }
                    if ((x->op==IR_OP_DIV||x->op==IR_OP_MOD) && (gpidx==2||gpidx==3)) live = false;
                    if ((x->op==IR_OP_SHL||x->op==IR_OP_SHR) && gpidx==3) live = false;
                    if (x->op==IR_OP_PARAM && x->dst==t) { if (!live) { reg_only_param=false; break; } continue; } /* def */
                    int refs = ir_inst_temp_refs(x, t);
                    if (refs==0) continue;
                    if (!live) { reg_only_param=false; break; }
                    bool ok=false;
                    if (x->op==IR_OP_FADD||x->op==IR_OP_FSUB||x->op==IR_OP_FMUL||x->op==IR_OP_FDIV||
                             x->op==IR_OP_FEQ||x->op==IR_OP_FNE||x->op==IR_OP_FLT||x->op==IR_OP_FLE||x->op==IR_OP_FGT||x->op==IR_OP_FGE||x->op==IR_OP_F2I) { ok=false; }
                    else if (refs>0) { ok=true; }
                    if (!ok) { reg_only_param=false; break; }
                }
                if (!reg_only_param) { /* keep slot */ }
                else { temp_slot_map[t] = -1; continue; }
            }
        }
        temp_slot_map[t] = slot_count++;
    }
    int effective_temp_slots = slot_count;
    /* trim trailing unused local slots (safe: no remap, preserves indices/contiguity) */
    int effective_local_count = f->local_count;
    {
        bool has_addr_local = false;
        int max_used_local = -1;
        for (size_t i=0;i<f->code.count;i++) {
            IRInst *ins = &f->code.items[i];
            if (ins->op == IR_OP_ADDR_LOCAL) { has_addr_local = true; break; }
            if ((ins->op == IR_OP_LOAD_LOCAL || ins->op == IR_OP_STORE_LOCAL) && ins->a >= 0) {
                if (ins->a > max_used_local) max_used_local = ins->a;
            }
        }
        if (!has_addr_local) {
            int trimmed = max_used_local + 1;
            if (trimmed < 0) trimmed = 0;
            if (trimmed < effective_local_count) effective_local_count = trimmed;
        }
    }
    int total_slots = effective_local_count + effective_temp_slots;
    bool has_param = false;
    for (size_t i=0;i<f->code.count;i++) { if (f->code.items[i].op == IR_OP_PARAM) { has_param = true; break; } }

    /* precompute param class indices */
    int param_gp[64]; int param_fp[64]; int gp=0, fp=0;
    size_t pc = f->decl ? f->decl->params.count : 0;
    if (pc > 64) pc = 64;
    for (size_t i=0;i<pc;i++) {
        TypeKind k = param_kind(f, i);
        if (is_float_kind(k)) { param_gp[i] = -1; param_fp[i] = fp++; }
        else { param_gp[i] = gp++; param_fp[i] = -1; }
    }
    int save_gp = 0, save_fp = 0;
    bool need_gp_save[6] = {false,false,false,false,false,false};
    bool need_fp_save[8] = {false,false,false,false,false,false,false,false};
    if (has_param) {
        if (f->decl && f->decl->is_variadic) { save_gp = 6; save_fp = 8; for(int i=0;i<6;i++) need_gp_save[i]=true; for(int i=0;i<8;i++) need_fp_save[i]=true; }
        else {
            bool sim_gp_live[6] = {true,true,true,true,true,true};
            bool sim_fp_live[8] = {true,true,true,true,true,true,true,true};
            for (size_t pi=0; pi<f->code.count; pi++) {
                IRInst *pins = &f->code.items[pi];
                if (pins->op == IR_OP_CALL) { for(int j=0;j<6;j++) sim_gp_live[j]=false; for(int j=0;j<8;j++) sim_fp_live[j]=false; }
                if (pins->op == IR_OP_DIV || pins->op == IR_OP_MOD) { sim_gp_live[2]=false; sim_gp_live[3]=false; }
                if (pins->op == IR_OP_SHL || pins->op == IR_OP_SHR) { sim_gp_live[3]=false; }
                if (pins->op != IR_OP_PARAM) continue;
                long long idx = pins->imm;
                if (idx >= 0 && (size_t)idx < pc && param_fp[(size_t)idx] >= 0) {
                    int fpidx = param_fp[(size_t)idx]; if (fpidx < 8 && fpidx + 1 > save_fp) save_fp = fpidx + 1;
                    if (fpidx >= 0 && fpidx < 8 && !sim_fp_live[fpidx]) need_fp_save[fpidx] = true;
                } else if (idx >= 0 && (size_t)idx < pc && param_gp[(size_t)idx] >= 0) {
                    int gpidx = param_gp[(size_t)idx]; if (gpidx < 6 && gpidx + 1 > save_gp) save_gp = gpidx + 1;
                    if (gpidx >= 0 && gpidx < 6 && !sim_gp_live[gpidx]) need_gp_save[gpidx] = true;
                } else if (idx >= 0 && idx < 6) {
                    int gpidx = (int)idx; if (gpidx + 1 > save_gp) save_gp = gpidx + 1; /* fallback/sret */
                    if (!sim_gp_live[gpidx]) need_gp_save[gpidx] = true;
                } else {
                    /* stack-passed: no reg save */
                }
            }
            if (pc == 0 && save_gp == 0 && save_fp == 0) { save_gp = 6; save_fp = 8; for(int i=0;i<6;i++) need_gp_save[i]=true; for(int i=0;i<8;i++) need_fp_save[i]=true; } /* conservative */
        }
    }
    bool any_arg_save = false;
    for (int i=0;i<save_gp;i++) if (need_gp_save[i]) { any_arg_save = true; break; }
    for (int i=0;i<save_fp;i++) if (need_fp_save[i]) { any_arg_save = true; break; }

    /* reserve slots: GPR arg regs (6) + XMM arg regs (8) only when home-slot saves are needed */
    int gpr_base = total_slots;
    int xmm_base = total_slots + (any_arg_save ? 6 : 0);
    int frame_slots = total_slots + (any_arg_save ? 14 : 0);
    int frame = frame_slots * 8;
    // align to 16
    if (frame % 16 != 0) frame += 16 - (frame % 16);
    bool has_call = false;
    for (size_t i=0;i<f->code.count;i++) { if (f->code.items[i].op == IR_OP_CALL) { has_call = true; break; } }
    bool leaf_align = (frame == 0 && has_call);

    fprintf(out, ".globl %s\n", f->name);
    fprintf(out, ".type %s, @function\n", f->name);
    fprintf(out, "%s:\n", f->name);
    if (frame > 0) {
        fprintf(out, "    pushq %%rbp\n");
        fprintf(out, "    movq %%rsp, %%rbp\n");
        fprintf(out, "    subq $%d, %%rsp\n", frame);
    } else if (leaf_align) {
        fprintf(out, "    subq $8, %%rsp\n");
    }
    /* save arg regs only when their home slot may be read */
    if (has_param) {
        for (int i = 0; i < save_gp; i++) {
            if (!need_gp_save[i]) continue;
            emit_store_slot(out, arg_regs[i], gpr_base + i);
        }
        for (int i = 0; i < save_fp; i++) {
            if (!need_fp_save[i]) continue;
            /* store xmmN to slot */
            fprintf(out, "    movsd %%xmm%d, %d(%%rbp)\n", i, slot_offset(xmm_base + i, 0));
        }
    }

    int rax_temp = -1;
    int rax_local = -1;
    int pending_imm_temp = -1;
    long long pending_imm_val = 0;
    bool dead_after_term = false;
    const char *seed_label = NULL;
    int seed_rax_temp = -1;
    int seed_rax_local = -1;
    bool gp_live[6] = {true,true,true,true,true,true};
    bool fp_live[8] = {true,true,true,true,true,true,true,true};
    int ret_count = 0;
    for (size_t ri=0; ri<f->code.count; ri++) if (f->code.items[ri].op == IR_OP_RET) ret_count++;
    bool shared_epilogue = ((frame > 0 || leaf_align) && ret_count > 1);
    for (size_t i = 0; i < f->code.count; i++) {
        IRInst *ins = &f->code.items[i];
        if (dead_after_term) {
            if (ins->op == IR_OP_LABEL) {
                dead_after_term = false;
            } else {
                continue;
            }
        }
        /* clear stale deferred imm if this op won't consume it */
        if (pending_imm_temp >= 0) {
            bool consumes = false;
            switch (ins->op) {
                case IR_OP_ADD: case IR_OP_MUL: case IR_OP_AND: case IR_OP_OR: case IR_OP_XOR:
                case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE:
                    consumes = (ins->a == pending_imm_temp || ins->b == pending_imm_temp);
                    break;
                case IR_OP_SUB:
                    consumes = (ins->b == pending_imm_temp);
                    break;
                default: consumes = false; break;
            }
            if (!consumes) pending_imm_temp = -1;
        }
        if (ins->op == IR_OP_DIV || ins->op == IR_OP_MOD) { gp_live[2]=false; gp_live[3]=false; }
        if (ins->op == IR_OP_SHL || ins->op == IR_OP_SHR) { gp_live[3]=false; }
        switch (ins->op) {
            case IR_OP_LABEL: {
                fprintf(out, "%s:\n", ins->label);
                /* seed rax cache if this label has a single predecessor branch */
                bool seeded = false;
                if (seed_label && ins->label && strcmp(seed_label, ins->label) == 0) {
                    /* verify single incoming edge and no fallthrough */
                    int edge_count = 0; bool has_fall = false;
                    for (size_t k=0;k<f->code.count;k++) {
                        IROp kop=f->code.items[k].op;
                        if ((kop==IR_OP_JMP||kop==IR_OP_BRZ||kop==IR_OP_BRNZ) && f->code.items[k].label && strcmp(f->code.items[k].label, ins->label)==0) edge_count++;
                    }
                    if (i > 0) { IROp pk=f->code.items[i-1].op; if (!(pk==IR_OP_JMP||pk==IR_OP_RET)) has_fall = true; }
                    if (edge_count == 1 && !has_fall) { rax_temp = seed_rax_temp; rax_local = seed_rax_local; seeded = true; }
                }
                if (!seeded) { rax_temp = -1; rax_local = -1; }
                seed_label = NULL; seed_rax_temp = -1; seed_rax_local = -1;
                break;
            }
            case IR_OP_IMM: {
                /* peephole: fuse imm -> store_local as direct memory store */
                if (temp_use_count && ins->dst >= 0 && ins->dst < f->temp_count && temp_use_count[ins->dst] == 1 && i + 1 < f->code.count) {
                    IRInst *n = &f->code.items[i + 1];
                    if (n->op == IR_OP_STORE_LOCAL && n->b == ins->dst && ins->imm >= (long long)-2147483648LL && ins->imm <= 2147483647LL) {
                        fprintf(out, "    movq $%lld, %d(%%rbp)\n", ins->imm, slot_offset(n->a, 0));
                        if (rax_local == n->a) rax_local = -1; /* memory changed; rax no longer holds this local */
                        pending_imm_temp = -1;
                        i++; /* skip STORE_LOCAL */
                        break;
                    }
                }
                /* peephole: defer immediate if next op can consume it as $imm */
                bool deferred = false;
                if (temp_use_count && ins->dst >= 0 && ins->dst < f->temp_count && temp_use_count[ins->dst] == 1 && i + 1 < f->code.count) {
                    IRInst *n = &f->code.items[i + 1];
                    bool can_imm = false;
                    if (n->op == IR_OP_ADD || n->op == IR_OP_MUL || n->op == IR_OP_AND || n->op == IR_OP_OR || n->op == IR_OP_XOR ||
                        n->op == IR_OP_EQ || n->op == IR_OP_NE || n->op == IR_OP_LT || n->op == IR_OP_GT || n->op == IR_OP_LE || n->op == IR_OP_GE) {
                        if (n->a == ins->dst || n->b == ins->dst) can_imm = true;
                    } else if (n->op == IR_OP_SUB) {
                        if (n->b == ins->dst) can_imm = true; /* a - imm */
                    }
                    /* x86 $imm is sign-extended 32-bit */
                    if (can_imm && ins->imm >= (long long)-2147483648LL && ins->imm <= 2147483647LL) {
                        pending_imm_temp = ins->dst;
                        pending_imm_val = ins->imm;
                        /* don't touch rax/rax_local; rax still holds previous value */
                        deferred = true;
                    }
                }
                /* peephole: single-use IMM used only as CALL arg -> materialize at call site */
                if (!deferred && temp_use_count && ins->dst >= 0 && ins->dst < f->temp_count && temp_use_count[ins->dst] == 1 &&
                    ins->imm >= (long long)-2147483648LL && ins->imm <= 2147483647LL) {
                    bool only_call_arg = false;
                    for (size_t ci=i+1; ci<f->code.count; ci++) {
                        IRInst *c=&f->code.items[ci];
                        if (c->op == IR_OP_CALL) {
                            for (size_t ak=0; ak<c->arg_count; ak++) { if (c->args[ak] == ins->dst) { only_call_arg = true; break; } }
                        }
                        /* any other ref? */
                        int refs = ir_inst_temp_refs(c, ins->dst);
                        if (refs > 0) { if (!only_call_arg) only_call_arg = false; break; }
                    }
                    if (only_call_arg) {
                        /* skip emit; CALL arg loader will use IMM def */
                        deferred = true;
                    }
                }
                if (!deferred) {
                    pending_imm_temp = -1;
                    if (ins->imm == 0) fprintf(out, "    xorl %%eax, %%eax\n");
                    else if (ins->imm > 0 && ins->imm <= 0x7fffffff) fprintf(out, "    movl $%lld, %%eax\n", ins->imm);
                    else fprintf(out, "    movq $%lld, %%rax\n", ins->imm);
                    emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                }
                break;
            }
            case IR_OP_FIMM:
                if (ins->imm == 0) fprintf(out, "    xorl %%eax, %%eax\n");
                else if (ins->imm > 0 && ins->imm <= 0x7fffffff) fprintf(out, "    movl $%lld, %%eax\n", ins->imm);
                else fprintf(out, "    movq $%lld, %%rax\n", ins->imm);
                emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                break;
            case IR_OP_MOV:
                emit_load_temp(out, f, ins->a, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                if (temp_use_count && ins->dst >= 0 && ins->dst < f->temp_count && temp_use_count[ins->dst] == 0) {
                    /* dead copy: keep source in rax cache */
                    rax_temp = ins->a;
                } else {
                    emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                }
                break;
            case IR_OP_NEG:
                emit_load_temp(out, f, ins->a, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                fprintf(out, "    negq %%rax\n");
                emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                break;
            case IR_OP_NOT: {
                int not_preg = -1;
                if (ins->a >= 0 && ins->a < f->temp_count) {
                    int la = (temp_alias_local && temp_alias_local[ins->a] >= 0) ? temp_alias_local[ins->a] : -1;
                    if (la < 0) {
                        for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==ins->a) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) not_preg=gpi; break; } }
                    }
                }
                if (not_preg >= 0) {
                    fprintf(out, "    testq %s, %s\n", arg_regs[not_preg], arg_regs[not_preg]);
                } else {
                    emit_load_temp(out, f, ins->a, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                    fprintf(out, "    testq %%rax, %%rax\n");
                }
                fprintf(out, "    sete %%al\n");
                fprintf(out, "    movzbq %%al, %%rax\n");
                emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                break;
            }
            case IR_OP_ADD:
            case IR_OP_SUB:
            case IR_OP_MUL: {
                int lhs = ins->a, rhs = ins->b;
                bool comm = (ins->op == IR_OP_ADD || ins->op == IR_OP_MUL);
                /* immediate operand peephole (deferred imm in rax not emitted) */
                if (pending_imm_temp >= 0) {
                    if (ins->op == IR_OP_SUB && rhs == pending_imm_temp && lhs != pending_imm_temp) {
                        int lhs_preg3 = -1;
                        if (lhs >= 0 && lhs < f->temp_count) {
                            int lhs_alias = (temp_alias_local && temp_alias_local[lhs] >= 0) ? temp_alias_local[lhs] : -1;
                            if (lhs_alias < 0) {
                                for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==lhs) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) lhs_preg3=gpi; break; } }
                            }
                        }
                        if (lhs_preg3 >= 0 && rax_temp != lhs && pending_imm_val >= (long long)-2147483647LL && pending_imm_val <= 2147483647LL) {
                            bool fused_subparam = false;
                            if (temp_use_count && ins->dst>=0 && ins->dst<f->temp_count && temp_use_count[ins->dst]==1 && i+1 < f->code.count) {
                                IRInst *naddp = &f->code.items[i+1];
                                if (naddp->op == IR_OP_ADD && (naddp->a == ins->dst || naddp->b == ins->dst)) {
                                    int other_add = (naddp->a == ins->dst) ? naddp->b : naddp->a;
                                    int other_add_preg = -1;
                                    if (other_add >= 0 && other_add < f->temp_count) {
                                        int oa = (temp_alias_local && temp_alias_local[other_add] >= 0) ? temp_alias_local[other_add] : -1;
                                        if (oa < 0) {
                                            for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==other_add) { int gpi2=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi2>=0 && gpi2<6 && gp_live[gpi2]) other_add_preg=gpi2; break; } }
                                        }
                                    }
                                    if (other_add_preg >= 0) {
                                        bool fused_disp2 = false;
                                        if (temp_use_count && naddp->dst>=0 && naddp->dst<f->temp_count && temp_use_count[naddp->dst]==1 && i+3 < f->code.count) {
                                            IRInst *nimm2 = &f->code.items[i+2];
                                            IRInst *nadd2 = &f->code.items[i+3];
                                            if (nimm2->op == IR_OP_IMM && imm_is_deferred(f, i+2, temp_use_count) && nimm2->imm >= (long long)-2147483648LL && nimm2->imm <= 2147483647LL) {
                                                bool is_add2 = (nadd2->op == IR_OP_ADD && (nadd2->a == naddp->dst || nadd2->b == naddp->dst));
                                                bool is_sub2 = (nadd2->op == IR_OP_SUB && nadd2->a == naddp->dst && nadd2->b == nimm2->dst);
                                                int add_imm_temp2 = is_add2 ? ((nadd2->a == naddp->dst) ? nadd2->b : nadd2->a) : -1;
                                                long long disp2 = 0; bool ok_disp2 = false;
                                                if (is_add2 && add_imm_temp2 == nimm2->dst) { disp2 = (-pending_imm_val) + nimm2->imm; ok_disp2 = (disp2 >= (long long)-2147483648LL && disp2 <= 2147483647LL); }
                                                else if (is_sub2) { disp2 = (-pending_imm_val) - nimm2->imm; ok_disp2 = (disp2 >= (long long)-2147483648LL && disp2 <= 2147483647LL); }
                                                if (ok_disp2) {
                                                    fprintf(out, "    leaq %lld(%s,%s), %%rax\n", disp2, arg_regs[lhs_preg3], arg_regs[other_add_preg]);
                                                    pending_imm_temp = -1;
                                                    emit_store_temp(out, f, "%rax", nadd2->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+3, effective_local_count);
                                                    i += 3;
                                                    break;
                                                }
                                            }
                                        }
                                        if (!fused_disp2) {
                                            fprintf(out, "    leaq %lld(%s,%s), %%rax\n", -pending_imm_val, arg_regs[lhs_preg3], arg_regs[other_add_preg]);
                                            pending_imm_temp = -1;
                                            emit_store_temp(out, f, "%rax", naddp->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+1, effective_local_count);
                                            i++;
                                            break;
                                        }
                                    }
                                }
                            }
                            fprintf(out, "    leaq %lld(%s), %%rax\n", -pending_imm_val, arg_regs[lhs_preg3]);
                        } else {
                            emit_load_temp(out, f, lhs, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                            if (pending_imm_val == 1) fprintf(out, "    decq %%rax\n");
                            else if (pending_imm_val == -1) fprintf(out, "    incq %%rax\n");
                            else fprintf(out, "    subq $%lld, %%rax\n", pending_imm_val);
                        }
                        pending_imm_temp = -1;
                        emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                        break;
                    }
                    if (comm && (rhs == pending_imm_temp || lhs == pending_imm_temp)) {
                        int other = (rhs == pending_imm_temp) ? lhs : rhs;
                        if (other != pending_imm_temp) {
                            /* fuse add-imm + store_local back to same local as memory op */
                            if (ins->op == IR_OP_ADD && temp_alias_local && other >= 0 && other < f->temp_count && temp_alias_local[other] >= 0 &&
                                i + 1 < f->code.count && temp_use_count && ins->dst >= 0 && ins->dst < f->temp_count && temp_use_count[ins->dst] == 1) {
                                IRInst *sn = &f->code.items[i+1];
                                int loc = temp_alias_local[other];
                                if (sn->op == IR_OP_STORE_LOCAL && sn->b == ins->dst && sn->a == loc) {
                                    if (pending_imm_val == 1) fprintf(out, "    incq %d(%%rbp)\n", slot_offset(loc,0));
                                    else if (pending_imm_val == -1) fprintf(out, "    decq %d(%%rbp)\n", slot_offset(loc,0));
                                    else fprintf(out, "    addq $%lld, %d(%%rbp)\n", pending_imm_val, slot_offset(loc,0));
                                    for (int _t=0; _t<f->temp_count; _t++) { if (temp_alias_local[_t] == loc) temp_alias_local[_t] = -1; }
                                    rax_temp = -1; rax_local = -1; pending_imm_temp = -1;
                                    i++; /* skip STORE_LOCAL */
                                    break;
                                }
                            }
                            int other_preg = -1;
                            if (other >= 0 && other < f->temp_count) {
                                int other_alias = (temp_alias_local && temp_alias_local[other] >= 0) ? temp_alias_local[other] : -1;
                                if (other_alias < 0) {
                                    for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==other) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) other_preg=gpi; break; } }
                                }
                            }
                            if (other_preg >= 0 && rax_temp != other) {
                                if (ins->op == IR_OP_ADD) {
                                    bool fused_add_mul = false;
                                    /* fuse add(param,imm1) + mul(result,imm2) -> lea scaled */
                                    if (temp_use_count && ins->dst>=0 && ins->dst<f->temp_count && temp_use_count[ins->dst]==1 && i+2 < f->code.count) {
                                        IRInst *nimm = &f->code.items[i+1];
                                        IRInst *nmul = &f->code.items[i+2];
                                        if (nimm->op == IR_OP_IMM && imm_is_deferred(f, i+1, temp_use_count) && nmul->op == IR_OP_MUL && (nmul->a == ins->dst || nmul->b == ins->dst)) {
                                            int mul_imm_temp = (nmul->a == ins->dst) ? nmul->b : nmul->a;
                                            if (mul_imm_temp == nimm->dst) {
                                                long long mv2 = nimm->imm;
                                                long long disp = pending_imm_val * mv2;
                                                if (disp >= (long long)-2147483648LL && disp <= 2147483647LL) {
                                                    if (mv2 == 2) { fprintf(out, "    leaq %lld(%s,%s), %%rax\n", disp, arg_regs[other_preg], arg_regs[other_preg]); fused_add_mul = true; }
                                                    else if (mv2 == 4) { fprintf(out, "    leaq %lld(,%s,4), %%rax\n", disp, arg_regs[other_preg]); fused_add_mul = true; }
                                                    else if (mv2 == 8) { fprintf(out, "    leaq %lld(,%s,8), %%rax\n", disp, arg_regs[other_preg]); fused_add_mul = true; }
                                                    else if (mv2 == 3) { fprintf(out, "    leaq %lld(%s,%s,2), %%rax\n", disp, arg_regs[other_preg], arg_regs[other_preg]); fused_add_mul = true; }
                                                    else if (mv2 == 5) { fprintf(out, "    leaq %lld(%s,%s,4), %%rax\n", disp, arg_regs[other_preg], arg_regs[other_preg]); fused_add_mul = true; }
                                                    else if (mv2 == 9) { fprintf(out, "    leaq %lld(%s,%s,8), %%rax\n", disp, arg_regs[other_preg], arg_regs[other_preg]); fused_add_mul = true; }
                                                    if (fused_add_mul) {
                                                        pending_imm_temp = -1;
                                                        emit_store_temp(out, f, "%rax", nmul->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+2, effective_local_count);
                                                        i += 2; /* skip IMM + MUL */
                                                        break;
                                                    }
                                                }
                                            }
                                        }
                                    }
                                    if (!fused_add_mul) {
                                        bool fused_addparam = false;
                                        if (temp_use_count && ins->dst>=0 && ins->dst<f->temp_count && temp_use_count[ins->dst]==1 && i+1 < f->code.count
                                            && pending_imm_val >= (long long)-2147483648LL && pending_imm_val <= 2147483647LL) {
                                            IRInst *naddp = &f->code.items[i+1];
                                            if (naddp->op == IR_OP_ADD && (naddp->a == ins->dst || naddp->b == ins->dst)) {
                                                int other_add = (naddp->a == ins->dst) ? naddp->b : naddp->a;
                                                int other_add_preg = -1;
                                                if (other_add >= 0 && other_add < f->temp_count) {
                                                    int oa = (temp_alias_local && temp_alias_local[other_add] >= 0) ? temp_alias_local[other_add] : -1;
                                                    if (oa < 0) {
                                                        for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==other_add) { int gpi2=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi2>=0 && gpi2<6 && gp_live[gpi2]) other_add_preg=gpi2; break; } }
                                                    }
                                                }
                                                if (other_add_preg >= 0) {
                                                    bool fused_disp2 = false;
                                                    if (temp_use_count && naddp->dst>=0 && naddp->dst<f->temp_count && temp_use_count[naddp->dst]==1 && i+3 < f->code.count) {
                                                        IRInst *nimm2 = &f->code.items[i+2];
                                                        IRInst *nadd2 = &f->code.items[i+3];
                                                        if (nimm2->op == IR_OP_IMM && imm_is_deferred(f, i+2, temp_use_count) && nimm2->imm >= (long long)-2147483648LL && nimm2->imm <= 2147483647LL) {
                                                            bool is_add2 = (nadd2->op == IR_OP_ADD && (nadd2->a == naddp->dst || nadd2->b == naddp->dst));
                                                            bool is_sub2 = (nadd2->op == IR_OP_SUB && nadd2->a == naddp->dst && nadd2->b == nimm2->dst);
                                                            int add_imm_temp2 = is_add2 ? ((nadd2->a == naddp->dst) ? nadd2->b : nadd2->a) : -1;
                                                            long long disp2 = 0; bool ok_disp2 = false;
                                                            if (is_add2 && add_imm_temp2 == nimm2->dst) { disp2 = pending_imm_val + nimm2->imm; ok_disp2 = (disp2 >= (long long)-2147483648LL && disp2 <= 2147483647LL); }
                                                            else if (is_sub2) { disp2 = pending_imm_val - nimm2->imm; ok_disp2 = (disp2 >= (long long)-2147483648LL && disp2 <= 2147483647LL); }
                                                            if (ok_disp2) {
                                                                fprintf(out, "    leaq %lld(%s,%s), %%rax\n", disp2, arg_regs[other_preg], arg_regs[other_add_preg]);
                                                                pending_imm_temp = -1;
                                                                emit_store_temp(out, f, "%rax", nadd2->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+3, effective_local_count);
                                                                i += 3;
                                                                fused_addparam = true;
                                                                fused_disp2 = true;
                                                                break;
                                                            }
                                                        }
                                                    }
                                                    if (!fused_disp2) {
                                                        fprintf(out, "    leaq %lld(%s,%s), %%rax\n", pending_imm_val, arg_regs[other_preg], arg_regs[other_add_preg]);
                                                        pending_imm_temp = -1;
                                                        emit_store_temp(out, f, "%rax", naddp->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+1, effective_local_count);
                                                        i++;
                                                        fused_addparam = true;
                                                        break;
                                                    }
                                                }
                                            }
                                        }
                                        if (!fused_addparam) {
                                            if (pending_imm_val >= (long long)-2147483648LL && pending_imm_val <= 2147483647LL)
                                                fprintf(out, "    leaq %lld(%s), %%rax\n", pending_imm_val, arg_regs[other_preg]);
                                            else { fprintf(out, "    movq %s, %%rax\n", arg_regs[other_preg]); fprintf(out, "    addq $%lld, %%rax\n", pending_imm_val); }
                                        }
                                    }
                                } else {
                                    long long mv = pending_imm_val;
                                    int sh = -1;
                                    if (mv > 0 && (mv & (mv - 1)) == 0) { int k = 0; long long t = mv; while (t > 1) { t >>= 1; k++; } sh = k; }
                                    /* fuse mul(param,scale) + add(other_param, result) -> lea (other, param, scale) */
                                    bool fused_lea = false;
                                    if ((mv==2||mv==3||mv==4||mv==5||mv==8||mv==9) && temp_use_count && ins->dst>=0 && ins->dst<f->temp_count && temp_use_count[ins->dst]==1 && i+1 < f->code.count) {
                                        IRInst *nadd = &f->code.items[i+1];
                                        if ((nadd->op == IR_OP_ADD && (nadd->a == ins->dst || nadd->b == ins->dst)) ||
                                            (nadd->op == IR_OP_SUB && nadd->a == ins->dst)) {
                                            int other_add = (nadd->op == IR_OP_ADD) ? ((nadd->a == ins->dst) ? nadd->b : nadd->a) : nadd->b;
                                            int other_add_preg = -1;
                                            if (other_add >= 0 && other_add < f->temp_count) {
                                                int oa = (temp_alias_local && temp_alias_local[other_add] >= 0) ? temp_alias_local[other_add] : -1;
                                                if (oa < 0) {
                                                    for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==other_add) { int gpi2=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi2>=0 && gpi2<6 && gp_live[gpi2]) other_add_preg=gpi2; break; } }
                                                }
                                            }
                                            if (other_add_preg >= 0) {
                                                if (nadd->op == IR_OP_ADD && (mv==2||mv==4||mv==8)) {
                                                    const char *base = arg_regs[other_add_preg];
                                                    const char *idxr = arg_regs[other_preg];
                                                    int scale = (int)mv;
                                                    bool fused_disp2 = false;
                                                    if (temp_use_count && nadd->dst>=0 && nadd->dst<f->temp_count && temp_use_count[nadd->dst]==1 && i+3 < f->code.count) {
                                                        IRInst *nimm2 = &f->code.items[i+2];
                                                        IRInst *nadd2 = &f->code.items[i+3];
                                                        if (nimm2->op == IR_OP_IMM && imm_is_deferred(f, i+2, temp_use_count) && nimm2->imm >= (long long)-2147483648LL && nimm2->imm <= 2147483647LL) {
                                                            bool is_add2 = (nadd2->op == IR_OP_ADD && (nadd2->a == nadd->dst || nadd2->b == nadd->dst));
                                                            bool is_sub2 = (nadd2->op == IR_OP_SUB && nadd2->a == nadd->dst && nadd2->b == nimm2->dst);
                                                            int add_imm_temp2 = is_add2 ? ((nadd2->a == nadd->dst) ? nadd2->b : nadd2->a) : -1;
                                                            long long disp = 0; bool ok_disp = false;
                                                            if (is_add2 && add_imm_temp2 == nimm2->dst) { disp = nimm2->imm; ok_disp = true; }
                                                            else if (is_sub2) { disp = -nimm2->imm; ok_disp = (disp >= (long long)-2147483648LL && disp <= 2147483647LL); }
                                                            if (ok_disp) {
                                                                fprintf(out, "    leaq %lld(%s,%s,%d), %%rax\n", disp, base, idxr, scale);
                                                                pending_imm_temp = -1;
                                                                emit_store_temp(out, f, "%rax", nadd2->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+3, effective_local_count);
                                                                i += 3;
                                                                fused_lea = true;
                                                                fused_disp2 = true;
                                                                break;
                                                            }
                                                        }
                                                    }
                                                    if (!fused_disp2) {
                                                        fprintf(out, "    leaq (%s,%s,%d), %%rax\n", base, idxr, scale);
                                                        pending_imm_temp = -1;
                                                        emit_store_temp(out, f, "%rax", nadd->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+1, effective_local_count);
                                                        i++; /* skip ADD */
                                                        fused_lea = true;
                                                        break; /* break switch (handled) */
                                                    }
                                                } else if (other_add_preg == other_preg) {
                                                    /* mul(param,scale) - param => param*(scale-1) */
                                                    int scale2 = (int)mv - 1;
                                                    bool ok2 = true;
                                                    if (scale2 == 1) fprintf(out, "    movq %s, %%rax\n", arg_regs[other_preg]);
                                                    else if (scale2 == 2) fprintf(out, "    leaq (%s,%s), %%rax\n", arg_regs[other_preg], arg_regs[other_preg]);
                                                    else if (scale2 == 3) fprintf(out, "    leaq (%s,%s,2), %%rax\n", arg_regs[other_preg], arg_regs[other_preg]);
                                                    else if (scale2 == 4) fprintf(out, "    leaq (,%s,4), %%rax\n", arg_regs[other_preg]);
                                                    else if (scale2 == 5) fprintf(out, "    leaq (%s,%s,4), %%rax\n", arg_regs[other_preg], arg_regs[other_preg]);
                                                    else if (scale2 == 8) fprintf(out, "    leaq (,%s,8), %%rax\n", arg_regs[other_preg]);
                                                    else ok2 = false;
                                                    if (ok2) {
                                                        pending_imm_temp = -1;
                                                        emit_store_temp(out, f, "%rax", nadd->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+1, effective_local_count);
                                                        i++; /* skip SUB */
                                                        fused_lea = true;
                                                        break;
                                                    }
                                                }
                                            }
                                        }
                                        /* fuse mul(param,scale) + imm/add -> lea disp(base,index,scale) */
                                        if (!fused_lea && i+2 < f->code.count) {
                                            IRInst *nimm2 = &f->code.items[i+1];
                                            IRInst *nadd2 = &f->code.items[i+2];
                                            if (nimm2->op == IR_OP_IMM && imm_is_deferred(f, i+1, temp_use_count) && nimm2->imm >= (long long)-2147483648LL && nimm2->imm <= 2147483647LL) {
                                                bool is_add = (nadd2->op == IR_OP_ADD && (nadd2->a == ins->dst || nadd2->b == ins->dst));
                                                bool is_sub = (nadd2->op == IR_OP_SUB && nadd2->a == ins->dst && nadd2->b == nimm2->dst);
                                                int add_imm_temp2 = is_add ? ((nadd2->a == ins->dst) ? nadd2->b : nadd2->a) : -1;
                                                long long disp = 0;
                                                bool ok_disp = false;
                                                if (is_add && add_imm_temp2 == nimm2->dst) { disp = nimm2->imm; ok_disp = true; }
                                                else if (is_sub) { disp = -nimm2->imm; ok_disp = (disp >= (long long)-2147483648LL && disp <= 2147483647LL); }
                                                if (ok_disp) {
                                                    int scale = (int)mv;
                                                    bool ok2 = true;
                                                    if (scale == 4 || scale == 8) fprintf(out, "    leaq %lld(,%s,%d), %%rax\n", disp, arg_regs[other_preg], scale);
                                                    else if (scale == 2) fprintf(out, "    leaq %lld(%s,%s), %%rax\n", disp, arg_regs[other_preg], arg_regs[other_preg]);
                                                    else if (scale == 3) fprintf(out, "    leaq %lld(%s,%s,2), %%rax\n", disp, arg_regs[other_preg], arg_regs[other_preg]);
                                                    else if (scale == 5) fprintf(out, "    leaq %lld(%s,%s,4), %%rax\n", disp, arg_regs[other_preg], arg_regs[other_preg]);
                                                    else if (scale == 9) fprintf(out, "    leaq %lld(%s,%s,8), %%rax\n", disp, arg_regs[other_preg], arg_regs[other_preg]);
                                                    else ok2 = false;
                                                    if (ok2) {
                                                        pending_imm_temp = -1;
                                                        emit_store_temp(out, f, "%rax", nadd2->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+2, effective_local_count);
                                                        i += 2;
                                                        fused_lea = true;
                                                        break;
                                                    }
                                                }
                                            }
                                        }
                                    }
                                    if (!fused_lea) {
                                        if (mv == 2) fprintf(out, "    leaq (%s,%s), %%rax\n", arg_regs[other_preg], arg_regs[other_preg]);
                                        else if (mv == 4) fprintf(out, "    leaq (,%s,4), %%rax\n", arg_regs[other_preg]);
                                        else if (mv == 8) fprintf(out, "    leaq (,%s,8), %%rax\n", arg_regs[other_preg]);
                                        else if (sh > 0) { fprintf(out, "    movq %s, %%rax\n", arg_regs[other_preg]); fprintf(out, "    shlq $%d, %%rax\n", sh); }
                                        else if (mv == 3) fprintf(out, "    leaq (%s,%s,2), %%rax\n", arg_regs[other_preg], arg_regs[other_preg]);
                                        else if (mv == 5) fprintf(out, "    leaq (%s,%s,4), %%rax\n", arg_regs[other_preg], arg_regs[other_preg]);
                                        else if (mv == 9) fprintf(out, "    leaq (%s,%s,8), %%rax\n", arg_regs[other_preg], arg_regs[other_preg]);
                                        else if (mv == 1) { fprintf(out, "    movq %s, %%rax\n", arg_regs[other_preg]); }
                                        else if (mv == -1) { fprintf(out, "    movq %s, %%rax\n", arg_regs[other_preg]); fprintf(out, "    negq %%rax\n"); }
                                        else { fprintf(out, "    imulq $%lld, %s, %%rax\n", pending_imm_val, arg_regs[other_preg]); }
                                    }
                                }
                            } else {
                                emit_load_temp(out, f, other, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                                if (ins->op == IR_OP_ADD) {
                                    if (pending_imm_val == 1) fprintf(out, "    incq %%rax\n");
                                    else if (pending_imm_val == -1) fprintf(out, "    decq %%rax\n");
                                    else fprintf(out, "    addq $%lld, %%rax\n", pending_imm_val);
                                } else {
                                    long long mv = pending_imm_val;
                                    int sh = -1;
                                    if (mv > 0 && (mv & (mv - 1)) == 0) {
                                        int k = 0; long long t = mv; while (t > 1) { t >>= 1; k++; } sh = k;
                                    }
                                    if (sh > 0) fprintf(out, "    shlq $%d, %%rax\n", sh);
                                    else if (mv == 3) fprintf(out, "    leaq (%%rax,%%rax,2), %%rax\n");
                                    else if (mv == 5) fprintf(out, "    leaq (%%rax,%%rax,4), %%rax\n");
                                    else if (mv == 9) fprintf(out, "    leaq (%%rax,%%rax,8), %%rax\n");
                                    else if (mv == 1) { /* identity, no-op */ }
                                    else if (mv == -1) fprintf(out, "    negq %%rax\n");
                                    else fprintf(out, "    imulq $%lld, %%rax, %%rax\n", pending_imm_val);
                                }
                            }
                            pending_imm_temp = -1;
                            emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                            break;
                        }
                    }
                    /* fallthrough: materialize deferred imm */
                    /* materialize deferred imm (cannot use imm form) */
                    if (pending_imm_val == 0) fprintf(out, "    xorl %%eax, %%eax\n");
                    else if (pending_imm_val > 0 && pending_imm_val <= 0x7fffffff) fprintf(out, "    movl $%lld, %%eax\n", pending_imm_val);
                    else fprintf(out, "    movq $%lld, %%rax\n", pending_imm_val);
                    emit_store_slot(out, "%rax", temp_slot_mapped(temp_slot_map, effective_local_count, pending_imm_temp));
                    rax_temp = pending_imm_temp;
                    rax_local = -1;
                    pending_imm_temp = -1;
                }
                /* fuse add/sub + store_local back to same local as memory op */
                if ((ins->op == IR_OP_ADD || ins->op == IR_OP_SUB) && temp_alias_local &&
                    i + 1 < f->code.count && temp_use_count && ins->dst >= 0 && ins->dst < f->temp_count && temp_use_count[ins->dst] == 1) {
                    IRInst *sn = &f->code.items[i+1];
                    if (sn->op == IR_OP_STORE_LOCAL) {
                        int loc = sn->a;
                        int cand_lhs = lhs, cand_rhs = rhs;
                        bool ok = false;
                        /* try lhs == local, rhs == other */
                        if (cand_lhs >= 0 && cand_lhs < f->temp_count && temp_alias_local[cand_lhs] == loc) ok = true;
                        /* try commuted add */
                        if (!ok && ins->op == IR_OP_ADD && cand_rhs >= 0 && cand_rhs < f->temp_count && temp_alias_local[cand_rhs] == loc) {
                            int t=cand_lhs; cand_lhs=cand_rhs; cand_rhs=t; ok = true;
                        }
                        if (ok && sn->b == ins->dst) {
                            emit_load_temp(out, f, cand_rhs, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                            if (ins->op == IR_OP_ADD) fprintf(out, "    addq %%rax, %d(%%rbp)\n", slot_offset(loc,0));
                            else fprintf(out, "    subq %%rax, %d(%%rbp)\n", slot_offset(loc,0));
                            for (int _t=0; _t<f->temp_count; _t++) { if (temp_alias_local[_t] == loc) temp_alias_local[_t] = -1; }
                            rax_temp = -1; rax_local = -1;
                            i++; /* skip STORE_LOCAL */
                            break;
                        }
                    }
                }
                if (comm && rax_temp == rhs && rax_temp != lhs) { lhs = ins->b; rhs = ins->a; }
                if (lhs == rhs && (ins->op == IR_OP_ADD || ins->op == IR_OP_MUL)) {
                    int self_preg = -1;
                    if (ins->op == IR_OP_ADD && rax_temp != lhs && lhs >= 0 && lhs < f->temp_count) {
                        int la = (temp_alias_local && temp_alias_local[lhs] >= 0) ? temp_alias_local[lhs] : -1;
                        if (la < 0) {
                            for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==lhs) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) self_preg=gpi; break; } }
                        }
                    }
                    if (self_preg >= 0) {
                        bool fused_self = false;
                        /* fuse self-add + add(param) -> lea (other,self,2) */
                        if (!fused_self && temp_use_count && ins->dst>=0 && ins->dst<f->temp_count && temp_use_count[ins->dst]==1 && i+1 < f->code.count) {
                            IRInst *naddp = &f->code.items[i+1];
                            if (naddp->op == IR_OP_ADD && (naddp->a == ins->dst || naddp->b == ins->dst)) {
                                int other_add = (naddp->a == ins->dst) ? naddp->b : naddp->a;
                                int other_add_preg = -1;
                                if (other_add >= 0 && other_add < f->temp_count) {
                                    int oa = (temp_alias_local && temp_alias_local[other_add] >= 0) ? temp_alias_local[other_add] : -1;
                                    if (oa < 0) {
                                        for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==other_add) { int gpi2=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi2>=0 && gpi2<6 && gp_live[gpi2]) other_add_preg=gpi2; break; } }
                                    }
                                }
                                if (other_add_preg >= 0) {
                                    bool fused_disp2 = false;
                                    /* a+a+a+a => 4*a (only when same param) */
                                    if (other_add_preg == self_preg && temp_use_count && naddp->dst>=0 && naddp->dst<f->temp_count && temp_use_count[naddp->dst]==1 && i+2 < f->code.count) {
                                        IRInst *nadd3 = &f->code.items[i+2];
                                        if (nadd3->op == IR_OP_ADD && (nadd3->a == naddp->dst || nadd3->b == naddp->dst)) {
                                            int other3 = (nadd3->a == naddp->dst) ? nadd3->b : nadd3->a;
                                            int other3_preg = -1;
                                            if (other3 >= 0 && other3 < f->temp_count) {
                                                int oa3 = (temp_alias_local && temp_alias_local[other3] >= 0) ? temp_alias_local[other3] : -1;
                                                if (oa3 < 0) {
                                                    for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==other3) { int gpi3=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi3>=0 && gpi3<6 && gp_live[gpi3]) other3_preg=gpi3; break; } }
                                                }
                                            }
                                            if (other3_preg == self_preg) {
                                                bool fused4disp = false;
                                                if (temp_use_count && nadd3->dst>=0 && nadd3->dst<f->temp_count && temp_use_count[nadd3->dst]==1 && i+4 < f->code.count) {
                                                    IRInst *nimm4 = &f->code.items[i+3];
                                                    IRInst *nadd4 = &f->code.items[i+4];
                                                    if (nimm4->op == IR_OP_IMM && imm_is_deferred(f, i+3, temp_use_count) && nimm4->imm >= (long long)-2147483648LL && nimm4->imm <= 2147483647LL) {
                                                        bool is_add4 = (nadd4->op == IR_OP_ADD && (nadd4->a == nadd3->dst || nadd4->b == nadd3->dst));
                                                        bool is_sub4 = (nadd4->op == IR_OP_SUB && nadd4->a == nadd3->dst && nadd4->b == nimm4->dst);
                                                        int add_imm_temp4 = is_add4 ? ((nadd4->a == nadd3->dst) ? nadd4->b : nadd4->a) : -1;
                                                        long long disp4 = 0; bool ok_disp4 = false;
                                                        if (is_add4 && add_imm_temp4 == nimm4->dst) { disp4 = nimm4->imm; ok_disp4 = true; }
                                                        else if (is_sub4) { disp4 = -nimm4->imm; ok_disp4 = (disp4 >= (long long)-2147483648LL && disp4 <= 2147483647LL); }
                                                        if (ok_disp4) {
                                                            fprintf(out, "    leaq %lld(,%s,4), %%rax\n", disp4, arg_regs[self_preg]);
                                                            emit_store_temp(out, f, "%rax", nadd4->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+4, effective_local_count);
                                                            i += 4;
                                                            fused_self = true;
                                                            fused_disp2 = true;
                                                            fused4disp = true;
                                                        }
                                                    }
                                                }
                                                if (!fused4disp) {
                                                    fprintf(out, "    leaq (,%s,4), %%rax\n", arg_regs[self_preg]);
                                                    emit_store_temp(out, f, "%rax", nadd3->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+2, effective_local_count);
                                                    i += 2;
                                                    fused_self = true;
                                                    fused_disp2 = true;
                                                }
                                            }
                                        }
                                    }
                                    if (!fused_disp2 && temp_use_count && naddp->dst>=0 && naddp->dst<f->temp_count && temp_use_count[naddp->dst]==1 && i+3 < f->code.count) {
                                        IRInst *nimm2 = &f->code.items[i+2];
                                        IRInst *nadd2 = &f->code.items[i+3];
                                        if (nimm2->op == IR_OP_IMM && imm_is_deferred(f, i+2, temp_use_count) && nimm2->imm >= (long long)-2147483648LL && nimm2->imm <= 2147483647LL) {
                                            bool is_add2 = (nadd2->op == IR_OP_ADD && (nadd2->a == naddp->dst || nadd2->b == naddp->dst));
                                            bool is_sub2 = (nadd2->op == IR_OP_SUB && nadd2->a == naddp->dst && nadd2->b == nimm2->dst);
                                            int add_imm_temp2 = is_add2 ? ((nadd2->a == naddp->dst) ? nadd2->b : nadd2->a) : -1;
                                            long long disp = 0; bool ok_disp = false;
                                            if (is_add2 && add_imm_temp2 == nimm2->dst) { disp = nimm2->imm; ok_disp = true; }
                                            else if (is_sub2) { disp = -nimm2->imm; ok_disp = (disp >= (long long)-2147483648LL && disp <= 2147483647LL); }
                                            if (ok_disp) {
                                                fprintf(out, "    leaq %lld(%s,%s,2), %%rax\n", disp, arg_regs[other_add_preg], arg_regs[self_preg]);
                                                emit_store_temp(out, f, "%rax", nadd2->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+3, effective_local_count);
                                                i += 3;
                                                fused_self = true;
                                                fused_disp2 = true;
                                            }
                                        }
                                    }
                                    if (!fused_disp2) {
                                        fprintf(out, "    leaq (%s,%s,2), %%rax\n", arg_regs[other_add_preg], arg_regs[self_preg]);
                                        emit_store_temp(out, f, "%rax", naddp->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+1, effective_local_count);
                                        i++;
                                        fused_self = true;
                                    }
                                }
                            }
                        }
                        if (!fused_self && temp_use_count && ins->dst>=0 && ins->dst<f->temp_count && temp_use_count[ins->dst]==1 && i+2 < f->code.count) {
                            IRInst *nimm = &f->code.items[i+1];
                            IRInst *nadd = &f->code.items[i+2];
                            if (nimm->op == IR_OP_IMM && nimm->dst >= 0 && nimm->dst < f->temp_count && temp_use_count[nimm->dst] == 1 && nimm->imm >= (long long)-2147483648LL && nimm->imm <= 2147483647LL) {
                                bool is_add = (nadd->op == IR_OP_ADD && (nadd->a == ins->dst || nadd->b == ins->dst));
                                bool is_sub = (nadd->op == IR_OP_SUB && nadd->a == ins->dst && nadd->b == nimm->dst);
                                int add_imm_temp = is_add ? ((nadd->a == ins->dst) ? nadd->b : nadd->a) : -1;
                                long long disp = 0; bool ok_disp = false;
                                if (is_add && add_imm_temp == nimm->dst) { disp = nimm->imm; ok_disp = true; }
                                else if (is_sub) { disp = -nimm->imm; ok_disp = (disp >= (long long)-2147483648LL && disp <= 2147483647LL); }
                                if (ok_disp) {
                                    fprintf(out, "    leaq %lld(%s,%s), %%rax\n", disp, arg_regs[self_preg], arg_regs[self_preg]);
                                    emit_store_temp(out, f, "%rax", nadd->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+2, effective_local_count);
                                    i += 2;
                                    fused_self = true;
                                }
                            }
                        }
                        if (!fused_self) {
                            fprintf(out, "    leaq (%s,%s), %%rax\n", arg_regs[self_preg], arg_regs[self_preg]);
                            emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                        }
                    } else {
                        emit_load_temp(out, f, lhs, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                        if (ins->op == IR_OP_ADD) fprintf(out, "    addq %%rax, %%rax\n");
                        else fprintf(out, "    imulq %%rax, %%rax\n");
                        emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                    }
                } else {
                    int lhs_preg2b = -1; int rhs_preg2b = -1;
                    if (ins->op == IR_OP_ADD && rax_temp != lhs && rax_temp != rhs) {
                        int la = (temp_alias_local && lhs >= 0 && lhs < f->temp_count) ? temp_alias_local[lhs] : -1;
                        int ra = (temp_alias_local && rhs >= 0 && rhs < f->temp_count) ? temp_alias_local[rhs] : -1;
                        if (la < 0 && lhs >= 0 && lhs < f->temp_count) { for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==lhs) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) lhs_preg2b=gpi; break; } } }
                        if (ra < 0 && rhs >= 0 && rhs < f->temp_count) { for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==rhs) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) rhs_preg2b=gpi; break; } } }
                    }
                    if (lhs_preg2b >= 0 && rhs_preg2b >= 0) {
                        bool fused_disp = false;
                        if (temp_use_count && ins->dst>=0 && ins->dst<f->temp_count && temp_use_count[ins->dst]==1 && i+2 < f->code.count) {
                            IRInst *nimm = &f->code.items[i+1];
                            IRInst *nadd = &f->code.items[i+2];
                            if (nimm->op == IR_OP_IMM && imm_is_deferred(f, i+1, temp_use_count) && nimm->imm >= (long long)-2147483648LL && nimm->imm <= 2147483647LL) {
                                bool is_add = (nadd->op == IR_OP_ADD && (nadd->a == ins->dst || nadd->b == ins->dst));
                                bool is_sub = (nadd->op == IR_OP_SUB && nadd->a == ins->dst && nadd->b == nimm->dst);
                                int add_imm_temp = is_add ? ((nadd->a == ins->dst) ? nadd->b : nadd->a) : -1;
                                long long disp = 0; bool ok_disp = false;
                                if (is_add && add_imm_temp == nimm->dst) { disp = nimm->imm; ok_disp = true; }
                                else if (is_sub) { disp = -nimm->imm; ok_disp = (disp >= (long long)-2147483648LL && disp <= 2147483647LL); }
                                if (ok_disp) {
                                    fprintf(out, "    leaq %lld(%s,%s), %%rax\n", disp, arg_regs[lhs_preg2b], arg_regs[rhs_preg2b]);
                                    emit_store_temp(out, f, "%rax", nadd->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+2, effective_local_count);
                                    i += 2;
                                    fused_disp = true;
                                }
                            }
                        }
                        if (!fused_disp) {
                            fprintf(out, "    leaq (%s,%s), %%rax\n", arg_regs[lhs_preg2b], arg_regs[rhs_preg2b]);
                            emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                        }
                    } else {
                    {
                        bool lhs_loaded = false;
                        if (rax_temp == lhs) { lhs_loaded = true; }
                        if (!lhs_loaded) {
                            int a_alias = (temp_alias_local && lhs >= 0 && lhs < f->temp_count) ? temp_alias_local[lhs] : -1;
                            if (a_alias < 0) {
                                int preg = -1;
                                for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==lhs) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) preg=gpi; break; } }
                                if (preg >= 0) { fprintf(out, "    movq %s, %%rax\n", arg_regs[preg]); rax_temp = lhs; rax_local = -1; lhs_loaded = true; }
                            }
                        }
                        if (!lhs_loaded) emit_load_temp(out, f, lhs, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                    }
                    if (rax_temp != rhs && !temp_rax_only(f, rhs, temp_use_count)) {
                        int rhs_alias = (temp_alias_local && rhs >= 0 && rhs < f->temp_count) ? temp_alias_local[rhs] : -1;
                        int preg = -1;
                        if (rhs_alias < 0) {
                            for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==rhs) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) preg=gpi; break; } }
                        }
                        if (preg >= 0) {
                            if (ins->op == IR_OP_ADD) fprintf(out, "    addq %s, %%rax\n", arg_regs[preg]);
                            else if (ins->op == IR_OP_SUB) fprintf(out, "    subq %s, %%rax\n", arg_regs[preg]);
                            else fprintf(out, "    imulq %s, %%rax\n", arg_regs[preg]);
                        } else {
                            int rhs_slot = (rhs_alias >= 0) ? rhs_alias : temp_slot_mapped(temp_slot_map, effective_local_count, rhs);
                            if (ins->op == IR_OP_ADD) fprintf(out, "    addq %d(%%rbp), %%rax\n", slot_offset(rhs_slot, 0));
                            else if (ins->op == IR_OP_SUB) fprintf(out, "    subq %d(%%rbp), %%rax\n", slot_offset(rhs_slot, 0));
                            else fprintf(out, "    imulq %d(%%rbp), %%rax\n", slot_offset(rhs_slot, 0));
                        }
                    } else {
                        emit_load_temp(out, f, rhs, "%rcx", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                        if (ins->op == IR_OP_ADD) fprintf(out, "    addq %%rcx, %%rax\n");
                        else if (ins->op == IR_OP_SUB) fprintf(out, "    subq %%rcx, %%rax\n");
                        else fprintf(out, "    imulq %%rcx, %%rax\n");
                    }
                    emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                    }
                }
                break;
            }
            case IR_OP_DIV:
            case IR_OP_MOD: {
                bool lhs_loaded = false;
                if (rax_temp == ins->a) { lhs_loaded = true; }
                if (!lhs_loaded) {
                    int a_alias = (temp_alias_local && ins->a >= 0 && ins->a < f->temp_count) ? temp_alias_local[ins->a] : -1;
                    if (a_alias < 0) {
                        int preg = -1;
                        for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==ins->a) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) preg=gpi; break; } }
                        if (preg >= 0) { fprintf(out, "    movq %s, %%rax\n", arg_regs[preg]); rax_temp = ins->a; rax_local = -1; lhs_loaded = true; }
                    }
                }
                if (!lhs_loaded) emit_load_temp(out, f, ins->a, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                fprintf(out, "    cqto\n");
                if (rax_temp != ins->b && !temp_rax_only(f, ins->b, temp_use_count)) {
                    int rhs_alias = (temp_alias_local && ins->b >= 0 && ins->b < f->temp_count) ? temp_alias_local[ins->b] : -1;
                    int preg = -1;
                    if (rhs_alias < 0) {
                        for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==ins->b) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) preg=gpi; break; } }
                    }
                    if (preg >= 0) {
                        fprintf(out, "    idivq %s\n", arg_regs[preg]);
                    } else {
                        int rhs_slot = (rhs_alias >= 0) ? rhs_alias : temp_slot_mapped(temp_slot_map, effective_local_count, ins->b);
                        fprintf(out, "    idivq %d(%%rbp)\n", slot_offset(rhs_slot, 0));
                    }
                } else {
                    emit_load_temp(out, f, ins->b, "%rcx", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                    fprintf(out, "    idivq %%rcx\n");
                }
                if (ins->op == IR_OP_DIV) {
                    emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                } else {
                    if (temp_use_count && ins->dst >= 0 && ins->dst < f->temp_count && temp_use_count[ins->dst] == 0) {
                        rax_temp = -1;
                    } else if (next_consumes_temp_rax(f, i, ins->dst, temp_use_count)) {
                        fprintf(out, "    movq %%rdx, %%rax\n");
                        rax_temp = ins->dst; rax_local = -1;
                    } else {
                        emit_store_temp(out, f, "%rdx", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                        rax_temp = -1;
                    }
                }
                break;
            }
            case IR_OP_AND:
            case IR_OP_OR:
            case IR_OP_XOR: {
                int lhs = ins->a, rhs = ins->b;
                if (pending_imm_temp >= 0 && (rhs == pending_imm_temp || lhs == pending_imm_temp)) {
                    int other = (rhs == pending_imm_temp) ? lhs : rhs;
                    if (other != pending_imm_temp) {
                        emit_load_temp(out, f, other, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                        if (ins->op == IR_OP_AND) fprintf(out, "    andq $%lld, %%rax\n", pending_imm_val);
                        else if (ins->op == IR_OP_OR) fprintf(out, "    orq $%lld, %%rax\n", pending_imm_val);
                        else fprintf(out, "    xorq $%lld, %%rax\n", pending_imm_val);
                        pending_imm_temp = -1;
                        emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                        break;
                    }
                    /* fallthrough: materialize deferred imm */
                    /* materialize deferred imm (cannot use imm form) */
                    if (pending_imm_val == 0) fprintf(out, "    xorl %%eax, %%eax\n");
                    else if (pending_imm_val > 0 && pending_imm_val <= 0x7fffffff) fprintf(out, "    movl $%lld, %%eax\n", pending_imm_val);
                    else fprintf(out, "    movq $%lld, %%rax\n", pending_imm_val);
                    emit_store_slot(out, "%rax", temp_slot_mapped(temp_slot_map, effective_local_count, pending_imm_temp));
                    rax_temp = pending_imm_temp;
                    rax_local = -1;
                    pending_imm_temp = -1;
                }
                if (rax_temp == rhs && rax_temp != lhs) { lhs = ins->b; rhs = ins->a; }
                emit_load_temp(out, f, lhs, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                if (rax_temp != rhs && !temp_rax_only(f, rhs, temp_use_count)) {
                    int rhs_alias = (temp_alias_local && rhs >= 0 && rhs < f->temp_count) ? temp_alias_local[rhs] : -1;
                    int preg = -1;
                    if (rhs_alias < 0) {
                        for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==rhs) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) preg=gpi; break; } }
                    }
                    if (preg >= 0) {
                        if (ins->op == IR_OP_AND) fprintf(out, "    andq %s, %%rax\n", arg_regs[preg]);
                        else if (ins->op == IR_OP_OR) fprintf(out, "    orq %s, %%rax\n", arg_regs[preg]);
                        else fprintf(out, "    xorq %s, %%rax\n", arg_regs[preg]);
                    } else {
                        int rhs_slot = (rhs_alias >= 0) ? rhs_alias : temp_slot_mapped(temp_slot_map, effective_local_count, rhs);
                        if (ins->op == IR_OP_AND) fprintf(out, "    andq %d(%%rbp), %%rax\n", slot_offset(rhs_slot, 0));
                        else if (ins->op == IR_OP_OR) fprintf(out, "    orq %d(%%rbp), %%rax\n", slot_offset(rhs_slot, 0));
                        else fprintf(out, "    xorq %d(%%rbp), %%rax\n", slot_offset(rhs_slot, 0));
                    }
                } else {
                    emit_load_temp(out, f, rhs, "%rcx", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                    if (ins->op == IR_OP_AND) fprintf(out, "    andq %%rcx, %%rax\n");
                    else if (ins->op == IR_OP_OR) fprintf(out, "    orq %%rcx, %%rax\n");
                    else fprintf(out, "    xorq %%rcx, %%rax\n");
                }
                emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                break;
            }
            case IR_OP_SHL:
            case IR_OP_SHR:
                emit_load_temp(out, f, ins->a, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                emit_load_temp(out, f, ins->b, "%rcx", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                if (ins->op == IR_OP_SHL) fprintf(out, "    shlq %%cl, %%rax\n");
                else fprintf(out, "    sarq %%cl, %%rax\n");
                emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                break;
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE: {
                int lhs = ins->a, rhs = ins->b;
                IROp cmp_op = ins->op;
                bool use_imm = false;
                long long cmp_imm = 0;
                if (pending_imm_temp >= 0) {
                    if (rhs == pending_imm_temp && lhs != pending_imm_temp) {
                        use_imm = true; cmp_imm = pending_imm_val; /* lhs vs imm */
                    } else if (lhs == pending_imm_temp && rhs != pending_imm_temp) {
                        /* swap: imm(lhs) op rhs  => rhs swapped_op imm */
                        IROp swapped = cmp_op;
                        switch (cmp_op) {
                            case IR_OP_EQ: swapped = IR_OP_EQ; break;
                            case IR_OP_NE: swapped = IR_OP_NE; break;
                            case IR_OP_LT: swapped = IR_OP_GT; break;
                            case IR_OP_GT: swapped = IR_OP_LT; break;
                            case IR_OP_LE: swapped = IR_OP_GE; break;
                            case IR_OP_GE: swapped = IR_OP_LE; break;
                            default: break;
                        }
                        lhs = rhs; cmp_op = swapped; use_imm = true; cmp_imm = pending_imm_val;
                    }
                    if (!use_imm) {
                        /* materialize deferred imm (cannot use imm form) */
                        if (pending_imm_val == 0) fprintf(out, "    xorl %%eax, %%eax\n");
                        else if (pending_imm_val > 0 && pending_imm_val <= 0x7fffffff) fprintf(out, "    movl $%lld, %%eax\n", pending_imm_val);
                        else fprintf(out, "    movq $%lld, %%rax\n", pending_imm_val);
                        emit_store_slot(out, "%rax", temp_slot_mapped(temp_slot_map, effective_local_count, pending_imm_temp));
                        rax_temp = pending_imm_temp;
                        rax_local = -1;
                    }
                    pending_imm_temp = -1;
                }
                if (!use_imm && rax_temp == rhs && rax_temp != lhs) {
                    IROp swapped = cmp_op;
                    switch (cmp_op) {
                        case IR_OP_EQ: swapped = IR_OP_EQ; break;
                        case IR_OP_NE: swapped = IR_OP_NE; break;
                        case IR_OP_LT: swapped = IR_OP_GT; break;
                        case IR_OP_GT: swapped = IR_OP_LT; break;
                        case IR_OP_LE: swapped = IR_OP_GE; break;
                        case IR_OP_GE: swapped = IR_OP_LE; break;
                        default: break;
                    }
                    lhs = ins->b; rhs = ins->a; cmp_op = swapped;
                }
                /* peephole: compare immediately followed by BRZ/BRNZ on same temp */
                if (i + 1 < f->code.count && ins->dst >= 0 && ins->dst < f->temp_count && temp_use_count[ins->dst] == 1) {
                    IRInst *next = &f->code.items[i + 1];
                    if ((next->op == IR_OP_BRZ || next->op == IR_OP_BRNZ) && next->a == ins->dst) {
                        int lhs_preg = -1;
                        {
                            int lhs_alias = (temp_alias_local && lhs >= 0 && lhs < f->temp_count) ? temp_alias_local[lhs] : -1;
                            if (lhs_alias < 0 && lhs >= 0 && lhs < f->temp_count) {
                                for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==lhs) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) lhs_preg=gpi; break; } }
                            }
                        }
                        bool lhs_in_rax = true;
                        if (lhs_preg >= 0 && rax_temp != lhs) {
                            /* compare directly against live param reg */
                            lhs_in_rax = false;
                        } else {
                            emit_load_temp(out, f, lhs, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                        }
                        const char *lhs_reg = lhs_in_rax ? "%rax" : arg_regs[lhs_preg];
                        if (use_imm) {
                            if (cmp_imm == 0) fprintf(out, "    testq %s, %s\n", lhs_reg, lhs_reg);
                            else fprintf(out, "    cmpq $%lld, %s\n", cmp_imm, lhs_reg);
                        }
                        else if (rax_temp != rhs) {
                            int rhs_alias = (temp_alias_local && rhs >= 0 && rhs < f->temp_count) ? temp_alias_local[rhs] : -1;
                            int preg = -1;
                            if (rhs_alias < 0) {
                                for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==rhs) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) preg=gpi; break; } }
                            }
                            if (preg >= 0) {
                                fprintf(out, "    cmpq %s, %s\n", arg_regs[preg], lhs_reg);
                            } else if (!temp_rax_only(f, rhs, temp_use_count)) {
                                int rhs_slot = (rhs_alias >= 0) ? rhs_alias : temp_slot_mapped(temp_slot_map, effective_local_count, rhs);
                                fprintf(out, "    cmpq %d(%%rbp), %s\n", slot_offset(rhs_slot, 0), lhs_reg);
                            } else {
                                emit_load_temp(out, f, rhs, "%rcx", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc); fprintf(out, "    cmpq %%rcx, %s\n", lhs_reg);
                            }
                        }
                        else { emit_load_temp(out, f, rhs, "%rcx", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc); fprintf(out, "    cmpq %%rcx, %s\n", lhs_reg); }
                        const char *jcc = "je";
                        bool brz = (next->op == IR_OP_BRZ);
                        switch (cmp_op) {
                            case IR_OP_EQ: jcc = brz ? "jne" : "je"; break;
                            case IR_OP_NE: jcc = brz ? "je"  : "jne"; break;
                            case IR_OP_LT: jcc = brz ? "jge" : "jl"; break;
                            case IR_OP_GT: jcc = brz ? "jle" : "jg"; break;
                            case IR_OP_LE: jcc = brz ? "jg"  : "jle"; break;
                            case IR_OP_GE: jcc = brz ? "jl"  : "jge"; break;
                            default: break;
                        }
                        fprintf(out, "    %s %s\n", jcc, next->label);
                        /* cmp does not clobber rax; keep rax_temp=lhs for fallthrough only when lhs is in rax */
                        rax_local = -1;
                        if (lhs_in_rax) rax_temp = lhs;
                        /* seed target label if single-predecessor */
                        { int ec=0; for(size_t k=0;k<f->code.count;k++){ IROp kop=f->code.items[k].op; if ((kop==IR_OP_JMP||kop==IR_OP_BRZ||kop==IR_OP_BRNZ) && f->code.items[k].label && next->label && strcmp(f->code.items[k].label,next->label)==0) ec++; }
                          if (ec==1) { seed_label = next->label; seed_rax_temp = rax_temp; seed_rax_local = rax_local; } else { seed_label=NULL; } }
                        i++; /* skip BRZ/BRNZ */
                        break;
                    }
                }
                int lhs_preg2 = -1;
                {
                    int lhs_alias = (temp_alias_local && lhs >= 0 && lhs < f->temp_count) ? temp_alias_local[lhs] : -1;
                    if (lhs_alias < 0 && lhs >= 0 && lhs < f->temp_count) {
                        for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==lhs) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) lhs_preg2=gpi; break; } }
                    }
                }
                bool lhs_in_rax2 = true;
                if (lhs_preg2 >= 0 && rax_temp != lhs && !( !use_imm && rax_temp == rhs )) {
                    lhs_in_rax2 = false;
                } else {
                    emit_load_temp(out, f, lhs, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                }
                const char *lhs_reg = lhs_in_rax2 ? "%rax" : arg_regs[lhs_preg2];
                if (use_imm) {
                    if (cmp_imm == 0) fprintf(out, "    testq %s, %s\n", lhs_reg, lhs_reg);
                    else fprintf(out, "    cmpq $%lld, %s\n", cmp_imm, lhs_reg);
                }
                else if (rax_temp != rhs) {
                    int rhs_alias = (temp_alias_local && rhs >= 0 && rhs < f->temp_count) ? temp_alias_local[rhs] : -1;
                    int preg = -1;
                    if (rhs_alias < 0) {
                        for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==rhs) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) preg=gpi; break; } }
                    }
                    if (preg >= 0) {
                        fprintf(out, "    cmpq %s, %s\n", arg_regs[preg], lhs_reg);
                    } else if (!temp_rax_only(f, rhs, temp_use_count)) {
                        int rhs_slot = (rhs_alias >= 0) ? rhs_alias : temp_slot_mapped(temp_slot_map, effective_local_count, rhs);
                        fprintf(out, "    cmpq %d(%%rbp), %s\n", slot_offset(rhs_slot, 0), lhs_reg);
                    } else {
                        emit_load_temp(out, f, rhs, "%rcx", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc); fprintf(out, "    cmpq %%rcx, %s\n", lhs_reg);
                    }
                }
                else { /* rax_temp == rhs */ emit_load_temp(out, f, rhs, "%rcx", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc); fprintf(out, "    cmpq %%rcx, %s\n", lhs_reg); }
                const char *set = "sete";
                switch (cmp_op) {
                    case IR_OP_EQ: set = "sete"; break;
                    case IR_OP_NE: set = "setne"; break;
                    case IR_OP_LT: set = "setl"; break;
                    case IR_OP_GT: set = "setg"; break;
                    case IR_OP_LE: set = "setle"; break;
                    case IR_OP_GE: set = "setge"; break;
                    default: break;
                }
                fprintf(out, "    %s %%al\n", set);
                fprintf(out, "    movzbq %%al, %%rax\n");
                emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                break;
            }
            case IR_OP_FADD: case IR_OP_FSUB: case IR_OP_FMUL: case IR_OP_FDIV: {
                fprintf(out, "    movsd %d(%%rbp), %%xmm0\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->a), 0));
                fprintf(out, "    movsd %d(%%rbp), %%xmm1\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->b), 0));
                if (ins->op == IR_OP_FADD) fprintf(out, "    addsd %%xmm1, %%xmm0\n");
                else if (ins->op == IR_OP_FSUB) fprintf(out, "    subsd %%xmm1, %%xmm0\n");
                else if (ins->op == IR_OP_FMUL) fprintf(out, "    mulsd %%xmm1, %%xmm0\n");
                else fprintf(out, "    divsd %%xmm1, %%xmm0\n");
                fprintf(out, "    movsd %%xmm0, %d(%%rbp)\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst), 0));
                break;
            }
            case IR_OP_I2F:
                emit_load_temp(out, f, ins->a, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                fprintf(out, "    cvtsi2sdq %%rax, %%xmm0\n");
                fprintf(out, "    movsd %%xmm0, %d(%%rbp)\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst), 0));
                break;
            case IR_OP_F2I:
                fprintf(out, "    movsd %d(%%rbp), %%xmm0\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->a), 0));
                fprintf(out, "    cvttsd2siq %%xmm0, %%rax\n");
                emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                break;
            case IR_OP_F64_TO_F32:
                fprintf(out, "    movsd %d(%%rbp), %%xmm0\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->a), 0));
                fprintf(out, "    cvtsd2ss %%xmm0, %%xmm0\n");
                fprintf(out, "    cvtss2sd %%xmm0, %%xmm0\n");
                fprintf(out, "    movsd %%xmm0, %d(%%rbp)\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst), 0));
                break;
            case IR_OP_F32_TO_F64:
                /* slots store f64-bitpattern; f32 is represented as float-precision double */
                fprintf(out, "    movsd %d(%%rbp), %%xmm0\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->a), 0));
                fprintf(out, "    movsd %%xmm0, %d(%%rbp)\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst), 0));
                break;
            case IR_OP_F64_TO_F32BITS:
                fprintf(out, "    movsd %d(%%rbp), %%xmm0\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->a), 0));
                fprintf(out, "    cvtsd2ss %%xmm0, %%xmm0\n");
                fprintf(out, "    movd %%xmm0, %%eax\n");
                emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                break;
            case IR_OP_F32BITS_TO_F64:
                emit_load_temp(out, f, ins->a, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                fprintf(out, "    movd %%eax, %%xmm0\n");
                fprintf(out, "    cvtss2sd %%xmm0, %%xmm0\n");
                fprintf(out, "    movsd %%xmm0, %d(%%rbp)\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst), 0));
                break;
            case IR_OP_FEQ: case IR_OP_FNE: case IR_OP_FLT: case IR_OP_FGT: case IR_OP_FLE: case IR_OP_FGE: {
                /* peephole: float compare immediately followed by BRZ/BRNZ on same single-use temp */
                if (i + 1 < f->code.count && ins->dst >= 0 && ins->dst < f->temp_count && temp_use_count[ins->dst] == 1) {
                    IRInst *next = &f->code.items[i + 1];
                    if ((next->op == IR_OP_BRZ || next->op == IR_OP_BRNZ) && next->a == ins->dst) {
                        bool brz = (next->op == IR_OP_BRZ);
                        fprintf(out, "    movsd %d(%%rbp), %%xmm0\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->a), 0));
                        fprintf(out, "    movsd %d(%%rbp), %%xmm1\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->b), 0));
                        fprintf(out, "    ucomisd %%xmm1, %%xmm0\n");
                        switch (ins->op) {
                            case IR_OP_FLT: fprintf(out, "    %s %s\n", brz ? "jae" : "jb", next->label); break;
                            case IR_OP_FLE: fprintf(out, "    %s %s\n", brz ? "ja" : "jbe", next->label); break;
                            case IR_OP_FGT: fprintf(out, "    %s %s\n", brz ? "jbe" : "ja", next->label); break;
                            case IR_OP_FGE: fprintf(out, "    %s %s\n", brz ? "jb" : "jae", next->label); break;
                            case IR_OP_FEQ:
                                if (brz) { fprintf(out, "    jne %s\n", next->label); fprintf(out, "    jp %s\n", next->label); }
                                else { char skip[64]; snprintf(skip,sizeof(skip),".Lfcmp_skip_%zu",i); fprintf(out,"    jne %s\n",skip); fprintf(out,"    jp %s\n",skip); fprintf(out,"    jmp %s\n",next->label); fprintf(out,"%s:\n",skip); }
                                break;
                            case IR_OP_FNE:
                                if (!brz) { fprintf(out, "    jne %s\n", next->label); fprintf(out, "    jp %s\n", next->label); }
                                else { char skip[64]; snprintf(skip,sizeof(skip),".Lfcmp_skip_%zu",i); fprintf(out,"    jne %s\n",skip); fprintf(out,"    jp %s\n",skip); fprintf(out,"    jmp %s\n",next->label); fprintf(out,"%s:\n",skip); }
                                break;
                            default: break;
                        }
                        rax_temp = -1; rax_local = -1;
                        i++; /* skip BRZ/BRNZ */
                        break;
                    }
                }
                fprintf(out, "    movsd %d(%%rbp), %%xmm0\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->a), 0));
                fprintf(out, "    movsd %d(%%rbp), %%xmm1\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->b), 0));
                fprintf(out, "    ucomisd %%xmm1, %%xmm0\n");
                const char *set = "sete";
                switch (ins->op) {
                    case IR_OP_FEQ: set = "sete"; break;
                    case IR_OP_FNE: set = "setne"; break;
                    case IR_OP_FLT: set = "setb"; break;
                    case IR_OP_FGT: set = "seta"; break;
                    case IR_OP_FLE: set = "setbe"; break;
                    case IR_OP_FGE: set = "setae"; break;
                    default: break;
                }
                fprintf(out, "    %s %%al\n", set);
                fprintf(out, "    movzbq %%al, %%rax\n");
                /* unordered NaN handling: for NE true on unordered, for EQ false etc. Minimal: accept ucomisd parity behavior */
                if (ins->op == IR_OP_FNE) {
                    /* setne sets on not-equal but also on unordered (PF=1) ucomisd sets ZF,PF,CF; setne is fine */
                }
                emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                break;
            }
            case IR_OP_JMP:
                fprintf(out, "    jmp %s\n", ins->label);
                rax_temp = -1; rax_local = -1;
                dead_after_term = true;
                break;
            case IR_OP_BRZ: {
                const char *r = "%rax";
                if (rax_temp != ins->a) {
                    int a_alias = (temp_alias_local && ins->a >= 0 && ins->a < f->temp_count) ? temp_alias_local[ins->a] : -1;
                    if (a_alias < 0) {
                        for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==ins->a) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) r = arg_regs[gpi]; break; } }
                    }
                }
                if (r[1] == 'r' && r[2] == 'a' && r[3] == 'x' && r[4] == 0) {
                    emit_load_temp(out, f, ins->a, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                }
                fprintf(out, "    testq %s, %s\n", r, r);
                fprintf(out, "    je %s\n", ins->label);
                /* testq preserves rax; keep rax_temp for fallthrough */
                rax_local = -1;
                { int ec=0; for(size_t k=0;k<f->code.count;k++){ IROp kop=f->code.items[k].op; if ((kop==IR_OP_JMP||kop==IR_OP_BRZ||kop==IR_OP_BRNZ) && f->code.items[k].label && ins->label && strcmp(f->code.items[k].label,ins->label)==0) ec++; }
                  if (ec==1) { seed_label = ins->label; seed_rax_temp = rax_temp; seed_rax_local = rax_local; } else { seed_label=NULL; } }
                break;
            }
            case IR_OP_BRNZ: {
                const char *r = "%rax";
                if (rax_temp != ins->a) {
                    int a_alias = (temp_alias_local && ins->a >= 0 && ins->a < f->temp_count) ? temp_alias_local[ins->a] : -1;
                    if (a_alias < 0) {
                        for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==ins->a) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) r = arg_regs[gpi]; break; } }
                    }
                }
                if (r[1] == 'r' && r[2] == 'a' && r[3] == 'x' && r[4] == 0) {
                    emit_load_temp(out, f, ins->a, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                }
                fprintf(out, "    testq %s, %s\n", r, r);
                fprintf(out, "    jne %s\n", ins->label);
                /* testq preserves rax; keep rax_temp for fallthrough */
                rax_local = -1;
                { int ec=0; for(size_t k=0;k<f->code.count;k++){ IROp kop=f->code.items[k].op; if ((kop==IR_OP_JMP||kop==IR_OP_BRZ||kop==IR_OP_BRNZ) && f->code.items[k].label && ins->label && strcmp(f->code.items[k].label,ins->label)==0) ec++; }
                  if (ec==1) { seed_label = ins->label; seed_rax_temp = rax_temp; seed_rax_local = rax_local; } else { seed_label=NULL; } }
                break;
            }
            case IR_OP_PARAM: {
                long long idx = ins->imm;
                if (idx >= 0 && (size_t)idx < pc && param_fp[idx] >= 0) {
                    int fpidx = param_fp[idx];
                    if (fpidx < 8) {
                        TypeKind pk = param_kind(f, (size_t)idx);
                        if (pk == TY_F32) {
                            bool keep_xmm = false;
                            if (temp_use_count && ins->dst>=0 && ins->dst<f->temp_count && temp_use_count[ins->dst]==1) {
                                size_t ni = i+1; while (ni < f->code.count && f->code.items[ni].op==IR_OP_PARAM) ni++;
                                if (ni < f->code.count) {
                                    IRInst *ninst = &f->code.items[ni];
                                    if (ninst->op == IR_OP_RET && ninst->a == ins->dst && ret_kind(f) == TY_F32) keep_xmm = true;
                                    if (!keep_xmm && ninst->op == IR_OP_CALL && pk == TY_F32) {
                                        int fp_n2 = 0;
                                        for (size_t k2=0;k2<ninst->arg_count;k2++) { int ms2=(ninst->arg_mem_slots?ninst->arg_mem_slots[k2]:0); if (ms2>0) continue; bool isf2 = ninst->arg_type_kinds && is_float_kind(ninst->arg_type_kinds[k2]); if (isf2) { if (ninst->args[k2]==ins->dst && fp_n2 < 8 && ninst->arg_type_kinds[k2]==TY_F32) {
                                            bool same = (fp_n2 == fpidx);
                                            bool ok = same;
                                            if (!ok) {
                                                int saves = 0; int fn=0;
                                                for (size_t a=0;a<ninst->arg_count;a++){ int ms3=(ninst->arg_mem_slots?ninst->arg_mem_slots[a]:0); if(ms3>0) continue; bool af=ninst->arg_type_kinds && is_float_kind(ninst->arg_type_kinds[a]); if(!af) continue; if(fn<8){ bool same2=false; int src2=-1; if(ninst->args[a]>=0&&ninst->args[a]<f->temp_count&&temp_use_count&&temp_use_count[ninst->args[a]]==1){ IRInst *pp2=NULL; for(int bi=(int)ni-1;bi>=0;bi--){ IRInst *ppx=&f->code.items[bi]; if(ppx->op==IR_OP_PARAM){ if(ppx->dst==ninst->args[a]){ pp2=ppx; break; } continue; } break; } if(pp2&&pp2->imm>=0&&(size_t)pp2->imm<pc){ int pfp2=param_fp[(size_t)pp2->imm]; TypeKind pk2b=param_kind(f,(size_t)pp2->imm); bool isf32b=ninst->arg_type_kinds[a]==TY_F32; if(pfp2>=0&&pfp2<8&&pk2b==(isf32b?TY_F32:TY_F64)){ if(pfp2==fn) same2=true; else src2=pfp2; } } } if(!same2 && src2>=0){ int fn3=fn+1; for(size_t b=a+1;b<ninst->arg_count;b++){ int ms4=(ninst->arg_mem_slots?ninst->arg_mem_slots[b]:0); if(ms4>0) continue; bool bf=ninst->arg_type_kinds&&is_float_kind(ninst->arg_type_kinds[b]); if(!bf) continue; if(fn3<8 && ninst->args[b]>=0&&ninst->args[b]<f->temp_count&&temp_use_count&&temp_use_count[ninst->args[b]]==1){ IRInst *pp3=NULL; for(int bi2=(int)ni-1;bi2>=0;bi2--){ IRInst *ppz=&f->code.items[bi2]; if(ppz->op==IR_OP_PARAM){ if(ppz->dst==ninst->args[b]){ pp3=ppz; break; } continue; } break; } if(pp3&&pp3->imm>=0&&(size_t)pp3->imm<pc){ int pfp3=param_fp[(size_t)pp3->imm]; if(pfp3==fn) saves++; } } fn3++; } } } fn++; }
                                                ok = (saves <= 1);
                                            }
                                            if (ok) keep_xmm=true;
                                        } fp_n2++; } }
                                    }
                                }
                            }
                            if (!keep_xmm) {
                                if (fp_live[fpidx]) {
                                    if (fpidx != 0) fprintf(out, "    movss %%xmm%d, %%xmm0\n", fpidx);
                                } else {
                                    fprintf(out, "    movss %d(%%rbp), %%xmm0\n", slot_offset(xmm_base + fpidx, 0));
                                }
                                fprintf(out, "    cvtss2sd %%xmm0, %%xmm0\n");
                                fprintf(out, "    movsd %%xmm0, %d(%%rbp)\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst), 0));
                            }
                        } else {
                            if (fp_live[fpidx]) {
                                bool keep_xmm = false;
                                if (temp_use_count && ins->dst>=0 && ins->dst<f->temp_count && temp_use_count[ins->dst]==1) {
                                    size_t ni = i+1; while (ni < f->code.count && f->code.items[ni].op==IR_OP_PARAM) ni++;
                                    if (ni < f->code.count) {
                                        IRInst *ninst = &f->code.items[ni];
                                        if (ninst->op == IR_OP_RET && ninst->a == ins->dst && ret_kind(f) == TY_F64 && pk == TY_F64) keep_xmm = true;
                                        if (!keep_xmm && ninst->op == IR_OP_CALL && pk == TY_F64) {
                                            int fp_n2 = 0;
                                            for (size_t k2=0;k2<ninst->arg_count;k2++) { int ms2=(ninst->arg_mem_slots?ninst->arg_mem_slots[k2]:0); if (ms2>0) continue; bool isf2 = ninst->arg_type_kinds && is_float_kind(ninst->arg_type_kinds[k2]); if (isf2) { if (ninst->args[k2]==ins->dst && fp_n2 < 8 && ninst->arg_type_kinds[k2]==TY_F64) {
                                                /* allow if same reg, or if at most 1 save needed overall */
                                                bool same = (fp_n2 == fpidx);
                                                bool ok = same;
                                                if (!ok) {
                                                    /* count saves needed */
                                                    int saves = 0; int fn=0;
                                                    for (size_t a=0;a<ninst->arg_count;a++){ int ms3=(ninst->arg_mem_slots?ninst->arg_mem_slots[a]:0); if(ms3>0) continue; bool af=ninst->arg_type_kinds && is_float_kind(ninst->arg_type_kinds[a]); if(!af) continue; if(fn<8){ bool same2=false; int src2=-1; if(ninst->args[a]>=0&&ninst->args[a]<f->temp_count&&temp_use_count&&temp_use_count[ninst->args[a]]==1){ IRInst *pp2=NULL; for(int bi=(int)ni-1;bi>=0;bi--){ IRInst *ppx=&f->code.items[bi]; if(ppx->op==IR_OP_PARAM){ if(ppx->dst==ninst->args[a]){ pp2=ppx; break; } continue; } break; } if(pp2&&pp2->imm>=0&&(size_t)pp2->imm<pc){ int pfp2=param_fp[(size_t)pp2->imm]; TypeKind pk2b=param_kind(f,(size_t)pp2->imm); bool isf32b=ninst->arg_type_kinds[a]==TY_F32; if(pfp2>=0&&pfp2<8&&pk2b==(isf32b?TY_F32:TY_F64)){ if(pfp2==fn) same2=true; else src2=pfp2; } } } if(!same2 && src2>=0){ int fn3=fn+1; for(size_t b=a+1;b<ninst->arg_count;b++){ int ms4=(ninst->arg_mem_slots?ninst->arg_mem_slots[b]:0); if(ms4>0) continue; bool bf=ninst->arg_type_kinds&&is_float_kind(ninst->arg_type_kinds[b]); if(!bf) continue; if(fn3<8 && ninst->args[b]>=0&&ninst->args[b]<f->temp_count&&temp_use_count&&temp_use_count[ninst->args[b]]==1){ IRInst *pp3=NULL; for(int bi2=(int)ni-1;bi2>=0;bi2--){ IRInst *ppz=&f->code.items[bi2]; if(ppz->op==IR_OP_PARAM){ if(ppz->dst==ninst->args[b]){ pp3=ppz; break; } continue; } break; } if(pp3&&pp3->imm>=0&&(size_t)pp3->imm<pc){ int pfp3=param_fp[(size_t)pp3->imm]; if(pfp3==fn) saves++; } } fn3++; } } } fn++; }
                                                    ok = (saves <= 1);
                                                }
                                                if (ok) keep_xmm=true;
                                            } fp_n2++; } }
                                        }
                                    }
                                }
                                if (!keep_xmm) {
                                    if (fpidx == 0) fprintf(out, "    movsd %%xmm0, %d(%%rbp)\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst), 0));
                                    else fprintf(out, "    movsd %%xmm%d, %d(%%rbp)\n", fpidx, slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst), 0));
                                }
                            } else {
                                fprintf(out, "    movsd %d(%%rbp), %%xmm0\n", slot_offset(xmm_base + fpidx, 0));
                                fprintf(out, "    movsd %%xmm0, %d(%%rbp)\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst), 0));
                            }
                        }
                    } else {
                        fprintf(out, "    movq $0, %%rax\n");
                        emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                    }
                } else if (idx >= 0 && (size_t)idx < pc && param_gp[idx] >= 0) {
                    int gpidx = param_gp[idx];
                    if (gpidx < 6) {
                        int tdst = ins->dst;
                        bool dead = (temp_use_count && tdst>=0 && tdst<f->temp_count && temp_use_count[tdst]==0);
                        bool keep_rax = (!dead && next_consumes_temp_rax(f, i, tdst, temp_use_count));
                        if (dead) {
                            /* skip dead param temp */
                        } else if (keep_rax) {
                            IRInst *ninst = (i + 1 < f->code.count) ? &f->code.items[i + 1] : NULL;
                            if (gp_live[gpidx] && ninst && ninst->op == IR_OP_STORE_LOCAL && ninst->b == tdst) {
                                fprintf(out, "    movq %s, %d(%%rbp)\n", arg_regs[gpidx], slot_offset(ninst->a, 0));
                                if (rax_local == ninst->a) rax_local = -1;
                                for (int _t=0; _t<f->temp_count; _t++) { if (temp_alias_local[_t] == ninst->a) temp_alias_local[_t] = -1; }
                                i++; /* consume STORE_LOCAL */
                                break;
                            }
                            if (gp_live[gpidx] && ninst && ninst->op == IR_OP_NOT && ninst->a == tdst && temp_use_count && temp_use_count[tdst] == 1) {
                                fprintf(out, "    testq %s, %s\n", arg_regs[gpidx], arg_regs[gpidx]);
                                fprintf(out, "    sete %%al\n");
                                fprintf(out, "    movzbq %%al, %%rax\n");
                                emit_store_temp(out, f, "%rax", ninst->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i+1, effective_local_count);
                                i++; /* consume NOT */
                                break;
                            }
                            bool call_same_reg = false;
                            if (gp_live[gpidx] && ninst && ninst->op == IR_OP_CALL) {
                                int gp_c2=0; size_t n2=ninst->arg_count;
                                int refs_bad = 0;
                                int needs_save = 0;
                                for (size_t k2=0;k2<n2;k2++){
                                    int ms2 = (ninst->arg_mem_slots ? ninst->arg_mem_slots[k2] : 0);
                                    bool isf2 = ninst->arg_type_kinds && is_float_kind(ninst->arg_type_kinds[k2]);
                                    if (ms2>0) { if (ninst->args[k2]==tdst) refs_bad++; continue; }
                                    if (isf2) { continue; }
                                    if (gp_c2 < 6) { if (ninst->args[k2] == tdst) { if (gpidx < gp_c2) needs_save++; } gp_c2++; }
                                    else { if (ninst->args[k2]==tdst) refs_bad++; }
                                }
                                /* allow rax-save for at most 1 clobbered-before-use param in this call */
                                if (needs_save > 1) refs_bad++;
                                /* global: only one clobbered param reg may need rax-save in whole call */
                                if (needs_save > 0) {
                                    int global_saves = 0;
                                    int gp_c3=0;
                                    for (size_t k3=0;k3<n2;k3++){
                                        int ms3 = (ninst->arg_mem_slots ? ninst->arg_mem_slots[k3] : 0);
                                        bool isf3 = ninst->arg_type_kinds && is_float_kind(ninst->arg_type_kinds[k3]);
                                        if (ms3>0) continue;
                                        if (isf3) continue;
                                        if (gp_c3 < 6) {
                                            int at = ninst->args[k3];
                                            if (at >= 0 && at < f->temp_count) {
                                                for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==at) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gpidx!=gpi && gpi < gp_c3) { /* other param also needs save - but only count distinct regs */ global_saves++; } break; } }
                                            }
                                            gp_c3++;
                                        }
                                    }
                                    /* conservative: allow only if this is the only one */
                                    if (global_saves > 0) refs_bad++;
                                }
                                if (refs_bad == 0) {
                                    int total_refs = ir_inst_temp_refs(ninst, tdst);
                                    if (total_refs > 0) call_same_reg = true;
                                }
                            }
                            bool cmp_reg_only = false;
                            if (!call_same_reg && gp_live[gpidx] && temp_use_count && tdst>=0 && tdst<f->temp_count && (temp_use_count[tdst] == 1 || temp_use_count[tdst] == 2)) {
                                IRInst *cinst = ninst;
                                size_t ci = i + 1;
                                /* look through a deferred IMM (IMM won't clobber param reg) */
                                if (cinst && cinst->op == IR_OP_IMM && imm_is_deferred(f, ci, temp_use_count) && cinst->dst != tdst) {
                                    ci = i + 2;
                                    cinst = (ci < f->code.count) ? &f->code.items[ci] : NULL;
                                }
                                if (cinst) {
                                    bool is_cmp = (cinst->op == IR_OP_EQ || cinst->op == IR_OP_NE || cinst->op == IR_OP_LT || cinst->op == IR_OP_GT || cinst->op == IR_OP_LE || cinst->op == IR_OP_GE);
                                    if (is_cmp && ir_inst_temp_refs(cinst, tdst) == 1 && ci + 1 < f->code.count) {
                                        IRInst *binst = &f->code.items[ci + 1];
                                        if ((binst->op == IR_OP_BRZ || binst->op == IR_OP_BRNZ) && binst->a == cinst->dst && temp_use_count[cinst->dst] == 1) {
                                            /* cmp will be fused with brz/brnz; emitter can use live param reg directly */
                                            cmp_reg_only = true;
                                        }
                                    }
                                    /* direct BRZ/BRNZ on live param reg (e.g. if(a) / if(a==0) lowered) */
                                    if (!cmp_reg_only && (cinst->op == IR_OP_BRZ || cinst->op == IR_OP_BRNZ) && cinst->a == tdst && ir_inst_temp_refs(cinst, tdst) == 1) {
                                        cmp_reg_only = true;
                                    }
                                    /* non-fused value CMP: can use live param reg directly (emitter supports reg lhs/rhs) */
                                    if (!cmp_reg_only && is_cmp && ir_inst_temp_refs(cinst, tdst) == 1) {
                                        bool fused_br = false;
                                        if (ci + 1 < f->code.count) {
                                            IRInst *binst2 = &f->code.items[ci + 1];
                                            if ((binst2->op == IR_OP_BRZ || binst2->op == IR_OP_BRNZ) && binst2->a == cinst->dst && temp_use_count[cinst->dst] == 1) fused_br = true;
                                        }
                                        if (!fused_br) cmp_reg_only = true;
                                    }
                                    /* ADD/SUB/MUL with deferred imm: can use param reg directly (leaq/imulq $imm, reg, %rax) */
                                    if (!cmp_reg_only && ir_inst_temp_refs(cinst, tdst) == 1) {
                                        bool is_add = (cinst->op == IR_OP_ADD);
                                        bool is_sub = (cinst->op == IR_OP_SUB);
                                        bool is_mul = (cinst->op == IR_OP_MUL);
                                        if (is_add || is_sub || is_mul) {
                                            int other = -1;
                                            bool ok = false;
                                            if (is_sub) {
                                                /* sub lhs, imm_rhs */
                                                if (cinst->a == tdst && ninst && ninst->op == IR_OP_IMM && ninst->dst == cinst->b && imm_is_deferred(f, i+1, temp_use_count)) ok = true;
                                            } else {
                                                /* commutative: either side is imm */
                                                if (cinst->a == tdst && ninst && ninst->op == IR_OP_IMM && ninst->dst == cinst->b && imm_is_deferred(f, i+1, temp_use_count)) ok = true;
                                                if (!ok && cinst->b == tdst && ninst && ninst->op == IR_OP_IMM && ninst->dst == cinst->a && imm_is_deferred(f, i+1, temp_use_count)) ok = true;
                                            }
                                            /* ADD of two live GP param regs: can emit leaq (reg,reg) */
                                            if (!ok && is_add) {
                                                int other2 = (cinst->a == tdst) ? cinst->b : (cinst->b == tdst ? cinst->a : -1);
                                                if (other2 >= 0 && other2 < f->temp_count) {
                                                    int gpo = -1;
                                                    for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==other2) { int gpi2=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi2>=0 && gpi2<6 && gp_live[gpi2]) gpo=gpi2; break; } }
                                                    if (gpo >= 0) ok = true;
                                                }
                                            }
                                            (void)other;
                                            if (ok) cmp_reg_only = true;
                                        }
                                    }
                                    /* self ADD/MUL on live GP param reg: can emit leaq (reg,reg), %rax */
                                    if (!cmp_reg_only && temp_use_count[tdst] == 2 && ir_inst_temp_refs(cinst, tdst) == 2 && cinst->a == tdst && cinst->b == tdst && (cinst->op == IR_OP_ADD || cinst->op == IR_OP_MUL)) {
                                        cmp_reg_only = true;
                                    }
                                }
                            }
                            if (call_same_reg || cmp_reg_only) {
                                /* param already in correct reg / can be used directly by fused cmp/brz/alu-imm; leave it there */
                            } else {
                                if (gp_live[gpidx]) fprintf(out, "    movq %s, %%rax\n", arg_regs[gpidx]);
                                else emit_load_slot(out, gpr_base + gpidx, "%rax");
                                emit_store_temp(out, f, "%rax", tdst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                            }
                        } else if (gp_live[gpidx]) {
                            /* skip dead-slot store if all uses can be served directly from live arg reg */
                            bool reg_only = (temp_use_count && tdst>=0 && tdst<f->temp_count && temp_use_count[tdst] > 0);
                            if (reg_only) {
                                bool live = true;
                                for (size_t j=i+1;j<f->code.count;j++) {
                                    IRInst *x=&f->code.items[j];
                                    if (x->op==IR_OP_CALL) {
                                        int refs = ir_inst_temp_refs(x, tdst);
                                        if (refs>0) {
                                            if (!live) { reg_only=false; break; }
                                            bool call_ok = true;
                                            int gp_c2=0; size_t n2=x->arg_count;
                                            int refs_bad = 0;
                                            int needs_save = 0;
                                            for (size_t k2=0;k2<n2;k2++){
                                                int ms2 = (x->arg_mem_slots ? x->arg_mem_slots[k2] : 0);
                                                bool isf2 = x->arg_type_kinds && is_float_kind(x->arg_type_kinds[k2]);
                                                if (ms2>0) { if (x->args[k2]==tdst) refs_bad++; continue; }
                                                if (isf2) { continue; }
                                                if (gp_c2 < 6) { if (x->args[k2] == tdst) { if (gpidx < gp_c2) needs_save++; } gp_c2++; }
                                                else { if (x->args[k2]==tdst) refs_bad++; }
                                            }
                                            if (needs_save > 1) refs_bad++;
                                            if (needs_save > 0) {
                                                int global_saves = 0;
                                                int gp_c3=0;
                                                for (size_t k3=0;k3<n2;k3++){
                                                    int ms3 = (x->arg_mem_slots ? x->arg_mem_slots[k3] : 0);
                                                    bool isf3 = x->arg_type_kinds && is_float_kind(x->arg_type_kinds[k3]);
                                                    if (ms3>0) continue;
                                                    if (isf3) continue;
                                                    if (gp_c3 < 6) {
                                                        int at = x->args[k3];
                                                        if (at >= 0 && at < f->temp_count) {
                                                            for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==at) { int gpi2=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi2>=0 && gpi2<6 && gpidx!=gpi2 && gpi2 < gp_c3) { global_saves++; } break; } }
                                                        }
                                                        gp_c3++;
                                                    }
                                                }
                                                if (global_saves > 0) refs_bad++;
                                            }
                                            if (refs_bad != 0) call_ok = false;
                                            if (!call_ok) { reg_only=false; break; }
                                        }
                                        live = false;
                                        continue;
                                    }
                                    if ((x->op==IR_OP_DIV||x->op==IR_OP_MOD) && (gpidx==2||gpidx==3)) live = false;
                                    if ((x->op==IR_OP_SHL||x->op==IR_OP_SHR) && gpidx==3) live = false;
                                    int refs = ir_inst_temp_refs(x, tdst);
                                    if (refs==0) continue;
                                    if (!live) { reg_only=false; break; }
                                    bool ok=false;
                                    if (x->op==IR_OP_FADD||x->op==IR_OP_FSUB||x->op==IR_OP_FMUL||x->op==IR_OP_FDIV||
                                             x->op==IR_OP_FEQ||x->op==IR_OP_FNE||x->op==IR_OP_FLT||x->op==IR_OP_FLE||x->op==IR_OP_FGT||x->op==IR_OP_FGE||x->op==IR_OP_F2I) { ok=false; }
                                    else if (refs>0) { ok=true; }
                                    if (!ok) { reg_only=false; break; }
                                }
                            }
                            if (!reg_only) {
                                int slot = temp_slot_mapped(temp_slot_map, effective_local_count, tdst);
                                fprintf(out, "    movq %s, %d(%%rbp)\n", arg_regs[gpidx], slot_offset(slot, 0));
                                /* rax_temp/rax_local unchanged (rax not clobbered) */
                            }
                            /* if reg_only: no slot store, no rax clobber */
                        } else {
                            emit_load_slot(out, gpr_base + gpidx, "%rax");
                            emit_store_temp(out, f, "%rax", tdst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                        }
                    } else {
                        /* stack arg: 7th GP arg at 16(%rbp), etc. */
                        int stack_off = 16 + (gpidx - 6) * 8;
                        fprintf(out, "    movq %d(%%rbp), %%rax\n", stack_off);
                        emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                    }
                } else if (idx >= 0 && (size_t)idx < pc && param_fp[idx] >= 0) {
                    int fpidx = param_fp[idx];
                    /* float stack args (rare in our slice) */
                    int stack_off = 16 + (fpidx - 8) * 8;
                    if (fpidx < 8) {
                        /* should have been handled above */
                        if (fp_live[fpidx]) {
                            fprintf(out, "    movsd %%xmm%d, %%xmm0\n", fpidx);
                        } else {
                            fprintf(out, "    movsd %d(%%rbp), %%xmm0\n", slot_offset(xmm_base + fpidx, 0));
                        }
                        fprintf(out, "    movsd %%xmm0, %d(%%rbp)\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst), 0));
                    } else {
                        fprintf(out, "    movsd %d(%%rbp), %%xmm0\n", stack_off);
                        fprintf(out, "    movsd %%xmm0, %d(%%rbp)\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst), 0));
                    }
                } else if (idx >= 0 && idx < 6) {
                    /* fallback */
                    if (gp_live[(int)idx]) {
                        fprintf(out, "    movq %s, %%rax\n", arg_regs[(int)idx]);
                    } else {
                        emit_load_slot(out, gpr_base + (int)idx, "%rax");
                    }
                    emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                } else {
                    int stack_off = 16 + ((int)idx - 6) * 8;
                    fprintf(out, "    movq %d(%%rbp), %%rax\n", stack_off);
                    emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                }
                break;
            }
            case IR_OP_CALL: {
                bool gp_live_before_call[6]; for(int _ci=0;_ci<6;_ci++) gp_live_before_call[_ci]=gp_live[_ci];
                for (int _ci=0; _ci<6; _ci++) gp_live[_ci]=false;
                for (int _ci=0; _ci<8; _ci++) fp_live[_ci]=false;
                size_t n = ins->arg_count;
                /* classify args */
                int gp_n = 0, fp_n = 0;
                int stack_words = 0;
                /* first pass: count stack args */
                int gp_c=0, fp_c=0;
                for (size_t k=0;k<n;k++){
                    int ms = (ins->arg_mem_slots ? ins->arg_mem_slots[k] : 0);
                    if (ms > 0) { stack_words += ms; continue; } /* MEMORY: stack only */
                    bool isf = ins->arg_type_kinds && is_float_kind(ins->arg_type_kinds[k]);
                    if (isf) { if (fp_c >= 8) stack_words++; fp_c++; }
                    else { if (gp_c >= 6) stack_words++; gp_c++; }
                }
                int pad = (stack_words % 2 == 1) ? 1 : 0; /* align to 16 */
                if (pad) fprintf(out, "    subq $8, %%rsp\n");
                /* collect stack arg indices in order */
                int stack_idx[64]; int stack_isf[64]; int stack_f32[64]; int stack_mem[64]; int stack_count=0;
                gp_c=0; fp_c=0;
                for (size_t k=0;k<n;k++){
                    int ms = (ins->arg_mem_slots ? ins->arg_mem_slots[k] : 0);
                    if (ms > 0) {
                        if (stack_count < 64) { stack_idx[stack_count]=(int)k; stack_isf[stack_count]=0; stack_f32[stack_count]=0; stack_mem[stack_count]=ms; stack_count++; }
                        continue;
                    }
                    bool isf = ins->arg_type_kinds && is_float_kind(ins->arg_type_kinds[k]);
                    bool isf32 = isf && ins->arg_type_kinds && ins->arg_type_kinds[k] == TY_F32;
                    if (isf) { if (fp_c >= 8 && stack_count < 64) { stack_idx[stack_count]= (int)k; stack_isf[stack_count]=1; stack_f32[stack_count]=isf32?1:0; stack_mem[stack_count]=0; stack_count++; } fp_c++; }
                    else { if (gp_c >= 6 && stack_count < 64) { stack_idx[stack_count]=(int)k; stack_isf[stack_count]=0; stack_f32[stack_count]=0; stack_mem[stack_count]=0; stack_count++; } gp_c++; }
                }
                for (int si = stack_count - 1; si >= 0; si--) {
                    int k = stack_idx[si];
                    if (stack_mem[si] > 0) {
                        /* MEMORY-class aggregate: copy N 8-byte slots to stack (field0 at lowest addr) */
                        int ms = stack_mem[si];
                        emit_load_temp(out, f, ins->args[k], "%r10", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc); /* base addr = field0 (lowest) */
                        for (int mi = ms - 1; mi >= 0; mi--) {
                            fprintf(out, "    movq %d(%%r10), %%rax\n", mi * 8);
                            fprintf(out, "    pushq %%rax\n");
                        }
                    } else if (stack_isf[si]) {
                        /* pass float stack arg as 8-byte */
                        fprintf(out, "    movsd %d(%%rbp), %%xmm0\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->args[k]), 0));
                        if (stack_f32[si]) fprintf(out, "    cvtsd2ss %%xmm0, %%xmm0\n");
                        fprintf(out, "    movq %%xmm0, %%rax\n");
                        fprintf(out, "    pushq %%rax\n");
                    } else {
                        if (rax_temp == ins->args[k]) {
                            fprintf(out, "    pushq %%rax\n");
                        } else {
                            int alias_local = (temp_alias_local && ins->args[k] >= 0 && ins->args[k] < f->temp_count) ? temp_alias_local[ins->args[k]] : -1;
                            long long immv = 0; bool imm_ok = false;
                            if (alias_local < 0 && ins->args[k] >= 0 && ins->args[k] < f->temp_count) {
                                for (size_t di=0; di<f->code.count; di++) { IRInst *d=&f->code.items[di]; if (d->op==IR_OP_IMM && d->dst==ins->args[k]) { immv=d->imm; imm_ok=true; break; } }
                            }
                            if (imm_ok && immv >= (long long)-2147483648LL && immv <= 2147483647LL) {
                                fprintf(out, "    pushq $%lld\n", immv);
                            } else {
                                int slot = (alias_local >= 0) ? alias_local : temp_slot_mapped(temp_slot_map, effective_local_count, ins->args[k]);
                                fprintf(out, "    pushq %d(%%rbp)\n", slot_offset(slot, 0));
                            }
                        }
                    }
                }
                /* register args */
                gp_n = 0; fp_n = 0;
                bool gp_clobbered[6] = {false,false,false,false,false,false};
                bool fp_saved_to8[8]; for(int _j=0;_j<8;_j++) fp_saved_to8[_j]=false;
                bool xmm8_busy = false;
                for (size_t k = 0; k < n; k++) {
                    int ms = (ins->arg_mem_slots ? ins->arg_mem_slots[k] : 0);
                    if (ms > 0) continue; /* MEMORY: no registers */
                    bool isf = ins->arg_type_kinds && is_float_kind(ins->arg_type_kinds[k]);
                    if (isf) {
                        if (fp_n < 8) {
                            bool isf32 = ins->arg_type_kinds && ins->arg_type_kinds[k] == TY_F32;
                            bool same_fp_param = false;
                            int fp_param_src = -1;
                            if (ins->args[k] >= 0 && ins->args[k] < f->temp_count && temp_use_count && temp_use_count[ins->args[k]] == 1) {
                                IRInst *prevp = NULL;
                                for (int bi = (int)i-1; bi >= 0; bi--) { IRInst *pp=&f->code.items[bi]; if (pp->op==IR_OP_PARAM) { if (pp->dst==ins->args[k]) { prevp=pp; break; } continue; } break; }
                                if (prevp && prevp->imm >= 0 && (size_t)prevp->imm < pc) {
                                    int pfp = param_fp[(size_t)prevp->imm];
                                    TypeKind pk2 = param_kind(f, (size_t)prevp->imm);
                                    if (pfp >= 0 && pfp < 8 && pk2 == (isf32 ? TY_F32 : TY_F64)) {
                                        if (pfp == fp_n) same_fp_param = true;
                                        else fp_param_src = pfp;
                                    }
                                }
                            }
                            if (!same_fp_param) {
                                bool did_reg_forward = false;
                                if (fp_param_src >= 0) {
                                    /* reg-to-reg forward; save target if a later arg still needs it */
                                    bool need_save = false;
                                    int fp_n3 = fp_n + 1;
                                    for (size_t k3=k+1;k3<n;k3++) { int ms3=(ins->arg_mem_slots?ins->arg_mem_slots[k3]:0); if(ms3>0) continue; bool isf3=ins->arg_type_kinds && is_float_kind(ins->arg_type_kinds[k3]); if(isf3){ if(fp_n3<8 && ins->args[k3]>=0 && ins->args[k3]<f->temp_count && temp_use_count && temp_use_count[ins->args[k3]]==1){ IRInst *pp2=NULL; for(int bi2=(int)i-1;bi2>=0;bi2--){ IRInst *ppx=&f->code.items[bi2]; if(ppx->op==IR_OP_PARAM){ if(ppx->dst==ins->args[k3]){ pp2=ppx; break; } continue; } break; } if(pp2 && pp2->imm>=0 && (size_t)pp2->imm<pc){ int pfp3=param_fp[(size_t)pp2->imm]; if(pfp3==fp_n && !fp_saved_to8[fp_n]) need_save=true; } } fp_n3++; } }
                                    if (!need_save || !xmm8_busy) {
                                        if (need_save) { fprintf(out, "    movsd %%xmm%d, %%xmm8\n", fp_n); fp_saved_to8[fp_n]=true; xmm8_busy=true; }
                                        int actual_src = (fp_saved_to8[fp_param_src] ? 8 : fp_param_src);
                                        if (isf32) fprintf(out, "    movss %%xmm%d, %%xmm%d\n", actual_src, fp_n);
                                        else fprintf(out, "    movsd %%xmm%d, %%xmm%d\n", actual_src, fp_n);
                                        did_reg_forward = true;
                                    }
                                }
                                if (!did_reg_forward) {
                                    if (isf32) {
                                        fprintf(out, "    movsd %d(%%rbp), %%xmm%d\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->args[k]), 0), fp_n);
                                        fprintf(out, "    cvtsd2ss %%xmm%d, %%xmm%d\n", fp_n, fp_n);
                                    } else {
                                        fprintf(out, "    movsd %d(%%rbp), %%xmm%d\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->args[k]), 0), fp_n);
                                    }
                                }
                            }
                        }
                        fp_n++;
                    } else {
                        if (gp_n < 6) {
                            int alias_local = (temp_alias_local && ins->args[k] >= 0 && ins->args[k] < f->temp_count) ? temp_alias_local[ins->args[k]] : -1;
                            int same_param_reg = 0;
                            int param_reg_src = -1;
                            if (alias_local < 0 && ins->args[k] >= 0 && ins->args[k] < f->temp_count) {
                                for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==ins->args[k]) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live_before_call[gpi]) { if (gpi==gp_n) same_param_reg = 1; else param_reg_src = gpi; } break; } }
                            }
                            /* save clobbered live param reg to rax if a later arg needs it */
                            if (!same_param_reg && rax_temp < 0 && gp_live_before_call[gp_n]) {
                                int preg_temp = -1;
                                for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi==gp_n) { preg_temp=p->dst; break; } } }
                                if (preg_temp >= 0 && preg_temp != ins->args[k]) {
                                    bool needed_later = false;
                                    for (size_t k2=k+1;k2<n;k2++) { if (ins->args[k2]==preg_temp) { needed_later=true; break; } }
                                    if (needed_later) {
                                        /* only when exactly one clobbered-before-use param exists in whole call */
                                        int global_saves = 0;
                                        int gp_c3=0;
                                        for (size_t k3=0;k3<n;k3++){
                                            int ms3 = (ins->arg_mem_slots ? ins->arg_mem_slots[k3] : 0);
                                            bool isf3 = ins->arg_type_kinds && is_float_kind(ins->arg_type_kinds[k3]);
                                            if (ms3>0) continue;
                                            if (isf3) continue;
                                            if (gp_c3 < 6) {
                                                int at = ins->args[k3];
                                                if (at >= 0 && at < f->temp_count) {
                                                    for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==at) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gpi < gp_c3) { global_saves++; } break; } }
                                                }
                                                gp_c3++;
                                            }
                                        }
                                        if (global_saves <= 1) {
                                            fprintf(out, "    movq %s, %%rax\n", arg_regs[gp_n]);
                                            rax_temp = preg_temp;
                                            rax_local = -1;
                                        }
                                    }
                                }
                            }
                            if (same_param_reg) {
                                /* arg already in correct GP register */
                            } else if (param_reg_src >= 0 && !gp_clobbered[param_reg_src]) {
                                fprintf(out, "    movq %s, %s\n", arg_regs[param_reg_src], arg_regs[gp_n]);
                                gp_clobbered[gp_n] = true;
                            } else if (rax_temp == ins->args[k]) {
                                fprintf(out, "    movq %%rax, %s\n", arg_regs[gp_n]);
                                gp_clobbered[gp_n] = true;
                            } else {
                                long long immv = 0; bool imm_ok = false;
                                if (alias_local < 0 && ins->args[k] >= 0 && ins->args[k] < f->temp_count) {
                                    for (size_t di=0; di<f->code.count; di++) { IRInst *d=&f->code.items[di]; if (d->op==IR_OP_IMM && d->dst==ins->args[k]) { immv=d->imm; imm_ok=true; break; } }
                                }
                                if (imm_ok && immv >= (long long)-2147483648LL && immv <= 2147483647LL) {
                                    if (immv == 0) fprintf(out, "    movl $0, %s\n", (gp_n==0?"%edi":gp_n==1?"%esi":gp_n==2?"%edx":gp_n==3?"%ecx":gp_n==4?"%r8d":"%r9d"));
                                    else fprintf(out, "    movq $%lld, %s\n", immv, arg_regs[gp_n]);
                                } else if (alias_local >= 0) emit_load_slot(out, alias_local, arg_regs[gp_n]);
                                else emit_load_slot(out, temp_slot_mapped(temp_slot_map, effective_local_count, ins->args[k]), arg_regs[gp_n]);
                                gp_clobbered[gp_n] = true;
                            }
                        }
                        gp_n++;
                    }
                }
                if (ins->is_variadic_call) {
                    fprintf(out, "    movl $%d, %%eax\n", fp_n < 8 ? fp_n : 8);
                }
                fprintf(out, "    call %s\n", ins->call_name);
                if (stack_words + pad > 0) fprintf(out, "    addq $%d, %%rsp\n", (stack_words + pad) * 8);
                if (ins->call_ret_agg2 == 1 || ins->call_ret_agg2 == 2) {
                    /* SysV: 1-2 eightbytes. INTEGER->rax/rdx, SSE->xmm0/xmm1 */
                    int gp_idx = 0; int fp_idx = 0;
                    int dsts[2] = { ins->dst, ins->b };
                    for (int ri=0; ri<ins->call_ret_agg2; ri++) {
                        TypeKind rk = ins->call_ret_agg2_kinds[ri];
                        if (is_float_kind(rk)) {
                            const char *xr = (fp_idx==0) ? "%xmm0" : "%xmm1";
                            fprintf(out, "    movsd %s, %d(%%rbp)\n", xr, slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, dsts[ri]), 0));
                            fp_idx++;
                        } else {
                            const char *gr = (gp_idx==0) ? "%rax" : "%rdx";
                            emit_store_temp(out, f, gr, dsts[ri], &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                            gp_idx++;
                        }
                    }
                } else if (is_float_kind(ins->call_ret_kind)) {
                    bool keep_xmm = false;
                    if (temp_use_count && ins->dst>=0 && ins->dst<f->temp_count && temp_use_count[ins->dst]==1 && i+1 < f->code.count) {
                        IRInst *ninst = &f->code.items[i+1];
                        if (ninst->op == IR_OP_RET && ninst->a == ins->dst && ret_kind(f) == ins->call_ret_kind) keep_xmm = true;
                    }
                    if (!keep_xmm) {
                        if (ins->call_ret_kind == TY_F32) {
                            fprintf(out, "    cvtss2sd %%xmm0, %%xmm0\n");
                            fprintf(out, "    movsd %%xmm0, %d(%%rbp)\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst), 0));
                        } else {
                            fprintf(out, "    movsd %%xmm0, %d(%%rbp)\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst), 0));
                        }
                    }
                } else {
                    emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                }
                break;
            }
            case IR_OP_RET:
                if (ins->a >= 0) {
                    if (is_float_kind(ret_kind(f))) {
                        bool skip_load = false;
                        int keep_fpidx = -1;
                        TypeKind rk = ret_kind(f);
                        if ((rk == TY_F64 || rk == TY_F32) && ins->a >= 0 && temp_use_count && ins->a < f->temp_count && temp_use_count[ins->a] == 1 && i > 0) {
                            IRInst *prev = &f->code.items[i-1];
                            if (prev->op == IR_OP_PARAM && prev->dst == ins->a && prev->imm >= 0 && (size_t)prev->imm < pc) {
                                int pfp = param_fp[(size_t)prev->imm];
                                if (pfp >= 0 && pfp < 8 && fp_live[pfp] && param_kind(f, (size_t)prev->imm) == rk) { skip_load = true; keep_fpidx = pfp; }
                            } else if (prev->op == IR_OP_CALL && prev->dst == ins->a && prev->call_ret_kind == rk) {
                                skip_load = true; keep_fpidx = 0;
                            }
                        }
                        if (skip_load) {
                            if (keep_fpidx > 0) {
                                if (rk == TY_F32) fprintf(out, "    movss %%xmm%d, %%xmm0\n", keep_fpidx);
                                else fprintf(out, "    movsd %%xmm%d, %%xmm0\n", keep_fpidx);
                            }
                        } else {
                            if (rk == TY_F32) {
                                fprintf(out, "    movsd %d(%%rbp), %%xmm0\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->a), 0));
                                fprintf(out, "    cvtsd2ss %%xmm0, %%xmm0\n");
                            } else {
                                fprintf(out, "    movsd %d(%%rbp), %%xmm0\n", slot_offset(temp_slot_mapped(temp_slot_map, effective_local_count, ins->a), 0));
                            }
                        }
                    } else {
                        emit_load_temp(out, f, ins->a, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                    }
                } else {
                    fprintf(out, "    xorl %%eax, %%eax\n");
                }
                if (shared_epilogue) {
                    bool only_labels_follow = true;
                    for (size_t j=i+1; j<f->code.count; j++) { if (f->code.items[j].op != IR_OP_LABEL) { only_labels_follow=false; break; } }
                    if (!only_labels_follow) fprintf(out, "    jmp .Lret_%s\n", f->name);
                } else {
                    if (frame > 0) {
                        fprintf(out, "    movq %%rbp, %%rsp\n");
                        fprintf(out, "    popq %%rbp\n");
                    } else if (leaf_align) {
                        fprintf(out, "    addq $8, %%rsp\n");
                    }
                    fprintf(out, "    ret\n");
                }
                dead_after_term = true;
                break;
            case IR_OP_STORE_LOCAL: {
                int preg = -1;
                if (rax_temp != ins->b) {
                    int a_alias = (temp_alias_local && ins->b >= 0 && ins->b < f->temp_count) ? temp_alias_local[ins->b] : -1;
                    if (a_alias < 0) {
                        for (size_t pi=0; pi<f->code.count; pi++) { IRInst *p=&f->code.items[pi]; if (p->op==IR_OP_PARAM && p->dst==ins->b) { int gpi=(p->imm>=0&&(size_t)p->imm<pc)?param_gp[p->imm]:-1; if (gpi>=0 && gpi<6 && gp_live[gpi]) preg=gpi; break; } }
                    }
                }
                if (preg >= 0) {
                    fprintf(out, "    movq %s, %d(%%rbp)\n", arg_regs[preg], slot_offset(ins->a, 0));
                    if (rax_local == ins->a) rax_local = -1;
                } else {
                    emit_load_temp(out, f, ins->b, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                    if (rax_local != ins->a) {
                        emit_store_slot(out, "%rax", ins->a);
                        rax_local = ins->a;
                    }
                }
                for (int _t=0; _t<f->temp_count; _t++) { if (temp_alias_local[_t] == ins->a) temp_alias_local[_t] = -1; }
                break;
            }
            case IR_OP_LOAD_LOCAL:
                {
                    if (rax_local == ins->a) {
                        /* rax already holds local[a] */
                        if (temp_use_count && ins->dst >= 0 && ins->dst < f->temp_count && temp_use_count[ins->dst] == 0) {
                            rax_temp = ins->dst; /* dead temp: keep rax_local */
                        } else if (next_consumes_temp_rax(f, i, ins->dst, temp_use_count)) {
                            rax_temp = ins->dst; /* keep in rax, preserve rax_local */
                        } else {
                            bool can_alias = false;
                            if (ins->a >= 0 && ins->dst >= 0 && ins->dst < f->temp_count && last_use[ins->dst] > (int)i) {
                                bool has_addr = false;
                                for (size_t qi=0; qi<f->code.count; qi++) { if (f->code.items[qi].op == IR_OP_ADDR_LOCAL) { has_addr = true; break; } }
                                if (!has_addr) {
                                    can_alias = true;
                                    for (int j = (int)i + 1; j <= last_use[ins->dst] && j < (int)f->code.count; j++) {
                                        IRInst *jj = &f->code.items[j];
                                        if (jj->op == IR_OP_LABEL || jj->op == IR_OP_JMP) { can_alias = false; break; }
                                        if (jj->op == IR_OP_STORE_LOCAL && jj->a == ins->a) { can_alias = false; break; }
                                    }
                                }
                            }
                            if (can_alias) {
                                temp_alias_local[ins->dst] = ins->a;
                                rax_temp = ins->dst; /* rax_local stays */
                            } else {
                                emit_store_slot(out, "%rax", temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst));
                                rax_temp = ins->dst; /* rax_local stays */
                            }
                        }
                    } else {
                        /* peephole: keep existing rax temp, load this local into rcx for next commutative alu */
                        bool fused = false;
                        if (rax_temp >= 0 && temp_use_count && ins->dst >= 0 && ins->dst < f->temp_count && temp_use_count[ins->dst] == 1 && i + 1 < f->code.count) {
                            IRInst *n = &f->code.items[i + 1];
                            if ((n->op == IR_OP_ADD || n->op == IR_OP_MUL || n->op == IR_OP_AND || n->op == IR_OP_OR || n->op == IR_OP_XOR) &&
                                ((n->a == ins->dst && n->b == rax_temp) || (n->b == ins->dst && n->a == rax_temp)) &&
                                n->a != n->b) {
                                /* memory-dest fusion: local = local +/- rax_temp (rax holds rax_temp) */
                                bool mem_fused = false;
                                if ((n->op == IR_OP_ADD || n->op == IR_OP_SUB) && i + 2 < f->code.count && temp_use_count[n->dst] == 1) {
                                    IRInst *sn = &f->code.items[i+2];
                                    bool local_is_lhs = (n->a == ins->dst && n->b == rax_temp);
                                    bool local_is_rhs = (n->b == ins->dst && n->a == rax_temp);
                                    bool shape_ok = local_is_lhs || (n->op == IR_OP_ADD && local_is_rhs);
                                    if (shape_ok && sn->op == IR_OP_STORE_LOCAL && sn->a == ins->a && sn->b == n->dst) {
                                        if (n->op == IR_OP_ADD) fprintf(out, "    addq %%rax, %d(%%rbp)\n", slot_offset(ins->a,0));
                                        else fprintf(out, "    subq %%rax, %d(%%rbp)\n", slot_offset(ins->a,0));
                                        for (int _t=0; _t<f->temp_count; _t++) { if (temp_alias_local[_t] == ins->a) temp_alias_local[_t] = -1; }
                                        /* rax still holds rax_temp */
                                        i += 2; /* skip ALU + STORE_LOCAL */
                                        fused = true;
                                        mem_fused = true;
                                    }
                                }
                                if (!mem_fused) {
                                /* load local into rcx (dst temp), keep rax_temp in rax */
                                emit_load_slot(out, ins->a, "%rcx");
                                /* emit alu: rax has rax_temp, rcx has dst */
                                if (n->op == IR_OP_ADD) fprintf(out, "    addq %%rcx, %%rax\n");
                                else if (n->op == IR_OP_MUL) fprintf(out, "    imulq %%rcx, %%rax\n");
                                else if (n->op == IR_OP_AND) fprintf(out, "    andq %%rcx, %%rax\n");
                                else if (n->op == IR_OP_OR) fprintf(out, "    orq %%rcx, %%rax\n");
                                else fprintf(out, "    xorq %%rcx, %%rax\n");
                                /* store result */
                                int result_dst = n->dst;
                                if (temp_use_count && result_dst >= 0 && result_dst < f->temp_count && temp_use_count[result_dst] == 0) {
                                    rax_temp = result_dst; rax_local = -1;
                                } else if (next_consumes_temp_rax(f, i + 1, result_dst, temp_use_count)) {
                                    rax_temp = result_dst; rax_local = -1;
                                } else {
                                    emit_store_slot(out, "%rax", temp_slot_mapped(temp_slot_map, effective_local_count, result_dst));
                                    rax_temp = result_dst; rax_local = -1;
                                }
                                i++; /* skip ALU */
                                fused = true;
                                }
                            }
                        }
                        if (!fused) {
                            bool dead = (temp_use_count && ins->dst >= 0 && ins->dst < f->temp_count && temp_use_count[ins->dst] == 0);
                            bool next_rax = (!dead && next_consumes_temp_rax(f, i, ins->dst, temp_use_count));
                            bool can_alias = false;
                            if (!dead && !next_rax && ins->a >= 0 && ins->dst >= 0 && ins->dst < f->temp_count && last_use[ins->dst] > (int)i) {
                                bool has_addr = false;
                                for (size_t qi=0; qi<f->code.count; qi++) { if (f->code.items[qi].op == IR_OP_ADDR_LOCAL) { has_addr = true; break; } }
                                if (!has_addr) {
                                    can_alias = true;
                                    for (int j = (int)i + 1; j <= last_use[ins->dst] && j < (int)f->code.count; j++) {
                                        IRInst *jj = &f->code.items[j];
                                        if (jj->op == IR_OP_LABEL || jj->op == IR_OP_JMP) { can_alias = false; break; }
                                        if (jj->op == IR_OP_STORE_LOCAL && jj->a == ins->a) { can_alias = false; break; }
                                    }
                                }
                            }
                            if (can_alias) {
                                temp_alias_local[ins->dst] = ins->a;
                                /* no load needed; rax_temp/rax_local unchanged */
                            } else {
                                emit_load_slot(out, ins->a, "%rax");
                                rax_local = ins->a;
                                if (dead) {
                                    rax_temp = ins->dst; /* dead temp */
                                } else if (next_rax) {
                                    rax_temp = ins->dst;
                                } else {
                                    emit_store_slot(out, "%rax", temp_slot_mapped(temp_slot_map, effective_local_count, ins->dst));
                                    rax_temp = ins->dst;
                                }
                            }
                        }
                    }
                }
                break;
            case IR_OP_ADDR_LOCAL:
                fprintf(out, "    leaq %d(%%rbp), %%rax\n", slot_offset(ins->a, 0));
                emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                break;
            case IR_OP_LOAD_PTR:
                emit_load_temp(out, f, ins->a, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                fprintf(out, "    movq (%%rax), %%rax\n");
                emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                break;
            case IR_OP_STORE_PTR:
                emit_load_temp(out, f, ins->a, "%rax", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                emit_load_temp(out, f, ins->b, "%rcx", &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count, temp_alias_local, gp_live, param_gp, pc);
                fprintf(out, "    movq %%rcx, (%%rax)\n");
                break;
            case IR_OP_STR:
                fprintf(out, "    leaq .Lstr_%lld(%%rip), %%rax\n", ins->imm);
                emit_store_temp(out, f, "%rax", ins->dst, &rax_temp, &rax_local, temp_use_count, temp_slot_map, i, effective_local_count);
                break;
        }
    }

    // fallback return (skip if function already terminated)
    if (!dead_after_term) {
        fprintf(out, "    movq $0, %%rax\n");
        if (shared_epilogue) {
            fprintf(out, "    jmp .Lret_%s\n", f->name);
        } else {
            if (frame > 0) {
                fprintf(out, "    movq %%rbp, %%rsp\n");
                fprintf(out, "    popq %%rbp\n");
            } else if (leaf_align) {
                fprintf(out, "    addq $8, %%rsp\n");
            }
            fprintf(out, "    ret\n");
        }
    }
    if (shared_epilogue) {
        fprintf(out, ".Lret_%s:\n", f->name);
        if (frame > 0) {
            fprintf(out, "    movq %%rbp, %%rsp\n");
            fprintf(out, "    popq %%rbp\n");
        } else if (leaf_align) {
            fprintf(out, "    addq $8, %%rsp\n");
        }
        fprintf(out, "    ret\n");
    }
    fprintf(out, ".size %s, .-%s\n\n", f->name, f->name);
    free(temp_use_count);
    free(temp_slot_map);
    free(last_use);
    free(first_def);
    free(temp_alias_local);
}

bool codegen_x64_emit(FILE *out, IRProgram *prog) {
    if (prog->strings.count > 0) {
        fprintf(out, "    .section .rodata\n");
        for (size_t i = 0; i < prog->strings.count; i++) {
            fprintf(out, ".Lstr_%zu:\n", i);
            fprintf(out, "    .asciz ");
            emit_asm_string(out, prog->strings.items[i]);
            fprintf(out, "\n");
        }
    }
    fprintf(out, "    .text\n");
    for (size_t i = 0; i < prog->funcs.count; i++) {
        emit_func(out, &prog->funcs.items[i]);
    }
    fprintf(out, "    .section .note.GNU-stack,\"\",@progbits\n");
    return true;
}
