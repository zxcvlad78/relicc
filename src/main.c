#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <errno.h>
#include <libgen.h>

#include "version.h"
#include "diag.h"
#include "arena.h"
#include "fs.h"
#include "lexer.h"
#include "parser.h"
#include "sema.h"
#include "ir.h"
#include "codegen_x64.h"
#include "codegen_c.h"

static void usage(FILE *out) {
    fprintf(out,
        "%s %s - Relic compiler\n\n"
        "Usage:\n"
        "  relicc help\n"
        "  relicc check <file.rl>\n"
        "  relicc emit-ir <file.rl>\n"
        "  relicc emit-asm <file.rl> [-o out.s]\n"
        "  relicc emit-c <file.rl> [-o out.c]\n"
        "  relicc build <file.rl> -o <output> [--target native|c]\n"
        "  relicc run <file.rl> [--target native|c]\n"
        "  relicc bind <header.h> -o <out.rl>\n",
        RELIC_NAME, RELIC_VERSION);
}

static bool ensure_rl(const char *path) { return fs_has_ext(path, ".rl"); }

typedef struct {
    char **items; size_t count; size_t cap;
} StrList;

static bool strlist_has(StrList *l, const char *s) {
    for (size_t i=0;i<l->count;i++) {
        if (strcmp(l->items[i], s)==0) return true;
    }
    return false;
}
static void strlist_push(StrList *l, const char *s) {
    if (strlist_has(l,s)) return;
    if (l->count+1>l->cap) { size_t nc=l->cap?l->cap*2:8; l->items=(char**)realloc(l->items,nc*sizeof(char*)); l->cap=nc; }
    l->items[l->count++] = strdup(s);
}

static char *path_join2(const char *a, const char *b) {
    size_t na=strlen(a), nb=strlen(b);
    bool slash = (na>0 && a[na-1]=='/');
    char *r=(char*)malloc(na+nb+2);
    if(!r) return NULL;
    memcpy(r,a,na);
    size_t p=na;
    if(!slash) r[p++]='/';
    memcpy(r+p,b,nb); p+=nb; r[p]='\0'; return r;
}

static char *dirname_dup(const char *path) {
    char *tmp = strdup(path);
    char *d = dirname(tmp);
    char *r = strdup(d);
    free(tmp);
    return r;
}

static char *module_to_relpath(const char *name, size_t len) {
    // foo.bar -> foo/bar.rl
    char *r = (char*)malloc(len + 4);
    if (!r) return NULL;
    for (size_t i=0;i<len;i++) r[i] = (name[i]=='.') ? '/' : name[i];
    memcpy(r+len, ".rl", 4);
    return r;
}

static bool file_exists(const char *path) { return access(path, R_OK) == 0; }

static char *resolve_import(const char *importer_path, const char *mod, size_t mod_len) {
    // if ends with .rl or contains /, treat as path
    bool looks_path = false;
    for (size_t i=0;i<mod_len;i++) if (mod[i]=='/' || mod[i]=='\\') looks_path = true;
    bool has_ext = (mod_len > 3 && memcmp(mod+mod_len-3, ".rl", 3)==0);
    char *rel = NULL;
    if (looks_path || has_ext) { rel = (char*)malloc(mod_len+1); memcpy(rel,mod,mod_len); rel[mod_len]='\0'; }
    else rel = module_to_relpath(mod, mod_len);
    if (!rel) return NULL;

    char *dir = dirname_dup(importer_path);
    char *p1 = path_join2(dir, rel);
    free(dir);
    if (p1 && file_exists(p1)) { free(rel); return p1; }
    // try ./src/
    char *p2 = path_join2("src", rel);
    if (p2 && file_exists(p2)) { free(p1); free(rel); return p2; }
    // try cwd relative
    if (file_exists(rel)) { free(p1); free(p2); return rel; }
    free(p2);
    /* return p1 as default (will fail to read with good error) */
    free(rel);
    return p1;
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
    StrList loaded;
} CompileUnit;

static void cu_init(CompileUnit *cu, const char *path) {
    memset(cu,0,sizeof(*cu));
    arena_init(&cu->arena, 16*1024);
    diag_init(&cu->diag, path);
}
static void cu_free(CompileUnit *cu) {
    if (cu->src) free(cu->src);
    for(size_t i=0;i<cu->loaded.count;i++) free(cu->loaded.items[i]);
    free(cu->loaded.items);
    arena_free(&cu->arena);
}


/* Better loader: owns source buffers */
typedef struct { char **items; size_t count; size_t cap; } SrcBufs;
static void srcbufs_push(SrcBufs *b, char *s){ if(b->count+1>b->cap){size_t nc=b->cap?b->cap*2:8; b->items=(char**)realloc(b->items,nc*sizeof(char*)); b->cap=nc;} b->items[b->count++]=s; }

static bool parse_and_merge(CompileUnit *cu, const char *path, Program *out, SrcBufs *bufs) {
    char *real = realpath(path, NULL);
    const char *key = real ? real : path;
    if (strlist_has(&cu->loaded, key)) { free(real); return true; }
    strlist_push(&cu->loaded, key);
    free(real);

    size_t len=0; char *src = fs_read_file(path, &len);
    if (!src) { diag_errorf(&cu->diag, "cannot read file: %s", path); return false; }
    srcbufs_push(bufs, src);

    Lexer lx; Parser p; Program sub; memset(&sub,0,sizeof(sub));
    lexer_init(&lx, src, len, path, &cu->diag);
    parser_init(&p, &lx, &cu->arena, &cu->diag);
    sub = parse_program(&p);
    if (p.had_error || diag_has_errors(&cu->diag)) return false;

    // load imports first (so deps available) - but simple merge is enough
    for (size_t i=0;i<sub.imports.count;i++) {
        ImportDecl *imp = &sub.imports.items[i];
        char *resolved = resolve_import(path, imp->path, imp->path_len);
        if (!resolved) { diag_errorf(&cu->diag, "cannot resolve import '%.*s' from %s", (int)imp->path_len, imp->path, path); return false; }
        bool ok = parse_and_merge(cu, resolved, out, bufs);
        free(resolved);
        if (!ok) return false;
    }

    // merge decls
    for (size_t j=0;j<sub.structs.count;j++) structlist_push(&cu->arena, &out->structs, sub.structs.items[j]);
    for (size_t j=0;j<sub.enums.count;j++) enumlist_push(&cu->arena, &out->enums, sub.enums.items[j]);
    for (size_t j=0;j<sub.funcs.count;j++) funclist_push(&cu->arena, &out->funcs, sub.funcs.items[j]);
    return true;
}

static bool cu_load(CompileUnit *cu, const char *path) {
    if (!ensure_rl(path)) { diag_errorf(&cu->diag, "expected .rl source file: %s", path); return false; }
    SrcBufs bufs; memset(&bufs,0,sizeof(bufs));
    Program prog; memset(&prog,0,sizeof(prog));
    if (!parse_and_merge(cu, path, &prog, &bufs)) { for(size_t i=0;i<bufs.count;i++) free(bufs.items[i]); free(bufs.items); return false; }
    cu->prog = prog;
    // keep source buffers alive (tokens/names point into them)
    if (bufs.count > 0) cu->src = bufs.items[0];
    static char **keep=NULL; static size_t keepn=0, keepc=0;
    for(size_t i=1;i<bufs.count;i++){ if(keepn+1>keepc){size_t nc=keepc?keepc*2:16; keep=(char**)realloc(keep,nc*sizeof(char*)); keepc=nc;} keep[keepn++]=bufs.items[i]; }
    free(bufs.items);

    sema_init(&cu->sema, &cu->arena, &cu->diag, &cu->prog);
    if (!sema_analyze(&cu->sema)) return false;
    irgen_init(&cu->irgen, &cu->arena, &cu->diag, &cu->prog, &cu->sema);
    if (!irgen_build(&cu->irgen)) return false;
    cu->ok = true;
    return true;
}

static int cmd_check(const char *path) { CompileUnit cu; cu_init(&cu,path); bool ok=cu_load(&cu,path); if(ok) fprintf(stdout,"OK: %s\n", path); cu_free(&cu); return ok?0:1; }
static int cmd_emit_ir(const char *path) { CompileUnit cu; cu_init(&cu,path); bool ok=cu_load(&cu,path); if(ok) ir_print(stdout,&cu.irgen.ir); cu_free(&cu); return ok?0:1; }

static bool has_unsupported_native_call_arity(IRProgram *ir, const char *path) {
    for (size_t i=0;i<ir->funcs.count;i++) {
        IRFunc *f = &ir->funcs.items[i];
        size_t param_count = 0;
        for (size_t j=0;j<f->code.count;j++) {
            IRInst *ins = &f->code.items[j];
            if (ins->op == IR_OP_PARAM && ins->imm >= (long long)param_count) param_count = (size_t)ins->imm + 1;
            /* >6 args/params supported via stack (SysV) */
        }
    }
    return false;
}

static bool is_aggregate_name(Program *prog, const char *name, size_t len) {
    for (size_t i=0;i<prog->structs.count;i++) { StructDecl *sd=prog->structs.items[i]; if (sd->name_len==len && memcmp(sd->name,name,len)==0) return true; }
    for (size_t i=0;i<prog->enums.count;i++) { EnumDecl *ed=prog->enums.items[i]; if (ed->name_len==len && memcmp(ed->name,name,len)==0) return true; }
    return false;
}

static int native_field_size(TypeRef *tr) {
    if (tr->is_ptr) return 8;
    if (!tr->name) return 0;
    if (tr->name_len==3 && (memcmp(tr->name,"i64",3)==0 || memcmp(tr->name,"u64",3)==0 || memcmp(tr->name,"f64",3)==0)) return 8;
    if (tr->name_len==3 && (memcmp(tr->name,"i32",3)==0 || memcmp(tr->name,"u32",3)==0 || memcmp(tr->name,"f32",3)==0)) return 4;
    if (tr->name_len==3 && (memcmp(tr->name,"i16",3)==0 || memcmp(tr->name,"u16",3)==0)) return 2;
    if (tr->name_len==2 && (memcmp(tr->name,"i8",2)==0 || memcmp(tr->name,"u8",2)==0)) return 1;
    if (tr->name_len==4 && memcmp(tr->name,"bool",4)==0) return 1;
    return 0;
}

/* Narrow SysV support: 1-2x8B scalar reg (INTEGER/SSE class each) (handled in IR/codegen). */
static bool is_sysv_one_or_two_scalar_8b_struct(Program *prog, const char *name, size_t len) {
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd=prog->structs.items[i];
        if (!(sd->name_len==len && memcmp(sd->name,name,len)==0)) continue;
        if (sd->fields.count == 1) {
            TypeRef *tr = &sd->fields.items[0].type;
            if (tr->is_ptr) return true;
            if (!tr->name) return false;
            if (tr->name_len==3 && (memcmp(tr->name,"i64",3)==0 || memcmp(tr->name,"u64",3)==0 || memcmp(tr->name,"f64",3)==0)) return true;
            /* small-int 1-field aggregate (one INTEGER eightbyte) */
            if (tr->name_len==2 && (memcmp(tr->name,"i8",2)==0 || memcmp(tr->name,"u8",2)==0)) return true;
            if (tr->name_len==3 && (memcmp(tr->name,"i16",3)==0 || memcmp(tr->name,"u16",3)==0 || memcmp(tr->name,"i32",3)==0 || memcmp(tr->name,"u32",3)==0)) return true;
            return false;
        }
        if (sd->fields.count == 2) {
            int sz0 = native_field_size(&sd->fields.items[0].type);
            int sz1 = native_field_size(&sd->fields.items[1].type);
            if (sz0 == 0 || sz1 == 0) return false;
            /* 2xf32 is SSE eightbyte packed */
            bool isf0 = (!sd->fields.items[0].type.is_ptr && sd->fields.items[0].type.name_len==3 && memcmp(sd->fields.items[0].type.name,"f32",3)==0);
            bool isf1 = (!sd->fields.items[1].type.is_ptr && sd->fields.items[1].type.name_len==3 && memcmp(sd->fields.items[1].type.name,"f32",3)==0);
            if (isf0 && isf1) return true;
            /* packed small-int same-eightbyte (both 32-bit ints) */
            bool i32ish0 = (!sd->fields.items[0].type.is_ptr && sd->fields.items[0].type.name_len==3 && (memcmp(sd->fields.items[0].type.name,"i32",3)==0||memcmp(sd->fields.items[0].type.name,"u32",3)==0));
            bool i32ish1 = (!sd->fields.items[1].type.is_ptr && sd->fields.items[1].type.name_len==3 && (memcmp(sd->fields.items[1].type.name,"i32",3)==0||memcmp(sd->fields.items[1].type.name,"u32",3)==0));
            if (i32ish0 && i32ish1) return true;
            /* mixed f32 + i32/u32 in one eightbyte (INTEGER class on SysV) */
            if ((isf0 && i32ish1) || (i32ish0 && isf1)) return true;
            /* separate eightbytes (2-regpair) */
            int off1 = sz0;
            int align1 = sz1; if (align1 > 8) align1 = 8;
            int pad = (align1 - (off1 % align1)) % align1;
            off1 += pad;
            if (off1 >= 8) return true; /* each field in its own eightbyte */
            return false;
        }
        if (sd->fields.count == 4) {
            bool all16 = true;
            for (size_t j=0;j<4;j++) {
                TypeRef *tr = &sd->fields.items[j].type;
                if (tr->is_ptr || !tr->name) { all16=false; break; }
                bool is16 = (tr->name_len==3 && (memcmp(tr->name,"i16",3)==0 || memcmp(tr->name,"u16",3)==0));
                if (!is16) { all16=false; break; }
            }
            if (all16) return true; /* packed 4x16 into one 8-byte eightbyte */
            return false;
        }
        if (sd->fields.count == 8) {
            bool all8 = true;
            for (size_t j=0;j<8;j++) {
                TypeRef *tr = &sd->fields.items[j].type;
                if (tr->is_ptr || !tr->name) { all8=false; break; }
                bool is8b = (tr->name_len==2 && (memcmp(tr->name,"i8",2)==0 || memcmp(tr->name,"u8",2)==0));
                if (!is8b) { all8=false; break; }
            }
            if (all8) return true; /* packed 8x8 into one 8-byte eightbyte */
            return false;
        }
        /* general: mixed small scalar fields (int + f32) totaling exactly 8 bytes (no C padding) */
        if (sd->fields.count >= 2 && sd->fields.count <= 8) {
            int total = 0; bool ok = true; int off = 0; bool has_f32 = false; bool has_int = false;
            for (size_t j=0;j<sd->fields.count;j++) {
                TypeRef *tr = &sd->fields.items[j].type;
                if (tr->is_ptr || !tr->name) { ok=false; break; }
                int sz = 0;
                if (tr->name_len==2 && (memcmp(tr->name,"i8",2)==0 || memcmp(tr->name,"u8",2)==0)) { sz=8; has_int=true; }
                else if (tr->name_len==3 && (memcmp(tr->name,"i16",3)==0 || memcmp(tr->name,"u16",3)==0)) { sz=16; has_int=true; }
                else if (tr->name_len==3 && (memcmp(tr->name,"i32",3)==0 || memcmp(tr->name,"u32",3)==0)) { sz=32; has_int=true; }
                else if (tr->name_len==3 && memcmp(tr->name,"f32",3)==0) { sz=32; has_f32=true; }
                else { ok=false; break; }
                int align = sz;
                int pad = (align - (off % align)) % align;
                if (pad != 0) { ok=false; break; } /* would mismatch C layout */
                off += sz;
                total += sz;
            }
            /* all-f32 (2xf32 SSE) is handled separately above; not an INTEGER eightbyte here */
            if (has_f32 && !has_int) return false;
            if (ok && off == total && (total == 64 || total == 32 || total == 16 || total == 8)) return true;
        }
        return false;
    }
    return false;
}
/* All-scalar INTEGER aggregate with C-natural layout and total size <= 8 bytes
 * (e.g. {i8}, {i8,i8}, {i8,i8,i8,i8}, {i16,i16}): SysV passes it in one
 * INTEGER register (same ABI as the C compiler for such small structs). */
static bool is_small_int_packed_agg(Program *prog, const char *name, size_t len) {
    if (!name || len==0) return false;
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd=prog->structs.items[i];
        if (!(sd->name_len==len && memcmp(sd->name,name,len)==0)) continue;
        int off=0;
        for (size_t j=0;j<sd->fields.count;j++) {
            TypeRef *tr=&sd->fields.items[j].type;
            if (tr->is_ptr || !tr->name) return false;
            int sz=0;
            if (tr->name_len==2 && (memcmp(tr->name,"i8",2)==0 || memcmp(tr->name,"u8",2)==0)) sz=1;
            else if (tr->name_len==3 && (memcmp(tr->name,"i16",3)==0 || memcmp(tr->name,"u16",3)==0)) sz=2;
            else if (tr->name_len==3 && (memcmp(tr->name,"i32",3)==0 || memcmp(tr->name,"u32",3)==0)) sz=4;
            else if (tr->name_len==3 && (memcmp(tr->name,"i64",3)==0 || memcmp(tr->name,"u64",3)==0)) sz=8;
            else return false; /* f32/f64/pointers/mixed not covered */
            int pad=(sz-(off%sz))%sz;
            if (pad!=0) return false; /* C-natural layout required: no inter-field padding */
            off+=sz;
            if (off>8) return false; /* total must fit in one 8-byte eightbyte */
        }
        return off<=8;
    }
    return false;
}
static bool is_sysv_two_scalar_8b_struct(Program *prog, const char *name, size_t len) {
    return is_sysv_one_or_two_scalar_8b_struct(prog, name, len);
}

/* SysV: 3-4 fields across 2 eightbytes, one eightbyte packs two 4B fields.
 * Each eightbyte is INTEGER (int/ptr) or SSE (one f64, or two f32 bits).
 * Covers {i32,i32,i32}, {i32,i32,i64}, {f64,i32,i32}, {f32,f32,i32}, {i32,i32,f64}. */
static bool is_sysv_2eb_3or4xi32_struct(Program *prog, const char *name, size_t len) {
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd=prog->structs.items[i];
        if (!(sd->name_len==len && memcmp(sd->name,name,len)==0)) continue;
        int nf=(int)sd->fields.count;
        if (nf<3 || nf>4) return false;
        int off=0, ne[2]={0,0}, f64c[2]={0,0}, f32c[2]={0,0};
        for (int j=0;j<nf;j++) {
            TypeRef *tr=&sd->fields.items[j].type;
            int ss=0;
            if (tr->is_ptr) ss=8;
            else if (tr->name && tr->name_len==3 && (memcmp(tr->name,"i64",3)==0||memcmp(tr->name,"u64",3)==0)) ss=8;
            else if (tr->name && tr->name_len==3 && memcmp(tr->name,"f64",3)==0) ss=8;
            else if (tr->name && tr->name_len==3 && memcmp(tr->name,"f32",3)==0) ss=4;
            else if (tr->name && tr->name_len==3 && (memcmp(tr->name,"i32",3)==0||memcmp(tr->name,"u32",3)==0)) ss=4;
            else return false;
            int pad=(ss-(off%ss))%ss; off+=pad;
            int eb=off/8, ineb=off%8;
            if (eb>=2 || ineb+ss>8 || (ss==8 && ineb!=0)) return false;
            if (tr->name && tr->name_len==3 && memcmp(tr->name,"f64",3)==0) f64c[eb]++;
            if (tr->name && tr->name_len==3 && memcmp(tr->name,"f32",3)==0) f32c[eb]++;
            ne[eb]++; off+=ss;
        }
        for (int eb=0;eb<2;eb++) {
            if (f64c[eb]>0 && !(f64c[eb]==1 && f32c[eb]==0 && ne[eb]==1)) return false;
            if (f32c[eb]>0 && !(f32c[eb]==2 && f64c[eb]==0 && ne[eb]==2)) return false;
        }
        if (ne[0]<1 || ne[1]<1 || ne[0]>2 || ne[1]>2) return false;
        return true;
    }
    return false;
}

/* MEMORY-class for SysV: >=3 scalar fields, each occupying its own eightbyte in C layout
 * (field offset multiple of 8). Supports 8B (i64/u64/f64/ptr) and 4B (i32/u32/f32) fields. */
static bool is_sysv_memory_sret_struct(Program *prog, const char *name, size_t len) {
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd=prog->structs.items[i];
        if (!(sd->name_len==len && memcmp(sd->name,name,len)==0)) continue;
        if (sd->fields.count < 3) return false;
        int off = 0;
        for (size_t j=0;j<sd->fields.count;j++) {
            TypeRef *tr = &sd->fields.items[j].type;
            int sz = 0;
            if (tr->is_ptr) sz = 8;
            else if (tr->name && tr->name_len==3 && (memcmp(tr->name,"i64",3)==0 || memcmp(tr->name,"u64",3)==0 || memcmp(tr->name,"f64",3)==0)) sz = 8;
            else if (tr->name && tr->name_len==3 && (memcmp(tr->name,"i32",3)==0 || memcmp(tr->name,"u32",3)==0 || memcmp(tr->name,"f32",3)==0)) sz = 4;
            else return false;
            int pad = (sz - (off % sz)) % sz;
            off += pad;
            if (off % 8 != 0) return false; /* two 4B fields sharing an eightbyte: not covered */
            off += sz;
        }
        return true; /* >2 eightbytes, each field own eightbyte, no SSEUP => MEMORY */
    }
    return false;
}

static bool has_unsupported_extern_aggregate_abi(Program *prog, const char *path) {
    for (size_t i=0;i<prog->funcs.count;i++) {
        FuncDecl *f = prog->funcs.items[i];
        if (!f->is_extern) continue;
        /* collect aggregate occurrences (return + params) */
        int agg_count = 0; int n3 = 0;
        bool ret_agg = is_aggregate_name(prog, f->ret_type.name, f->ret_type.name_len) && !f->ret_type.is_ptr;
        if (ret_agg) agg_count++;
        for (size_t j=0;j<f->params.count;j++) {
            TypeRef *tr=&f->params.items[j].type;
            if (!tr->is_ptr && tr->name && is_aggregate_name(prog, tr->name, tr->name_len)) agg_count++;
        }
        if (ret_agg && is_sysv_2eb_3or4xi32_struct(prog, f->ret_type.name, f->ret_type.name_len)) n3++;
        for (size_t j=0;j<f->params.count;j++) {
            TypeRef *tr=&f->params.items[j].type;
            if (!tr->is_ptr && tr->name && is_aggregate_name(prog, tr->name, tr->name_len) && is_sysv_2eb_3or4xi32_struct(prog, tr->name, tr->name_len)) n3++;
        }
        if (n3 > 0) {
            /* dedicated lowering supports exactly one 3xi32 aggregate and no other aggregates */
            if (agg_count == 1) continue;
            fprintf(stderr, "%s:1:1: error: native backend: extern aggregate-by-value mixed with 3/4xi32 regpair not supported (ABI mismatch risk); use --target c or a C shim\n", path);
            return true;
        }
        if (ret_agg) {
            if (is_sysv_one_or_two_scalar_8b_struct(prog, f->ret_type.name, f->ret_type.name_len)) {
                /* supported: 2x8B scalar regpair */
            } else if (is_sysv_memory_sret_struct(prog, f->ret_type.name, f->ret_type.name_len)) {
                /* supported: MEMORY-class sret return */
            } else if (is_small_int_packed_agg(prog, f->ret_type.name, f->ret_type.name_len)) {
                /* supported: small all-INTEGER aggregate (<= 8 bytes) in one register */
            } else {
                fprintf(stderr, "%s:1:1: error: native backend: extern aggregate-by-value return not supported (ABI mismatch risk); use --target c or a C shim\n", path);
                return true;
            }
        }
        for (size_t j=0;j<f->params.count;j++) {
            TypeRef *tr = &f->params.items[j].type;
            if (!tr->is_ptr && tr->name && is_aggregate_name(prog, tr->name, tr->name_len)) {
                if (is_sysv_one_or_two_scalar_8b_struct(prog, tr->name, tr->name_len)) {
                    /* supported: 2x8B scalar regpair */
                } else if (is_sysv_memory_sret_struct(prog, tr->name, tr->name_len)) {
                    /* supported: MEMORY-class by-value param (stack copy) */
                } else if (is_small_int_packed_agg(prog, tr->name, tr->name_len)) {
                    /* supported: small all-INTEGER aggregate (<= 8 bytes) in one register */
                } else {
                    fprintf(stderr, "%s:1:1: error: native backend: extern aggregate-by-value param not supported (ABI mismatch risk); use --target c or a C shim\n", path);
                    return true;
                }
            }
        }
    }
    return false;
}

static bool has_unsupported_nested_aggregate_fields(Program *prog, const char *path) {
    for (size_t i=0;i<prog->structs.count;i++) {
        StructDecl *sd = prog->structs.items[i];
        for (size_t j=0;j<sd->fields.count;j++) {
            StructField *fd = &sd->fields.items[j];
            if (fd->type.is_ptr || !fd->type.name) continue;
            if (is_aggregate_name(prog, fd->type.name, fd->type.name_len)) {
                fprintf(stderr, "%s:%zu:%zu: error: native backend: nested aggregate struct fields not supported yet; use --target c\n",
                        fd->loc.file?fd->loc.file:path, fd->loc.line, fd->loc.col);
                return true;
            }
        }
    }
    return false;
}

static int write_asm(CompileUnit *cu, const char *out_path) {
    FILE *f=fopen(out_path,"w"); if(!f){ diag_errorf(&cu->diag, "cannot open output file: %s", out_path); return 1; }
    bool ok=codegen_x64_emit(f,&cu->irgen.ir); fclose(f); return ok?0:1;
}
static int write_c(CompileUnit *cu, const char *out_path) {
    FILE *f=fopen(out_path,"w"); if(!f){ diag_errorf(&cu->diag, "cannot open output file: %s", out_path); return 1; }
    bool ok=codegen_c_emit(f,&cu->prog,&cu->sema); fclose(f); return ok?0:1;
}

static int cmd_emit_asm(const char *path, const char *out_path) { CompileUnit cu; cu_init(&cu,path); bool ok=cu_load(&cu,path); int rc=1; if(ok){ if (has_unsupported_nested_aggregate_fields(&cu.prog, path)) { cu_free(&cu); return 1; } if (has_unsupported_extern_aggregate_abi(&cu.prog, path)) { cu_free(&cu); return 1; } if (has_unsupported_native_call_arity(&cu.irgen.ir, path)) { cu_free(&cu); return 1; } if(out_path) rc=write_asm(&cu,out_path); else rc=codegen_x64_emit(stdout,&cu.irgen.ir)?0:1; } cu_free(&cu); return rc; }
static int cmd_emit_c(const char *path, const char *out_path) { CompileUnit cu; cu_init(&cu,path); bool ok=cu_load(&cu,path); int rc=1; if(ok){ if(out_path) rc=write_c(&cu,out_path); else rc=codegen_c_emit(stdout,&cu.prog,&cu.sema)?0:1; } cu_free(&cu); return rc; }

static int run_process(char *const argv[]) {
    pid_t pid=fork(); if(pid<0){ perror("fork"); return -1; }
    if(pid==0){ execvp(argv[0],argv); perror("execvp"); _exit(127); }
    int status=0; if(waitpid(pid,&status,0)<0){ perror("waitpid"); return -1; }
    if(WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}

static char *make_temp_path(const char *suffix) {
    const char *tmp=getenv("TMPDIR"); if(!tmp||!*tmp) tmp="/tmp";
    size_t n=strlen(tmp)+32+strlen(suffix); char *buf=(char*)malloc(n); if(!buf) return NULL;
    snprintf(buf,n,"%s/relicc-XXXXXX%s", tmp, suffix);
    int fd=mkstemps(buf,(int)strlen(suffix)); if(fd<0){ free(buf); return NULL; } close(fd); return buf;
}

static int cmd_build(const char *path, const char *out_path, const char *target) {
    if (!out_path) { fprintf(stderr, "relicc: error: build requires -o <output>\n"); return 1; }
    CompileUnit cu; cu_init(&cu,path);
    bool ok=cu_load(&cu,path); int rc=1;
    if (ok) {
        if (target && strcmp(target,"c")==0) {
            char *cpath = make_temp_path(".c");
            if(!cpath){ fprintf(stderr,"relicc: error: failed to create temp file\n"); cu_free(&cu); return 1; }
            rc = write_c(&cu, cpath);
            if (rc==0) { char *argv[]={"cc","-O2","-pipe","-o",(char*)out_path,cpath,NULL}; rc=run_process(argv); if(rc!=0) fprintf(stderr,"relicc: error: C compile/link failed (cc exit %d)\n", rc); }
            unlink(cpath); free(cpath);
        } else {
            if (has_unsupported_extern_aggregate_abi(&cu.prog, path)) { cu_free(&cu); return 1; }
            if (has_unsupported_native_call_arity(&cu.irgen.ir, path)) { cu_free(&cu); return 1; }
            char *asm_path = make_temp_path(".s");
            if(!asm_path){ fprintf(stderr,"relicc: error: failed to create temp file\n"); cu_free(&cu); return 1; }
            rc = write_asm(&cu, asm_path);
            if (rc==0) { char *argv[]={"cc","-no-pie","-o",(char*)out_path,(char*)asm_path,NULL}; rc=run_process(argv); if(rc!=0) fprintf(stderr,"relicc: error: linker/assembler failed (cc exit %d)\n", rc); }
            unlink(asm_path); free(asm_path);
        }
    }
    cu_free(&cu); return rc;
}

static int cmd_run(const char *path, const char *target) {
    char *bin = make_temp_path(".out"); if(!bin){ fprintf(stderr,"relicc: error: failed to create temp file\n"); return 1; }
    int rc = cmd_build(path, bin, target);
    if (rc==0) { char *argv[]={bin,NULL}; rc=run_process(argv); }
    unlink(bin); free(bin); return rc;
}

static void map_c_type(const char *c, char *out, size_t outsz);
static void map_c_type_resolved(const char *buf, const char *c, char *out, size_t outsz);

static bool bind_resolve_typedef_once(const char *buf, const char *name, char *out, size_t outsz) {
    char needle[300];
    snprintf(needle, sizeof(needle), "\"name\": \"%s\"", name);
    const char *cur = buf;
    while ((cur = strstr(cur, "\"kind\": \"TypedefDecl\"")) != NULL) {
        const char *next = strstr(cur + 22, "\"kind\": \"");
        const char *end = next ? next : buf + strlen(buf);
        const char *nm = strstr(cur, needle);
        if (nm && nm < end) {
            const char *qt = strstr(cur, "\"qualType\": \"");
            if (qt && qt < end) {
                qt += 13;
                const char *e = strchr(qt, '"');
                if (e && e < end) {
                    size_t l = (size_t)(e-qt);
                    if (l >= outsz) l = outsz-1;
                    memcpy(out, qt, l); out[l]=0;
                    return out[0] != 0;
                }
            }
        }
        cur = cur + 22;
    }
    return false;
}

typedef struct { char name[64]; char type[128]; } BindField;

static int bind_extract_struct_fields(const char *buf, const char *struct_name, BindField *out, int max_out) {
    /* find RecordDecl with this name */
    char needle[300];
    snprintf(needle, sizeof(needle), "\"kind\": \"RecordDecl\"");
    const char *cur = buf;
    const char *rec = NULL; const char *rec_end = NULL;
    while ((cur = strstr(cur, needle)) != NULL) {
        const char *next = strstr(cur + 20, "\"kind\": \"RecordDecl\"");
        const char *end = next ? next : buf + strlen(buf);
        /* make sure this is the definition (has FieldDecl) and name matches */
        char nneedle[300]; snprintf(nneedle, sizeof(nneedle), "\"name\": \"%s\"", struct_name);
        const char *nm = strstr(cur, nneedle);
        if (nm && nm < end) {
            /* also ensure there is a FieldDecl inside */
            const char *fd = strstr(cur, "\"kind\": \"FieldDecl\"");
            if (fd && fd < end) { rec = cur; rec_end = end; break; }
        }
        cur = cur + 20;
    }
    if (!rec) return 0;
    int n = 0;
    const char *p = rec;
    while (n < max_out) {
        const char *fd = strstr(p, "\"kind\": \"FieldDecl\"");
        if (!fd || fd >= rec_end) break;
        /* bounds: next FieldDecl or rec_end */
        const char *nextfd = strstr(fd + 20, "\"kind\": \"FieldDecl\"");
        const char *fend = (nextfd && nextfd < rec_end) ? nextfd : rec_end;
        memset(&out[n], 0, sizeof(out[n]));
        const char *nm = strstr(fd, "\"name\": \"");
        if (nm && nm < fend) { nm += 9; const char *e=strchr(nm,'"'); if(e&&e<fend){ size_t l=(size_t)(e-nm); if(l>=sizeof(out[n].name)) l=sizeof(out[n].name)-1; memcpy(out[n].name,nm,l); out[n].name[l]=0; } }
        const char *qt = strstr(fd, "\"desugaredQualType\": \"");
        if (qt && qt < fend) { qt += 22; } else { qt = strstr(fd, "\"qualType\": \""); if (qt && qt < fend) qt += 13; else qt=NULL; }
        if (qt) { const char *e=strchr(qt,'"'); if(e&&e<fend){ size_t l=(size_t)(e-qt); if(l>=sizeof(out[n].type)) l=sizeof(out[n].type)-1; memcpy(out[n].type,qt,l); out[n].type[l]=0; } }
        if (out[n].name[0] && out[n].type[0]) n++;
        p = fend;
    }
    return n;
}

static bool bind_flatten_out_fields(const char *buf, const char *struct_name,
    char *argsbuf3, size_t argsbuf3_sz,
    char *shim_decl3, size_t shim_decl3_sz,
    char *shim_post, size_t shim_post_sz,
    const char *c_access_prefix, /* e.g. "__r" or "__r.in" */
    int depth) {
    if (depth > 2) return false;
    BindField fields[16]; int fn = bind_extract_struct_fields(buf, struct_name, fields, 16);
    if (fn <= 0) return false;
    for (int fi=0; fi<fn; fi++) {
        const char *ft = fields[fi].type;
        bool ptr = (strchr(ft,'*') != NULL);
        if (!ptr && strncmp(ft, "struct ", 7) == 0 && !strchr(ft,'[')) {
            const char *ns = ft + 7; while (*ns==' ') ns++;
            char ns_buf[128]={0}; strncpy(ns_buf, ns, sizeof(ns_buf)-1);
            size_t sl=strlen(ns_buf); while(sl>0 && ns_buf[sl-1]==' ') ns_buf[--sl]=0;
            char nested_prefix[256];
            snprintf(nested_prefix, sizeof(nested_prefix), "%s.%s", c_access_prefix, fields[fi].name);
            if (!bind_flatten_out_fields(buf, ns_buf, argsbuf3,argsbuf3_sz, shim_decl3,shim_decl3_sz, shim_post,shim_post_sz, nested_prefix, depth+1))
                return false;
            continue;
        }
        /* array type? e.g. "int [4]" */
        const char *lb = strchr(ft, '[');
        const char *rb = lb ? strchr(lb, ']') : NULL;
        if (lb && rb && rb > lb+1) {
            char elem_t[128]={0};
            size_t el = (size_t)(lb - ft);
            if (el >= sizeof(elem_t)) el = sizeof(elem_t)-1;
            memcpy(elem_t, ft, el); elem_t[el]=0;
            while (el>0 && elem_t[el-1]==' ') elem_t[--el]=0;
            int cnt = atoi(lb+1);
            if (cnt <= 0 || cnt > 16) return false;
            char m[64]; map_c_type_resolved(buf, elem_t, m, sizeof(m));
            if (strcmp(m,"/*unknown*/")!=0) {
                char rptr[64];
                if (strcmp(m,"i64")==0) snprintf(rptr,sizeof(rptr),"*mut i64");
                else if (strcmp(m,"u64")==0) snprintf(rptr,sizeof(rptr),"*mut u64");
                else if (strcmp(m,"i32")==0) snprintf(rptr,sizeof(rptr),"*mut i32");
                else if (strcmp(m,"u32")==0) snprintf(rptr,sizeof(rptr),"*mut u32");
                else if (strcmp(m,"i16")==0) snprintf(rptr,sizeof(rptr),"*mut i16");
                else if (strcmp(m,"u16")==0) snprintf(rptr,sizeof(rptr),"*mut u16");
                else if (strcmp(m,"i8")==0) snprintf(rptr,sizeof(rptr),"*mut i8");
                else if (strcmp(m,"u8")==0) snprintf(rptr,sizeof(rptr),"*mut u8");
                else if (strcmp(m,"f64")==0) snprintf(rptr,sizeof(rptr),"*mut f64");
                else if (strcmp(m,"f32")==0) snprintf(rptr,sizeof(rptr),"*mut f32");
                else if (strcmp(m,"bool")==0) snprintf(rptr,sizeof(rptr),"*mut bool");
                else if (strcmp(m,"*char")==0) snprintf(rptr,sizeof(rptr),"*mut *char");
                else snprintf(rptr,sizeof(rptr),"*mut i64");
                const char *suffix = c_access_prefix;
                if (strncmp(suffix, "__r.", 4)==0) suffix = suffix+4;
                else if (strcmp(suffix, "__r")==0) suffix = "";
                for (int ai=0; ai<cnt; ai++) {
                    char flatname[256];
                    if (suffix[0]) snprintf(flatname,sizeof(flatname),"__out_%s_%s_%d", suffix, fields[fi].name, ai);
                    else snprintf(flatname,sizeof(flatname),"__out_%s_%d", fields[fi].name, ai);
                    for (char *pp=flatname; *pp; pp++) if (*pp=='.' || *pp=='[' || *pp==']') *pp='_';
                    char piece[160]; snprintf(piece,sizeof(piece), "%s%s %s", argsbuf3[0]?", ":"", rptr, flatname);
                    strncat(argsbuf3, piece, argsbuf3_sz-strlen(argsbuf3)-1);
                    char pdecl[320]; snprintf(pdecl,sizeof(pdecl), "%s%s* %s", shim_decl3[0]?", ":"", elem_t, flatname);
                    strncat(shim_decl3, pdecl, shim_decl3_sz-strlen(shim_decl3)-1);
                    char setline[360]; snprintf(setline,sizeof(setline), "    *%s = %s.%s[%d];\n", flatname, c_access_prefix, fields[fi].name, ai);
                    strncat(shim_post, setline, shim_post_sz-strlen(shim_post)-1);
                }
                continue;
            }
            /* array of structs: flatten each element */
            if (strncmp(elem_t, "struct ", 7) == 0) {
                const char *es = elem_t + 7; while (*es==' ') es++;
                char es_buf[128]={0}; strncpy(es_buf, es, sizeof(es_buf)-1);
                size_t esl=strlen(es_buf); while(esl>0 && es_buf[esl-1]==' ') es_buf[--esl]=0;
                for (int ai=0; ai<cnt; ai++) {
                    char nested_prefix[300];
                    snprintf(nested_prefix, sizeof(nested_prefix), "%s.%s[%d]", c_access_prefix, fields[fi].name, ai);
                    if (!bind_flatten_out_fields(buf, es_buf, argsbuf3,argsbuf3_sz, shim_decl3,shim_decl3_sz, shim_post,shim_post_sz, nested_prefix, depth+1))
                        return false;
                }
                continue;
            }
            return false;
        }
        char m[64]; map_c_type_resolved(buf, ft, m, sizeof(m));
        if (strcmp(m,"/*unknown*/")==0) {
            /* fnptr field: out as *mut *mut u8 */
            if (strstr(ft,"(*") && strchr(ft,')')) {
                const char *suffix = c_access_prefix;
                if (strncmp(suffix, "__r.", 4)==0) suffix = suffix+4;
                else if (strcmp(suffix, "__r")==0) suffix = "";
                char flatname[256];
                if (suffix[0]) snprintf(flatname,sizeof(flatname),"__out_%s_%s", suffix, fields[fi].name);
                else snprintf(flatname,sizeof(flatname),"__out_%s", fields[fi].name);
                for (char *pp=flatname; *pp; pp++) if (*pp=='.' || *pp=='[' || *pp==']') *pp='_';
                char piece[160]; snprintf(piece,sizeof(piece), "%s*mut *mut u8 %s", argsbuf3[0]?", ":"", flatname);
                strncat(argsbuf3, piece, argsbuf3_sz-strlen(argsbuf3)-1);
                char pdecl[320]; snprintf(pdecl,sizeof(pdecl), "%svoid** %s", shim_decl3[0]?", ":"", flatname);
                strncat(shim_decl3, pdecl, shim_decl3_sz-strlen(shim_decl3)-1);
                char setline[360]; snprintf(setline,sizeof(setline), "    *%s = (void*)%s.%s;\n", flatname, c_access_prefix, fields[fi].name);
                strncat(shim_post, setline, shim_post_sz-strlen(shim_post)-1);
                continue;
            }
            return false;
        }
        char rptr[64];
        if (strcmp(m,"i64")==0) snprintf(rptr,sizeof(rptr),"*mut i64");
        else if (strcmp(m,"u64")==0) snprintf(rptr,sizeof(rptr),"*mut u64");
        else if (strcmp(m,"i32")==0) snprintf(rptr,sizeof(rptr),"*mut i32");
        else if (strcmp(m,"u32")==0) snprintf(rptr,sizeof(rptr),"*mut u32");
        else if (strcmp(m,"i16")==0) snprintf(rptr,sizeof(rptr),"*mut i16");
        else if (strcmp(m,"u16")==0) snprintf(rptr,sizeof(rptr),"*mut u16");
        else if (strcmp(m,"i8")==0) snprintf(rptr,sizeof(rptr),"*mut i8");
        else if (strcmp(m,"u8")==0) snprintf(rptr,sizeof(rptr),"*mut u8");
        else if (strcmp(m,"f64")==0) snprintf(rptr,sizeof(rptr),"*mut f64");
        else if (strcmp(m,"f32")==0) snprintf(rptr,sizeof(rptr),"*mut f32");
        else if (strcmp(m,"bool")==0) snprintf(rptr,sizeof(rptr),"*mut bool");
        else if (strcmp(m,"*char")==0) snprintf(rptr,sizeof(rptr),"*mut *char");
        else snprintf(rptr,sizeof(rptr),"*mut i64");
        /* build a flat out name from access prefix suffix */
        char flatname[256];
        /* c_access_prefix like "__r" or "__r.in" -> want "in_x" */
        const char *suffix = c_access_prefix;
        if (strncmp(suffix, "__r.", 4)==0) suffix = suffix+4;
        else if (strcmp(suffix, "__r")==0) suffix = "";
        if (suffix[0]) snprintf(flatname,sizeof(flatname),"__out_%s_%s", suffix, fields[fi].name);
        else snprintf(flatname,sizeof(flatname),"__out_%s", fields[fi].name);
        /* sanitize dots */
        for (char *pp=flatname; *pp; pp++) if (*pp=='.' || *pp=='[' || *pp==']') *pp='_';
        char piece[160]; snprintf(piece,sizeof(piece), "%s%s %s", argsbuf3[0]?", ":"", rptr, flatname);
        strncat(argsbuf3, piece, argsbuf3_sz-strlen(argsbuf3)-1);
        char pdecl[320]; snprintf(pdecl,sizeof(pdecl), "%s%s* %s", shim_decl3[0]?", ":"", ft, flatname);
        strncat(shim_decl3, pdecl, shim_decl3_sz-strlen(shim_decl3)-1);
        char setline[320]; snprintf(setline,sizeof(setline), "    *%s = %s.%s;\n", flatname, c_access_prefix, fields[fi].name);
        strncat(shim_post, setline, shim_post_sz-strlen(shim_post)-1);
    }
    return true;
}

static bool bind_flatten_struct_fields(const char *buf, const char *struct_name,
    char *argsbuf2, size_t argsbuf2_sz,
    char *shim_decl2, size_t shim_decl2_sz,
    char *shim_prelude, size_t shim_prelude_sz,
    const char *c_access_prefix, /* e.g. "__sv0" or "__sv0.in" */
    int *flat_idx, int depth) {
    if (depth > 2) return false;
    BindField fields[16]; int fn = bind_extract_struct_fields(buf, struct_name, fields, 16);
    if (fn <= 0) return false;
    for (int fi=0; fi<fn; fi++) {
        const char *ft = fields[fi].type;
        bool ptr = (strchr(ft,'*') != NULL);
        if (!ptr && strncmp(ft, "struct ", 7) == 0 && !strchr(ft,'[')) {
            /* nested struct: recurse */
            const char *ns = ft + 7; while (*ns==' ') ns++;
            char ns_buf[128]={0}; strncpy(ns_buf, ns, sizeof(ns_buf)-1);
            size_t sl=strlen(ns_buf); while(sl>0 && ns_buf[sl-1]==' ') ns_buf[--sl]=0;
            char nested_prefix[256];
            snprintf(nested_prefix, sizeof(nested_prefix), "%s.%s", c_access_prefix, fields[fi].name);
            if (!bind_flatten_struct_fields(buf, ns_buf, argsbuf2,argsbuf2_sz, shim_decl2,shim_decl2_sz, shim_prelude,shim_prelude_sz, nested_prefix, flat_idx, depth+1))
                return false;
            continue;
        }
        /* array type? e.g. "int [4]" or "int[4]" */
        const char *lb = strchr(ft, '[');
        const char *rb = lb ? strchr(lb, ']') : NULL;
        if (lb && rb && rb > lb+1) {
            char elem_t[128]={0};
            size_t el = (size_t)(lb - ft);
            if (el >= sizeof(elem_t)) el = sizeof(elem_t)-1;
            memcpy(elem_t, ft, el); elem_t[el]=0;
            /* trim */
            while (el>0 && elem_t[el-1]==' ') elem_t[--el]=0;
            int cnt = atoi(lb+1);
            if (cnt <= 0 || cnt > 16) return false;
            char mape[64]; map_c_type_resolved(buf, elem_t, mape, sizeof(mape));
            if (strcmp(mape,"/*unknown*/")!=0) {
                for (int ai=0; ai<cnt; ai++) {
                    char piece[128]; snprintf(piece,sizeof(piece), "%s%s a%d", argsbuf2[0]?", ":"", mape, *flat_idx);
                    strncat(argsbuf2, piece, argsbuf2_sz-strlen(argsbuf2)-1);
                    char pdecl[300]; snprintf(pdecl,sizeof(pdecl), "%s%s a%d", shim_decl2[0]?", ":"", elem_t, *flat_idx);
                    strncat(shim_decl2, pdecl, shim_decl2_sz-strlen(shim_decl2)-1);
                    char setline[320]; snprintf(setline,sizeof(setline), "%s.%s[%d] = a%d; ", c_access_prefix, fields[fi].name, ai, *flat_idx);
                    strncat(shim_prelude, setline, shim_prelude_sz-strlen(shim_prelude)-1);
                    (*flat_idx)++;
                }
                continue;
            }
            /* array of structs: flatten each element */
            if (strncmp(elem_t, "struct ", 7) == 0) {
                const char *es = elem_t + 7; while (*es==' ') es++;
                char es_buf[128]={0}; strncpy(es_buf, es, sizeof(es_buf)-1);
                size_t esl=strlen(es_buf); while(esl>0 && es_buf[esl-1]==' ') es_buf[--esl]=0;
                for (int ai=0; ai<cnt; ai++) {
                    char nested_prefix[300];
                    snprintf(nested_prefix, sizeof(nested_prefix), "%s.%s[%d]", c_access_prefix, fields[fi].name, ai);
                    if (!bind_flatten_struct_fields(buf, es_buf, argsbuf2,argsbuf2_sz, shim_decl2,shim_decl2_sz, shim_prelude,shim_prelude_sz, nested_prefix, flat_idx, depth+1))
                        return false;
                }
                continue;
            }
            return false;
        }
        char mappedf[64]; map_c_type_resolved(buf, ft, mappedf, sizeof(mappedf));
        if (strcmp(mappedf,"/*unknown*/")==0) {
            /* fnptr field: pass as *mut u8 and cast in shim */
            if (strstr(ft,"(*") && strchr(ft,')')) {
                char piece[128]; snprintf(piece,sizeof(piece), "%s*mut u8 a%d", argsbuf2[0]?", ":"", *flat_idx);
                strncat(argsbuf2, piece, argsbuf2_sz-strlen(argsbuf2)-1);
                char pdecl[300]; snprintf(pdecl,sizeof(pdecl), "%svoid* a%d", shim_decl2[0]?", ":"", *flat_idx);
                strncat(shim_decl2, pdecl, shim_decl2_sz-strlen(shim_decl2)-1);
                /* build cast type: replace (*name) not needed since ft is field type like 'int (*)(int)' */
                char setline[420]; snprintf(setline,sizeof(setline), "%s.%s = (%s)a%d; ", c_access_prefix, fields[fi].name, ft, *flat_idx);
                strncat(shim_prelude, setline, shim_prelude_sz-strlen(shim_prelude)-1);
                (*flat_idx)++;
                continue;
            }
            return false;
        }
        char piece[128]; snprintf(piece,sizeof(piece), "%s%s a%d", argsbuf2[0]?", ":"", mappedf, *flat_idx);
        strncat(argsbuf2, piece, argsbuf2_sz-strlen(argsbuf2)-1);
        char pdecl[300]; snprintf(pdecl,sizeof(pdecl), "%s%s a%d", shim_decl2[0]?", ":"", ft, *flat_idx);
        strncat(shim_decl2, pdecl, shim_decl2_sz-strlen(shim_decl2)-1);
        char setline[320]; snprintf(setline,sizeof(setline), "%s.%s = a%d; ", c_access_prefix, fields[fi].name, *flat_idx);
        strncat(shim_prelude, setline, shim_prelude_sz-strlen(shim_prelude)-1);
        (*flat_idx)++;
    }
    return true;
}

static bool bind_resolve_typedef(const char *buf, const char *name, char *out, size_t outsz) {
    /* resolve typedef chain (depth-limited) */
    char cur_name[256]; strncpy(cur_name, name, sizeof(cur_name)-1); cur_name[sizeof(cur_name)-1]=0;
    for (int depth=0; depth<4; depth++) {
        char tmp[256] = {0};
        if (!bind_resolve_typedef_once(buf, cur_name, tmp, sizeof(tmp))) return depth > 0;
        strncpy(out, tmp, outsz-1); out[outsz-1]=0;
        /* if resolved to same name or to a known primitive/pointer, stop */
        if (strcmp(tmp, cur_name) == 0) return true;
        /* if it maps cleanly now, stop */
        char mapped[64]={0}; map_c_type(tmp, mapped, sizeof(mapped));
        if (strcmp(mapped, "/*unknown*/") != 0) return true;
        /* otherwise continue resolving if tmp is a simple identifier */
        bool simple = tmp[0] != 0;
        for (const char *p=tmp; *p; p++) { if (!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='_')) { simple=false; break; } }
        if (!simple) return true;
        strncpy(cur_name, tmp, sizeof(cur_name)-1); cur_name[sizeof(cur_name)-1]=0;
    }
    return out[0] != 0;
}

static void map_c_type_resolved(const char *buf, const char *c, char *out, size_t outsz) {
    map_c_type(c, out, outsz);
    if (strcmp(out, "/*unknown*/") == 0) {
        /* try typedef resolution (one level, then map) */
        char underlying[256] = {0};
        if (bind_resolve_typedef(buf, c, underlying, sizeof(underlying))) {
            map_c_type(underlying, out, outsz);
        }
    }
}

static void map_c_type(const char *c, char *out, size_t outsz) {
    /* very small best-effort mapper */
    while (*c == ' ') c++;
    if (strncmp(c, "const ", 6) == 0) c += 6;
    /* function pointer types are not plain pointers */
    if (strstr(c, "(*")) { snprintf(out,outsz,"/*unknown*/"); return; }
    /* pointers */
    const char *star = strrchr(c, '*');
    if (star) {
        char base[256]; size_t bl = (size_t)(star - c);
        if (bl >= sizeof(base)) bl = sizeof(base)-1;
        memcpy(base, c, bl); base[bl] = 0;
        /* trim trailing spaces/qualifiers */
        for (;;) {
            size_t l = strlen(base);
            while (l>0 && (base[l-1]==' '||base[l-1]=='\t')) { base[l-1]=0; l--; }
            if (l>=6 && strcmp(base+l-6, " const")==0) { base[l-6]=0; continue; }
            if (l>=5 && strcmp(base+l-5, "const")==0 && (l==5 || base[l-6]==' ')) { base[l-5]=0; continue; }
            if (l>=9 && strcmp(base+l-9, " volatile")==0) { base[l-9]=0; continue; }
            if (l>=9 && strcmp(base+l-9, " restrict")==0) { base[l-9]=0; continue; }
            break;
        }
        /* trim leading spaces/qualifiers */
        char *bp = base;
        for (;;) {
            while (*bp==' '||*bp=='\t') bp++;
            if (strncmp(bp, "const ", 6)==0) { bp+=6; continue; }
            if (strncmp(bp, "volatile ", 9)==0) { bp+=9; continue; }
            if (strncmp(bp, "restrict ", 9)==0) { bp+=9; continue; }
            break;
        }
        /* char* / const char* */
        if (strcmp(bp, "char") == 0 || strcmp(bp, "signed char") == 0 || strcmp(bp, "unsigned char") == 0) { snprintf(out, outsz, "*char"); return; }
        if (strcmp(bp, "void") == 0) { snprintf(out, outsz, "*mut u8"); return; }
        /* map pointee */
        char mapped[64] = {0};
        /* direct map for known primitives */
        if (strcmp(bp,"int")==0||strcmp(bp,"signed int")==0) snprintf(mapped,sizeof(mapped),"i32");
        else if (strcmp(bp,"unsigned int")==0||strcmp(bp,"unsigned")==0) snprintf(mapped,sizeof(mapped),"u32");
        else if (strcmp(bp,"long")==0||strcmp(bp,"long int")==0||strcmp(bp,"long long")==0||strcmp(bp,"long long int")==0) snprintf(mapped,sizeof(mapped),"i64");
        else if (strcmp(bp,"unsigned long")==0||strcmp(bp,"unsigned long long")==0||strcmp(bp,"unsigned long long int")==0) snprintf(mapped,sizeof(mapped),"u64");
        else if (strcmp(bp,"short")==0||strcmp(bp,"short int")==0||strcmp(bp,"signed short")==0||strcmp(bp,"signed short int")==0) snprintf(mapped,sizeof(mapped),"i16");
        else if (strcmp(bp,"unsigned short")==0||strcmp(bp,"unsigned short int")==0) snprintf(mapped,sizeof(mapped),"u16");
        else if (strcmp(bp,"float")==0) snprintf(mapped,sizeof(mapped),"f32");
        else if (strcmp(bp,"double")==0) snprintf(mapped,sizeof(mapped),"f64");
        else if (strcmp(bp,"_Bool")==0||strcmp(bp,"bool")==0) snprintf(mapped,sizeof(mapped),"bool");
        else if (strcmp(bp,"size_t")==0) snprintf(mapped,sizeof(mapped),"usize");
        else if (strcmp(bp,"ssize_t")==0||strcmp(bp,"ptrdiff_t")==0||strcmp(bp,"intptr_t")==0) snprintf(mapped,sizeof(mapped),"isize");
        else if (strcmp(bp,"uintptr_t")==0) snprintf(mapped,sizeof(mapped),"usize");
        else if (strcmp(bp,"int8_t")==0) snprintf(mapped,sizeof(mapped),"i8");
        else if (strcmp(bp,"uint8_t")==0) snprintf(mapped,sizeof(mapped),"u8");
        else if (strcmp(bp,"int16_t")==0) snprintf(mapped,sizeof(mapped),"i16");
        else if (strcmp(bp,"uint16_t")==0) snprintf(mapped,sizeof(mapped),"u16");
        else if (strcmp(bp,"int32_t")==0) snprintf(mapped,sizeof(mapped),"i32");
        else if (strcmp(bp,"uint32_t")==0) snprintf(mapped,sizeof(mapped),"u32");
        else if (strcmp(bp,"int64_t")==0) snprintf(mapped,sizeof(mapped),"i64");
        else if (strcmp(bp,"uint64_t")==0) snprintf(mapped,sizeof(mapped),"u64");
        if (mapped[0]) { snprintf(out, outsz, "*mut %s", mapped); return; }
        /* unknown pointee: keep opaque pointer (ABI-safe) */
        snprintf(out, outsz, "*mut u8"); return;
    }
    if (strcmp(c, "void") == 0) { snprintf(out,outsz,"void"); return; }
    if (strcmp(c, "int") == 0 || strcmp(c, "signed int") == 0) { snprintf(out,outsz,"i32"); return; }
    if (strcmp(c, "unsigned int") == 0 || strcmp(c, "unsigned") == 0) { snprintf(out,outsz,"u32"); return; }
    if (strcmp(c, "long") == 0 || strcmp(c, "long int") == 0 || strcmp(c, "long long") == 0 || strcmp(c, "long long int") == 0) { snprintf(out,outsz,"i64"); return; }
    if (strcmp(c, "unsigned long") == 0 || strcmp(c, "unsigned long long") == 0) { snprintf(out,outsz,"u64"); return; }
    if (strcmp(c, "short") == 0) { snprintf(out,outsz,"i16"); return; }
    if (strcmp(c, "unsigned short") == 0) { snprintf(out,outsz,"u16"); return; }
    if (strcmp(c, "char") == 0 || strcmp(c, "signed char") == 0) { snprintf(out,outsz,"i8"); return; }
    if (strcmp(c, "unsigned char") == 0) { snprintf(out,outsz,"u8"); return; }
    if (strcmp(c, "float") == 0) { snprintf(out,outsz,"f32"); return; }
    if (strcmp(c, "double") == 0) { snprintf(out,outsz,"f64"); return; }
    if (strcmp(c, "_Bool") == 0 || strcmp(c, "bool") == 0) { snprintf(out,outsz,"bool"); return; }
    if (strcmp(c, "float") == 0) { snprintf(out,outsz,"f32"); return; }
    if (strcmp(c, "double") == 0) { snprintf(out,outsz,"f64"); return; }
    if (strcmp(c, "size_t") == 0 || strcmp(c, "__size_t") == 0 || strcmp(c, "uintptr_t") == 0) { snprintf(out,outsz,"usize"); return; }
    if (strncmp(c, "enum ", 5) == 0) { snprintf(out,outsz,"i32"); return; }
    if (strcmp(c, "ssize_t") == 0 || strcmp(c, "__ssize_t") == 0 || strcmp(c, "ptrdiff_t") == 0 || strcmp(c, "intptr_t") == 0) { snprintf(out,outsz,"isize"); return; }
    if (strcmp(c, "int8_t") == 0 || strcmp(c, "__int8_t") == 0) { snprintf(out,outsz,"i8"); return; }
    if (strcmp(c, "uint8_t") == 0 || strcmp(c, "__uint8_t") == 0) { snprintf(out,outsz,"u8"); return; }
    if (strcmp(c, "int16_t") == 0 || strcmp(c, "__int16_t") == 0) { snprintf(out,outsz,"i16"); return; }
    if (strcmp(c, "uint16_t") == 0 || strcmp(c, "__uint16_t") == 0) { snprintf(out,outsz,"u16"); return; }
    if (strcmp(c, "int32_t") == 0 || strcmp(c, "__int32_t") == 0) { snprintf(out,outsz,"i32"); return; }
    if (strcmp(c, "uint32_t") == 0 || strcmp(c, "__uint32_t") == 0) { snprintf(out,outsz,"u32"); return; }
    if (strcmp(c, "int64_t") == 0 || strcmp(c, "__int64_t") == 0) { snprintf(out,outsz,"i64"); return; }
    if (strcmp(c, "uint64_t") == 0 || strcmp(c, "__uint64_t") == 0) { snprintf(out,outsz,"u64"); return; }
    /* fallback: unknown C type */
    snprintf(out,outsz,"/*unknown*/");
}

typedef struct { char type[256]; char name[128]; } BindParam;

static int bind_extract_params(const char *block, const char *end, BindParam *out, int max_out) {
    int n = 0;
    const char *cur = block;
    while (cur < end && n < max_out) {
        const char *pd = strstr(cur, "\"kind\": \"ParmVarDecl\"");
        if (!pd || pd >= end) break;
        const char *next_pd = strstr(pd + 20, "\"kind\": \"ParmVarDecl\"");
        const char *pd_end = next_pd && next_pd < end ? next_pd : end;
        /* name */
        const char *nm = strstr(pd, "\"name\": \"");
        if (nm && nm < pd_end) {
            nm += 9;
            const char *nm_end = strchr(nm, '"');
            if (nm_end) {
                size_t l = (size_t)(nm_end - nm);
                if (l >= sizeof(out[n].name)) l = sizeof(out[n].name)-1;
                memcpy(out[n].name, nm, l); out[n].name[l]=0;
            }
        }
        /* prefer desugaredQualType (resolves typedefs like cb_t) */
        const char *qt = strstr(pd, "\"desugaredQualType\": \"");
        if (qt && qt < pd_end) {
            qt += 22;
        } else {
            qt = strstr(pd, "\"qualType\": \"");
            if (qt && qt < pd_end) qt += 13; else qt = NULL;
        }
        if (qt) {
            const char *qt_end = strchr(qt, '"');
            if (qt_end) {
                size_t l = (size_t)(qt_end - qt);
                if (l >= sizeof(out[n].type)) l = sizeof(out[n].type)-1;
                memcpy(out[n].type, qt, l); out[n].type[l]=0;
            }
        }
        if (out[n].type[0]) { if (!out[n].name[0]) snprintf(out[n].name, sizeof(out[n].name), "a%d", n); n++; }
        cur = pd_end;
    }
    return n;
}

/* Find "..." at top level only (not inside a function-pointer parameter type). */
static char *bind_find_top_dots(char *p) {
    int depth = 0;
    for (; *p; p++) {
        if (*p=='(' || *p=='[' || *p=='{') depth++;
        else if (*p==')' || *p==']' || *p=='}') { if (depth>0) depth--; }
        else if (depth==0 && *p=='.' && p[1]=='.' && p[2]=='.') return p;
    }
    return NULL;
}

/* Split a C parameter list at top-level commas only, ignoring commas nested inside
 * parentheses/brackets (e.g. function-pointer parameter lists like void (*)(int, int)). */
static char *bind_next_top_comma(char *p) {
    int depth = 0;
    for (; *p; p++) {
        if (*p=='(' || *p=='[' || *p=='{') depth++;
        else if (*p==')' || *p==']' || *p=='}') { if (depth>0) depth--; }
        else if (*p==',' && depth==0) { *p=0; return p+1; }
    }
    return NULL;
}

static int cmd_bind(const char *header, const char *out_path) {
    char cmd[4096];
    snprintf(cmd, sizeof(cmd), "clang -Xclang -ast-dump=json -fsyntax-only \"%s\" 2>/dev/null", header);
    FILE *p = popen(cmd, "r");
    if (!p) { fprintf(stderr, "relicc: error: failed to run clang for bind\n"); return 1; }
    /* read all */
    char *buf=NULL; size_t cap=0, len=0; int ch;
    while ((ch=fgetc(p))!=EOF) { if (len+2>cap){ cap=cap?cap*2:4096; buf=(char*)realloc(buf,cap); if(!buf){pclose(p); return 1;} } buf[len++]=(char)ch; }
    if (buf) buf[len]=0;
    int prc = pclose(p);
    FILE *out = stdout;
    FILE *shim = NULL;
    char shim_path[4096]; shim_path[0]=0;
    if (out_path) { out = fopen(out_path, "w"); if(!out){ fprintf(stderr,"relicc: error: cannot open %s\n", out_path); free(buf); return 1; } }
    if (out_path) {
        snprintf(shim_path, sizeof(shim_path), "%s.shim.c", out_path);
        shim = fopen(shim_path, "w");
        if (shim) {
            const char *hbase = strrchr(header, '/');
            hbase = hbase ? hbase + 1 : header;
            fprintf(shim, "/* Auto shim for function-pointer callback lowering */\n");
            fprintf(shim, "#include \"%s\"\n#include <stdint.h>\n#include <stddef.h>\n#include <string.h>\n\n", hbase);
        }
    }
    bool shim_used = false;
    fprintf(out, "// Auto-bound from %s\n", header);
    fprintf(out, "// NOTE: best-effort bindings. Review before production use.\n\n");

    /* track emitted names to avoid duplicates */
    char emitted[1024][256];
    size_t emitted_count = 0;

    /* optional varargs fixed-arity wrapper spec: <header>.varargs
       format per line: c_name|relic_name|relic_ret|relic_args|c_params|c_call_args
       example: printf_like|printf_like_i32|i32|*char a0, i32 a1|const char* a0, int a1|a0, a1
    */
    {
        char spec_path[4096]; snprintf(spec_path, sizeof(spec_path), "%s.varargs", header);
        FILE *sf = fopen(spec_path, "r");
        if (sf && shim) {
            char line[2048];
            while (fgets(line, sizeof(line), sf)) {
                char *nl = strchr(line, '\n'); if (nl) *nl = 0;
                if (line[0]==0 || line[0]=='#') continue;
                char *parts[6] = {0};
                int pc=0; char *pcur=line;
                parts[pc++] = pcur;
                for (char *q=line; *q && pc<6; q++) { if (*q=='|') { *q=0; parts[pc++]=q+1; } }
                if (pc < 6) continue;
                const char *cname=parts[0], *rname=parts[1], *rret=parts[2], *rargs=parts[3], *cparams=parts[4], *ccall=parts[5];
                fprintf(out, "extern \"C\" %s %s(%s);\n", rret, rname, rargs);
                /* determine C return type from relic ret */
                const char *cret = "int";
                if (strcmp(rret, "void")==0) cret="void";
                else if (strcmp(rret, "i64")==0) cret="long long";
                else if (strcmp(rret, "u64")==0 || strcmp(rret,"usize")==0) cret="unsigned long long";
                else if (strcmp(rret, "i32")==0) cret="int";
                else if (strcmp(rret, "u32")==0) cret="unsigned int";
                else if (strcmp(rret, "i16")==0) cret="short";
                else if (strcmp(rret, "u16")==0) cret="unsigned short";
                else if (strcmp(rret, "i8")==0) cret="signed char";
                else if (strcmp(rret, "u8")==0) cret="unsigned char";
                else if (strcmp(rret, "bool")==0) cret="int";
                else if (strcmp(rret, "*mut u8")==0 || strcmp(rret,"*char")==0) cret="void*";
                else if (strcmp(rret, "f64")==0) cret="double";
                else if (strcmp(rret, "f32")==0) cret="float";
                if (strcmp(cret, "void")==0)
                    fprintf(shim, "void %s(%s) { %s(%s); }\n\n", rname, cparams, cname, ccall);
                else
                    fprintf(shim, "%s %s(%s) { return (%s)%s(%s); }\n\n", cret, rname, cparams, cret, cname, ccall);
                shim_used = true;
                if (emitted_count < 1024) { snprintf(emitted[emitted_count], sizeof(emitted[emitted_count]), "%s", rname); emitted_count++; }
            }
            fclose(sf);
        } else if (sf) { fclose(sf); }
    }
    if (!buf) { if(out_path) fclose(out); return prc==0?0:1; }

    const char *cur = buf;
    while ((cur = strstr(cur, "\"kind\": \"FunctionDecl\"")) != NULL) {
        const char *next = strstr(cur + 22, "\"kind\": \"FunctionDecl\"");
        const char *end = next ? next : buf + len;
        char name[256]={0}; char qual[1024]={0};
        const char *n = strstr(cur, "\"name\": \"");
        if (n && n < end) { n += 9; const char *e=strchr(n,'"'); if(e && e<end){ size_t l=(size_t)(e-n); if(l<sizeof(name)){ memcpy(name,n,l); name[l]=0; } } }
        const char *first_param = strstr(cur, "\"kind\": \"ParmVarDecl\"");
        const char *type_limit = (first_param && first_param < end) ? first_param : end;
        const char *q = strstr(cur, "\"desugaredQualType\": \"");
        if (q && q < type_limit) { q += 22; const char *e=strchr(q,'"'); if(e && e<end){ size_t l=(size_t)(e-q); if(l<sizeof(qual)){ memcpy(qual,q,l); qual[l]=0; } } }
        else {
            q = strstr(cur, "\"qualType\": \"");
            if (q && q < type_limit) { q += 13; const char *e=strchr(q,'"'); if(e && e<end){ size_t l=(size_t)(e-q); if(l<sizeof(qual)){ memcpy(qual,q,l); qual[l]=0; } } }
            else { q = NULL; }
        }

        if (name[0] && qual[0] && strchr(qual,'(')) {
            /* skip compiler builtins */
            bool skip_builtin = (strncmp(name, "__builtin", 9) == 0);
            /* skip function-pointer-heavy signatures (best-effort) */
            bool has_fnptr = (strstr(qual, "(*") != NULL);
            BindParam _scan[16]; int _sn = bind_extract_params(cur, end, _scan, 16);
            if (!has_fnptr) {
                /* also detect fnptr params hidden behind typedefs */
                for (int _si=0; _si<_sn; _si++) { if (strstr(_scan[_si].type, "(*") != NULL) { has_fnptr = true; break; } }
            }
            /* K&R/unspecified params: `int foo();` has no ParmVarDecl and empty ().
             * Binding as zero-arg is unsafe (C treats params as unspecified). */
            bool unspecified_params = false;
            if (_sn == 0) {
                const char *op = strchr(qual, '(');
                if (op) {
                    const char *cp = op + 1;
                    while (*cp==' '||*cp=='\t') cp++;
                    if (*cp == ')') unspecified_params = true; /* empty () */
                }
            }
            /* dedupe */
            bool dup = false;
            for (size_t i=0;i<emitted_count && !dup;i++) { if (strcmp(emitted[i], name)==0) dup=true; }
            if (dup || skip_builtin) {
                /* silently skip duplicates/builtins */
            } else if (unspecified_params && !has_fnptr) {
                fprintf(out, "// skipped unspecified-params declaration (K&R/ambiguous; use explicit prototype): %s %s\n", name, qual);
            } else {
                char retbuf[256]={0}; char argsbuf[1024]={0};
                bool skip=false;
                char *paren = strchr(qual, '(');
                size_t rl = (size_t)(paren - qual);
                while (rl>0 && qual[rl-1]==' ') rl--;
                char retc[256]={0}; if (rl>=sizeof(retc)) rl=sizeof(retc)-1; memcpy(retc, qual, rl); retc[rl]=0;
                const char *first_fnptr = strstr(qual, "(*");
                bool ret_fnptr = (first_fnptr != NULL && first_fnptr <= paren);
                /* count fnptr occurrences */
                int fnptr_count2 = 0; for (const char *fc=qual; (fc=strstr(fc, "(*"))!=NULL; fc+=2) fnptr_count2++;
                /* resolve typedef return that may hide fnptr (e.g. cb_t (void)) */
                char retc_resolved[256]={0};
                if (!ret_fnptr) {
                    char ret_tmp[64]={0}; map_c_type_resolved(buf, retc, ret_tmp, sizeof(ret_tmp));
                    if (strcmp(ret_tmp, "/*unknown*/") == 0) {
                        /* try to resolve typedef chain to see if it's fnptr */
                        char underlying[256]={0};
                        char cur_name[256]; strncpy(cur_name, retc, sizeof(cur_name)-1); cur_name[sizeof(cur_name)-1]=0;
                        for (int depth=0; depth<4; depth++) {
                            char tmp2[256]={0};
                            if (!bind_resolve_typedef_once(buf, cur_name, tmp2, sizeof(tmp2))) break;
                            strncpy(underlying, tmp2, sizeof(underlying)-1); underlying[sizeof(underlying)-1]=0;
                            if (strstr(underlying, "(*")) { strncpy(retc_resolved, underlying, sizeof(retc_resolved)-1); break; }
                            /* continue if simple identifier */
                            bool simple = underlying[0] != 0; for (const char *p=underlying; *p; p++) { if (!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='_')) { simple=false; break; } }
                            if (!simple) break;
                            strncpy(cur_name, underlying, sizeof(cur_name)-1); cur_name[sizeof(cur_name)-1]=0;
                        }
                    }
                    if (retc_resolved[0] && strstr(retc_resolved, "(*")) {
                        /* treat as fnptr-return using resolved type */
                        ret_fnptr = true;
                        has_fnptr = true;
                        fnptr_count2++;
                        /* synthesize qual-like for downstream? we'll handle specially */
                    }
                }
                if (has_fnptr && ret_fnptr) {
                    /* Narrow safe lowering: fnptr-return with void/no args, e.g. int (*(void))(int) */
                    bool void_args = (strstr(qual, "(*(void))") != NULL) || (strstr(qual, "(*())") != NULL);
                    if (fnptr_count2 == 1 && void_args && shim) {
                        char wname[300]; snprintf(wname, sizeof(wname), "%s__cb", name);
                        fprintf(out, "extern \"C\" *mut u8 %s();\n", wname);
                        fprintf(shim, "void* %s(void) { return (void*)%s(); }\n\n", wname, name);
                        shim_used = true;
                        if (emitted_count < 1024) { snprintf(emitted[emitted_count], sizeof(emitted[emitted_count]), "%s", name); emitted_count++; }
                        cur = cur + 22;
                        continue;
                    }
                    /* Broader safe lowering: fnptr-return, normal and/or fnptr params parsed from ParmVarDecls */
                    if (fnptr_count2 >= 1 && shim) {
                        BindParam bps[16]; int bpn = bind_extract_params(cur, end, bps, 16);
                        char wname[300]; snprintf(wname, sizeof(wname), "%s__cb", name);
                        char argsbuf2[1024]={0}; char shim_decl2[2048]={0}; char shim_call2[2048]={0};
                        bool okp = true;
                        for (int bi=0; bi<bpn && okp; bi++) {
                            char mapped[64]; map_c_type_resolved(buf, bps[bi].type, mapped, sizeof(mapped));
                            bool param_fnptr = (strstr(bps[bi].type, "(*") != NULL);
                            if (param_fnptr) {
                                /* opaque callback in Relic, void* in shim decl, cast in call */
                                snprintf(mapped, sizeof(mapped), "*mut u8");
                                char pdecl[300]; snprintf(pdecl,sizeof(pdecl), "%svoid* a%d", shim_decl2[0]?", ":"", bi);
                                strncat(shim_decl2, pdecl, sizeof(shim_decl2)-strlen(shim_decl2)-1);
                                /* build cast by stripping param name from fnptr type */
                                char castbuf[300]; strncpy(castbuf, bps[bi].type, sizeof(castbuf)-1); castbuf[sizeof(castbuf)-1]=0;
                                char *starparen = strstr(castbuf, "(*");
                                if (starparen) {
                                    char *pname = starparen + 2;
                                    while (*pname==' ') pname++;
                                    if (*pname && *pname != ')') {
                                        char *endname = pname;
                                        while (*endname && *endname != ')' && *endname != '(' && *endname!=' ' && *endname!='\t') endname++;
                                        memmove(pname, endname, strlen(endname)+1);
                                    }
                                }
                                char cpiece[320]; snprintf(cpiece,sizeof(cpiece), "%s((%s)a%d)", shim_call2[0]?", ":"", castbuf, bi);
                                strncat(shim_call2, cpiece, sizeof(shim_call2)-strlen(shim_call2)-1);
                            } else {
                                if (!mapped[0] || strcmp(mapped,"/*unknown*/")==0) { okp=false; break; }
                                char pdecl[300]; snprintf(pdecl,sizeof(pdecl), "%s%s a%d", shim_decl2[0]?", ":"", bps[bi].type, bi);
                                strncat(shim_decl2, pdecl, sizeof(shim_decl2)-strlen(shim_decl2)-1);
                                char cpiece[64]; snprintf(cpiece,sizeof(cpiece), "%sa%d", shim_call2[0]?", ":"", bi);
                                strncat(shim_call2, cpiece, sizeof(shim_call2)-strlen(shim_call2)-1);
                            }
                            char piece[128]; snprintf(piece,sizeof(piece), "%s%s a%d", argsbuf2[0]?", ":"", mapped, bi);
                            strncat(argsbuf2, piece, sizeof(argsbuf2)-strlen(argsbuf2)-1);
                        }
                        if (okp) {
                            fprintf(out, "extern \"C\" *mut u8 %s(%s);\n", wname, argsbuf2);
                            fprintf(shim, "void* %s(%s) { return (void*)%s(%s); }\n\n", wname, shim_decl2[0]?shim_decl2:"void", name, shim_call2);
                            shim_used = true;
                            if (emitted_count < 1024) { snprintf(emitted[emitted_count], sizeof(emitted[emitted_count]), "%s", name); emitted_count++; }
                            cur = cur + 22;
                            continue;
                        }
                    }
                    /* function-pointer return is too complex for auto shim */
                    fprintf(out, "// skipped function-pointer signature (manual wrapper may be required): %s %s\n", name, qual);
                    if (emitted_count < 1024) { snprintf(emitted[emitted_count], sizeof(emitted[emitted_count]), "%s", name); emitted_count++; }
                    cur = cur + 22;
                    continue;
                }
                map_c_type_resolved(buf, retc, retbuf, sizeof(retbuf));
                if (strcmp(retbuf, "/*unknown*/") == 0) retbuf[0] = 0;
                char *ae = strrchr(paren, ')');
                /* collect args; for fnptr params generate opaque *mut u8 + shim */
                char shim_call[2048]={0};
                char shim_decl_params[2048]={0};
                bool needs_shim = false;
                bool has_sbv_param = false;
                bool has_union_sbv_param = false;
                bool is_variadic = false;
                if (ae && ae > paren+1) {
                    char inner[1024]={0}; size_t il=(size_t)(ae-paren-1); if(il>=sizeof(inner)) il=sizeof(inner)-1; memcpy(inner, paren+1, il); inner[il]=0;
                    if (bind_find_top_dots(inner)) {
                        is_variadic = true;
                        /* parse fixed args before top-level ... */
                        char *dots = bind_find_top_dots(inner);
                        if (dots) *dots = 0;
                        /* trim trailing comma/space */
                        size_t il2 = strlen(inner);
                        while (il2>0 && (inner[il2-1]==' '||inner[il2-1]==',')) inner[--il2]=0;
                    }
                    if (!(strcmp(inner, "void")==0 || inner[0]==0)) {
                        char tmp[1024]; strncpy(tmp, inner, sizeof(tmp)-1); tmp[sizeof(tmp)-1]=0;
                        BindParam bps_txt[16]; int bpn_txt = bind_extract_params(cur,end,bps_txt,16);
                        char *tok = tmp;
                        int idx=0;
                        while (tok) {
                            char *next = bind_next_top_comma(tok);
                            while(*tok==' ') tok++;
                            char tcopy[256]; strncpy(tcopy,tok,sizeof(tcopy)-1); tcopy[sizeof(tcopy)-1]=0;
                            size_t tl=strlen(tcopy); while(tl>0 && tcopy[tl-1]==' ') tcopy[--tl]=0;
                            char rawparam[256]; strncpy(rawparam,tcopy,sizeof(rawparam)-1); rawparam[sizeof(rawparam)-1]=0;
                            bool param_fnptr = (strstr(tcopy, "(*") != NULL);
                            char mapped[64];
                            if (param_fnptr) {
                                /* opaque callback pointer for Relic side */
                                snprintf(mapped, sizeof(mapped), "*mut u8");
                                needs_shim = true;
                                char pdecl[300]; snprintf(pdecl,sizeof(pdecl), "%svoid* a%d", shim_decl_params[0]?", ":"", idx);
                                strncat(shim_decl_params, pdecl, sizeof(shim_decl_params)-strlen(shim_decl_params)-1);
                                /* build cast: strip param name from fnptr type if present */
                                char castbuf[300]; strncpy(castbuf, rawparam, sizeof(castbuf)-1); castbuf[sizeof(castbuf)-1]=0;
                                char *starparen = strstr(castbuf, "(*");
                                if (starparen) {
                                    char *pname = starparen + 2;
                                    while (*pname==' ') pname++;
                                    if (*pname && *pname != ')') {
                                        char *endname = pname;
                                        while (*endname && *endname != ')' && *endname != '(' && *endname!=' ' && *endname!='\t') endname++;
                                        memmove(pname, endname, strlen(endname)+1);
                                    }
                                }
                                char callpiece[320];
                                snprintf(callpiece, sizeof(callpiece), "%s((%s)a%d)", shim_call[0]?", ":"", castbuf, idx);
                                strncat(shim_call, callpiece, sizeof(shim_call)-strlen(shim_call)-1);
                            } else {
                                char *lastsp = strrchr(tcopy,' ');
                                if (lastsp && lastsp[1] && lastsp[1]!='*') {
                                    char *last = lastsp + 1;
                                    bool last_is_type_kw = (strcmp(last,"int")==0||strcmp(last,"char")==0||strcmp(last,"void")==0||strcmp(last,"long")==0||strcmp(last,"short")==0||strcmp(last,"unsigned")==0||strcmp(last,"signed")==0||strcmp(last,"double")==0||strcmp(last,"float")==0||strcmp(last,"const")==0||strcmp(last,"struct")==0||strcmp(last,"union")==0||strcmp(last,"enum")==0||strcmp(last,"__restrict")==0||strcmp(last,"restrict")==0);
                                    char before[256]={0}; size_t bl=(size_t)(lastsp-tcopy); memcpy(before,tcopy,bl); before[bl]=0;
                                    if (!last_is_type_kw) {
                                        bool before_is_type = (strchr(before,' ')!=NULL) || strchr(before,'*')!=NULL ||
                                            strcmp(before,"int")==0||strcmp(before,"char")==0||strcmp(before,"void")==0||strcmp(before,"long")==0||strcmp(before,"short")==0||strcmp(before,"unsigned")==0||strcmp(before,"signed")==0||strcmp(before,"double")==0||strcmp(before,"float")==0||strcmp(before,"const")==0||strcmp(before,"struct")==0||strcmp(before,"union")==0||strcmp(before,"enum")==0;
                                        if (before_is_type) tcopy[bl]=0;
                                    }
                                }
                                tl=strlen(tcopy); while(tl>0 && tcopy[tl-1]==' ') tcopy[--tl]=0;
                                map_c_type_resolved(buf, tcopy, mapped, sizeof(mapped));
                                if (strcmp(mapped, "/*unknown*/") == 0 && idx < bpn_txt && bps_txt[idx].type[0]) {
                                    /* fallback to desugared AST param type */
                                    map_c_type_resolved(buf, bps_txt[idx].type, mapped, sizeof(mapped));
                                    if (strcmp(mapped, "/*unknown*/") != 0) {
                                        strncpy(tcopy, bps_txt[idx].type, sizeof(tcopy)-1); tcopy[sizeof(tcopy)-1]=0;
                                    }
                                }
                                if (strcmp(mapped, "/*unknown*/") == 0) {
                                    const char *svt = (idx < bpn_txt && bps_txt[idx].type[0]) ? bps_txt[idx].type : tcopy;
                                    if (strncmp(svt, "struct ", 7) == 0 && !strchr(svt,'*')) {
                                        has_sbv_param = true; needs_shim = true;
                                        /* defer to flat-shim path; skip normal arg append */
                                        idx++; tok=next;
                                        continue;
                                    }
                                    if (strncmp(svt, "union ", 6) == 0 && !strchr(svt,'*')) {
                                        has_union_sbv_param = true; needs_shim = true;
                                        /* defer to union-bits shim path */
                                        idx++; tok=next;
                                        continue;
                                    }
                                    skip = true; break;
                                }
                                char pdecl[300]; snprintf(pdecl,sizeof(pdecl), "%s%s a%d", shim_decl_params[0]?", ":"", tcopy, idx);
                                strncat(shim_decl_params, pdecl, sizeof(shim_decl_params)-strlen(shim_decl_params)-1);
                                char callpiece[64]; snprintf(callpiece,sizeof(callpiece), "%sa%d", shim_call[0]?", ":"", idx);
                                strncat(shim_call, callpiece, sizeof(shim_call)-strlen(shim_call)-1);
                            }
                            char piece[128]; snprintf(piece,sizeof(piece), "%s%s a%d", argsbuf[0]?", ":"", mapped, idx);
                            strncat(argsbuf, piece, sizeof(argsbuf)-strlen(argsbuf)-1);
                            idx++; tok=next;
                        }
                    }
                }
                if (has_fnptr && !needs_shim && shim) {
                    /* AST-based fnptr-param shim (handles typedef'd fnptr params like cb_t) */
                    BindParam bps2[16]; int bpn2 = bind_extract_params(cur, end, bps2, 16);
                    char wname[300]; snprintf(wname, sizeof(wname), "%s__cb", name);
                    char argsbuf2[1024]={0}; char shim_decl2[2048]={0}; char shim_call2[2048]={0};
                    bool okp=true;
                    for (int bi=0; bi<bpn2 && okp; bi++) {
                        char mapped[64]; map_c_type_resolved(buf, bps2[bi].type, mapped, sizeof(mapped));
                        bool param_fnptr = (strstr(bps2[bi].type, "(*") != NULL);
                        if (param_fnptr) {
                            snprintf(mapped, sizeof(mapped), "*mut u8");
                            char pdecl[300]; snprintf(pdecl,sizeof(pdecl), "%svoid* a%d", shim_decl2[0]?", ":"", bi);
                            strncat(shim_decl2, pdecl, sizeof(shim_decl2)-strlen(shim_decl2)-1);
                            char castbuf[300]; strncpy(castbuf, bps2[bi].type, sizeof(castbuf)-1); castbuf[sizeof(castbuf)-1]=0;
                            char *starparen = strstr(castbuf, "(*");
                            if (starparen) {
                                char *pname = starparen + 2;
                                while (*pname==' ') pname++;
                                if (*pname && *pname != ')') {
                                    char *endname = pname;
                                    while (*endname && *endname != ')' && *endname != '(' && *endname!=' ' && *endname!='\t') endname++;
                                    memmove(pname, endname, strlen(endname)+1);
                                }
                            }
                            char cpiece[320]; snprintf(cpiece,sizeof(cpiece), "%s((%s)a%d)", shim_call2[0]?", ":"", castbuf, bi);
                            strncat(shim_call2, cpiece, sizeof(shim_call2)-strlen(shim_call2)-1);
                        } else {
                            if (!mapped[0] || strcmp(mapped,"/*unknown*/")==0) { okp=false; break; }
                            char pdecl[300]; snprintf(pdecl,sizeof(pdecl), "%s%s a%d", shim_decl2[0]?", ":"", bps2[bi].type, bi);
                            strncat(shim_decl2, pdecl, sizeof(shim_decl2)-strlen(shim_decl2)-1);
                            char cpiece[64]; snprintf(cpiece,sizeof(cpiece), "%sa%d", shim_call2[0]?", ":"", bi);
                            strncat(shim_call2, cpiece, sizeof(shim_call2)-strlen(shim_call2)-1);
                        }
                        char piece[128]; snprintf(piece,sizeof(piece), "%s%s a%d", argsbuf2[0]?", ":"", mapped, bi);
                        strncat(argsbuf2, piece, sizeof(argsbuf2)-strlen(argsbuf2)-1);
                    }
                    if (okp && retbuf[0]) {
                        fprintf(out, "extern \"C\" %s %s(%s);\n", retbuf, wname, argsbuf2);
                        fprintf(shim, "%s %s(%s) {\n", retc, wname, shim_decl2[0]?shim_decl2:"void");
                        if (strcmp(retc, "void") == 0)
                            fprintf(shim, "    %s(%s);\n}\n\n", name, shim_call2);
                        else
                            fprintf(shim, "    return %s(%s);\n}\n\n", name, shim_call2);
                        shim_used = true;
                        if (emitted_count < 1024) { snprintf(emitted[emitted_count], sizeof(emitted[emitted_count]), "%s", name); emitted_count++; }
                        cur = cur + 22;
                        continue;
                    }
                    fprintf(out, "// skipped function-pointer signature (manual wrapper may be required): %s %s\n", name, qual);
                    if (emitted_count < 1024) { snprintf(emitted[emitted_count], sizeof(emitted[emitted_count]), "%s", name); emitted_count++; }
                    cur = cur + 22;
                    continue;
                }
                if (!skip && retbuf[0] && has_union_sbv_param && !has_sbv_param && shim && !has_fnptr && !is_variadic) {
                    /* union-by-value params: pass as i64 bits (C-layout safe via memcpy in shim; C asserts size<=8) */
                    BindParam bpu[16]; int bpun = bind_extract_params(cur, end, bpu, 16);
                    bool okp = true;
                    char argsbuf2[1024]={0}; char shim_decl2[2048]={0}; char shim_call2[2048]={0}; char shim_prelude[2048]={0};
                    for (int bi=0; bi<bpun && okp; bi++) {
                        bool param_ptr = (strchr(bpu[bi].type, '*') != NULL);
                        bool is_union = (!param_ptr && strncmp(bpu[bi].type,"union ",6)==0);
                        bool is_struct = (!param_ptr && strncmp(bpu[bi].type,"struct ",7)==0);
                        if (is_struct) { okp=false; break; } /* mixed union+struct sbv not supported here */
                        if (is_union) {
                            char p[160]; snprintf(p,sizeof(p), "%si64 a%d", argsbuf2[0]?", ":"", bi);
                            strncat(argsbuf2,p,sizeof(argsbuf2)-strlen(argsbuf2)-1);
                            char d[200]; snprintf(d,sizeof(d), "%sint64_t a%d", shim_decl2[0]?", ":"", bi);
                            strncat(shim_decl2,d,sizeof(shim_decl2)-strlen(shim_decl2)-1);
                            char prel[700];
                            snprintf(prel,sizeof(prel),
                                "    _Static_assert(sizeof(%s) <= 8, \"union-by-value bits shim supports only <=8 byte unions\");\n"
                                "    %s __u%d; memset(&__u%d,0,sizeof(__u%d)); "
                                "{ uint64_t __b%d = (uint64_t)a%d; memcpy(&__u%d,&__b%d,sizeof(__u%d)<sizeof(__b%d)?sizeof(__u%d):sizeof(__b%d)); }\n",
                                bpu[bi].type,
                                bpu[bi].type, bi, bi, bi, bi, bi, bi, bi, bi, bi, bi, bi);
                            strncat(shim_prelude, prel, sizeof(shim_prelude)-strlen(shim_prelude)-1);
                            char c[64]; snprintf(c,sizeof(c), "%s__u%d", shim_call2[0]?", ":"", bi);
                            strncat(shim_call2,c,sizeof(shim_call2)-strlen(shim_call2)-1);
                        } else {
                            char mapped[64]; map_c_type_resolved(buf, bpu[bi].type, mapped, sizeof(mapped));
                            if (strcmp(mapped,"/*unknown*/")==0) { okp=false; break; }
                            char p[128]; snprintf(p,sizeof(p), "%s%s a%d", argsbuf2[0]?", ":"", mapped, bi);
                            strncat(argsbuf2,p,sizeof(argsbuf2)-strlen(argsbuf2)-1);
                            char d[300]; snprintf(d,sizeof(d), "%s%s a%d", shim_decl2[0]?", ":"", bpu[bi].type, bi);
                            strncat(shim_decl2,d,sizeof(shim_decl2)-strlen(shim_decl2)-1);
                            char c[64]; snprintf(c,sizeof(c), "%sa%d", shim_call2[0]?", ":"", bi);
                            strncat(shim_call2,c,sizeof(shim_call2)-strlen(shim_call2)-1);
                        }
                    }
                    if (okp) {
                        char wname[300]; snprintf(wname, sizeof(wname), "%s__bits", name);
                        fprintf(out, "extern \"C\" %s %s(%s);\n", retbuf, wname, argsbuf2);
                        fprintf(shim, "%s %s(%s) {\n%s", retc, wname, shim_decl2[0]?shim_decl2:"void", shim_prelude);
                        if (strcmp(retc, "void") == 0)
                            fprintf(shim, "    %s(%s);\n}\n\n", name, shim_call2);
                        else
                            fprintf(shim, "    return %s(%s);\n}\n\n", name, shim_call2);
                        shim_used = true;
                    } else {
                        fprintf(out, "// skipped unsupported signature (union-by-value/complex layout; manual wrapper may be required): %s %s\n", name, qual);
                    }
                } else if (!skip && retbuf[0] && has_sbv_param && shim && !has_fnptr && !is_variadic) {
                    /* struct-by-value params: flattened-field shim (C-compatible, no layout assumptions) */
                    BindParam bps4[16]; int bpn4 = bind_extract_params(cur, end, bps4, 16);
                    bool okp = true;
                    char argsbuf2[1024]={0}; char shim_decl2[2048]={0}; char shim_call2[2048]={0}; char shim_prelude[2048]={0};
                    int flat_idx = 0;
                    for (int bi=0; bi<bpn4 && okp; bi++) {
                        bool param_ptr = (strchr(bps4[bi].type, '*') != NULL);
                        bool param_sv = (!param_ptr && (strncmp(bps4[bi].type,"struct ",7)==0));
                        if (param_sv) {
                            const char *sname = bps4[bi].type + 7;
                            while (*sname==' ') sname++;
                            char sname_buf[128]={0}; strncpy(sname_buf, sname, sizeof(sname_buf)-1);
                            size_t sl=strlen(sname_buf); while(sl>0 && sname_buf[sl-1]==' ') sname_buf[--sl]=0;
                            char struct_arg[64]; snprintf(struct_arg,sizeof(struct_arg),"__sv%d", bi);
                            char pline[256]; snprintf(pline,sizeof(pline),"    %s %s; ", bps4[bi].type, struct_arg);
                            strncat(shim_prelude, pline, sizeof(shim_prelude)-strlen(shim_prelude)-1);
                            if (!bind_flatten_struct_fields(buf, sname_buf, argsbuf2,sizeof(argsbuf2), shim_decl2,sizeof(shim_decl2), shim_prelude,sizeof(shim_prelude), struct_arg, &flat_idx, 0)) { okp=false; break; }
                            char cpiece[64]; snprintf(cpiece,sizeof(cpiece), "%s%s", shim_call2[0]?", ":"", struct_arg);
                            strncat(shim_call2, cpiece, sizeof(shim_call2)-strlen(shim_call2)-1);
                        } else {
                            char mapped[64]; map_c_type_resolved(buf, bps4[bi].type, mapped, sizeof(mapped));
                            if (strcmp(mapped,"/*unknown*/")==0) { okp=false; break; }
                            char piece[128]; snprintf(piece,sizeof(piece), "%s%s a%d", argsbuf2[0]?", ":"", mapped, flat_idx);
                            strncat(argsbuf2, piece, sizeof(argsbuf2)-strlen(argsbuf2)-1);
                            char pdecl[300]; snprintf(pdecl,sizeof(pdecl), "%s%s a%d", shim_decl2[0]?", ":"", bps4[bi].type, flat_idx);
                            strncat(shim_decl2, pdecl, sizeof(shim_decl2)-strlen(shim_decl2)-1);
                            char cpiece[64]; snprintf(cpiece,sizeof(cpiece), "%sa%d", shim_call2[0]?", ":"", flat_idx);
                            strncat(shim_call2, cpiece, sizeof(shim_call2)-strlen(shim_call2)-1);
                            flat_idx++;
                        }
                    }
                    if (okp && flat_idx >= 0) {
                        char wname[300]; snprintf(wname, sizeof(wname), "%s__flat", name);
                        fprintf(out, "extern \"C\" %s %s(%s);\n", retbuf, wname, argsbuf2);
                        fprintf(shim, "%s %s(%s) {\n%s\n", retc, wname, shim_decl2[0]?shim_decl2:"void", shim_prelude);
                        if (strcmp(retc, "void") == 0)
                            fprintf(shim, "    %s(%s);\n}\n\n", name, shim_call2);
                        else
                            fprintf(shim, "    return %s(%s);\n}\n\n", name, shim_call2);
                        shim_used = true;
                    } else {
                        const char *reason = "unsupported";
                        if (strstr(qual, "union ") && strstr(qual, "(*)") == NULL) reason = "union-by-value/complex layout";
                        else if (strstr(qual, "struct ")) reason = "struct-by-value/complex layout";
                        fprintf(out, "// skipped unsupported signature (%s; manual wrapper may be required): %s %s\n", reason, name, qual);
                    }
                } else if (!skip && retbuf[0]) {
                    if (is_variadic && !needs_shim) {
                        fprintf(out, "extern \"C\" %s %s(%s%s...);\n", retbuf, name, argsbuf, argsbuf[0] ? ", " : "");
                    } else if (needs_shim && shim) {
                        /* emit wrapper */
                        char wname[300]; snprintf(wname, sizeof(wname), "%s__cb", name);
                        fprintf(out, "extern \"C\" %s %s(%s);\n", retbuf, wname, argsbuf);
                        /* shim */
                        fprintf(shim, "%s %s(%s) {\n", retc, wname, shim_decl_params[0]?shim_decl_params:"void");
                        if (strcmp(retc, "void") == 0)
                            fprintf(shim, "    %s(%s);\n}\n\n", name, shim_call);
                        else
                            fprintf(shim, "    return %s(%s);\n}\n\n", name, shim_call);
                        shim_used = true;
                    } else {
                        fprintf(out, "extern \"C\" %s %s(%s);\n", retbuf, name, argsbuf);
                    }
                } else if (!skip && !retbuf[0] && shim && strncmp(retc, "union ", 6) == 0 && !strchr(retc, '*')) {
                    /* union-by-value return: return as i64 bits (C-layout safe via memcpy; C asserts size<=8) */
                    BindParam bpr[16]; int bprn = bind_extract_params(cur, end, bpr, 16);
                    bool okp=true;
                    char argsbuf2[1024]={0}; char shim_decl2[2048]={0}; char shim_call2[2048]={0};
                    for (int bi=0; bi<bprn && okp; bi++) {
                        bool param_ptr = (strchr(bpr[bi].type, '*') != NULL);
                        bool is_union = (!param_ptr && strncmp(bpr[bi].type,"union ",6)==0);
                        bool is_struct = (!param_ptr && strncmp(bpr[bi].type,"struct ",7)==0);
                        if (is_union || is_struct) { okp=false; break; }
                        char mapped[64]; map_c_type_resolved(buf, bpr[bi].type, mapped, sizeof(mapped));
                        if (strcmp(mapped,"/*unknown*/")==0) { okp=false; break; }
                        char piece[128]; snprintf(piece,sizeof(piece), "%s%s a%d", argsbuf2[0]?", ":"", mapped, bi);
                        strncat(argsbuf2, piece, sizeof(argsbuf2)-strlen(argsbuf2)-1);
                        char pdecl[300]; snprintf(pdecl,sizeof(pdecl), "%s%s a%d", shim_decl2[0]?", ":"", bpr[bi].type, bi);
                        strncat(shim_decl2, pdecl, sizeof(shim_decl2)-strlen(shim_decl2)-1);
                        char cp[64]; snprintf(cp,sizeof(cp), "%sa%d", shim_call2[0]?", ":"", bi);
                        strncat(shim_call2, cp, sizeof(shim_call2)-strlen(shim_call2)-1);
                    }
                    if (okp) {
                        char wname[300]; snprintf(wname, sizeof(wname), "%s__bits", name);
                        fprintf(out, "extern \"C\" i64 %s(%s);\n", wname, argsbuf2);
                        fprintf(shim,
                            "int64_t %s(%s) {\n"
                            "    _Static_assert(sizeof(%s) <= 8, \"union-by-value bits shim supports only <=8 byte unions\");\n"
                            "    %s __r = %s(%s);\n"
                            "    uint64_t __b = 0; memcpy(&__b, &__r, sizeof(__r));\n"
                            "    return (int64_t)__b;\n}\n\n",
                            wname, shim_decl2[0]?shim_decl2:"void", retc, retc, name, shim_call2);
                        shim_used = true;
                    } else {
                        fprintf(out, "// skipped unsupported signature (union-by-value/complex layout; manual wrapper may be required): %s %s\n", name, qual);
                    }
                } else if (!skip && !retbuf[0] && shim && strncmp(retc, "struct ", 7) == 0 && !strchr(retc, '*')) {
                    /* aggregate-by-value return: generate out-pointer shim */
                    BindParam bps3[16]; int bpn3 = bind_extract_params(cur, end, bps3, 16);
                    bool okp=true; bool any_sbv=false;
                    char argsbuf2[1024]={0}; char shim_decl2[2048]={0}; char shim_call2[2048]={0};
                    for (int bi=0; bi<bpn3 && okp; bi++) {
                        bool param_ptr = (strchr(bps3[bi].type, '*') != NULL);
                        bool param_sv = (!param_ptr && (strncmp(bps3[bi].type,"struct ",7)==0));
                        if (param_sv) { any_sbv=true; break; }
                        char mapped[64]; map_c_type_resolved(buf, bps3[bi].type, mapped, sizeof(mapped));
                        if (strcmp(mapped,"/*unknown*/")==0) { okp=false; break; }
                        char piece[128]; snprintf(piece,sizeof(piece), "%s%s a%d", argsbuf2[0]?", ":"", mapped, bi);
                        strncat(argsbuf2, piece, sizeof(argsbuf2)-strlen(argsbuf2)-1);
                        char pdecl[300]; snprintf(pdecl,sizeof(pdecl), "%s%s a%d", shim_decl2[0]?", ":"", bps3[bi].type, bi);
                        strncat(shim_decl2, pdecl, sizeof(shim_decl2)-strlen(shim_decl2)-1);
                        char cpiece[64]; snprintf(cpiece,sizeof(cpiece), "%sa%d", shim_call2[0]?", ":"", bi);
                        strncat(shim_call2, cpiece, sizeof(shim_call2)-strlen(shim_call2)-1);
                    }
                    /* safety: out-pointer byte-copy shim is only safe when field layout matches Relic slot layout (8-byte scalars) */
                    bool layout_safe = true;
                    BindField rf[16]; int rfn = 0; char sname_buf[128]={0};
                    {
                        const char *sname = retc + 7; while (*sname==' ') sname++;
                        strncpy(sname_buf,sname,sizeof(sname_buf)-1);
                        size_t sl=strlen(sname_buf); while(sl>0 && sname_buf[sl-1]==' ') sname_buf[--sl]=0;
                        rfn = bind_extract_struct_fields(buf, sname_buf, rf, 16);
                        if (rfn <= 0) layout_safe = false;
                        for (int fi=0; fi<rfn && layout_safe; fi++) {
                            char m[64]; map_c_type_resolved(buf, rf[fi].type, m, sizeof(m));
                            if (!(strcmp(m,"i64")==0 || strcmp(m,"u64")==0 || strcmp(m,"f64")==0 || strncmp(m,"*mut",4)==0 || strcmp(m,"*char")==0)) layout_safe = false;
                            if (strchr(rf[fi].type,'[') || strchr(rf[fi].type,':')) layout_safe = false;
                        }
                    }
                    if (okp && !any_sbv && layout_safe) {
                        char wname[300]; snprintf(wname, sizeof(wname), "%s__out", name);
                        if (argsbuf2[0]) fprintf(out, "extern \"C\" void %s(*mut u8 out, %s);\n", wname, argsbuf2);
                        else fprintf(out, "extern \"C\" void %s(*mut u8 out);\n", wname);
                        if (shim_decl2[0]) fprintf(shim, "void %s(void* out, %s) { *(%s*)out = %s(%s); }\n\n", wname, shim_decl2, retc, name, shim_call2);
                        else fprintf(shim, "void %s(void* out) { *(%s*)out = %s(); }\n\n", wname, retc, name);
                        shim_used = true;
                    } else if (okp && !any_sbv && !layout_safe) {
                        /* field-wise out shim for non-8B-safe layouts (C-layout safe) */
                        bool okf = (rfn > 0);
                        char argsbuf3[1024]={0}; char shim_decl3[2048]={0}; char shim_post[2048]={0};
                        /* inputs */
                        for (int bi=0; bi<bpn3 && okf; bi++) {
                            char mapped[64]; map_c_type_resolved(buf, bps3[bi].type, mapped, sizeof(mapped));
                            if (strcmp(mapped,"/*unknown*/")==0) { okf=false; break; }
                            char piece[128]; snprintf(piece,sizeof(piece), "%s%s a%d", argsbuf3[0]?", ":"", mapped, bi);
                            strncat(argsbuf3, piece, sizeof(argsbuf3)-strlen(argsbuf3)-1);
                            char pdecl[300]; snprintf(pdecl,sizeof(pdecl), "%s%s a%d", shim_decl3[0]?", ":"", bps3[bi].type, bi);
                            strncat(shim_decl3, pdecl, sizeof(shim_decl3)-strlen(shim_decl3)-1);
                        }
                        /* out fields (flatten nested structs) */
                        if (okf) {
                            if (!bind_flatten_out_fields(buf, sname_buf, argsbuf3,sizeof(argsbuf3), shim_decl3,sizeof(shim_decl3), shim_post,sizeof(shim_post), "__r", 0)) okf=false;
                        }
                        if (okf) {
                            char wname[300]; snprintf(wname, sizeof(wname), "%s__out", name);
                            fprintf(out, "extern \"C\" void %s(%s);\n", wname, argsbuf3);
                            fprintf(shim, "void %s(%s) { %s __r = %s(%s);\n%s}\n\n", wname, shim_decl3[0]?shim_decl3:"void", retc, name, shim_call2, shim_post);
                            shim_used = true;
                        } else {
                            const char *reason = "struct-by-value/complex layout";
                            fprintf(out, "// skipped unsupported signature (%s; manual wrapper may be required): %s %s\n", reason, name, qual);
                        }
                    } else {
                        const char *reason = "unsupported";
                        if (strstr(qual, "union ") && strstr(qual, "(*)") == NULL) reason = "union-by-value/complex layout";
                        else if (strstr(qual, "struct ")) reason = "struct-by-value/complex layout";
                        fprintf(out, "// skipped unsupported signature (%s; manual wrapper may be required): %s %s\n", reason, name, qual);
                    }
                } else if (skip && is_variadic) {
                    fprintf(out, "// skipped variadic (manual wrapper/shim may be required): %s %s\n", name, qual);
                } else if (skip) {
                    const char *reason = "unsupported";
                    if (strstr(qual, "union ") && strstr(qual, "(*)") == NULL) reason = "union-by-value/complex layout";
                    else if (strstr(qual, "struct ") && strstr(qual, "(*)") == NULL) reason = "struct-by-value/complex layout";
                    fprintf(out, "// skipped unsupported signature (%s; manual wrapper may be required): %s %s\n", reason, name, qual);
                } else {
                    fprintf(out, "// skipped unsupported signature (manual wrapper may be required): %s %s\n", name, qual);
                }
                if (emitted_count < 1024) { snprintf(emitted[emitted_count], sizeof(emitted[emitted_count]), "%s", name); emitted_count++; }
            }
        }
        cur = cur + 22;
    }
    free(buf);
    if (shim) { fclose(shim); if (!shim_used && shim_path[0]) remove(shim_path); }
    if (out_path) fclose(out);
    if (prc != 0) fprintf(stderr, "relicc: warning: clang bind exited with code %d (bindings may be incomplete)\n", prc);
    if (shim_used && out_path) fprintf(stderr, "relicc: note: generated callback shim: %s\n", shim_path);
    return 0;
}

static const char *get_flag(int argc, char **argv, const char *name) {
    for (int i=1;i<argc-1;i++) if (strcmp(argv[i], name)==0) return argv[i+1];
    return NULL;
}

int main(int argc, char **argv) {
    if (argc < 2) { usage(stderr); return 1; }
    const char *cmd = argv[1];
    if (strcmp(cmd,"help")==0||strcmp(cmd,"--help")==0||strcmp(cmd,"-h")==0) { usage(stdout); return 0; }
    if (strcmp(cmd,"version")==0||strcmp(cmd,"--version")==0) { printf("%s %s\n", RELIC_NAME, RELIC_VERSION); return 0; }
    if (strcmp(cmd,"check")==0) { if(argc!=3){fprintf(stderr,"relicc: error: check requires <file.rl>\n"); return 1;} return cmd_check(argv[2]); }
    if (strcmp(cmd,"emit-ir")==0) { if(argc!=3){fprintf(stderr,"relicc: error: emit-ir requires <file.rl>\n"); return 1;} return cmd_emit_ir(argv[2]); }
    if (strcmp(cmd,"emit-asm")==0) {
        if (argc==3) return cmd_emit_asm(argv[2], NULL);
        if (argc==5 && strcmp(argv[3],"-o")==0) return cmd_emit_asm(argv[2], argv[4]);
        fprintf(stderr,"relicc: error: usage: relicc emit-asm <file.rl> [-o out.s]\n"); return 1;
    }
    if (strcmp(cmd,"emit-c")==0) {
        if (argc==3) return cmd_emit_c(argv[2], NULL);
        if (argc==5 && strcmp(argv[3],"-o")==0) return cmd_emit_c(argv[2], argv[4]);
        fprintf(stderr,"relicc: error: usage: relicc emit-c <file.rl> [-o out.c]\n"); return 1;
    }
    if (strcmp(cmd,"build")==0) {
        const char *outp = get_flag(argc, argv, "-o");
        const char *target = get_flag(argc, argv, "--target");
        const char *input = NULL;
        if (argc >= 3 && argv[2][0] != '-') input = argv[2];
        if (!input) {
            /* cargo-like: default src/main.rl */
            if (access("src/main.rl", R_OK)==0) input = "src/main.rl";
        }
        if (!input) { fprintf(stderr,"relicc: error: usage: relicc build <file.rl> -o <output> [--target native|c]\n"); return 1; }
        if (!outp) { fprintf(stderr,"relicc: error: build requires -o <output>\n"); return 1; }
        return cmd_build(input, outp, target);
    }
    if (strcmp(cmd,"run")==0) {
        const char *target = get_flag(argc, argv, "--target");
        const char *input = (argc >= 3 && argv[2][0] != '-') ? argv[2] : NULL;
        if (!input && access("src/main.rl", R_OK)==0) input = "src/main.rl";
        if (!input) { fprintf(stderr,"relicc: error: run requires <file.rl> (or src/main.rl)\n"); return 1; }
        return cmd_run(input, target);
    }
    if (strcmp(cmd,"bind")==0) {
        if (argc < 4) { fprintf(stderr,"relicc: error: usage: relicc bind <header.h> -o <out.rl>\n"); return 1; }
        const char *outp = get_flag(argc, argv, "-o");
        return cmd_bind(argv[2], outp);
    }

    fprintf(stderr, "relicc: error: unknown command '%s'\n", cmd);
    usage(stderr);
    return 1;
}
