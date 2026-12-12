#ifndef RELIC_CODEGEN_X64_H
#define RELIC_CODEGEN_X64_H

#include <stdio.h>
#include "ir.h"

bool codegen_x64_emit(FILE *out, IRProgram *prog);

#endif
