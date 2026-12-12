#include "codegen_x64.h"
#include <string.h>

static const char *arg_regs[] = {"%rdi", "%rsi", "%rdx", "%rcx", "%r8", "%r9"};

static int slot_offset(int slot_index, int total_slots) {
    // slots are below rbp: -8*(slot_index+1)
    (void)total_slots;
    return -8 * (slot_index + 1);
}

static int temp_slot(IRFunc *f, int temp) {
    return f->local_count + temp;
}

static void emit_load_slot(FILE *out, int slot_index, const char *reg) {
    fprintf(out, "    movq %d(%%rbp), %s\n", slot_offset(slot_index, 0), reg);
}

static void emit_store_slot(FILE *out, const char *reg, int slot_index) {
    fprintf(out, "    movq %s, %d(%%rbp)\n", reg, slot_offset(slot_index, 0));
}

static void emit_load_temp(FILE *out, IRFunc *f, int temp, const char *reg) {
    emit_load_slot(out, temp_slot(f, temp), reg);
}

static void emit_store_temp(FILE *out, IRFunc *f, const char *reg, int temp) {
    emit_store_slot(out, reg, temp_slot(f, temp));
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

static void emit_func(FILE *out, IRFunc *f) {
    fprintf(out, ".globl %s\n", f->name);
    fprintf(out, ".type %s, @function\n", f->name);
    fprintf(out, "%s:\n", f->name);
    fprintf(out, "    pushq %%rbp\n");
    fprintf(out, "    movq %%rsp, %%rbp\n");

    int total_slots = f->local_count + f->temp_count;
    int frame_slots = total_slots + 6; /* reserve slots for arg regs */
    int frame = frame_slots * 8;
    // align to 16
    if (frame % 16 != 0) frame += 16 - (frame % 16);
    if (frame > 0) fprintf(out, "    subq $%d, %%rsp\n", frame);
    /* save arg regs to reserved slots so PARAM can read them after rcx/r8/r9 are clobbered */
    for (int i = 0; i < 6; i++) {
        emit_store_slot(out, arg_regs[i], total_slots + i);
    }

    for (size_t i = 0; i < f->code.count; i++) {
        IRInst *ins = &f->code.items[i];
        switch (ins->op) {
            case IR_OP_LABEL:
                fprintf(out, "%s:\n", ins->label);
                break;
            case IR_OP_IMM:
                fprintf(out, "    movq $%lld, %%rax\n", ins->imm);
                emit_store_temp(out, f, "%rax", ins->dst);
                break;
            case IR_OP_MOV:
                emit_load_temp(out, f, ins->a, "%rax");
                emit_store_temp(out, f, "%rax", ins->dst);
                break;
            case IR_OP_NEG:
                emit_load_temp(out, f, ins->a, "%rax");
                fprintf(out, "    negq %%rax\n");
                emit_store_temp(out, f, "%rax", ins->dst);
                break;
            case IR_OP_NOT:
                emit_load_temp(out, f, ins->a, "%rax");
                fprintf(out, "    cmpq $0, %%rax\n");
                fprintf(out, "    sete %%al\n");
                fprintf(out, "    movzbq %%al, %%rax\n");
                emit_store_temp(out, f, "%rax", ins->dst);
                break;
            case IR_OP_ADD:
            case IR_OP_SUB:
            case IR_OP_MUL:
                emit_load_temp(out, f, ins->a, "%rax");
                emit_load_temp(out, f, ins->b, "%rcx");
                if (ins->op == IR_OP_ADD) fprintf(out, "    addq %%rcx, %%rax\n");
                else if (ins->op == IR_OP_SUB) fprintf(out, "    subq %%rcx, %%rax\n");
                else fprintf(out, "    imulq %%rcx, %%rax\n");
                emit_store_temp(out, f, "%rax", ins->dst);
                break;
            case IR_OP_DIV:
            case IR_OP_MOD:
                emit_load_temp(out, f, ins->a, "%rax");
                fprintf(out, "    cqto\n");
                emit_load_temp(out, f, ins->b, "%rcx");
                fprintf(out, "    idivq %%rcx\n");
                if (ins->op == IR_OP_DIV) emit_store_temp(out, f, "%rax", ins->dst);
                else emit_store_temp(out, f, "%rdx", ins->dst);
                break;
            case IR_OP_EQ: case IR_OP_NE: case IR_OP_LT: case IR_OP_GT: case IR_OP_LE: case IR_OP_GE: {
                emit_load_temp(out, f, ins->a, "%rax");
                emit_load_temp(out, f, ins->b, "%rcx");
                fprintf(out, "    cmpq %%rcx, %%rax\n");
                const char *set = "sete";
                switch (ins->op) {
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
                emit_store_temp(out, f, "%rax", ins->dst);
                break;
            }
            case IR_OP_JMP:
                fprintf(out, "    jmp %s\n", ins->label);
                break;
            case IR_OP_BRZ:
                emit_load_temp(out, f, ins->a, "%rax");
                fprintf(out, "    cmpq $0, %%rax\n");
                fprintf(out, "    je %s\n", ins->label);
                break;
            case IR_OP_BRNZ:
                emit_load_temp(out, f, ins->a, "%rax");
                fprintf(out, "    cmpq $0, %%rax\n");
                fprintf(out, "    jne %s\n", ins->label);
                break;
            case IR_OP_PARAM: {
                long long idx = ins->imm;
                int total_slots = f->local_count + f->temp_count;
                if (idx >= 0 && idx < 6) {
                    emit_load_slot(out, total_slots + (int)idx, "%rax");
                    emit_store_temp(out, f, "%rax", ins->dst);
                } else {
                    // stack args not supported in MVP (more than 6)
                    fprintf(out, "    movq $0, %%rax\n");
                    emit_store_temp(out, f, "%rax", ins->dst);
                }
                break;
            }
            case IR_OP_CALL: {
                // SysV: up to 6 args in registers
                size_t n = ins->arg_count;
                // For simplicity, don't support >6
                for (size_t k = 0; k < n && k < 6; k++) {
                    emit_load_temp(out, f, ins->args[k], "%rax");
                    fprintf(out, "    movq %%rax, %s\n", arg_regs[k]);
                }
                fprintf(out, "    call %s\n", ins->call_name);
                emit_store_temp(out, f, "%rax", ins->dst);
                break;
            }
            case IR_OP_RET:
                if (ins->a >= 0) {
                    emit_load_temp(out, f, ins->a, "%rax");
                } else {
                    fprintf(out, "    movq $0, %%rax\n");
                }
                fprintf(out, "    movq %%rbp, %%rsp\n");
                fprintf(out, "    popq %%rbp\n");
                fprintf(out, "    ret\n");
                break;
            case IR_OP_STORE_LOCAL:
                emit_load_temp(out, f, ins->b, "%rax");
                emit_store_slot(out, "%rax", ins->a);
                break;
            case IR_OP_LOAD_LOCAL:
                emit_load_slot(out, ins->a, "%rax");
                emit_store_temp(out, f, "%rax", ins->dst);
                break;
            case IR_OP_ADDR_LOCAL:
                fprintf(out, "    leaq %d(%%rbp), %%rax\n", slot_offset(ins->a, 0));
                emit_store_temp(out, f, "%rax", ins->dst);
                break;
            case IR_OP_LOAD_PTR:
                emit_load_temp(out, f, ins->a, "%rax");
                fprintf(out, "    movq (%%rax), %%rax\n");
                emit_store_temp(out, f, "%rax", ins->dst);
                break;
            case IR_OP_STORE_PTR:
                emit_load_temp(out, f, ins->a, "%rax");
                emit_load_temp(out, f, ins->b, "%rcx");
                fprintf(out, "    movq %%rcx, (%%rax)\n");
                break;
            case IR_OP_STR:
                fprintf(out, "    leaq .Lstr_%lld(%%rip), %%rax\n", ins->imm);
                emit_store_temp(out, f, "%rax", ins->dst);
                break;
        }
    }

    // fallback return
    fprintf(out, "    movq $0, %%rax\n");
    fprintf(out, "    movq %%rbp, %%rsp\n");
    fprintf(out, "    popq %%rbp\n");
    fprintf(out, "    ret\n");
    fprintf(out, ".size %s, .-%s\n\n", f->name, f->name);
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
