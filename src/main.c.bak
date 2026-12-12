#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <errno.h>

#include "version.h"
#include "diag.h"
#include "arena.h"
#include "fs.h"
#include "lexer.h"
#include "parser.h"
#include "sema.h"
#include "ir.h"
#include "codegen_x64.h"

static void usage(FILE *out) {
    fprintf(out,
        "%s %s - Relic compiler\n\n"
        "Usage:\n"
        "  relicc help\n"
        "  relicc check <file.rl>\n"
        "  relicc emit-ir <file.rl>\n"
        "  relicc emit-asm <file.rl> [-o out.s]\n"
        "  relicc build <file.rl> -o <output>\n"
        "  relicc run <file.rl>\n",
        RELIC_NAME, RELIC_VERSION);
}

static bool ensure_rl(const char *path) {
    return fs_has_ext(path, ".rl");
}

typedef struct {
    char *src;
    size_t src_len;
    Arena arena;
    Diag diag;
    Lexer lx;
    Parser parser;
    Program prog;
    Sema sema;
    IRGen irgen;
    bool ok;
} CompileUnit;

static void cu_init(CompileUnit *cu, const char *path) {
    memset(cu, 0, sizeof(*cu));
    arena_init(&cu->arena, 16 * 1024);
    diag_init(&cu->diag, path);
}

static void cu_free(CompileUnit *cu) {
    if (cu->src) free(cu->src);
    arena_free(&cu->arena);
}

static bool cu_load(CompileUnit *cu, const char *path) {
    if (!ensure_rl(path)) {
        diag_errorf(&cu->diag, "expected .rl source file: %s", path);
        return false;
    }
    cu->src = fs_read_file(path, &cu->src_len);
    if (!cu->src) {
        diag_errorf(&cu->diag, "cannot read file: %s", path);
        return false;
    }
    lexer_init(&cu->lx, cu->src, cu->src_len, path, &cu->diag);
    parser_init(&cu->parser, &cu->lx, &cu->arena, &cu->diag);
    cu->prog = parse_program(&cu->parser);
    if (cu->parser.had_error || diag_has_errors(&cu->diag)) return false;
    sema_init(&cu->sema, &cu->arena, &cu->diag, &cu->prog);
    if (!sema_analyze(&cu->sema)) return false;
    irgen_init(&cu->irgen, &cu->arena, &cu->diag, &cu->prog, &cu->sema);
    if (!irgen_build(&cu->irgen)) return false;
    cu->ok = true;
    return true;
}

static int cmd_check(const char *path) {
    CompileUnit cu; cu_init(&cu, path);
    bool ok = cu_load(&cu, path);
    if (ok) {
        fprintf(stdout, "OK: %s\n", path);
    }
    cu_free(&cu);
    return ok ? 0 : 1;
}

static int cmd_emit_ir(const char *path) {
    CompileUnit cu; cu_init(&cu, path);
    bool ok = cu_load(&cu, path);
    if (ok) {
        ir_print(stdout, &cu.irgen.ir);
    }
    cu_free(&cu);
    return ok ? 0 : 1;
}

static int write_asm(CompileUnit *cu, const char *out_path) {
    FILE *f = fopen(out_path, "w");
    if (!f) {
        diag_errorf(&cu->diag, "cannot open output file: %s", out_path);
        return 1;
    }
    bool ok = codegen_x64_emit(f, &cu->irgen.ir);
    fclose(f);
    return ok ? 0 : 1;
}

static int cmd_emit_asm(const char *path, const char *out_path) {
    CompileUnit cu; cu_init(&cu, path);
    bool ok = cu_load(&cu, path);
    int rc = 1;
    if (ok) {
        if (out_path) {
            rc = write_asm(&cu, out_path);
        } else {
            rc = codegen_x64_emit(stdout, &cu.irgen.ir) ? 0 : 1;
        }
    }
    cu_free(&cu);
    return rc;
}

static int run_process(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return -1;
    }
    if (pid == 0) {
        execvp(argv[0], argv);
        perror("execvp");
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        perror("waitpid");
        return -1;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}

static int assemble_and_link(const char *asm_path, const char *out_path) {
    char *argv[] = {"cc", "-no-pie", "-o", (char *)out_path, (char *)asm_path, NULL};
    int rc = run_process(argv);
    if (rc != 0) {
        fprintf(stderr, "relicc: error: linker/assembler failed (cc exit %d)\n", rc);
    }
    return rc;
}

static char *make_temp_path(const char *suffix) {
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    size_t n = strlen(tmp) + 32 + strlen(suffix);
    char *buf = (char *)malloc(n);
    if (!buf) return NULL;
    snprintf(buf, n, "%s/relicc-XXXXXX%s", tmp, suffix);
    int fd = mkstemps(buf, (int)strlen(suffix));
    if (fd < 0) { free(buf); return NULL; }
    close(fd);
    return buf;
}

static int cmd_build(const char *path, const char *out_path) {
    if (!out_path) {
        fprintf(stderr, "relicc: error: build requires -o <output>\n");
        return 1;
    }
    CompileUnit cu; cu_init(&cu, path);
    bool ok = cu_load(&cu, path);
    int rc = 1;
    if (ok) {
        char *asm_path = make_temp_path(".s");
        if (!asm_path) {
            fprintf(stderr, "relicc: error: failed to create temp file\n");
            cu_free(&cu);
            return 1;
        }
        rc = write_asm(&cu, asm_path);
        if (rc == 0) {
            rc = assemble_and_link(asm_path, out_path);
        }
        unlink(asm_path);
        free(asm_path);
    }
    cu_free(&cu);
    return rc;
}

static int cmd_run(const char *path) {
    char *bin_path = make_temp_path(".out");
    if (!bin_path) {
        fprintf(stderr, "relicc: error: failed to create temp file\n");
        return 1;
    }
    int rc = cmd_build(path, bin_path);
    if (rc == 0) {
        char *argv[] = {bin_path, NULL};
        rc = run_process(argv);
    }
    unlink(bin_path);
    free(bin_path);
    return rc;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        usage(stderr);
        return 1;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
        usage(stdout);
        return 0;
    }
    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0) {
        printf("%s %s\n", RELIC_NAME, RELIC_VERSION);
        return 0;
    }
    if (strcmp(cmd, "check") == 0) {
        if (argc != 3) { fprintf(stderr, "relicc: error: check requires <file.rl>\n"); return 1; }
        return cmd_check(argv[2]);
    }
    if (strcmp(cmd, "emit-ir") == 0) {
        if (argc != 3) { fprintf(stderr, "relicc: error: emit-ir requires <file.rl>\n"); return 1; }
        return cmd_emit_ir(argv[2]);
    }
    if (strcmp(cmd, "emit-asm") == 0) {
        if (argc == 3) return cmd_emit_asm(argv[2], NULL);
        if (argc == 5 && strcmp(argv[3], "-o") == 0) return cmd_emit_asm(argv[2], argv[4]);
        fprintf(stderr, "relicc: error: usage: relicc emit-asm <file.rl> [-o out.s]\n");
        return 1;
    }
    if (strcmp(cmd, "build") == 0) {
        if (argc == 5 && strcmp(argv[3], "-o") == 0) return cmd_build(argv[2], argv[4]);
        fprintf(stderr, "relicc: error: usage: relicc build <file.rl> -o <output>\n");
        return 1;
    }
    if (strcmp(cmd, "run") == 0) {
        if (argc != 3) { fprintf(stderr, "relicc: error: run requires <file.rl>\n"); return 1; }
        return cmd_run(argv[2]);
    }

    fprintf(stderr, "relicc: error: unknown command '%s'\n", cmd);
    usage(stderr);
    return 1;
}
