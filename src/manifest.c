#define _GNU_SOURCE
#include "manifest.h"
#include "platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <limits.h>
#ifndef _WIN32
#include <unistd.h>
#else
#include <io.h>
#endif

static char *xstrdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *r = (char*)malloc(n+1);
    if (!r) return NULL;
    memcpy(r,s,n+1);
    return r;
}

void manifest_strlist_push(ManifestStrList *l, const char *s) {
    if (!s) return;
    if (manifest_strlist_has(l,s)) return;
    if (l->count + 1 > l->cap) {
        size_t nc = l->cap ? l->cap * 2 : 4;
        char **ni = (char**)realloc(l->items, nc * sizeof(char*));
        if (!ni) return;
        l->items = ni; l->cap = nc;
    }
    l->items[l->count++] = xstrdup(s);
}
bool manifest_strlist_has(ManifestStrList *l, const char *s) {
    for (size_t i=0;i<l->count;i++) if (strcmp(l->items[i], s)==0) return true;
    return false;
}
static void strlist_free(ManifestStrList *l) {
    for (size_t i=0;i<l->count;i++) free(l->items[i]);
    free(l->items);
    l->items=NULL; l->count=l->cap=0;
}

void manifest_init(Manifest *m) { memset(m,0,sizeof(*m)); }
static void cdep_free(ManifestCDep *d) {
    free(d->name); free(d->version); free(d->header); free(d->pkg_config);
    strlist_free(&d->headers);
    strlist_free(&d->link); strlist_free(&d->include_dirs); strlist_free(&d->lib_dirs);
    strlist_free(&d->cflags); strlist_free(&d->ldflags);
    free(d->path); free(d->git); free(d->rev); free(d->tag); free(d->branch); free(d->kind); free(d->source); free(d->registry); free(d->resolved_url); free(d->resolved_sha256); free(d->resolved_path); free(d->resolved_version); free(d->requires);
}

static void reg_free(ManifestRegistry *r) {
    free(r->name); free(r->kind); free(r->url); free(r->path); free(r->ref);
}
void manifest_free(Manifest *m) {
    if (!m) return;
    free(m->name); free(m->version); free(m->type); free(m->entry); free(m->target); free(m->cc); free(m->registry); free(m->default_registry);
    strlist_free(&m->cflags); strlist_free(&m->ldflags);
    for (size_t i=0;i<m->c_dep_count;i++) cdep_free(&m->c_deps[i]);
    free(m->c_deps);
    for (size_t i=0;i<m->registry_count;i++) reg_free(&m->registries[i]);
    free(m->registries);
    free(m->path); free(m->dir);
    memset(m,0,sizeof(*m));
}

static char *path_dirname_dup(const char *path) {
    const char *sl = strrchr(path, '/');
    const char *bsl = strrchr(path, '\\');
    if (!sl || (bsl && bsl > sl)) sl = bsl;
    if (!sl) return xstrdup(".");
    size_t n = (size_t)(sl - path);
    if (n == 0) n = 1;
    /* handle windows drive root like C:\ */
    if (n == 2 && path[1] == ':') n = 3;
    char *r = (char*)malloc(n+1);
    if (!r) return NULL;
    memcpy(r,path,n); r[n]=0;
    return r;
}

static char *path_join2(const char *a, const char *b) {
    size_t na=strlen(a), nb=strlen(b);
    bool slash = (na>0 && a[na-1]=='/');
    char *r=(char*)malloc(na+nb+2); if(!r) return NULL;
    memcpy(r,a,na); size_t p=na; if(!slash) r[p++]='/'; memcpy(r+p,b,nb); p+=nb; r[p]=0; return r;
}

char *manifest_find(const char *start_dir) {
    char buf[PATH_MAX];
    const char *dir = start_dir;
    if (!dir || !dir[0]) { if (!getcwd(buf,sizeof(buf))) return NULL; dir = buf; }
    char *cur = plat_realpath(dir);
    if (!cur) cur = xstrdup(dir);
    for (int depth=0; depth<64; depth++) {
        char *cand = path_join2(cur, "relic.toml");
        if (cand && plat_file_exists(cand)) { free(cur); return cand; }
        free(cand);
        /* stop at root */
        if (strcmp(cur, "/")==0) break;
        if (strlen(cur) == 3 && cur[1]==':' && (cur[2]=='\\' || cur[2]=='/')) break;
        char *sl = strrchr(cur, '/');
        char *bsl = strrchr(cur, '\\');
        if (!sl || (bsl && bsl > sl)) sl = bsl;
        if (!sl) break;
        if (sl == cur) { cur[1]=0; continue; }
        if (sl == cur+2 && cur[1]==':') { cur[3]=0; continue; }
        *sl = 0;
    }
    free(cur);
    return NULL;
}

static void trim(char *s) {
    if (!s) return;
    char *p = s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s,p,strlen(p)+1);
    size_t n = strlen(s);
    while (n>0 && isspace((unsigned char)s[n-1])) s[--n]=0;
}

static bool parse_string_val(const char *v, char *out, size_t outsz) {
    /* expects "..." */
    const char *q = strchr(v, '"');
    if (!q) return false;
    q++;
    size_t i=0;
    while (*q && *q != '"') {
        if (*q == '\\' && q[1]) { q++; if (i+1<outsz) out[i++] = *q; q++; continue; }
        if (i+1<outsz) out[i++] = *q;
        q++;
    }
    if (*q != '"') return false;
    out[i]=0;
    return true;
}

static void strlist_push_unique(ManifestStrList *l, const char *s) { manifest_strlist_push(l,s); }

static bool parse_string_array(const char *v, ManifestStrList *out) {
    const char *p = strchr(v, '[');
    if (!p) return false;
    p++;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p == ']') return true;
        if (*p == ',') { p++; continue; }
        if (*p == '"') {
            char tmp[1024]; size_t i=0; p++;
            while (*p && *p != '"') { if (*p=='\\' && p[1]) { p++; if(i+1<sizeof(tmp)) tmp[i++]=*p; p++; continue; } if(i+1<sizeof(tmp)) tmp[i++]=*p; p++; }
            if (*p=='"') p++;
            tmp[i]=0; if (tmp[0]) strlist_push_unique(out,tmp);
            continue;
        }
        /* bare token until , or ] */
        char tmp[1024]; size_t i=0;
        while (*p && *p!=',' && *p!=']' && !isspace((unsigned char)*p)) { if(i+1<sizeof(tmp)) tmp[i++]=*p; p++; }
        tmp[i]=0; if (tmp[0]) strlist_push_unique(out,tmp);
    }
    return false;
}

static const char *skip_ws(const char *p){ while(p&&*p&&isspace((unsigned char)*p)) p++; return p; }

static bool parse_inline_table_cdep(const char *v, ManifestCDep *d) {
    const char *p = strchr(v, '{');
    if (!p) return false;
    p++;
    while (*p) {
        p = skip_ws(p);
        if (*p == '}') return true;
        if (*p == ',') { p++; continue; }
        /* key */
        char key[128]; size_t ki=0;
        while (*p && (isalnum((unsigned char)*p) || *p=='_' || *p=='-')) { if(ki+1<sizeof(key)) key[ki++]=*p; p++; }
        key[ki]=0;
        p = skip_ws(p);
        if (*p != '=') { /* skip unknown */ while(*p && *p!=',' && *p!='}') p++; continue; }
        p++; p = skip_ws(p);
        if (*p == '"') {
            char val[1024]; if (!parse_string_val(p,val,sizeof(val))) return false;
            if (strcmp(key,"header")==0) { free(d->header); d->header=xstrdup(val); strlist_push_unique(&d->headers,val); }
            else if (strcmp(key,"version")==0) { free(d->version); d->version=xstrdup(val); }
            else if (strcmp(key,"pkg_config")==0 || strcmp(key,"pkg-config")==0) { free(d->pkg_config); d->pkg_config=xstrdup(val); }
            else if (strcmp(key,"path")==0) { free(d->path); d->path=xstrdup(val); }
            else if (strcmp(key,"git")==0) { free(d->git); d->git=xstrdup(val); }
            else if (strcmp(key,"rev")==0) { free(d->rev); d->rev=xstrdup(val); }
            else if (strcmp(key,"tag")==0) { free(d->tag); d->tag=xstrdup(val); }
            else if (strcmp(key,"branch")==0) { free(d->branch); d->branch=xstrdup(val); }
            else if (strcmp(key,"kind")==0 || strcmp(key,"type")==0) { free(d->kind); d->kind=xstrdup(val); }
            else if (strcmp(key,"source")==0) { free(d->source); d->source=xstrdup(val); }
            else if (strcmp(key,"registry")==0) { free(d->registry); d->registry=xstrdup(val); }
            else if (strcmp(key,"link")==0) { strlist_push_unique(&d->link,val); }
            else if (strcmp(key,"include_dirs")==0 || strcmp(key,"include_dir")==0 || strcmp(key,"include")==0) { strlist_push_unique(&d->include_dirs,val); }
            else if (strcmp(key,"lib_dirs")==0 || strcmp(key,"lib_dir")==0) { strlist_push_unique(&d->lib_dirs,val); }
            /* advance past quoted string */
            const char *q = p + 1;
            while (*q && *q != '"') { if (*q=='\\' && q[1]) q+=2; else q++; }
            if (*q == '"') q++;
            p = q;
        } else if (*p == '[') {
            const char *end = strchr(p, ']');
            if (!end) return false;
            char buf[2048]; size_t bl = (size_t)(end - p + 1); if (bl>=sizeof(buf)) bl=sizeof(buf)-1; memcpy(buf,p,bl); buf[bl]=0;
            if (strcmp(key,"link")==0 || strcmp(key,"libs")==0) parse_string_array(buf, &d->link);
            else if (strcmp(key,"headers")==0) parse_string_array(buf, &d->headers);
            else if (strcmp(key,"include_dirs")==0 || strcmp(key,"include")==0) parse_string_array(buf, &d->include_dirs);
            else if (strcmp(key,"lib_dirs")==0) parse_string_array(buf, &d->lib_dirs);
            else if (strcmp(key,"cflags")==0) parse_string_array(buf, &d->cflags);
            else if (strcmp(key,"ldflags")==0) parse_string_array(buf, &d->ldflags);
            p = end + 1;
        } else {
            /* bare token */
            char val[1024]; size_t vi=0; while(*p && *p!=',' && *p!='}' && !isspace((unsigned char)*p)) { if(vi+1<sizeof(val)) val[vi++]=*p; p++; }
            val[vi]=0;
            if (strcmp(key,"pkg_config")==0) { free(d->pkg_config); d->pkg_config=xstrdup(val); }
        }
    }
    return false;
}

static ManifestRegistry *manifest_get_or_add_registry(Manifest *m, const char *name) {
    for (size_t i=0;i<m->registry_count;i++) if (strcmp(m->registries[i].name,name)==0) return &m->registries[i];
    if (m->registry_count+1 > m->registry_cap) {
        size_t nc = m->registry_cap?m->registry_cap*2:4;
        ManifestRegistry *nr = (ManifestRegistry*)realloc(m->registries, nc*sizeof(ManifestRegistry));
        if (!nr) return NULL;
        m->registries = nr; m->registry_cap = nc;
    }
    ManifestRegistry *r = &m->registries[m->registry_count++];
    memset(r,0,sizeof(*r)); r->name=xstrdup(name); r->priority = (int)m->registry_count;
    return r;
}

ManifestCDep *manifest_get_or_add_cdep(Manifest *m, const char *name) {
    for (size_t i=0;i<m->c_dep_count;i++) if (strcmp(m->c_deps[i].name, name)==0) return &m->c_deps[i];
    if (m->c_dep_count + 1 > m->c_dep_cap) {
        size_t nc = m->c_dep_cap ? m->c_dep_cap*2 : 4;
        ManifestCDep *nd = (ManifestCDep*)realloc(m->c_deps, nc*sizeof(ManifestCDep));
        if (!nd) return NULL;
        m->c_deps = nd; m->c_dep_cap = nc;
    }
    ManifestCDep *d = &m->c_deps[m->c_dep_count++];
    memset(d,0,sizeof(*d)); d->name = xstrdup(name);
    return d;
}

bool manifest_load(const char *path, Manifest *m, char *err, size_t errsz) {
    FILE *f = fopen(path, "r");
    if (!f) { if(err&&errsz) snprintf(err,errsz,"cannot open %s",path); return false; }
    manifest_init(m);
    m->path = xstrdup(path);
    m->dir = path_dirname_dup(path);

    char linebuf[4096];
    char section[128] = "";
    while (fgets(linebuf, sizeof(linebuf), f)) {
        /* strip newline */
        size_t ln = strlen(linebuf); while(ln>0 && (linebuf[ln-1]=='\n' || linebuf[ln-1]=='\r')) linebuf[--ln]=0;
        char raw[4096]; strncpy(raw,linebuf,sizeof(raw)-1); raw[sizeof(raw)-1]=0;
        trim(raw);
        if (raw[0]==0 || raw[0]=='#') continue;
        if (raw[0]=='[') {
            char *end = strchr(raw, ']');
            if (!end) { fclose(f); if(err&&errsz) snprintf(err,errsz,"bad section in %s",path); manifest_free(m); return false; }
            *end = 0;
            strncpy(section, raw+1, sizeof(section)-1); section[sizeof(section)-1]=0;
            trim(section);
            continue;
        }
        /* key = value */
        char *eq = strchr(raw, '=');
        if (!eq) continue;
        *eq = 0;
        char key[256]; strncpy(key,raw,sizeof(key)-1); key[sizeof(key)-1]=0; trim(key);
        char *val = eq+1; trim(val);
        /* strip inline comment (simple: only if not inside quotes/braces/brackets) */
        {
            bool inq=false; int br=0, bc=0; char *c=val;
            for (; *c; c++) {
                if (*c=='"' && (c==val || *(c-1)!='\\')) inq=!inq;
                if (!inq) { if(*c=='[') br++; else if(*c==']') br--; else if(*c=='{') bc++; else if(*c=='}') bc--; else if(*c=='#' && br==0 && bc==0) { *c=0; break; } }
            }
            /* trim tail */
            size_t vn=strlen(val); while(vn>0 && isspace((unsigned char)val[vn-1])) val[--vn]=0;
        }

        if (strcmp(section, "package")==0) {
            char sv[1024]; if (parse_string_val(val,sv,sizeof(sv))) {
                if (strcmp(key,"name")==0) { free(m->name); m->name=xstrdup(sv); }
                else if (strcmp(key,"version")==0) { free(m->version); m->version=xstrdup(sv); }
                else if (strcmp(key,"type")==0) { free(m->type); m->type=xstrdup(sv); }
            }
        } else if (strcmp(section, "build")==0) {
            char sv[1024];
            if (parse_string_val(val,sv,sizeof(sv))) {
                if (strcmp(key,"entry")==0) { free(m->entry); m->entry=xstrdup(sv); }
                else if (strcmp(key,"target")==0) { free(m->target); m->target=xstrdup(sv); }
                else if (strcmp(key,"cc")==0) { free(m->cc); m->cc=xstrdup(sv); }
            } else if (val[0]=='[') {
                if (strcmp(key,"cflags")==0) parse_string_array(val,&m->cflags);
                else if (strcmp(key,"ldflags")==0) parse_string_array(val,&m->ldflags);
            }
        } else if (strcmp(section, "registry")==0) {
            char sv[1024];
            if (parse_string_val(val,sv,sizeof(sv))) {
                if (strcmp(key,"url")==0 || strcmp(key,"index")==0) { free(m->registry); m->registry=xstrdup(sv); }
                else if (strcmp(key,"default")==0 || strcmp(key,"name")==0) { free(m->default_registry); m->default_registry=xstrdup(sv); }
            }
        } else if (strcmp(section, "registries")==0) {
            char sv[1024];
            if (parse_string_val(val,sv,sizeof(sv))) {
                if (strcmp(key,"default")==0) { free(m->default_registry); m->default_registry=xstrdup(sv); }
            }
        } else if (strncmp(section, "registries.", 11)==0) {
            const char *rname = section + 11;
            if (*rname) {
                ManifestRegistry *r = manifest_get_or_add_registry(m, rname);
                if (r) {
                    char sv[1024];
                    if (parse_string_val(val,sv,sizeof(sv))) {
                        if (strcmp(key,"kind")==0 || strcmp(key,"type")==0) { free(r->kind); r->kind=xstrdup(sv); }
                        else if (strcmp(key,"url")==0 || strcmp(key,"index")==0) { free(r->url); r->url=xstrdup(sv); }
                        else if (strcmp(key,"path")==0) { free(r->path); r->path=xstrdup(sv); }
                        else if (strcmp(key,"ref")==0 || strcmp(key,"branch")==0 || strcmp(key,"tag")==0) { free(r->ref); r->ref=xstrdup(sv); }
                    } else {
                        /* priority as integer */
                        char *endp=NULL; long p = strtol(val,&endp,10);
                        if (endp && endp!=val) { if (strcmp(key,"priority")==0) r->priority=(int)p; }
                    }
                }
            }
        } else if (strcmp(section, "dependencies.c")==0) {
            ManifestCDep *d = manifest_get_or_add_cdep(m, key);
            if (!d) { fclose(f); if(err&&errsz) snprintf(err,errsz,"oom"); manifest_free(m); return false; }
            if (val[0]=='"') {
                char sv[1024]; if (parse_string_val(val,sv,sizeof(sv))) {
                    /* shorthand: name = "pkg-config-name" */
                    free(d->pkg_config); d->pkg_config=xstrdup(sv);
                }
            } else if (val[0]=='{') {
                parse_inline_table_cdep(val, d);
            }
        } else if (strcmp(section, "dependencies")==0) {
            ManifestCDep *d = manifest_get_or_add_cdep(m, key);
            if (!d) { fclose(f); if(err&&errsz) snprintf(err,errsz,"oom"); manifest_free(m); return false; }
            if (val[0]=='"') {
                char sv[1024]; if (parse_string_val(val,sv,sizeof(sv))) {
                    free(d->version); d->version=xstrdup(sv);
                    /* plain string version in [dependencies]: keep Rust-like. 
                       Default to C/system pkg-config dep for now unless marked as relic crate. */
                    if (!d->kind) d->kind = xstrdup("c");
                    if (!d->pkg_config) d->pkg_config=xstrdup(key);
                    if (d->headers.count==0 && !d->header) { char h[512]; snprintf(h,sizeof(h),"%s.h", key); d->header=xstrdup(h); manifest_strlist_push(&d->headers,h); }
                }
            } else if (val[0]=='{') {
                parse_inline_table_cdep(val, d);
                bool is_relic = (d->path || d->git || (d->kind && strcmp(d->kind,"relic")==0));
                bool is_c = (d->kind && strcmp(d->kind,"c")==0) || d->pkg_config || d->header || d->headers.count>0 || d->link.count>0 || d->include_dirs.count>0 || d->lib_dirs.count>0;
                if (is_relic) {
                    if (!d->kind) d->kind = xstrdup("relic");
                } else if (is_c) {
                    if (!d->kind) d->kind = xstrdup("c");
                    if (!d->pkg_config) d->pkg_config=xstrdup(key);
                    if (d->headers.count==0 && !d->header) { char h[512]; snprintf(h,sizeof(h),"%s.h", key); d->header=xstrdup(h); manifest_strlist_push(&d->headers,h); }
                } else {
                    /* bare { version = "..." } -> treat as C/system dep for now */
                    if (!d->kind) d->kind = xstrdup("c");
                    if (!d->pkg_config) d->pkg_config=xstrdup(key);
                    if (d->headers.count==0 && !d->header) { char h[512]; snprintf(h,sizeof(h),"%s.h", key); d->header=xstrdup(h); manifest_strlist_push(&d->headers,h); }
                }
            } else {
                /* bare version like raylib = 1 */
                char *vv = val; trim(vv);
                if (vv[0]) { free(d->version); d->version=xstrdup(vv); }
                if (!d->kind) d->kind = xstrdup("c");
                if (!d->pkg_config) d->pkg_config=xstrdup(key);
                if (d->headers.count==0 && !d->header) { char h[512]; snprintf(h,sizeof(h),"%s.h", key); d->header=xstrdup(h); manifest_strlist_push(&d->headers,h); }
            }
        } else {
            /* ignore unknown sections for forward compat */
        }
    }
    fclose(f);

    if (!m->entry) m->entry = xstrdup("src/main.rl");
    if (!m->target) m->target = xstrdup("native");
    if (!m->cc) m->cc = xstrdup("cc");
    return true;
}

static void save_strlist(FILE *f, const char *key, ManifestStrList *l) {
    fprintf(f, "%s = [", key);
    for (size_t i=0;i<l->count;i++) { if(i) fprintf(f, ", "); fprintf(f, "\"%s\"", l->items[i]); }
    fprintf(f, "]\n");
}

static bool dep_is_relic(ManifestCDep *d) {
    return d->path || d->git || (d->kind && strcmp(d->kind, "relic")==0);
}
static bool dep_is_simple_c(ManifestCDep *d) {
    /* simple C/system dep: pkg-config by same name, guessed header name.h only */
    if (dep_is_relic(d)) return false;
    if (d->source && d->source[0]) return false; /* explicit source needs structured form */
    if (!d->pkg_config || strcmp(d->pkg_config, d->name)!=0) return false;
    if (d->link.count>0 || d->include_dirs.count>0 || d->lib_dirs.count>0 || d->cflags.count>0 || d->ldflags.count>0) return false;
    if (d->headers.count == 0) return true;
    if (d->headers.count == 1) {
        char guess[512]; snprintf(guess,sizeof(guess), "%s.h", d->name);
        return strcmp(d->headers.items[0], guess)==0;
    }
    return false;
}

bool manifest_save(const Manifest *m, char *err, size_t errsz) {
    if (!m || !m->path) { if(err&&errsz) snprintf(err,errsz,"no manifest path"); return false; }
    FILE *f = fopen(m->path, "w");
    if (!f) { if(err&&errsz) snprintf(err,errsz,"cannot write %s", m->path); return false; }
    fprintf(f, "[package]\n");
    fprintf(f, "name = \"%s\"\n", m->name?m->name:"app");
    fprintf(f, "version = \"%s\"\n", m->version?m->version:"0.1.0");
    if (m->type) fprintf(f, "type = \"%s\"\n", m->type);
    fprintf(f, "\n[build]\n");
    fprintf(f, "entry = \"%s\"\n", m->entry?m->entry:"src/main.rl");
    fprintf(f, "target = \"%s\"\n", m->target?m->target:"native");
    if (m->cc && strcmp(m->cc,"cc")!=0) fprintf(f, "cc = \"%s\"\n", m->cc);
    if (m->cflags.count>0) save_strlist(f, "cflags", (ManifestStrList*)&m->cflags);
    if (m->ldflags.count>0) save_strlist(f, "ldflags", (ManifestStrList*)&m->ldflags);
    if (m->default_registry && m->default_registry[0]) {
        fprintf(f, "\n[registries]\n");
        fprintf(f, "default = \"%s\"\n", m->default_registry);
    }
    if (m->registry && m->registry[0]) { fprintf(f, "\n[registry]\nurl = \"%s\"\n", m->registry); }
    for (size_t i=0;i<m->registry_count;i++) {
        ManifestRegistry *r = &m->registries[i];
        fprintf(f, "\n[registries.%s]\n", r->name?r->name:"unnamed");
        if (r->kind) fprintf(f, "kind = \"%s\"\n", r->kind);
        if (r->url) fprintf(f, "url = \"%s\"\n", r->url);
        if (r->path) fprintf(f, "path = \"%s\"\n", r->path);
        if (r->ref) fprintf(f, "ref = \"%s\"\n", r->ref);
        if (r->priority) fprintf(f, "priority = %d\n", r->priority);
    }

    /* Rust-like [dependencies] (Relic crate deps + simple C/system deps) */
    bool has_simple=false, has_relic=false, has_advanced_c=false;
    for (size_t i=0;i<m->c_dep_count;i++) {
        if (dep_is_relic(&m->c_deps[i])) has_relic=true;
        else if (dep_is_simple_c(&m->c_deps[i])) has_simple=true;
        else has_advanced_c=true;
    }
    if (has_simple || has_relic) {
        fprintf(f, "\n[dependencies]\n");
        for (size_t i=0;i<m->c_dep_count;i++) {
            ManifestCDep *d = &m->c_deps[i];
            if (dep_is_relic(d)) {
                fprintf(f, "%s = { ", d->name);
                bool first=true;
                if (d->path) { fprintf(f, "%spath = \"%s\"", first?"":", ", d->path); first=false; }
                if (d->git) { fprintf(f, "%sgit = \"%s\"", first?"":", ", d->git); first=false; }
                if (d->rev) { fprintf(f, "%srev = \"%s\"", first?"":", ", d->rev); first=false; }
                if (d->tag) { fprintf(f, "%stag = \"%s\"", first?"":", ", d->tag); first=false; }
                if (d->branch) { fprintf(f, "%sbranch = \"%s\"", first?"":", ", d->branch); first=false; }
                if (d->version && d->version[0]) { fprintf(f, "%sversion = \"%s\"", first?"":", ", d->version); first=false; }
                if (d->source && d->source[0]) { fprintf(f, "%ssource = \"%s\"", first?"":", ", d->source); first=false; }
                if (d->registry && d->registry[0]) { fprintf(f, "%sregistry = \"%s\"", first?"":", ", d->registry); first=false; }
                fprintf(f, " }\n");
                continue;
            }
            if (!dep_is_simple_c(d)) continue;
            const char *ver = (d->version && d->version[0]) ? d->version : "*";
            fprintf(f, "%s = \"%s\"\n", d->name, ver);
        }
    }
    if (has_advanced_c) {
        fprintf(f, "\n[dependencies.c]\n");
        for (size_t i=0;i<m->c_dep_count;i++) {
            ManifestCDep *d = &m->c_deps[i];
            if (dep_is_relic(d) || dep_is_simple_c(d)) continue;
            bool has_headers = (d->headers.count > 0) || (d->header && d->header[0]);
            bool only_pkg = d->pkg_config && !has_headers && d->link.count==0 && d->include_dirs.count==0 && d->lib_dirs.count==0 && d->cflags.count==0 && d->ldflags.count==0;
            if (only_pkg) { fprintf(f, "%s = \"%s\"\n", d->name, d->pkg_config); continue; }
            fprintf(f, "%s = { ", d->name);
            bool first=true;
            if (d->version && d->version[0]) { fprintf(f, "%sversion = \"%s\"", first?"":", ", d->version); first=false; }
                if (d->source && d->source[0]) { fprintf(f, "%ssource = \"%s\"", first?"":", ", d->source); first=false; }
                if (d->registry && d->registry[0]) { fprintf(f, "%sregistry = \"%s\"", first?"":", ", d->registry); first=false; }
            if (d->headers.count > 1) {
                fprintf(f, "%sheaders = [", first?"":", ");
                for(size_t j=0;j<d->headers.count;j++){ if(j) fprintf(f,", "); fprintf(f,"\"%s\"", d->headers.items[j]); }
                fprintf(f, "]"); first=false;
            } else if (d->headers.count == 1) {
                fprintf(f, "%sheader = \"%s\"", first?"":", ", d->headers.items[0]); first=false;
            } else if (d->header) {
                fprintf(f, "%sheader = \"%s\"", first?"":", ", d->header); first=false; }
            if (d->pkg_config) { fprintf(f, "%spkg_config = \"%s\"", first?"":", ", d->pkg_config); first=false; }
            if (d->link.count>0) { fprintf(f, "%slink = [", first?"":", "); for(size_t j=0;j<d->link.count;j++){ if(j) fprintf(f,", "); fprintf(f,"\"%s\"",d->link.items[j]); } fprintf(f,"]"); first=false; }
            if (d->include_dirs.count>0) { fprintf(f, "%sinclude_dirs = [", first?"":", "); for(size_t j=0;j<d->include_dirs.count;j++){ if(j) fprintf(f,", "); fprintf(f,"\"%s\"",d->include_dirs.items[j]); } fprintf(f,"]"); first=false; }
            if (d->lib_dirs.count>0) { fprintf(f, "%slib_dirs = [", first?"":", "); for(size_t j=0;j<d->lib_dirs.count;j++){ if(j) fprintf(f,", "); fprintf(f,"\"%s\"",d->lib_dirs.items[j]); } fprintf(f,"]"); first=false; }
            if (d->cflags.count>0) { fprintf(f, "%scflags = [", first?"":", "); for(size_t j=0;j<d->cflags.count;j++){ if(j) fprintf(f,", "); fprintf(f,"\"%s\"",d->cflags.items[j]); } fprintf(f,"]"); first=false; }
            if (d->ldflags.count>0) { fprintf(f, "%sldflags = [", first?"":", "); for(size_t j=0;j<d->ldflags.count;j++){ if(j) fprintf(f,", "); fprintf(f,"\"%s\"",d->ldflags.items[j]); } fprintf(f,"]"); first=false; }
            fprintf(f, " }\n");
        }
    }
    fclose(f);
    return true;
}
