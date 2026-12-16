#ifndef RELIC_IR_H
#define RELIC_IR_H

#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include "ast.h"
#include "sema.h"
#include "types.h"

typedef enum {
    IR_OP_IMM,
    IR_OP_MOV,
    IR_OP_NEG,
    IR_OP_NOT,
    IR_OP_ADD,
    IR_OP_SUB,
    IR_OP_MUL,
    IR_OP_DIV,
    IR_OP_MOD,
    IR_OP_AND,
    IR_OP_OR,
    IR_OP_XOR,
    IR_OP_SHL,
    IR_OP_SHR,
    IR_OP_EQ,
    IR_OP_NE,
    IR_OP_LT,
    IR_OP_GT,
    IR_OP_LE,
    IR_OP_GE,
    IR_OP_LABEL,
    IR_OP_JMP,
    IR_OP_BRZ,      // if cond == 0 jump label
    IR_OP_BRNZ,     // if cond != 0 jump label
    IR_OP_PARAM,    // load param i into dst
    IR_OP_CALL,
    IR_OP_RET,
    IR_OP_STORE_LOCAL,
    IR_OP_LOAD_LOCAL,
    IR_OP_ADDR_LOCAL,   // dst = &local[a]
    IR_OP_LOAD_PTR,     // dst = *addr(a)
    IR_OP_STORE_PTR,    // *addr(a) = value(b)
    IR_OP_STR,          // dst = &string_table[imm]
    IR_OP_FIMM,         // dst = f64 bits(imm)
    IR_OP_FADD, IR_OP_FSUB, IR_OP_FMUL, IR_OP_FDIV,
    IR_OP_FEQ, IR_OP_FNE, IR_OP_FLT, IR_OP_FGT, IR_OP_FLE, IR_OP_FGE,
    IR_OP_I2F,   // int bits in a -> f64 bits in dst
    IR_OP_F2I,   // f64 bits in a -> int bits in dst
    IR_OP_F64_TO_F32,
    IR_OP_F32_TO_F64,
    IR_OP_F64_TO_F32BITS, /* f64 bits in a -> low32 f32 bits in dst (as i64) */
    IR_OP_F32BITS_TO_F64, /* low32 f32 bits in a -> f64 bits in dst */
} IROp;

typedef struct {
    IROp op;
    int dst;
    int a;
    int b;
    long long imm;
    const char *label;
    const char *call_name;
    int *args;
    size_t arg_count;
    bool is_variadic_call;
    TypeKind *arg_type_kinds; /* per-arg type kind (for ABI lowering) */
    TypeKind call_ret_kind;
    int call_ret_agg2; /* 0=normal, 2=SysV two-8B-scalar aggregate returned in rax/rdx or xmm */
    TypeKind call_ret_agg2_kinds[2];
    int *arg_mem_slots; /* per arg: 0 normal, N => pass N 8B slots from addr by value (SysV MEMORY) */
} IRInst;

typedef struct {
    IRInst *items;
    size_t count;
    size_t cap;
} IRInstList;

typedef struct {
    char *name;      // mangled
    FuncDecl *decl;
    FuncInstance *inst;
    IRInstList code;
    int temp_count;
    int local_count;
    Type ret_type;
} IRFunc;

typedef struct {
    IRFunc *items;
    size_t count;
    size_t cap;
} IRFuncList;

typedef struct {
    char **items;
    size_t count;
    size_t cap;
} IRStringList;

typedef struct {
    IRFuncList funcs;
    IRStringList strings;
} IRProgram;

typedef struct {
    Arena *arena;
    Diag *diag;
    Program *prog;
    Sema *sema;
    IRProgram ir;
    int label_id;
} IRGen;

void irgen_init(IRGen *g, Arena *arena, Diag *diag, Program *prog, Sema *sema);
bool irgen_build(IRGen *g);
bool ir_verify(IRProgram *p, Diag *diag);
void ir_print(FILE *out, IRProgram *p);

#endif
