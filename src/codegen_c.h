#ifndef RELIC_CODEGEN_C_H
#define RELIC_CODEGEN_C_H

#include <stdio.h>
#include "ast.h"
#include "sema.h"

bool codegen_c_emit(FILE *out, Program *prog, Sema *sema);

#endif
