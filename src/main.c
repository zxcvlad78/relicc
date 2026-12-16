#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <errno.h>
#include <ctype.h>
#ifndef _WIN32
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <libgen.h>
#else
#include <direct.h>
#include <io.h>
#endif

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
#include "manifest.h"
#include "platform.h"
#include "pkg.h"

static void usage(FILE *out) {
    fprintf(out,
        "%s %s - Relic compiler\n\n"
        "Usage:\n"
        "  relicc help\n"
        "  relicc check [file.rl]\n"
        "  relicc emit-ir <file.rl>\n"
        "  relicc emit-asm <file.rl> [-o out.s]\n"
        "  relicc emit-c <file.rl> [-o out.c]\n"
        "  relicc build [file.rl] [-o <output>] [--target native|c]\n"
        "  relicc run [file.rl] [--target native|c]\n"
        "  relicc bind <header.h> -o <out.rl> [-I <dir> ...]\n"
        "  relicc init [name]\n"
        "  relicc add <name> [--header H ...] [--pkg-config P] [--link L] [-I dir] [-L dir]\n"
        "  relicc lock|fetch [--locked] [--update] [--offline]\n"
        "  relicc tree\n"
        "  relicc doctor\n"
        "  relicc verify --checksums SHA256SUMS [--sig SHA256SUMS.minisig] [--pubkey keys/relic-release.pub] [--dir .]\n",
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
    if (!tmp) return NULL;
    size_t n = strlen(tmp);
    while (n > 0 && (tmp[n-1]=='/' || tmp[n-1]=='\\')) tmp[--n]=0;
    char *sl = strrchr(tmp, '/');
#ifdef _WIN32
    char *bsl = strrchr(tmp, '\\');
    if (!sl || (bsl && bsl > sl)) sl = bsl;
#endif
    if (!sl) { free(tmp); return strdup("."); }
    if (sl == tmp) { sl[1]=0; return tmp; }
    *sl = 0;
    return tmp;
}

static char *module_to_relpath(const char *name, size_t len) {
    // foo.bar -> foo/bar.rl
    char *r = (char*)malloc(len + 4);
    if (!r) return NULL;
    for (size_t i=0;i<len;i++) r[i] = (name[i]=='.') ? '/' : name[i];
    memcpy(r+len, ".rl", 4);
    return r;
}

static bool file_exists(const char *path) { return plat_file_exists(path); }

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
    StrList import_dirs;
} CompileUnit;

static char *resolve_import(CompileUnit *cu, const char *importer_path, const char *mod, size_t mod_len) {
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
    /* try extra import dirs (crate deps) */
    for (size_t i=0;i<cu->import_dirs.count;i++) {
        char *p3 = path_join2(cu->import_dirs.items[i], rel);
        if (p3 && file_exists(p3)) { free(p1); free(rel); return p3; }
        free(p3);
        /* also try <dir>/src/<rel> */
        char *srcdir = path_join2(cu->import_dirs.items[i], "src");
        char *p4 = path_join2(srcdir, rel);
        free(srcdir);
        if (p4 && file_exists(p4)) { free(p1); free(rel); return p4; }
        free(p4);
        /* crate-name import: import mylib; -> <depdir>/src/lib.rl */
        if (!looks_path && !has_ext) {
            const char *base = strrchr(cu->import_dirs.items[i], '/');
            base = base ? base+1 : cu->import_dirs.items[i];
            if (strlen(base) == mod_len && memcmp(base, mod, mod_len) == 0) {
                char *srcd = path_join2(cu->import_dirs.items[i], "src");
                char *pl = path_join2(srcd, "lib.rl");
                free(srcd);
                if (pl && file_exists(pl)) { free(p1); free(rel); return pl; }
                free(pl);
                char *pl2 = path_join2(cu->import_dirs.items[i], "lib.rl");
                if (pl2 && file_exists(pl2)) { free(p1); free(rel); return pl2; }
                free(pl2);
            }
        }
    }
    /* fallback: C dep bind cache (e.g. import raylib; when raylib is a bound C dep) */
    if (!looks_path && !has_ext) {
        char namebuf[256]; size_t n = mod_len < sizeof(namebuf)-1 ? mod_len : sizeof(namebuf)-1;
        memcpy(namebuf, mod, n); namebuf[n]=0;
        char bindrel[512]; snprintf(bindrel,sizeof(bindrel), ".relicc/cache/bind_%s.rl", namebuf);
        if (file_exists(bindrel)) { free(p1); free(rel); return strdup(bindrel); }
    }
    /* return p1 as default (will fail to read with good error) */
    free(rel);
    return p1;
}



static void cu_init(CompileUnit *cu, const char *path) {
    memset(cu,0,sizeof(*cu));
    arena_init(&cu->arena, 16*1024);
    diag_init(&cu->diag, path);
}
static void cu_free(CompileUnit *cu) {
    if (cu->src) free(cu->src);
    for(size_t i=0;i<cu->loaded.count;i++) free(cu->loaded.items[i]);
    free(cu->loaded.items);
    for(size_t i=0;i<cu->import_dirs.count;i++) free(cu->import_dirs.items[i]);
    free(cu->import_dirs.items);
    arena_free(&cu->arena);
}


/* Better loader: owns source buffers */
typedef struct { char **items; size_t count; size_t cap; } SrcBufs;
static void srcbufs_push(SrcBufs *b, char *s){ if(b->count+1>b->cap){size_t nc=b->cap?b->cap*2:8; b->items=(char**)realloc(b->items,nc*sizeof(char*)); b->cap=nc;} b->items[b->count++]=s; }

static const char *import_default_ns(const char *path, size_t len) {
    /* last segment, strip .rl; foo.bar -> bar */
    const char *s = path;
    for (const char *q=path; q<path+len; q++) { if (*q=='/'||*q=='\\') s=q+1; }
    const char *end = path+len;
    if ((size_t)(end-s) > 3 && memcmp(end-3, ".rl", 3)==0) end -= 3;
    const char *dot = s;
    for (const char *q=s; q<end; q++) if (*q=='.') dot=q+1;
    return dot; /* NOTE: not null-terminated; length is (end-dot) */
}
static size_t import_default_ns_len(const char *path, size_t len) {
    const char *s = path;
    for (const char *q=path; q<path+len; q++) { if (*q=='/'||*q=='\\') s=q+1; }
    const char *end = path+len;
    if ((size_t)(end-s) > 3 && memcmp(end-3, ".rl", 3)==0) end -= 3;
    const char *dot = s;
    for (const char *q=s; q<end; q++) if (*q=='.') dot=q+1;
    return (size_t)(end-dot);
}

static bool parse_and_merge(CompileUnit *cu, const char *path, Program *out, SrcBufs *bufs, const char *module_ns, size_t module_ns_len) {
    char *real = plat_realpath(path);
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
        char *resolved = resolve_import(cu, path, imp->path, imp->path_len);
        if (!resolved) { diag_errorf(&cu->diag, "cannot resolve import '%.*s' from %s", (int)imp->path_len, imp->path, path); return false; }
        const char *ns = NULL;
        size_t ns_len = 0;
        bool is_quoted_path = (imp->path_len > 0 && (memchr(imp->path, '/', imp->path_len) || memchr(imp->path, '\\', imp->path_len) || (imp->path_len > 3 && memcmp(imp->path+imp->path_len-3, ".rl", 3)==0)));
        if (imp->has_alias) {
            ns = imp->alias; ns_len = imp->alias_len;
        } else if (is_quoted_path) {
            /* quoted/path import without alias: merge into local scope for ergonomics (bind/generated files) */
            ns = ""; ns_len = 0;
        } else {
            /* module/crate import: manual namespace by default */
            ns = import_default_ns(imp->path, imp->path_len);
            ns_len = import_default_ns_len(imp->path, imp->path_len);
        }
        bool ok = parse_and_merge(cu, resolved, out, bufs, ns, ns_len);
        free(resolved);
        if (!ok) return false;
    }

    // merge decls (tag module)
    for (size_t j=0;j<sub.structs.count;j++) { sub.structs.items[j]->module = module_ns; sub.structs.items[j]->module_len = module_ns_len; structlist_push(&cu->arena, &out->structs, sub.structs.items[j]); }
    for (size_t j=0;j<sub.enums.count;j++) { sub.enums.items[j]->module = module_ns; sub.enums.items[j]->module_len = module_ns_len; enumlist_push(&cu->arena, &out->enums, sub.enums.items[j]); }
    for (size_t j=0;j<sub.funcs.count;j++) { sub.funcs.items[j]->module = module_ns; sub.funcs.items[j]->module_len = module_ns_len; funclist_push(&cu->arena, &out->funcs, sub.funcs.items[j]); }
    return true;
}

static bool cu_load_ex(CompileUnit *cu, const char *path, char **extra_sources, size_t extra_count, char **import_dirs, size_t import_dir_count) {
    if (!ensure_rl(path)) { diag_errorf(&cu->diag, "expected .rl source file: %s", path); return false; }
    for(size_t i=0;i<import_dir_count;i++) if(import_dirs[i]) strlist_push(&cu->import_dirs, import_dirs[i]);
    SrcBufs bufs; memset(&bufs,0,sizeof(bufs));
    Program prog; memset(&prog,0,sizeof(prog));
    for (size_t i=0;i<extra_count;i++) {
        if (!extra_sources[i]) continue;
        /* derive module namespace from crate dir name: .../<name>/src/lib.rl -> <name> */
        const char *p = extra_sources[i];
        const char *slash = strrchr(p,'/');
        char modbuf[256]; modbuf[0]=0; const char *modns=NULL; size_t modnslen=0;
        bool is_bind = (strstr(p, "/.relicc/cache/bind_") != NULL) || (strstr(p, "/bind/") != NULL) || (strstr(p, "\\.relicc\\cache\\bind_") != NULL);
        if (slash && !is_bind) {
            /* take parent dir name */
            char *dir = dirname_dup(p);
            char *base = strrchr(dir,'/');
            const char *bn = base ? base+1 : dir;
            /* if base is "src", go up one more */
            if (strcmp(bn, "src")==0) {
                char *dir2 = dirname_dup(dir);
                char *base2 = strrchr(dir2,'/');
                bn = base2 ? base2+1 : dir2;
                snprintf(modbuf,sizeof(modbuf),"%s",bn);
                free(dir2);
            } else {
                snprintf(modbuf,sizeof(modbuf),"%s",bn);
            }
            free(dir);
            modns = modbuf; modnslen = strlen(modbuf);
        } else if (is_bind) {
            modns = ""; modnslen = 0; /* C binds are global */
        }
        if (!parse_and_merge(cu, extra_sources[i], &prog, &bufs, modns, modnslen)) { for(size_t k=0;k<bufs.count;k++) free(bufs.items[k]); free(bufs.items); return false; }
    }
    if (!parse_and_merge(cu, path, &prog, &bufs, "", 0)) { for(size_t i=0;i<bufs.count;i++) free(bufs.items[i]); free(bufs.items); return false; }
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

static bool cu_load(CompileUnit *cu, const char *path) { return cu_load_ex(cu, path, NULL, 0, NULL, 0); }

typedef struct { char **items; size_t count; size_t cap; } ArgList;
static void arglist_push(ArgList *a, const char *s) {
    if (!s || !*s) return;
    if (a->count + 2 > a->cap) { size_t nc=a->cap?a->cap*2:16; char **ni=(char**)realloc(a->items,nc*sizeof(char*)); if(!ni) return; a->items=ni; a->cap=nc; }
    a->items[a->count++] = strdup(s);
    a->items[a->count] = NULL;
}
static void arglist_push_owned(ArgList *a, char *s) {
    if (!s || !*s) { free(s); return; }
    if (a->count + 2 > a->cap) { size_t nc=a->cap?a->cap*2:16; char **ni=(char**)realloc(a->items,nc*sizeof(char*)); if(!ni){ free(s); return; } a->items=ni; a->cap=nc; }
    a->items[a->count++] = s;
    a->items[a->count] = NULL;
}
static void arglist_free(ArgList *a) { for(size_t i=0;i<a->count;i++) free(a->items[i]); free(a->items); a->items=NULL; a->count=a->cap=0; }

static void push_words_from_string(ArgList *a, const char *s) {
    if (!s) return;
    const char *p = s;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char *start = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        size_t n = (size_t)(p - start);
        char *w = (char*)malloc(n+1); if(!w) return;
        memcpy(w,start,n); w[n]=0;
        arglist_push_owned(a,w);
    }
}
static char *run_capture(const char *cmd) { return plat_run_capture(cmd); }

static bool pkg_config_query(const char *pkg, bool cflags, ArgList *out) {
    const char *tool = getenv("PKG_CONFIG"); if (!tool || !*tool) tool = "pkg-config";
    char *tmp = plat_make_temp_path(".txt");
    if (!tmp) return false;
    char *const argv[] = { (char*)tool, (char*)(cflags?"--cflags":"--libs"), (char*)pkg, NULL };
    int rc = plat_run_argv_capture(argv, tmp);
    if (rc != 0) { plat_unlink(tmp); free(tmp); return false; }
    FILE *f = fopen(tmp, "rb");
    if (!f) { plat_unlink(tmp); free(tmp); return false; }
    char buf[8192]; size_t n = fread(buf,1,sizeof(buf)-1,f); buf[n]=0; fclose(f);
    plat_unlink(tmp); free(tmp);
    push_words_from_string(out, buf);
    return true;
}
static int cmd_bind(const char *header, const char *out_path, char **include_dirs, size_t include_dir_count);

static void ensure_dir(const char *path) {
    (void)plat_mkdir_p(path);
}

static char *manifest_cache_dir(const Manifest *m) {
    return path_join2(m->dir, ".relicc/cache");
}

static char *resolve_dep_path(const Manifest *m, const ManifestCDep *d) {
    if (!d->path) return NULL;
    if (d->path[0] == '/' || !m->dir) return strdup(d->path);
    return path_join2(m->dir, d->path);
}

static char *dep_cache_git_dir(const Manifest *m, const ManifestCDep *d) {
    char *base = path_join2(m->dir, ".relicc/deps/git");
    ensure_dir(base);
    /* simple name-based dir; good enough for MVP */
    char *p = path_join2(base, d->name);
    free(base);
    return p;
}

static bool ensure_git_dep(const Manifest *m, const ManifestCDep *d, char *out_dir, size_t outsz, char *err, size_t errsz) {
    char *dir = dep_cache_git_dir(m,d);
    if (!dir) { if(err&&errsz) snprintf(err,errsz,"oom"); return false; }
    if (!file_exists(dir)) {
        ensure_dir(dir);
        /* clone */
        char *const argv[] = { "git", "clone", "--depth", "1", (char*)d->git, dir, NULL };
        int rc = plat_run_process(argv);
        if (rc != 0) { if(err&&errsz) snprintf(err,errsz,"git clone failed for dependency '%s'", d->name); free(dir); return false; }
    }
    /* checkout rev/tag/branch if specified */
    const char *ref = d->rev ? d->rev : (d->tag ? d->tag : d->branch);
    if (ref && ref[0]) {
        /* run git -C dir fetch/checkout */
        char *const fetch[] = { "git", "-C", dir, "fetch", "--depth", "1", "origin", (char*)ref, NULL };
        (void)plat_run_process(fetch);
        char *const co[] = { "git", "-C", dir, "checkout", (char*)ref, NULL };
        int rc = plat_run_process(co);
        if (rc != 0) { if(err&&errsz) snprintf(err,errsz,"git checkout failed for dependency '%s' (%s)", d->name, ref); free(dir); return false; }
    }
    snprintf(out_dir, outsz, "%s", dir);
    free(dir);
    return true;
}

static char *crate_entry_path(const char *crate_dir) {
    /* prefer manifest entry, then src/lib.rl, then src/main.rl */
    char *mf = path_join2(crate_dir, "relic.toml");
    if (file_exists(mf)) {
        Manifest m; char em[256]; em[0]=0;
        if (manifest_load(mf, &m, em, sizeof(em))) {
            const char *ent = m.entry ? m.entry : "src/lib.rl";
            char *p = path_join2(crate_dir, ent);
            manifest_free(&m); free(mf);
            if (file_exists(p)) return p;
            free(p);
        } else {
            manifest_free(&m);
        }
    }
    free(mf);
    char *lib = path_join2(crate_dir, "src/lib.rl");
    if (file_exists(lib)) return lib;
    free(lib);
    char *mainp = path_join2(crate_dir, "src/main.rl");
    if (file_exists(mainp)) return mainp;
    free(mainp);
    return NULL;
}

/* Collect Relic crate dep sources recursively. */
static bool collect_relic_deps(const Manifest *m, ArgList *extra_sources, ArgList *import_dirs, StrList *seen, char *err, size_t errsz) {
    for (size_t i=0;i<m->c_dep_count;i++) {
        ManifestCDep *d = &m->c_deps[i];
        bool is_relic = (d->path || d->git || (d->kind && strcmp(d->kind,"relic")==0));
        if (!is_relic) continue;
        char depdir[4096]; depdir[0]=0;
        char *p = NULL;
        if (d->path) {
            p = resolve_dep_path(m,d);
            if (!p) { if(err&&errsz) snprintf(err,errsz,"bad path for dependency '%s'", d->name); return false; }
            snprintf(depdir,sizeof(depdir),"%s",p); free(p);
        } else if (d->git) {
            if (!ensure_git_dep(m,d,depdir,sizeof(depdir),err,errsz)) return false;
        } else {
            if (err&&errsz) snprintf(err,errsz,"relic dependency '%s' has no path/git", d->name);
            return false;
        }
        char *real = plat_realpath(depdir);
        if (strlist_has(seen, real?real:depdir)) { free(real); continue; }
        strlist_push(seen, real?real:depdir);
        free(real);

        /* load dep manifest (for transitive deps) */
        char *dmf = path_join2(depdir, "relic.toml");
        if (file_exists(dmf)) {
            Manifest dm; char em[256]; em[0]=0;
            if (manifest_load(dmf, &dm, em, sizeof(em))) {
                if (!collect_relic_deps(&dm, extra_sources, import_dirs, seen, err, errsz)) { manifest_free(&dm); free(dmf); return false; }
                manifest_free(&dm);
            }
        }
        free(dmf);

        /* add import dirs */
        arglist_push(import_dirs, depdir);
        char *dep_src = path_join2(depdir, "src");
        arglist_push(import_dirs, dep_src);
        free(dep_src);

        char *entry = crate_entry_path(depdir);
        if (!entry) { if(err&&errsz) snprintf(err,errsz,"cannot find crate entry for dependency '%s' (%s)", d->name, depdir); return false; }
        arglist_push(extra_sources, entry);
        free(entry);
    }
    return true;
}

static const char *default_registry_url(void) {
    const char *e = getenv("RELIC_REGISTRY");
    if (e && e[0]) return e;
    return "https://packages.relic-lang.org";
}

static char *json_get_string(const char *json, const char *key) {
    char pat[256]; snprintf(pat,sizeof(pat),"\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return NULL;
    p = strchr(p + strlen(pat), ':');
    if (!p) return NULL;
    p++;
    while (*p==' '||*p=='\t'||*p=='\n'||*p=='\r') p++;
    if (*p != '"') return NULL;
    p++;
    const char *e = strchr(p,'"');
    if (!e) return NULL;
    size_t n = (size_t)(e-p);
    char *out = (char*)malloc(n+1); if(!out) return NULL;
    memcpy(out,p,n); out[n]=0; return out;
}

static bool fetch_to_file(const char *url, const char *out_path) {
    char *const argv[] = { "curl", "-fsSL", "-o", (char*)out_path, (char*)url, NULL };
    return plat_run_process(argv) == 0;
}

static bool sha256_file_matches(const char *path, const char *expected) {
    if (!expected || !expected[0]) return true; /* no checksum provided */
    char *tmp = plat_make_temp_path(".sha");
    if (!tmp) return false;
    char cmd[2048];
    snprintf(cmd,sizeof(cmd),"sha256sum '%s' > '%s' 2>/dev/null", path, tmp);
    /* use sh -c for portability of redirect */
    char *const argv[] = { "sh", "-c", cmd, NULL };
    int rc = plat_run_process(argv);
    if (rc != 0) { plat_unlink(tmp); free(tmp); return true; /* sha256sum may be missing; don't hard-fail MVP */ }
    FILE *f=fopen(tmp,"rb"); if(!f){ plat_unlink(tmp); free(tmp); return false; }
    char buf[256]; size_t n=fread(buf,1,sizeof(buf)-1,f); buf[n]=0; fclose(f);
    plat_unlink(tmp); free(tmp);
    char got[256]; got[0]=0; sscanf(buf, "%255s", got);
    return strcmp(got, expected)==0;
}

static bool extract_archive(const char *archive, const char *out_dir) {
    char cmd[4096];
    snprintf(cmd,sizeof(cmd),"mkdir -p '%s' && tar -xf '%s' -C '%s' 2>/dev/null", out_dir, archive, out_dir);
    char *const argv[] = { "sh", "-c", cmd, NULL };
    if (plat_run_process(argv) == 0) return true;
    /* fallback unzip */
    snprintf(cmd,sizeof(cmd),"mkdir -p '%s' && unzip -oq '%s' -d '%s' 2>/dev/null", out_dir, archive, out_dir);
    char *const argv2[] = { "sh", "-c", cmd, NULL };
    return plat_run_process(argv2) == 0;
}

static char *official_cache_dir(const Manifest *m) {
    const char *home = getenv("HOME");
    if (home && home[0]) {
        char *base = path_join2(home, ".cache/relicc/packages");
        (void)plat_mkdir_p(base);
        return base;
    }
    return path_join2(m->dir, ".relicc/packages");
}

static const char *platform_target_name(void) {
#if defined(_WIN32)
    return "windows-x86_64";
#elif defined(__APPLE__)
  #if defined(__aarch64__)
    return "macos-aarch64";
  #else
    return "macos-x86_64";
  #endif
#else
  #if defined(__aarch64__)
    return "linux-aarch64";
  #else
    return "linux-x86_64";
  #endif
#endif
}

static bool install_official_dep(const Manifest *m, const ManifestCDep *d, const char *target, char *out_dir, size_t outsz, char *err, size_t errsz) {
    const char *reg = (m->registry && m->registry[0]) ? m->registry : default_registry_url();
    const char *ver = (d->version && d->version[0] && strcmp(d->version,"*")!=0) ? d->version : "latest";
    const char *tgt = (target && target[0] && strcmp(target,"native")!=0 && strcmp(target,"c")!=0) ? target : platform_target_name();
    char url[2048];
    snprintf(url,sizeof(url),"%s/v1/packages/%s/%s/resolve?target=%s", reg, d->name, ver, tgt);
    char *tmp = plat_make_temp_path(".json");
    if (!tmp) { if(err&&errsz) snprintf(err,errsz,"temp file failed"); return false; }
    if (!fetch_to_file(url, tmp)) { if(err&&errsz) snprintf(err,errsz,"failed to query registry: %s", url); plat_unlink(tmp); free(tmp); return false; }
    FILE *f=fopen(tmp,"rb"); if(!f){ if(err&&errsz) snprintf(err,errsz,"cannot read registry response"); plat_unlink(tmp); free(tmp); return false; }
    fseek(f,0,SEEK_END); long sz=ftell(f); fseek(f,0,SEEK_SET);
    char *json=(char*)malloc((size_t)sz+1); if(!json){ fclose(f); plat_unlink(tmp); free(tmp); return false; }
    fread(json,1,(size_t)sz,f); json[sz]=0; fclose(f); plat_unlink(tmp); free(tmp);
    char *art_url = json_get_string(json, "url");
    char *sha = json_get_string(json, "sha256");
    free(json);
    if (!art_url) { if(err&&errsz) snprintf(err,errsz,"registry response missing 'url' for %s", d->name); free(sha); return false; }
    char *cache = official_cache_dir(m);
    char pkgdir[1024]; snprintf(pkgdir,sizeof(pkgdir),"%s/%s/%s", cache, d->name, ver);
    (void)plat_mkdir_p(pkgdir);
    char *archive = plat_make_temp_path(".pkg");
    if (!archive) { free(cache); free(art_url); free(sha); if(err&&errsz) snprintf(err,errsz,"temp file failed"); return false; }
    if (!fetch_to_file(art_url, archive)) { if(err&&errsz) snprintf(err,errsz,"failed to download package: %s", art_url); plat_unlink(archive); free(archive); free(cache); free(art_url); free(sha); return false; }
    if (!sha256_file_matches(archive, sha)) { if(err&&errsz) snprintf(err,errsz,"sha256 mismatch for %s", d->name); plat_unlink(archive); free(archive); free(cache); free(art_url); free(sha); return false; }
    if (!extract_archive(archive, pkgdir)) { if(err&&errsz) snprintf(err,errsz,"failed to extract package for %s", d->name); plat_unlink(archive); free(archive); free(cache); free(art_url); free(sha); return false; }
    plat_unlink(archive); free(archive); free(cache); free(art_url); free(sha);
    snprintf(out_dir,outsz,"%s",pkgdir);
    return true;
}

static void apply_official_package(const char *pkgdir, ManifestCDep *d, ArgList *cc_args, ArgList *link_args, ArgList *bind_sources) {
    /* include/ */
    char *inc = path_join2(pkgdir, "include");
    if (file_exists(inc)) { char buf[1200]; snprintf(buf,sizeof(buf),"-I%s", inc); arglist_push(cc_args, buf); }
    free(inc);
    /* lib/ */
    char *lib = path_join2(pkgdir, "lib");
    if (file_exists(lib)) { char buf[1200]; snprintf(buf,sizeof(buf),"-L%s", lib); arglist_push(link_args, buf); }
    free(lib);
    /* bind .rl files */
    char *binddir = path_join2(pkgdir, "bind");
    /* if no bind dir, try package root */
    const char *bd = file_exists(binddir) ? binddir : pkgdir;
    /* pick bind/<name>.rl or any *.rl in bind dir */
    char guess[1024]; snprintf(guess,sizeof(guess),"%s/%s.rl", bd, d->name);
    if (file_exists(guess)) { arglist_push(bind_sources, guess); fprintf(stderr, "relicc: note: using official bind %s\n", guess); }
    else {
        /* try first .rl in dir via shell ls - not portable; just try common names */
        char g2[1024]; snprintf(g2,sizeof(g2),"%s/bind.rl", bd);
        if (file_exists(g2)) { arglist_push(bind_sources, g2); fprintf(stderr, "relicc: note: using official bind %s\n", g2); }
        else { fprintf(stderr, "relicc: note: no bind found in %s\n", bd); }
    }
    /* add link flags */
    char lbuf[1200]; snprintf(lbuf,sizeof(lbuf),"-l%s", d->name); arglist_push(link_args, lbuf);
    if (bd == binddir) free(binddir);
    /* link name default */
    if (d->link.count == 0) manifest_strlist_push(&d->link, d->name);
}

static bool should_try_official(const ManifestCDep *d) {
    const char *s = d->source ? d->source : "auto";
    return strcmp(s, "official")==0 || strcmp(s, "auto")==0;
}
static bool source_is_official_only(const ManifestCDep *d) {
    return d->source && strcmp(d->source, "official")==0;
}

/* Resolve deps into args and generate bind files. Returns false on hard error. */
static bool manifest_prepare_cdeps(const Manifest *m, ArgList *cc_args, ArgList *link_args, ArgList *bind_sources, ArgList *shim_c_files, char *err, size_t errsz) {
    (void)link_args;
    for (size_t i=0;i<m->c_dep_count;i++) {
        ManifestCDep *d = &m->c_deps[i];
        bool is_relic = (d->path || d->git || (d->kind && strcmp(d->kind,"relic")==0));
        if (is_relic) continue; /* relic crates handled separately */
        if (d->resolved_path && d->resolved_path[0]) continue; /* resolved by pkg module */

        /* official-only: install and apply */
        if (source_is_official_only(d)) {
            char pkgdir[4096]; pkgdir[0]=0;
            if (!install_official_dep(m, d, m->target?m->target:"linux-x86_64", pkgdir, sizeof(pkgdir), err, errsz)) return false;
            apply_official_package(pkgdir, d, cc_args, link_args, bind_sources);
            continue;
        }

        ArgList pkg_cflags; memset(&pkg_cflags,0,sizeof(pkg_cflags));
        ArgList pkg_libs; memset(&pkg_libs,0,sizeof(pkg_libs));
        bool pkg_ok = true;
        bool tried_pkg = false;
        if (d->pkg_config && d->pkg_config[0]) {
            tried_pkg = true;
            if (!pkg_config_query(d->pkg_config, true, &pkg_cflags) || !pkg_config_query(d->pkg_config, false, &pkg_libs)) {
                pkg_ok = false;
            }
        }
        /* If no system integration info is provided and source allows official, try official package. */
        bool has_system_hints = (d->pkg_config && d->pkg_config[0]) || d->header || d->headers.count>0 || d->link.count>0 || d->include_dirs.count>0 || d->lib_dirs.count>0;
        if (!has_system_hints && should_try_official(d)) {
            char pkgdir[4096]; pkgdir[0]=0;
            char oerr[512]; oerr[0]=0;
            if (install_official_dep(m, d, m->target?m->target:"linux-x86_64", pkgdir, sizeof(pkgdir), oerr, sizeof(oerr))) {
                arglist_free(&pkg_cflags); arglist_free(&pkg_libs);
                apply_official_package(pkgdir, d, cc_args, link_args, bind_sources);
                continue;
            }
            /* if auto and official failed, fall back to normal (may fail later) */
            if (source_is_official_only(d)) {
                if (err&&errsz) snprintf(err,errsz,"official package resolve failed for '%s': %s", d->name, oerr[0]?oerr:"unknown error");
                arglist_free(&pkg_cflags); arglist_free(&pkg_libs);
                return false;
            }
        }
        if (tried_pkg && !pkg_ok) {
            if (should_try_official(d)) {
                char pkgdir[4096]; pkgdir[0]=0;
                char oerr[512]; oerr[0]=0;
                if (install_official_dep(m, d, m->target?m->target:"linux-x86_64", pkgdir, sizeof(pkgdir), oerr, sizeof(oerr))) {
                    arglist_free(&pkg_cflags); arglist_free(&pkg_libs);
                    apply_official_package(pkgdir, d, cc_args, link_args, bind_sources);
                    continue;
                }
                if (err&&errsz) snprintf(err,errsz,"pkg-config failed for '%s' and official fallback failed: %s", d->pkg_config, oerr[0]?oerr:"unknown error");
            } else {
                if (err&&errsz) snprintf(err,errsz,"pkg-config --cflags/libs failed for '%s'", d->pkg_config);
            }
            arglist_free(&pkg_cflags); arglist_free(&pkg_libs);
            return false;
        }
        /* include dirs */
        for(size_t j=0;j<d->include_dirs.count;j++){
            const char *inc=d->include_dirs.items[j];
            char buf[1200];
            if (inc[0]=='/' || !m->dir) snprintf(buf,sizeof(buf),"-I%s",inc);
            else { char *rp=path_join2(m->dir,inc); snprintf(buf,sizeof(buf),"-I%s",rp); free(rp); }
            arglist_push(cc_args,buf);
        }
        /* pkg-config cflags (may include -I/-D etc) */
        for(size_t j=0;j<pkg_cflags.count;j++) arglist_push(cc_args,pkg_cflags.items[j]);
        for(size_t j=0;j<d->cflags.count;j++) arglist_push(cc_args,d->cflags.items[j]);

        /* lib dirs */
        for(size_t j=0;j<d->lib_dirs.count;j++){
            const char *ld=d->lib_dirs.items[j];
            char buf[1200];
            if (ld[0]=='/' || !m->dir) snprintf(buf,sizeof(buf),"-L%s",ld);
            else { char *rp=path_join2(m->dir,ld); snprintf(buf,sizeof(buf),"-L%s",rp); free(rp); }
            arglist_push(link_args,buf);
        }
        /* libs */
        for(size_t j=0;j<d->link.count;j++){ char buf[1024]; snprintf(buf,sizeof(buf),"-l%s",d->link.items[j]); arglist_push(link_args,buf); }
        /* pkg-config libs */
        for(size_t j=0;j<pkg_libs.count;j++) arglist_push(link_args,pkg_libs.items[j]);
        for(size_t j=0;j<d->ldflags.count;j++) arglist_push(link_args,d->ldflags.items[j]);

        /* auto-bind headers */
        {
            /* collect header list (headers[] or legacy header) */
            size_t hcount = d->headers.count;
            const char *single = (hcount==0 && d->header && d->header[0]) ? d->header : NULL;
            if (hcount > 0 || single) {
                char *cache = manifest_cache_dir(m);
                ensure_dir(cache);
                ArgList incs; memset(&incs,0,sizeof(incs));
                for(size_t j=0;j<d->include_dirs.count;j++) {
                    const char *inc = d->include_dirs.items[j];
                    if (inc[0] == '/' || !m->dir) arglist_push(&incs, inc);
                    else { char *p = path_join2(m->dir, inc); arglist_push_owned(&incs, p); }
                }
                for(size_t j=0;j<pkg_cflags.count;j++) {
                    if (strncmp(pkg_cflags.items[j], "-I", 2)==0 && pkg_cflags.items[j][2]) arglist_push(&incs, pkg_cflags.items[j]+2);
                }
                for (size_t hi=0; hi < (hcount>0?hcount:1); hi++) {
                    const char *hdr = (hcount>0) ? d->headers.items[hi] : single;
                    if (!hdr || !hdr[0]) continue;
                    char namebuf[512];
                    if (hcount > 1) snprintf(namebuf,sizeof(namebuf),"%s/bind_%s_%zu.rl", cache, d->name, hi);
                    else snprintf(namebuf,sizeof(namebuf),"%s/bind_%s.rl", cache, d->name);
                    char *header_path = NULL;
                    if (hdr[0] == '/' || !m->dir) {
                        header_path = strdup(hdr);
                    } else {
                        char *rel = path_join2(m->dir, hdr);
                        if (rel && file_exists(rel)) header_path = rel;
                        else { free(rel); header_path = strdup(hdr); }
                    }
                    int brc = cmd_bind(header_path, namebuf, incs.items, incs.count);
                    if (brc != 0) {
                        bool recovered = false;
                        if (should_try_official(d)) {
                            char pkgdir[4096]; pkgdir[0]=0; char oerr[512]; oerr[0]=0;
                            if (install_official_dep(m, d, m->target?m->target:"linux-x86_64", pkgdir, sizeof(pkgdir), oerr, sizeof(oerr))) {
                                apply_official_package(pkgdir, d, cc_args, link_args, bind_sources);
                                recovered = true;
                                fprintf(stderr, "relicc: note: system bind failed for '%s', used official package fallback\n", d->name);
                            } else {
                                fprintf(stderr, "relicc: note: official fallback unavailable for '%s': %s\n", d->name, oerr[0]?oerr:"unknown");
                            }
                        }
                        if (!recovered) { if(err&&errsz) snprintf(err,errsz,"bind failed for dependency '%s' (header %s)", d->name, hdr); free(header_path); free(cache); arglist_free(&incs); arglist_free(&pkg_cflags); arglist_free(&pkg_libs); return false; }
                        free(header_path);
                        /* skip adding failed bind output */
                        continue;
                    }
                    free(header_path);
                    arglist_push(bind_sources, namebuf);
                    char shim[1024]; snprintf(shim,sizeof(shim),"%s.shim.c", namebuf);
                    if (file_exists(shim)) arglist_push(shim_c_files, shim);
                }
                arglist_free(&incs);
                free(cache);
            }
        }
        arglist_free(&pkg_cflags); arglist_free(&pkg_libs);
    }
    return true;
}

typedef struct {
    Manifest manifest;
    bool has_manifest;
    ArgList cc_args;
    ArgList link_args;
    ArgList bind_sources;
    ArgList shim_c_files;
    ArgList import_dirs;
} ProjectCtx;

static void project_ctx_free(ProjectCtx *p) {
    if (p->has_manifest) manifest_free(&p->manifest);
    arglist_free(&p->cc_args); arglist_free(&p->link_args); arglist_free(&p->bind_sources); arglist_free(&p->shim_c_files); arglist_free(&p->import_dirs);
}

static void write_lockfile(const Manifest *m) {
    if (!m || !m->dir) return;
    char *p = path_join2(m->dir, "relic.lock");
    FILE *f = fopen(p, "w");
    if (!f) { free(p); return; }
    fprintf(f, "# relic.lock (generated)\n");
    for (size_t i=0;i<m->c_dep_count;i++) {
        ManifestCDep *d = &m->c_deps[i];
        const char *src = d->source ? d->source : ( (d->path||d->git) ? "relic" : "auto");
        fprintf(f, "\n[[dependency]]\n");
        fprintf(f, "name = \"%s\"\n", d->name);
        if (d->version) fprintf(f, "version = \"%s\"\n", d->version);
        fprintf(f, "source = \"%s\"\n", src);
        if (d->path) fprintf(f, "path = \"%s\"\n", d->path);
        if (d->git) fprintf(f, "git = \"%s\"\n", d->git);
        if (d->rev) fprintf(f, "rev = \"%s\"\n", d->rev);
        if (d->tag) fprintf(f, "tag = \"%s\"\n", d->tag);
        if (d->branch) fprintf(f, "branch = \"%s\"\n", d->branch);
    }
    fclose(f);
    free(p);
}

static bool project_ctx_load(ProjectCtx *p, const char *start_dir, bool required, char *err, size_t errsz) {
    memset(p,0,sizeof(*p));
    char *m = manifest_find(start_dir);
    if (!m) {
        if (required) { if(err&&errsz) snprintf(err,errsz,"relic.toml not found"); return false; }
        return true;
    }
    char emsg[512]; emsg[0]=0;
    if (!manifest_load(m, &p->manifest, emsg, sizeof(emsg))) {
        if(err&&errsz) snprintf(err,errsz,"%s",emsg[0]?emsg:"failed to load manifest");
        free(m); return false;
    }
    free(m);
    p->has_manifest = true;
    if (!pkg_prepare_manifest(&p->manifest, (PkgStrList*)&p->cc_args, (PkgStrList*)&p->link_args, (PkgStrList*)&p->bind_sources, (PkgStrList*)&p->shim_c_files, err, errsz)) return false;
    /* make resolved registry package modules discoverable by import name */
    for(size_t i=0;i<p->manifest.c_dep_count;i++){ ManifestCDep*d=&p->manifest.c_deps[i]; if(d->resolved_path && d->resolved_path[0]){ arglist_push(&p->import_dirs, d->resolved_path); char *bd = path_join2(d->resolved_path, "bind"); if(file_exists(bd)) arglist_push(&p->import_dirs, bd); free(bd); } }
    if (!manifest_prepare_cdeps(&p->manifest, &p->cc_args, &p->link_args, &p->bind_sources, &p->shim_c_files, err, errsz)) return false;
    {
        StrList seen; memset(&seen,0,sizeof(seen));
        ArgList relic_sources; memset(&relic_sources,0,sizeof(relic_sources));
        if (!collect_relic_deps(&p->manifest, &relic_sources, &p->import_dirs, &seen, err, errsz)) { arglist_free(&relic_sources); for(size_t i=0;i<seen.count;i++) free(seen.items[i]); free(seen.items); return false; }
        for(size_t i=0;i<relic_sources.count;i++) arglist_push(&p->bind_sources, relic_sources.items[i]);
        arglist_free(&relic_sources);
        for(size_t i=0;i<seen.count;i++) free(seen.items[i]); free(seen.items);
    }
    return true;
}

static char *default_project_output(const Manifest *m) {
    const char *name = (m && m->name && m->name[0]) ? m->name : "app";
    const char *dir = (m && m->dir) ? m->dir : ".";
    char *builddir = path_join2(dir, "build");
    ensure_dir(builddir);
    const char *exe = plat_exe_suffix();
    size_t n = strlen(name) + strlen(exe) + 1;
    char *namex = (char*)malloc(n);
    if (!namex) { free(builddir); return NULL; }
    snprintf(namex,n,"%s%s",name,exe);
    char *out = path_join2(builddir, namex);
    free(namex);
    free(builddir);
    return out;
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


static int run_process(char *const argv[]) { return plat_run_process(argv); }



static char *make_temp_path(const char *suffix) { return plat_make_temp_path(suffix); }

typedef struct {
    const char *input;
    const char *output;
    const char *target; /* native|c */
    const char *cc;
    char **extra_sources; size_t extra_source_count;
    char **extra_cc_args; size_t extra_cc_arg_count;   /* both compile+link */
    char **extra_link_args; size_t extra_link_arg_count; /* link only */
    char **shim_c_files; size_t shim_c_file_count; /* generated C shims to compile/link */
    char **import_dirs; size_t import_dir_count;
} BuildOpts;

static void ensure_parent_dir(const char *path) {
    char *d = dirname_dup(path);
    if (!d) return;
    if (strcmp(d, ".") != 0) { (void)plat_mkdir_p(d); }
    free(d);
}

static int cmd_build_opts(const BuildOpts *opt) {
    const char *path = opt->input;
    const char *out_path = opt->output;
    const char *target = opt->target;
    const char *cc = (opt->cc && opt->cc[0]) ? opt->cc : (getenv("CC") && getenv("CC")[0] ? getenv("CC") : "cc");
    if (!out_path) { fprintf(stderr, "relicc: error: build requires -o <output>\n"); return 1; }
    ensure_parent_dir(out_path);
    CompileUnit cu; cu_init(&cu,path);
    bool ok=cu_load_ex(&cu, path, opt->extra_sources, opt->extra_source_count, opt->import_dirs, opt->import_dir_count); int rc=1;
    if (ok) {
        if (target && strcmp(target,"c")==0) {
            char *cpath = make_temp_path(".c");
            if(!cpath){ fprintf(stderr,"relicc: error: failed to create temp file\n"); cu_free(&cu); return 1; }
            rc = write_c(&cu, cpath);
            if (rc==0) {
                ArgList a; memset(&a,0,sizeof(a));
                arglist_push(&a, cc);
                arglist_push(&a, "-O2"); arglist_push(&a, "-pipe");
                for(size_t i=0;i<opt->extra_cc_arg_count;i++) arglist_push(&a,opt->extra_cc_args[i]);
                arglist_push(&a, "-o"); arglist_push(&a, out_path); arglist_push(&a, cpath);
                for(size_t i=0;i<opt->shim_c_file_count;i++) if(opt->shim_c_files[i]) arglist_push(&a,opt->shim_c_files[i]);
                for(size_t i=0;i<opt->extra_link_arg_count;i++) arglist_push(&a,opt->extra_link_args[i]);
                rc=run_process(a.items);
                if(rc!=0) fprintf(stderr,"relicc: error: C compile/link failed (cc exit %d)\n", rc);
                arglist_free(&a);
            }
            plat_unlink(cpath); free(cpath);
        } else {
            if (has_unsupported_extern_aggregate_abi(&cu.prog, path)) { cu_free(&cu); return 1; }
            if (has_unsupported_native_call_arity(&cu.irgen.ir, path)) { cu_free(&cu); return 1; }
            char *asm_path = make_temp_path(".s");
            if(!asm_path){ fprintf(stderr,"relicc: error: failed to create temp file\n"); cu_free(&cu); return 1; }
            rc = write_asm(&cu, asm_path);
            if (rc==0) {
                ArgList a; memset(&a,0,sizeof(a));
                arglist_push(&a, cc);
                arglist_push(&a, "-no-pie");
                for(size_t i=0;i<opt->extra_cc_arg_count;i++) arglist_push(&a,opt->extra_cc_args[i]);
                arglist_push(&a, "-o"); arglist_push(&a, out_path); arglist_push(&a, asm_path);
                for(size_t i=0;i<opt->shim_c_file_count;i++) if(opt->shim_c_files[i]) arglist_push(&a,opt->shim_c_files[i]);
                for(size_t i=0;i<opt->extra_link_arg_count;i++) arglist_push(&a,opt->extra_link_args[i]);
                rc=run_process(a.items);
                if(rc!=0) fprintf(stderr,"relicc: error: linker/assembler failed (cc exit %d)\n", rc);
                arglist_free(&a);
            }
            plat_unlink(asm_path); free(asm_path);
        }
    }
    cu_free(&cu); return rc;
}

static int cmd_build(const char *path, const char *out_path, const char *target) {
    BuildOpts opt; memset(&opt,0,sizeof(opt));
    opt.input=path; opt.output=out_path; opt.target=target; opt.cc="cc";
    return cmd_build_opts(&opt);
}

static int cmd_run_opts(const BuildOpts *base) {
    const char *suf = plat_exe_suffix();
    char suffix[32]; snprintf(suffix,sizeof(suffix),"%s", (suf && suf[0]) ? suf : ".out");
    char *bin = make_temp_path(suffix); if(!bin){ fprintf(stderr,"relicc: error: failed to create temp file\n"); return 1; }
    BuildOpts opt = *base;
    opt.output = bin;
    int rc = cmd_build_opts(&opt);
    if (rc==0) { char *argv[]={bin,NULL}; rc=run_process(argv); }
    plat_unlink(bin); free(bin); return rc;
}

static int cmd_run(const char *path, const char *target) {
    BuildOpts opt; memset(&opt,0,sizeof(opt));
    opt.input=path; opt.target=target; opt.cc="cc";
    return cmd_run_opts(&opt);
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

static int cmd_bind(const char *header, const char *out_path, char **include_dirs, size_t include_dir_count) {
    /* Run clang AST dump via argv (cross-platform) and capture stdout to temp file. */
    char *tmp_json = make_temp_path(".json");
    if (!tmp_json) { fprintf(stderr, "relicc: error: failed to create temp file for bind\n"); return 1; }
    ArgList argv; memset(&argv,0,sizeof(argv));
    const char *clang = getenv("CLANG"); if (!clang || !*clang) clang = "clang";
    arglist_push(&argv, clang);
    arglist_push(&argv, "-Xclang"); arglist_push(&argv, "-ast-dump=json");
    arglist_push(&argv, "-fsyntax-only");
    for (size_t i=0; i<include_dir_count; i++) { arglist_push(&argv, "-I"); arglist_push(&argv, include_dirs[i]); }
    arglist_push(&argv, header);
    int prc = plat_run_argv_capture(argv.items, tmp_json);
    arglist_free(&argv);
    /* read all */
    FILE *p = fopen(tmp_json, "rb");
    char *buf=NULL; size_t cap=0, len=0; int ch;
    if (p) {
        while ((ch=fgetc(p))!=EOF) { if (len+2>cap){ cap=cap?cap*2:4096; buf=(char*)realloc(buf,cap); if(!buf){fclose(p); p=NULL; break;} } buf[len++]=(char)ch; }
        if (p) fclose(p);
    }
    if (buf) buf[len]=0;
    plat_unlink(tmp_json);
    free(tmp_json);
    if (prc != 0 && (!buf || len == 0)) {
        fprintf(stderr, "relicc: error: bind failed for header '%s' (clang exit %d, no AST). Check header name/include paths/pkg-config.\n", header, prc);
        free(buf);
        return 1;
    }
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
static bool has_flag(int argc, char **argv, const char *name) {
    for (int i=1;i<argc;i++) if (strcmp(argv[i], name)==0) return true;
    return false;
}
static const char *get_flag_any(int argc, char **argv, const char *name, const char *name2) {
    const char *v = get_flag(argc,argv,name); if (v) return v; return name2?get_flag(argc,argv,name2):NULL;
}

static void collect_flag_values(int argc, char **argv, const char *name, ArgList *out) {
    for (int i=1;i<argc-1;i++) if (strcmp(argv[i], name)==0) arglist_push(out, argv[i+1]);
}

static int cmd_init(int argc, char **argv) {
    const char *name = (argc >= 3 && argv[2][0] != '-') ? argv[2] : "app";
    if (file_exists("relic.toml")) { fprintf(stderr, "relicc: error: relic.toml already exists\n"); return 1; }
    ensure_dir("src");
    if (!file_exists("src/main.rl")) {
        FILE *f = fopen("src/main.rl", "w");
        if (!f) { fprintf(stderr, "relicc: error: cannot create src/main.rl\n"); return 1; }
        fprintf(f, "i32 main() {\n    0\n}\n");
        fclose(f);
    }
    Manifest m; manifest_init(&m);
    m.path = strdup("relic.toml"); m.dir = strdup(".");
    m.name = strdup(name); m.version = strdup("0.1.0"); m.type = strdup("bin");
    m.entry = strdup("src/main.rl"); m.target = strdup("native"); m.cc = strdup("cc");
    char err[512]; err[0]=0;
    if (!manifest_save(&m, err, sizeof(err))) { fprintf(stderr, "relicc: error: %s\n", err); manifest_free(&m); return 1; }
    manifest_free(&m);
    printf("Initialized Relic project '%s'\n", name);
    return 0;
}

static int cmd_add(int argc, char **argv) {
    /* relicc add <name> [--header H] [--link L] [--pkg-config P] [-I dir] [-L dir]
       relicc add c <name> ... (compat) */
    if (argc < 3) {
        fprintf(stderr, "relicc: error: usage: relicc add <name> [--header H] [--link L] [--pkg-config P] [-I dir] [-L dir]\n");
        return 1;
    }
    const char *name = NULL;
    const char *ver_arg = NULL;
    int argi = 2;
    if (strcmp(argv[2], "c") == 0) {
        if (argc < 4) { fprintf(stderr, "relicc: error: usage: relicc add c <name> [...]\n"); return 1; }
        name = argv[3]; argi = 4;
    } else {
        name = argv[2]; argi = 3;
    }
    /* support: relicc add raylib@5.0  or  relicc add raylib 5.0 */
    char namebuf2[256]; namebuf2[0]=0;
    const char *at = strchr(name, '@');
    if (at && at != name && at[1]) {
        size_t nl = (size_t)(at - name);
        if (nl < sizeof(namebuf2)) { memcpy(namebuf2, name, nl); namebuf2[nl]=0; name = namebuf2; ver_arg = at+1; }
    } else if (argi < argc && argv[argi][0] != '-') {
        /* next positional could be version */
        char c = argv[argi][0];
        if (isdigit((unsigned char)c) || c=='*' || c=='^' || c=='~') { ver_arg = argv[argi]; argi++; }
    }
    char *mfp = manifest_find(".");
    Manifest m; bool loaded=false;
    if (mfp) {
        char err[512]; err[0]=0;
        if (!manifest_load(mfp,&m,err,sizeof(err))) { fprintf(stderr,"relicc: error: %s\n", err); free(mfp); return 1; }
        loaded=true;
    } else {
        /* create minimal manifest in cwd */
        mfp = strdup("relic.toml");
        manifest_init(&m);
        m.path = strdup(mfp);
        m.dir = strdup(".");
        m.name = strdup("app");
        m.version = strdup("0.1.0");
        m.type = strdup("bin");
        m.entry = strdup("src/main.rl");
        m.target = strdup("native");
        m.cc = strdup("cc");
        loaded=true;
    }
    ManifestCDep *d = manifest_get_or_add_cdep(&m, name);
    if (!d) { fprintf(stderr,"relicc: error: out of memory\n"); if(loaded) manifest_free(&m); free(mfp); return 1; }
    const char *pkg = get_flag_any(argc,argv,"--pkg-config","--pkgconfig");
    const char *link = get_flag_any(argc,argv,"--link","-l");
    const char *pathdep = get_flag_any(argc,argv,"--path",NULL);
    const char *gitdep = get_flag_any(argc,argv,"--git",NULL);
    const char *rev = get_flag_any(argc,argv,"--rev",NULL);
    const char *tag = get_flag_any(argc,argv,"--tag",NULL);
    const char *branch = get_flag_any(argc,argv,"--branch",NULL);
    const char *source = get_flag_any(argc,argv,"--source",NULL);
    /* collect repeated --header */
    for (int i=argi;i<argc-1;i++) {
        if (strcmp(argv[i],"--header")==0) {
            manifest_strlist_push(&d->headers, argv[i+1]);
            free(d->header); d->header=strdup(argv[i+1]);
        }
    }
    if (pkg) { free(d->pkg_config); d->pkg_config=strdup(pkg); }
    if (link) manifest_strlist_push(&d->link, link);
    if (pathdep) { free(d->path); d->path=strdup(pathdep); free(d->kind); d->kind=strdup("relic"); }
    if (gitdep) { free(d->git); d->git=strdup(gitdep); free(d->kind); d->kind=strdup("relic"); }
    if (rev) { free(d->rev); d->rev=strdup(rev); }
    if (tag) { free(d->tag); d->tag=strdup(tag); }
    if (branch) { free(d->branch); d->branch=strdup(branch); }
    if (source) { free(d->source); d->source=strdup(source); }

    /* smart defaults: "relicc add raylib" -> pkg-config + header guess (C/system dep) */
    bool is_relic = (d->path || d->git || (d->kind && strcmp(d->kind,"relic")==0));
    bool explicit_official = (d->source && strcmp(d->source,"official")==0);
    if (!is_relic && !explicit_official && !d->pkg_config && d->headers.count==0 && d->link.count==0 && d->include_dirs.count==0 && d->lib_dirs.count==0) {
        d->pkg_config = strdup(name);
        char h[512]; snprintf(h,sizeof(h),"%s.h", name);
        d->header = strdup(h);
        manifest_strlist_push(&d->headers, h);
        if (!d->kind) d->kind = strdup("c");
    } else if (!is_relic) {
        if (!d->header && d->pkg_config && d->headers.count==0) {
            char h[512]; snprintf(h,sizeof(h),"%s.h", name);
            d->header = strdup(h);
            manifest_strlist_push(&d->headers, h);
        }
        if (!d->kind) d->kind = strdup("c");
    }
    if (ver_arg) { free(d->version); d->version = strdup(ver_arg); }
    /* collect repeated -I / -L */
    for (int i=argi;i<argc-1;i++) {
        if (strcmp(argv[i],"-I")==0 || strcmp(argv[i],"--include-dir")==0) manifest_strlist_push(&d->include_dirs, argv[i+1]);
        if (strcmp(argv[i],"-L")==0 || strcmp(argv[i],"--lib-dir")==0) manifest_strlist_push(&d->lib_dirs, argv[i+1]);
        if (strcmp(argv[i],"--link")==0 || strcmp(argv[i],"-l")==0) manifest_strlist_push(&d->link, argv[i+1]);
    }
    char err[512]; err[0]=0;
    if (!manifest_save(&m, err, sizeof(err))) { fprintf(stderr,"relicc: error: %s\n", err); manifest_free(&m); free(mfp); return 1; }
    if (d->path || d->git || (d->kind && strcmp(d->kind,"relic")==0))
        printf("Added dependency '%s' to %s\n", name, m.path);
    else
        printf("Added C dependency '%s' to %s\n", name, m.path);
    manifest_free(&m); free(mfp);
    return 0;
}

static int cmd_build_project_or_file(int argc, char **argv, bool run_mode) {
    const char *outp = get_flag(argc, argv, "-o");
    const char *target_cli = get_flag(argc, argv, "--target");
    const char *input = NULL;
    for (int i=2;i<argc;i++) {
        if (argv[i][0]=='-') { /* skip flag value if known */ if ((strcmp(argv[i],"-o")==0||strcmp(argv[i],"--target")==0) && i+1<argc) i++; continue; }
        input = argv[i]; break;
    }
    /* If input is a .rl file, keep old behavior but also load manifest for link flags if present. */
    ProjectCtx ctx; char err[512]; err[0]=0;
    if (input && ensure_rl(input)) {
        /* load manifest from input dir if exists, but not required */
        char *dir = dirname_dup(input);
        if (!project_ctx_load(&ctx, dir, false, err, sizeof(err))) { fprintf(stderr,"relicc: error: %s\n", err); free(dir); return 1; }
        free(dir);
        BuildOpts opt; memset(&opt,0,sizeof(opt));
        opt.input=input; opt.output=outp; opt.target=target_cli ? target_cli : (ctx.has_manifest?ctx.manifest.target:NULL);
        opt.cc = (ctx.has_manifest && ctx.manifest.cc) ? ctx.manifest.cc : "cc";
        opt.extra_sources = ctx.bind_sources.items; opt.extra_source_count = ctx.bind_sources.count;
        opt.extra_cc_args = ctx.cc_args.items; opt.extra_cc_arg_count = ctx.cc_args.count;
        opt.extra_link_args = ctx.link_args.items; opt.extra_link_arg_count = ctx.link_args.count;
        opt.shim_c_files = ctx.shim_c_files.items; opt.shim_c_file_count = ctx.shim_c_files.count;
        opt.import_dirs = ctx.import_dirs.items; opt.import_dir_count = ctx.import_dirs.count;
        if (run_mode) { int rc = cmd_run_opts(&opt); project_ctx_free(&ctx); return rc; }
        if (!outp) { fprintf(stderr,"relicc: error: build requires -o <output>\n"); project_ctx_free(&ctx); return 1; }
        int rc = cmd_build_opts(&opt); project_ctx_free(&ctx); return rc;
    }

    /* project mode */
    if (!project_ctx_load(&ctx, ".", true, err, sizeof(err))) {
        /* fallback to src/main.rl for backward compat */
        if (file_exists("src/main.rl")) {
            memset(&ctx,0,sizeof(ctx));
            BuildOpts opt; memset(&opt,0,sizeof(opt)); opt.input="src/main.rl"; opt.output=outp; opt.target=target_cli; opt.cc="cc";
            if (run_mode) return cmd_run_opts(&opt);
            if (!outp) { fprintf(stderr,"relicc: error: build requires -o <output>\n"); return 1; }
            return cmd_build_opts(&opt);
        }
        fprintf(stderr,"relicc: error: %s\n", err[0]?err:"no input file and no relic.toml found");
        return 1;
    }
    /* manifest project */
    const char *entry = ctx.manifest.entry ? ctx.manifest.entry : "src/main.rl";
    char *entry_path = path_join2(ctx.manifest.dir, entry);
    char *out_owned = NULL;
    if (!outp && !run_mode) { out_owned = default_project_output(&ctx.manifest); outp = out_owned; }
    BuildOpts opt; memset(&opt,0,sizeof(opt));
    opt.input = entry_path;
    opt.output = outp;
    opt.target = target_cli ? target_cli : ctx.manifest.target;
    opt.cc = ctx.manifest.cc ? ctx.manifest.cc : "cc";
    opt.extra_sources = ctx.bind_sources.items; opt.extra_source_count = ctx.bind_sources.count;
    opt.import_dirs = ctx.import_dirs.items; opt.import_dir_count = ctx.import_dirs.count;
    /* merge manifest build cflags/ldflags too */
    ArgList cc_all; memset(&cc_all,0,sizeof(cc_all));
    for(size_t i=0;i<ctx.cc_args.count;i++) arglist_push(&cc_all, ctx.cc_args.items[i]);
    for(size_t i=0;i<ctx.manifest.cflags.count;i++) arglist_push(&cc_all, ctx.manifest.cflags.items[i]);
    ArgList ld_all; memset(&ld_all,0,sizeof(ld_all));
    for(size_t i=0;i<ctx.link_args.count;i++) arglist_push(&ld_all, ctx.link_args.items[i]);
    for(size_t i=0;i<ctx.manifest.ldflags.count;i++) arglist_push(&ld_all, ctx.manifest.ldflags.items[i]);
    opt.extra_cc_args = cc_all.items; opt.extra_cc_arg_count = cc_all.count;
    opt.extra_link_args = ld_all.items; opt.extra_link_arg_count = ld_all.count;
    opt.shim_c_files = ctx.shim_c_files.items; opt.shim_c_file_count = ctx.shim_c_files.count;
    int rc;
    if (run_mode) rc = cmd_run_opts(&opt);
    else {
        if (!outp) { fprintf(stderr,"relicc: error: build requires -o <output>\n"); rc=1; }
        else rc = cmd_build_opts(&opt);
    }
    free(entry_path); free(out_owned);
    arglist_free(&cc_all); arglist_free(&ld_all);
    project_ctx_free(&ctx);
    return rc;
}

static int cmd_verify(int argc, char **argv) {
    const char *checksums=NULL,*sig=NULL,*pubkey=NULL,*dir=NULL;
    for(int i=2;i<argc;i++){
        if(strcmp(argv[i],"--checksums")==0 && i+1<argc) checksums=argv[++i];
        else if(strcmp(argv[i],"--sig")==0 && i+1<argc) sig=argv[++i];
        else if(strcmp(argv[i],"--pubkey")==0 && i+1<argc) pubkey=argv[++i];
        else if(strcmp(argv[i],"--dir")==0 && i+1<argc) dir=argv[++i];
        else { fprintf(stderr,"relicc: error: unknown verify arg: %s\n", argv[i]); return 1; }
    }
    if(!checksums){ fprintf(stderr,"relicc: error: verify requires --checksums <file>\n"); return 1; }
    if((sig && !pubkey) || (!sig && pubkey)){ fprintf(stderr,"relicc: error: --sig and --pubkey must be used together\n"); return 1; }
    if(sig && pubkey){
        char *const ms[] = {"minisign","-Vm",(char*)checksums,"-p",(char*)pubkey,"-x",(char*)sig,NULL};
        int rc = plat_run_process(ms);
        if(rc!=0){ fprintf(stderr,"relicc: error: minisign signature verification failed (is minisign installed?)\n"); return 1; }
        printf("OK: signature verified (%s)\n", checksums);
    }
    size_t len=0; char *src = fs_read_file(checksums,&len);
    if(!src){ fprintf(stderr,"relicc: error: cannot read checksums: %s\n", checksums); return 1; }
    char basebuf[4096]; basebuf[0]=0;
    if(dir) snprintf(basebuf,sizeof(basebuf),"%s",dir);
    else { char *d=dirname_dup(checksums); if(d){ snprintf(basebuf,sizeof(basebuf),"%s",d); free(d);} else snprintf(basebuf,sizeof(basebuf),"."); }
    int bad=0,ok=0;
    char *line=src;
    while(line && *line){
        char *nl=strpbrk(line,"\n\r"); if(nl) *nl=0;
        while(*line==' '||*line=='\t') line++;
        if(*line==0 || *line=='#'){ if(!nl) break; line=nl+1; continue; }
        char hash[256]; hash[0]=0; char name[1024]; name[0]=0;
        if(sscanf(line, "%255s %1023[^\n]", hash, name) < 2){ if(!nl) break; line=nl+1; continue; }
        char *fn=name; while(*fn==' '||*fn=='\t'||*fn=='*') fn++;
        size_t n=strlen(fn); while(n>0 && (fn[n-1]==' '||fn[n-1]=='\t'||fn[n-1]=='\r')) fn[--n]=0;
        if(!*fn){ if(!nl) break; line=nl+1; continue; }
        char full[8192];
        if(fn[0]=='/') snprintf(full,sizeof(full),"%s",fn);
        else snprintf(full,sizeof(full),"%s/%s", basebuf, fn);
        char *tmp=plat_make_temp_path(".sha"); if(!tmp){ fprintf(stderr,"relicc: error: temp path failed\n"); free(src); return 1; }
        char cmd[32768];
        snprintf(cmd,sizeof(cmd)," (sha256sum '%s' 2>/dev/null || shasum -a 256 '%s' 2>/dev/null) > '%s'", full, full, tmp);
        char *const shargv[]={"sh","-c",cmd,NULL};
        int rc=plat_run_process(shargv);
        if(rc!=0){ fprintf(stderr,"FAIL: %s (cannot hash)\n", fn); bad++; plat_unlink(tmp); free(tmp); if(!nl) break; line=nl+1; continue; }
        FILE *hf=fopen(tmp,"rb"); if(!hf){ fprintf(stderr,"FAIL: %s (cannot read hash)\n", fn); bad++; plat_unlink(tmp); free(tmp); if(!nl) break; line=nl+1; continue; }
        char gotbuf[512]; size_t gn=fread(gotbuf,1,sizeof(gotbuf)-1,hf); gotbuf[gn]=0; fclose(hf); plat_unlink(tmp); free(tmp);
        char got[256]; got[0]=0; sscanf(gotbuf,"%255s", got);
        if(got[0] && strcmp(got,hash)==0){ printf("OK: %s\n", fn); ok++; }
        else { fprintf(stderr,"FAIL: %s (expected %s got %s)\n", fn, hash, got[0]?got:"(none)"); bad++; }
        if(!nl) break; line=nl+1;
    }
    free(src);
    if(bad>0){ fprintf(stderr,"relicc: error: %d checksum(s) failed, %d ok\n", bad, ok); return 1; }
    printf("OK: %d checksum(s) verified\n", ok);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) { usage(stderr); return 1; }
    bool off=false,locked=false,upd=false;
    for(int i=1;i<argc;i++){ if(strcmp(argv[i],"--offline")==0) off=true; if(strcmp(argv[i],"--locked")==0) locked=true; if(strcmp(argv[i],"--update")==0) upd=true; }
    pkg_set_mode_flags(off,locked,upd);
#ifdef _WIN32
    if(off) _putenv("RELIC_OFFLINE=1");
    if(locked) _putenv("RELIC_LOCKED=1");
    if(upd) _putenv("RELIC_UPDATE=1");
#else
    if(off) setenv("RELIC_OFFLINE","1",1);
    if(locked) setenv("RELIC_LOCKED","1",1);
    if(upd) setenv("RELIC_UPDATE","1",1);
#endif
    const char *cmd = argv[1];
    if (strcmp(cmd,"help")==0||strcmp(cmd,"--help")==0||strcmp(cmd,"-h")==0) { usage(stdout); return 0; }
    if (strcmp(cmd,"version")==0||strcmp(cmd,"--version")==0) { printf("%s %s\n", RELIC_NAME, RELIC_VERSION); return 0; }
    if (strcmp(cmd,"check")==0) {
        const char *input = (argc >= 3 && argv[2][0] != '-') ? argv[2] : NULL;
        if (!input) {
            ProjectCtx ctx; char err[512]; err[0]=0;
            if (project_ctx_load(&ctx, ".", false, err, sizeof(err)) && ctx.has_manifest) {
                char *entry = path_join2(ctx.manifest.dir, ctx.manifest.entry?ctx.manifest.entry:"src/main.rl");
                CompileUnit cu; cu_init(&cu, entry);
                bool ok=cu_load_ex(&cu, entry, ctx.bind_sources.items, ctx.bind_sources.count, ctx.import_dirs.items, ctx.import_dirs.count);
                if(ok) fprintf(stdout,"OK: %s\n", entry);
                cu_free(&cu); free(entry); project_ctx_free(&ctx); return ok?0:1;
            }
            project_ctx_free(&ctx);
            if (file_exists("src/main.rl")) input = "src/main.rl";
        }
        if(!input){fprintf(stderr,"relicc: error: check requires <file.rl> or relic.toml\n"); return 1;}
        /* if manifest exists nearby, include its bind sources */
        ProjectCtx ctx; char err[512]; err[0]=0;
        char *dir = dirname_dup(input);
        if (project_ctx_load(&ctx, dir, false, err, sizeof(err)) && ctx.has_manifest) {
            CompileUnit cu; cu_init(&cu,input); bool ok=cu_load_ex(&cu,input,ctx.bind_sources.items,ctx.bind_sources.count, ctx.import_dirs.items, ctx.import_dirs.count); if(ok) fprintf(stdout,"OK: %s\n", input); cu_free(&cu); free(dir); project_ctx_free(&ctx); return ok?0:1;
        }
        free(dir); project_ctx_free(&ctx);
        return cmd_check(input);
    }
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
        return cmd_build_project_or_file(argc, argv, false);
    }
    if (strcmp(cmd,"run")==0) {
        return cmd_build_project_or_file(argc, argv, true);
    }
    if (strcmp(cmd,"lock")==0 || strcmp(cmd,"fetch")==0) {
        char *mf = manifest_find(".");
        if(!mf){ fprintf(stderr,"relicc: error: relic.toml not found\n"); return 1; }
        Manifest m; manifest_init(&m); char err[512]; err[0]=0;
        if(!manifest_load(mf,&m,err,sizeof(err))){ fprintf(stderr,"relicc: error: %s\n",err[0]?err:"failed to load manifest"); free(mf); return 1; }
        PkgStrList cc={0}, ld={0}, bs={0}, sh={0};
        bool ok = pkg_prepare_manifest(&m,&cc,&ld,&bs,&sh,err,sizeof(err));
        pkg_strlist_free(&cc); pkg_strlist_free(&ld); pkg_strlist_free(&bs); pkg_strlist_free(&sh);
        if(!ok){ fprintf(stderr,"relicc: error: %s\n", err[0]?err:"dependency resolution failed"); manifest_free(&m); free(mf); return 1; }
        printf("OK: %s/relic.lock\n", m.dir?m.dir:".");
        manifest_free(&m); free(mf); return 0;
    }
    if (strcmp(cmd,"tree")==0) {
        char *mf = manifest_find("."); if(!mf){ fprintf(stderr,"relicc: error: relic.toml not found\n"); return 1; }
        Manifest m; manifest_init(&m); char err[512]; err[0]=0;
        if(!manifest_load(mf,&m,err,sizeof(err))){ fprintf(stderr,"relicc: error: %s\n",err[0]?err:"failed to load manifest"); free(mf); return 1; }
        printf("%s %s\n", m.name?m.name:"(app)", m.version?m.version:"");
        for(size_t i=0;i<m.c_dep_count;i++){ ManifestCDep*d=&m.c_deps[i]; printf("- %s", d->name); if(d->version&&d->version[0]) printf(" %s", d->version); printf(" (%s", d->source?d->source:"auto"); if(d->registry) printf(", registry=%s", d->registry); printf(")\n"); }
        manifest_free(&m); free(mf); return 0;
    }
    if (strcmp(cmd,"doctor")==0) {
        printf("relicc 0.1.0\n");
        printf("cc: %s\n", system("cc --version >/dev/null 2>&1")==0?"ok":"missing");
        printf("clang: %s\n", system("clang --version >/dev/null 2>&1")==0?"ok":"missing");
        printf("git: %s\n", system("git --version >/dev/null 2>&1")==0?"ok":"missing");
        printf("curl: %s\n", system("curl --version >/dev/null 2>&1")==0?"ok":"missing");
        printf("pkg-config: %s\n", system("pkg-config --version >/dev/null 2>&1")==0?"ok":"missing");
        const char*e=getenv("RELIC_REGISTRY"); printf("RELIC_REGISTRY: %s\n", e&&e[0]?e:"(unset)");
        return 0;
    }
    if (strcmp(cmd,"verify")==0) {
        return cmd_verify(argc, argv);
    }
    if (strcmp(cmd,"bind")==0) {
        if (argc < 4) { fprintf(stderr,"relicc: error: usage: relicc bind <header.h> -o <out.rl> [-I <dir> ...]\n"); return 1; }
        const char *outp = get_flag(argc, argv, "-o");
        ArgList incs; memset(&incs,0,sizeof(incs));
        collect_flag_values(argc, argv, "-I", &incs);
        collect_flag_values(argc, argv, "--include-dir", &incs);
        int rc = cmd_bind(argv[2], outp, incs.items, incs.count);
        arglist_free(&incs);
        return rc;
    }
    if (strcmp(cmd,"init")==0) {
        return cmd_init(argc, argv);
    }
    if (strcmp(cmd,"add")==0) {
        return cmd_add(argc, argv);
    }

    fprintf(stderr, "relicc: error: unknown command '%s'\n", cmd);
    usage(stderr);
    return 1;
}
