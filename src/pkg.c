#define _XOPEN_SOURCE 700
#include "pkg.h"
#include "fs.h"
#include "platform.h"
#include "sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <limits.h>

static bool g_offline=false,g_locked=false,g_update=false;
void pkg_set_mode_flags(bool offline,bool locked,bool update){ g_offline=offline; g_locked=locked; g_update=update; }
static bool is_offline(void){ const char*e=getenv("RELIC_OFFLINE"); return g_offline || (e&&e[0]&&strcmp(e,"0")!=0&&strcmp(e,"false")!=0); }
static bool is_locked(void){ const char*e=getenv("RELIC_LOCKED"); return g_locked || (e&&e[0]&&strcmp(e,"0")!=0&&strcmp(e,"false")!=0); }
static bool is_update(void){ const char*e=getenv("RELIC_UPDATE"); return g_update || (e&&e[0]&&strcmp(e,"0")!=0&&strcmp(e,"false")!=0); }

void pkg_strlist_push(PkgStrList*l,const char*s){ if(!l||!s) return; for(size_t i=0;i<l->count;i++) if(strcmp(l->items[i],s)==0) return; if(l->count+1>l->cap){ size_t nc=l->cap?l->cap*2:8; char**ni=(char**)realloc(l->items,nc*sizeof(char*)); if(!ni) return; l->items=ni; l->cap=nc; } size_t n=strlen(s); char*c=(char*)malloc(n+1); if(!c) return; memcpy(c,s,n+1); l->items[l->count++]=c; }
void pkg_strlist_free(PkgStrList*l){ if(!l) return; for(size_t i=0;i<l->count;i++) free(l->items[i]); free(l->items); l->items=NULL; l->count=l->cap=0; }
static char*dupstr(const char*s){ if(!s) return NULL; size_t n=strlen(s); char*r=(char*)malloc(n+1); if(!r) return NULL; memcpy(r,s,n+1); return r; }
static char*join2(const char*a,const char*b){ size_t na=strlen(a),nb=strlen(b); bool sl=na&& (a[na-1]=='/'||a[na-1]=='\\'); char*r=(char*)malloc(na+nb+2); if(!r) return NULL; memcpy(r,a,na); size_t p=na; if(!sl) r[p++]='/'; memcpy(r+p,b,nb); p+=nb; r[p]=0; return r; }
static bool file_exists(const char*p){ FILE*f=fopen(p,"rb"); if(f){fclose(f); return true;} return false; }

static bool file_size_bytes(const char*p,size_t*out){ if(out) *out=0; FILE*f=fopen(p,"rb"); if(!f) return false; if(fseek(f,0,SEEK_END)!=0){ fclose(f); return false; } long n=ftell(f); fclose(f); if(n<0) return false; if(out) *out=(size_t)n; return true; }

typedef struct { char*name; char*version; char*source; char*registry; char*resolved_version; char*resolved_url; char*sha256; char*resolved_path; char*requires; size_t size; bool has_size; } LockDep;
typedef struct { LockDep*items; size_t count,cap; int schema; char*target; } LockFile;
static void lockdep_free(LockDep*d){ free(d->name); free(d->version); free(d->source); free(d->registry); free(d->resolved_version); free(d->resolved_url); free(d->sha256); free(d->resolved_path); free(d->requires); }
static void lockfile_free(LockFile*l){ if(!l) return; for(size_t i=0;i<l->count;i++) lockdep_free(&l->items[i]); free(l->items); free(l->target); memset(l,0,sizeof(*l)); }

static bool parse_str_val(const char*v,char*out,size_t outsz){ while(*v==' '||*v=='\t') v++; if(*v!='"') return false; v++; size_t i=0; while(*v && *v!='"' && i+1<outsz) out[i++]=*v++; out[i]=0; return *v=='"'; }
static bool read_lockfile(const char*path, LockFile*out){ memset(out,0,sizeof(*out)); size_t len=0; char*src=fs_read_file(path,&len); if(!src) return false; LockDep cur; memset(&cur,0,sizeof(cur)); bool in_dep=false; char*line=src; while(line && *line){ char*nl=strpbrk(line,"\n\r"); if(nl) *nl=0; while(*line==' '||*line=='\t') line++; if(*line && *line!='#'){ if(strcmp(line,"[[dependency]]")==0){ if(in_dep){ if(out->count+1>out->cap){ size_t nc=out->cap?out->cap*2:8; LockDep*ni=(LockDep*)realloc(out->items,nc*sizeof(LockDep)); out->items=ni; out->cap=nc; } out->items[out->count++]=cur; memset(&cur,0,sizeof(cur)); } in_dep=true; } else { char*eq=strchr(line,'='); if(eq){ *eq=0; char*k=line; char*v=eq+1; char*ke=k+strlen(k); while(ke>k&&(ke[-1]==' '||ke[-1]=='\t')){ke[-1]=0; ke--;} while(*v==' '||*v=='\t') v++; char sv[2048]; sv[0]=0; bool is_str=parse_str_val(v,sv,sizeof(sv)); if(!in_dep){ if(strcmp(k,"lock_schema")==0) out->schema=atoi(v); else if(strcmp(k,"target")==0 && is_str){ free(out->target); out->target=dupstr(sv);} } else { if(strcmp(k,"name")==0&&is_str){free(cur.name);cur.name=dupstr(sv);} else if(strcmp(k,"version")==0&&is_str){free(cur.version);cur.version=dupstr(sv);} else if(strcmp(k,"source")==0&&is_str){free(cur.source);cur.source=dupstr(sv);} else if(strcmp(k,"registry")==0&&is_str){free(cur.registry);cur.registry=dupstr(sv);} else if(strcmp(k,"resolved_version")==0&&is_str){free(cur.resolved_version);cur.resolved_version=dupstr(sv);} else if(strcmp(k,"resolved_url")==0&&is_str){free(cur.resolved_url);cur.resolved_url=dupstr(sv);} else if(strcmp(k,"sha256")==0&&is_str){free(cur.sha256);cur.sha256=dupstr(sv);} else if(strcmp(k,"resolved_path")==0&&is_str){free(cur.resolved_path);cur.resolved_path=dupstr(sv);} else if(strcmp(k,"requires")==0&&is_str){free(cur.requires);cur.requires=dupstr(sv);} else if(strcmp(k,"size")==0){cur.size=(size_t)strtoull(v,NULL,10); cur.has_size=true;} } } } }
    if(!nl) break; line=nl+1; }
    if(in_dep){ if(out->count+1>out->cap){ size_t nc=out->cap?out->cap*2:8; LockDep*ni=(LockDep*)realloc(out->items,nc*sizeof(LockDep)); out->items=ni; out->cap=nc; } out->items[out->count++]=cur; }
    free(src); return true; }
static const LockDep* lockfile_find(const LockFile*l,const char*name){ if(!l||!name) return NULL; for(size_t i=0;i<l->count;i++) if(l->items[i].name && strcmp(l->items[i].name,name)==0) return &l->items[i]; return NULL; }

static void write_lockfile(const Manifest*m){
    if(!m||!m->dir) return; char*p=join2(m->dir,"relic.lock"); FILE*f=fopen(p,"w"); if(!f){ free(p); return; }
    fprintf(f,"# relic.lock (generated)\nlock_schema = 1\n"); if(m->target) fprintf(f,"target = \"%s\"\n", m->target);
    for(size_t i=0;i<m->c_dep_count;i++){ ManifestCDep*d=&m->c_deps[i]; const char*src=d->source?d->source:((d->path||d->git)?"relic":"auto");
        fprintf(f,"\n[[dependency]]\nname = \"%s\"\n", d->name); if(d->version) fprintf(f,"version = \"%s\"\n", d->version);
        if(d->resolved_url || d->resolved_path) { fprintf(f,"resolved_version = \"%s\"\n", d->version?d->version:""); }
        fprintf(f,"source = \"%s\"\n", src);
        if(d->registry) fprintf(f,"registry = \"%s\"\n", d->registry); if(d->path) fprintf(f,"path = \"%s\"\n", d->path); if(d->git) fprintf(f,"git = \"%s\"\n", d->git);
        if(d->rev) fprintf(f,"rev = \"%s\"\n", d->rev); if(d->tag) fprintf(f,"tag = \"%s\"\n", d->tag); if(d->branch) fprintf(f,"branch = \"%s\"\n", d->branch);
        if(d->resolved_url) fprintf(f,"resolved_url = \"%s\"\n", d->resolved_url); if(d->resolved_sha256) fprintf(f,"sha256 = \"%s\"\n", d->resolved_sha256); if(d->resolved_path) fprintf(f,"resolved_path = \"%s\"\n", d->resolved_path);
        if(d->has_resolved_size) fprintf(f,"size = %zu\n", d->resolved_size);
        if(d->requires && d->requires[0]) fprintf(f,"requires = \"%s\"\n", d->requires);
    }
    fclose(f); free(p);
}

static bool lock_has_dep_name(const LockFile*l,const char*name){ if(!l||!name) return false; for(size_t i=0;i<l->count;i++) if(l->items[i].name && strcmp(l->items[i].name,name)==0) return true; return false; }

bool pkg_validate_lock_for_manifest(const Manifest*m,char*err,size_t errsz){
    char*lfp=join2(m->dir?m->dir:".","relic.lock"); LockFile lf; memset(&lf,0,sizeof(lf)); bool ok=read_lockfile(lfp,&lf); free(lfp);
    if(!ok){ if(err&&errsz) snprintf(err,errsz,"--locked requires relic.lock"); return false; }
    if(lf.schema!=1){ if(err&&errsz) snprintf(err,errsz,"unsupported lock schema %d (expected 1)", lf.schema); lockfile_free(&lf); return false; }
    if(lf.target && m->target && strcmp(lf.target,m->target)!=0){ if(err&&errsz) snprintf(err,errsz,"lock target '%s' does not match project target '%s'", lf.target,m->target); lockfile_free(&lf); return false; }
    /* strict lock entry validation */
    for(size_t i=0;i<lf.count;i++){
        LockDep*ld=&lf.items[i];
        if(!ld->name||!ld->name[0]){ if(err&&errsz) snprintf(err,errsz,"lock entry missing name"); lockfile_free(&lf); return false; }
        if(!ld->source||!ld->source[0]){ if(err&&errsz) snprintf(err,errsz,"lock entry '%s' missing source", ld->name); lockfile_free(&lf); return false; }
        if(!ld->version||!ld->version[0]){ if(err&&errsz) snprintf(err,errsz,"lock entry '%s' missing version", ld->name); lockfile_free(&lf); return false; }
        for(size_t j=i+1;j<lf.count;j++){ if(lf.items[j].name && strcmp(lf.items[j].name,ld->name)==0){ if(err&&errsz) snprintf(err,errsz,"duplicate lock entry for '%s'", ld->name); lockfile_free(&lf); return false; } }
        if(ld->requires && ld->requires[0]){
            char tmp[1024]; snprintf(tmp,sizeof(tmp),"%s",ld->requires);
            char*save=NULL; for(char*t=strtok_r(tmp,",",&save); t; t=strtok_r(NULL,",",&save)){
                while(*t==' '||*t=='\t') t++; if(!*t) continue;
                if(!lock_has_dep_name(&lf,t)){ if(err&&errsz) snprintf(err,errsz,"lock entry '%s' requires unknown dep '%s'", ld->name, t); lockfile_free(&lf); return false; }
            }
        }
    }
    for(size_t i=0;i<m->c_dep_count;i++){ ManifestCDep*d=&m->c_deps[i]; const LockDep*ld=lockfile_find(&lf,d->name); if(!ld){ if(err&&errsz) snprintf(err,errsz,"lock missing dependency '%s'", d->name); lockfile_free(&lf); return false; }
        const char*src=d->source?d->source:"auto"; if(!(strcmp(src,"path")==0||strcmp(src,"git")==0||d->path||d->git)){ if(!ld->sha256||!ld->sha256[0]){ if(err&&errsz) snprintf(err,errsz,"lock missing sha256 for '%s'", d->name); lockfile_free(&lf); return false; } if(!ld->resolved_path||!ld->resolved_path[0]){ if(err&&errsz) snprintf(err,errsz,"lock missing resolved_path for '%s'", d->name); lockfile_free(&lf); return false; } if(!ld->resolved_version||!ld->resolved_version[0]){ if(err&&errsz) snprintf(err,errsz,"lock missing resolved_version for '%s'", d->name); lockfile_free(&lf); return false; } if(!ld->resolved_url||!ld->resolved_url[0]){ if(err&&errsz) snprintf(err,errsz,"lock missing resolved_url for '%s'", d->name); lockfile_free(&lf); return false; } } }
    lockfile_free(&lf); return true;
}


static bool has_unsafe_chars(const char*s){
    if(!s||!*s) return true;
    for(const unsigned char*p=(const unsigned char*)s; *p; p++){
        if(*p < 0x20 || *p==0x7f) return true;
    }
    return false;
}

static bool fetch_to_file(const char*url,const char*out){
    if(has_unsafe_chars(url) || has_unsafe_chars(out)) return false;
    char *const argv[]={"curl","-fsSL","--proto","=https,http,file","-o",(char*)out,(char*)url,NULL};
    return plat_run_process(argv)==0;
}
static bool fetch_url_to_file(const char*url_or_path,const char*out_path,char*err,size_t errsz){
    const char*p=url_or_path; if(strncmp(p,"file://",7)==0) p+=7;
    if(strncmp(p,"http://",7)==0||strncmp(p,"https://",8)==0){
        if(is_offline()){ if(err&&errsz) snprintf(err,errsz,"offline mode: network fetch disabled (%s)", p); return false; }
        if(has_unsafe_chars(p) || has_unsafe_chars(out_path)){ if(err&&errsz) snprintf(err,errsz,"invalid URL/path"); return false; }
        if(fetch_to_file(p,out_path)) return true;
        if(err&&errsz) snprintf(err,errsz,"failed to fetch: %s", p); return false;
    }
    size_t len=0; char*buf=fs_read_file(p,&len); if(!buf){ if(err&&errsz) snprintf(err,errsz,"failed to read local file: %s", p); return false; }
    FILE*f=fopen(out_path,"wb"); if(!f){ free(buf); if(err&&errsz) snprintf(err,errsz,"failed to write temp: %s", out_path); return false; } fwrite(buf,1,len,f); fclose(f); free(buf); return true;
}
static bool json_get_string_any(const char*json,const char*key,char*out,size_t outsz){ char pat[256]; snprintf(pat,sizeof(pat),"\"%s\"",key); const char*p=strstr(json,pat); while(p){ const char*colon=strchr(p+strlen(pat),':'); if(!colon) return false; const char*q=colon+1; while(*q==' '||*q=='\t'||*q=='\n'||*q=='\r') q++; if(*q=='\"'){ q++; const char*e=strchr(q,'\"'); if(!e) return false; size_t n=(size_t)(e-q); if(n+1>outsz) n=outsz-1; memcpy(out,q,n); out[n]=0; return true; } p=strstr(colon+1,pat);} return false; }
static bool sha256_hex_eq(const char*a,const char*b){
    if(!a||!b) return false;
    for(size_t i=0;i<64;i++){
        unsigned char ca=(unsigned char)a[i], cb=(unsigned char)b[i];
        if(!ca||!cb) return false;
        if(ca>='A'&&ca<='F') ca=(unsigned char)(ca-'A'+'a');
        if(cb>='A'&&cb<='F') cb=(unsigned char)(cb-'A'+'a');
        if(ca!=cb) return false;
    }
    return a[64]==0 && b[64]==0;
}

static bool sha256_file_matches(const char*path,const char*expected){
    if(!relic_is_sha256_hex(expected)) return false;
    char got[65];
    if(!relic_sha256_file_hex(path, got)) return false;
    return sha256_hex_eq(got, expected);
}

static bool archive_path_is_safe(const char*full){
    if(!full||!full[0]) return false;
    if(full[0]=='/' || full[0]=='\\') return false;
    if(strlen(full)>1 && full[1]==':') return false;
    /* reject traversal segments */
    const char*p=full;
    while(*p){
        const char*seg=p;
        while(*p && *p!='/' && *p!='\\') p++;
        size_t n=(size_t)(p-seg);
        if(n==2 && seg[0]=='.' && seg[1]=='.') return false;
        if(n==0 && (*p=='/'||*p=='\\')) { /* empty segment like // */ return false; }
        if(*p) p++;
    }
    /* reject control chars */
    for(const unsigned char*q=(const unsigned char*)full; *q; q++){ if(*q<0x20 || *q==0x7f) return false; }
    return true;
}

static bool tar_parse_octal_size(const unsigned char field[12], uint64_t *out){
    /* reject base-256 (high bit set) */
    if(field[0] & 0x80) return false;
    size_t i=0;
    while(i<12 && (field[i]==' ' || field[i]=='\0')) i++;
    if(i==12){ *out=0; return true; }
    uint64_t v=0;
    size_t digits=0;
    for(; i<12; i++){
        unsigned char c=field[i];
        if(c==' ' || c=='\0') break;
        if(c<'0' || c>'7') return false;
        if(v > (UINT64_MAX - (uint64_t)(c-'0'))/8) return false;
        v = v*8 + (uint64_t)(c-'0');
        digits++;
    }
    if(digits==0) return false;
    for(; i<12; i++){ if(field[i]!=' ' && field[i]!='\0') return false; }
    *out=v;
    return true;
}

static bool tar_header_checksum_ok(const unsigned char buf[512]){
    unsigned long sum=0;
    for(int i=0;i<512;i++){
        if(i>=148 && i<156) sum += 32; /* chksum field treated as spaces */
        else sum += buf[i];
    }
    /* parse checksum field (octal) */
    unsigned long chk=0;
    size_t i=148;
    while(i<156 && (buf[i]==' ' || buf[i]=='\0')) i++;
    if(i==156) return false;
    size_t digits=0;
    for(; i<156; i++){
        unsigned char c=buf[i];
        if(c==' ' || c=='\0') break;
        if(c<'0' || c>'7') return false;
        chk = chk*8 + (unsigned long)(c-'0');
        digits++;
    }
    if(digits==0) return false;
    for(; i<156; i++){ if(buf[i]!=' ' && buf[i]!='\0') return false; }
    return sum == chk;
}

static bool tar_archive_is_safe(const char*archive){
    FILE*f=fopen(archive,"rb"); if(!f) return false;
    unsigned char buf[512];
    int zero_blocks=0;
    for(;;){
        size_t n=fread(buf,1,512,f);
        if(n==0){ fclose(f); return false; /* unexpected EOF without terminator */ }
        if(n!=512){ fclose(f); return false; }
        bool allzero=true; for(int i=0;i<512;i++){ if(buf[i]!=0){ allzero=false; break; } }
        if(allzero){ zero_blocks++; if(zero_blocks>=2) break; continue; }
        zero_blocks=0;
        if(!tar_header_checksum_ok(buf)){ fclose(f); return false; }
        char name[101]; memset(name,0,sizeof(name)); memcpy(name,buf,100);
        char prefix[156]; memset(prefix,0,sizeof(prefix)); memcpy(prefix,buf+345,155); /* ustar prefix at 345 */
        char full[512]; full[0]=0;
        if(prefix[0]) snprintf(full,sizeof(full),"%s/%s", prefix, name);
        else snprintf(full,sizeof(full),"%s", name);
        if(!archive_path_is_safe(full)){ fclose(f); return false; }
        unsigned char typeflag = buf[156];
        /* allow regular files ('0' or NUL) and directories ('5') only */
        if(!(typeflag==0 || typeflag=='0' || typeflag=='5')){ fclose(f); return false; }
        /* reject pax/gnu longname/longlink/symlink/hardlink/device/etc by typeflag above */
        uint64_t sz=0;
        if(!tar_parse_octal_size(buf+124, &sz)){ fclose(f); return false; }
        /* directories should not carry payload */
        if((typeflag=='5') && sz!=0){ fclose(f); return false; }
        if(sz > UINT64_MAX - 511ULL){ fclose(f); return false; }
        uint64_t blocks=(sz + 511ULL) / 512ULL;
        if(blocks > (UINT64_MAX / 512ULL)) { fclose(f); return false; }
        uint64_t offset64 = blocks * 512ULL;
        if(offset64 > (uint64_t)LONG_MAX){ fclose(f); return false; }
        if(fseek(f,(long)offset64,SEEK_CUR)!=0){ fclose(f); return false; }
    }
    fclose(f); return true;
}

static uint16_t rd_u16_le(const unsigned char*p){ return (uint16_t)(p[0] | ((uint16_t)p[1]<<8)); }
static uint32_t rd_u32_le(const unsigned char*p){ return (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24); }

static bool zip_extra_fields_safe(FILE*f, uint16_t exlen){
    if(exlen==0) return true;
    unsigned char *buf=(unsigned char*)malloc(exlen);
    if(!buf) return false;
    if(fread(buf,1,exlen,f)!=exlen){ free(buf); return false; }
    size_t off=0;
    while(off + 4 <= exlen){
        uint16_t id = rd_u16_le(buf+off);
        uint16_t sz = rd_u16_le(buf+off+2);
        off += 4;
        if((size_t)sz > (size_t)exlen - off){ free(buf); return false; }
        /* reject fields that can carry alternate names/paths or change size/offset semantics */
        if(id==0x7075u /*Info-ZIP Unicode Path*/ ||
           id==0x756eu /*ASi Unix*/ ||
           id==0x6375u /*Unicode Comment*/ ||
           id==0x0001u /*ZIP64 extended info - unsupported, fail closed*/){ free(buf); return false; }
        off += sz;
    }
    if(off != exlen){ free(buf); return false; }
    free(buf);
    return true;
}

typedef struct { char *name; uint32_t crc; uint32_t csize; uint32_t usize; uint32_t local_off; uint16_t flags; uint16_t method; bool used; } ZipEnt;

static void zip_ents_free(ZipEnt *ents, size_t n){ if(!ents) return; for(size_t i=0;i<n;i++) free(ents[i].name); free(ents); }

static int zip_ent_off_cmp(const void *a,const void *b){
    const ZipEnt *ea = *(ZipEnt* const*)a;
    const ZipEnt *eb = *(ZipEnt* const*)b;
    if(ea->local_off < eb->local_off) return -1;
    if(ea->local_off > eb->local_off) return 1;
    return 0;
}

static ZipEnt *zip_find_by_off(ZipEnt **sorted, size_t n, uint32_t off){
    size_t lo=0, hi=n;
    while(lo<hi){
        size_t mid = lo + (hi-lo)/2;
        uint32_t v = sorted[mid]->local_off;
        if(v == off) return sorted[mid];
        if(v < off) lo = mid+1; else hi = mid;
    }
    return NULL;
}

static bool zip_archive_is_safe(const char*archive){
    FILE*f=fopen(archive,"rb"); if(!f) return false;
    if(fseek(f,0,SEEK_END)!=0){ fclose(f); return false; }
    long fszl = ftell(f);
    if(fszl < 0){ fclose(f); return false; }
    uint64_t fsz = (uint64_t)fszl;
    if(fseek(f,0,SEEK_SET)!=0){ fclose(f); return false; }
    unsigned char sig[4];
    bool saw_central=false;
    uint64_t total_uncompressed=0;
    size_t local_count=0, central_count=0;
    size_t cap=0;
    ZipEnt *locals=NULL;
    ZipEnt **sorted=NULL;
    long first_cd_pos = -1;
    const uint64_t max_total_uncompressed = 256ULL * 1024ULL * 1024ULL;
    for(;;){
        size_t n=fread(sig,1,4,f);
        if(n==0) break;
        if(n!=4){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
        uint32_t sgn = rd_u32_le(sig);
        if(sgn==0x04034b50u){ /* local file header */
            if(saw_central){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            long local_off_l = ftell(f);
            if(local_off_l < 4){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            uint32_t local_off = (uint32_t)(local_off_l - 4);
            if((long)local_off != local_off_l - 4){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            unsigned char h[26];
            if(fread(h,1,26,f)!=26){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            uint16_t flags = rd_u16_le(h+2);
            uint16_t method = rd_u16_le(h+4);
            uint32_t crc = rd_u32_le(h+10);
            uint32_t csize = rd_u32_le(h+14);
            uint32_t usize = rd_u32_le(h+18);
            uint16_t fnlen = rd_u16_le(h+22);
            uint16_t exlen = rd_u16_le(h+24);
            if(fnlen==0 || fnlen>4096){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            char name[4097]; if(fread(name,1,fnlen,f)!=fnlen){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; } name[fnlen]=0;
            if(!archive_path_is_safe(name)){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if(flags & 0x1){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            (void)method;
            if(!zip_extra_fields_safe(f, exlen)){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            bool has_dd = (flags & 0x8) != 0;
            if(has_dd || csize==0xFFFFFFFFu || usize==0xFFFFFFFFu){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if((uint64_t)usize > max_total_uncompressed - total_uncompressed){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            total_uncompressed += (uint64_t)usize;
            if((uint64_t)csize > fsz){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if(fseek(f,(long)csize,SEEK_CUR)!=0){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if(local_count >= 100000u){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if(local_count+1 > cap){ size_t nc=cap?cap*2:16; ZipEnt*ne=(ZipEnt*)realloc(locals,nc*sizeof(ZipEnt)); if(!ne){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; } locals=ne; cap=nc; }
            locals[local_count].name=strdup(name);
            locals[local_count].crc=crc; locals[local_count].csize=csize; locals[local_count].usize=usize;
            locals[local_count].local_off=local_off; locals[local_count].flags=flags; locals[local_count].method=method;
            locals[local_count].used=false;
            if(!locals[local_count].name){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            local_count++;
        } else if(sgn==0x02014b50u){
            if(first_cd_pos < 0){
                first_cd_pos = ftell(f);
                if(first_cd_pos>=4) first_cd_pos -= 4;
                /* build sorted index once */
                sorted = (ZipEnt**)malloc(sizeof(ZipEnt*)*local_count);
                if(!sorted && local_count>0){ zip_ents_free(locals, local_count); fclose(f); return false; }
                for(size_t i=0;i<local_count;i++) sorted[i]=&locals[i];
                qsort(sorted, local_count, sizeof(ZipEnt*), zip_ent_off_cmp);
                for(size_t i=1;i<local_count;i++){ if(sorted[i]->local_off == sorted[i-1]->local_off){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; } }
            }
            unsigned char h[42];
            if(fread(h,1,42,f)!=42){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            uint16_t ver_made = rd_u16_le(h+0);
            /* uint16_t ver_need = rd_u16_le(h+2); */
            uint16_t flags = rd_u16_le(h+4);
            uint16_t method = rd_u16_le(h+6);
            uint32_t crc = rd_u32_le(h+12);
            uint32_t csize = rd_u32_le(h+16);
            uint32_t usize = rd_u32_le(h+20);
            uint16_t fnlen = rd_u16_le(h+24);
            uint16_t exlen = rd_u16_le(h+26);
            uint16_t cmlen = rd_u16_le(h+28);
            /* uint16_t disk_start = rd_u16_le(h+30); */
            /* uint16_t int_attrs = rd_u16_le(h+32); */
            uint32_t ext_attrs = rd_u32_le(h+34);
            uint32_t local_off = rd_u32_le(h+38);
            if(fnlen==0 || fnlen>4096){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            char name[4097]; if(fread(name,1,fnlen,f)!=fnlen){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; } name[fnlen]=0;
            if(!archive_path_is_safe(name)){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if(flags & 0x1){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            uint8_t made_os = (uint8_t)((ver_made >> 8) & 0xff);
            uint32_t mode = (ext_attrs >> 16) & 0xffffu;
            if(made_os == 3 /*unix*/ || made_os == 7 /*mac*/ || mode != 0){
                uint32_t ftype = mode & 0170000u; /* S_IFMT */
                if(ftype == 0120000u /*symlink*/ || ftype == 0010000u /*fifo*/ || ftype == 0060000u /*blk*/ || ftype == 0020000u /*chr*/ || ftype == 0140000u /*socket*/) { free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
                if(mode != 0 && ftype != 0100000u /*regular*/ && ftype != 0040000u /*dir*/ && ftype != 0) { free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            } else { (void)ext_attrs; }
            if(!zip_extra_fields_safe(f, exlen)){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if(fseek(f,(long)cmlen,SEEK_CUR)!=0){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if(rd_u16_le(h+30) != 0){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; } /* disk_start */
            if(central_count >= local_count){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            ZipEnt *le = zip_find_by_off(sorted, local_count, local_off);
            if(!le){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if(le->used){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if(strcmp(le->name,name)!=0 || le->crc!=crc || le->csize!=csize || le->usize!=usize || le->flags!=flags || le->method!=method || le->local_off!=local_off){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            le->used = true;
            central_count++;
            saw_central=true;
        } else if(sgn==0x06054b50u){
            long eocd_pos = ftell(f);
            if(eocd_pos >= 4) eocd_pos -= 4;
            unsigned char e[18];
            if(fread(e,1,18,f)!=18){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            uint16_t disk_no = rd_u16_le(e+0);
            uint16_t cd_disk = rd_u16_le(e+2);
            uint16_t ents_disk = rd_u16_le(e+4);
            uint16_t ents_total = rd_u16_le(e+6);
            uint32_t cd_size = rd_u32_le(e+8);
            uint32_t cd_offset = rd_u32_le(e+12);
            uint16_t comment_len = rd_u16_le(e+16);
            if(disk_no != 0 || cd_disk != 0){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if(ents_disk != ents_total){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if((uint32_t)central_count != ents_total || (uint32_t)local_count != ents_total){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if(first_cd_pos < 0 || (uint64_t)first_cd_pos != (uint64_t)cd_offset){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if((uint64_t)cd_offset + (uint64_t)cd_size != (uint64_t)eocd_pos){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if((uint64_t)cd_offset + (uint64_t)cd_size > fsz){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            long pos = ftell(f);
            if(pos < 0){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            if((uint64_t)pos + (uint64_t)comment_len != fsz){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; }
            /* ensure every local entry was referenced */
            for(size_t i=0;i<local_count;i++){ if(!locals[i].used){ free(sorted); zip_ents_free(locals, local_count); fclose(f); return false; } }
            free(sorted); zip_ents_free(locals, local_count); fclose(f);
            return saw_central && local_count == central_count && local_count > 0;
        } else if(sgn==0x08074b50u){
            free(sorted); zip_ents_free(locals, local_count); fclose(f); return false;
        } else {
            /* unknown signature - fail closed */
            free(sorted); zip_ents_free(locals, local_count); fclose(f); return false;
        }
    }
    free(sorted); zip_ents_free(locals, local_count); fclose(f);
    return false; /* missing EOCD */
}
static bool extract_archive(const char*archive,const char*out_dir){
    if(has_unsafe_chars(archive) || has_unsafe_chars(out_dir)) return false;
    if(plat_mkdir_p(out_dir) != 0) return false;
    if(tar_archive_is_safe(archive)){
        char *const tarargv[]={"tar","-xf",(char*)archive,"-C",(char*)out_dir,NULL};
        return plat_run_process(tarargv)==0;
    }
    if(zip_archive_is_safe(archive)){
        char *const uzargv[]={"unzip","-oq",(char*)archive,"-d",(char*)out_dir,NULL};
        return plat_run_process(uzargv)==0;
    }
    return false;
}
static const char*platform_target_name(void){
#if defined(__APPLE__) && defined(__aarch64__)
    return "macos-aarch64";
#elif defined(__APPLE__)
    return "macos-x86_64";
#elif defined(_WIN32)
    return "windows-x86_64";
#elif defined(__aarch64__)
    return "linux-aarch64";
#else
    return "linux-x86_64";
#endif
}

typedef struct { int major,minor,patch; bool ok; } SemVer;
typedef struct { SemVer min; SemVer max; bool has_min; bool has_max; bool max_inclusive; bool exact; bool any; bool ok; } SemRange;

static SemVer semver_make(int major,int minor,int patch){ SemVer v; v.major=major; v.minor=minor; v.patch=patch; v.ok=true; return v; }
static bool parse_u31_strict(const char*s, const char**end, int*out){
    if(!s||!*s||s[0]<'0'||s[0]>'9') return false;
    if(s[0]=='0' && s[1]>='0' && s[1]<='9') return false; /* leading zero */
    errno=0;
    char *e=NULL;
    long v=strtol(s,&e,10);
    if(e==s) return false;
    if(errno==ERANGE || v<0 || v>INT_MAX) return false;
    /* ensure digits only consumed */
    for(const char*p=s;p<e;p++){ if(*p<'0'||*p>'9') return false; }
    *out=(int)v;
    *end=e;
    return true;
}

static SemVer semver_parse(const char*s){
    SemVer v={0,0,0,false}; if(!s||!*s) return v;
    if(s[0]=='v') s++;
    const char*p=s; const char*e=NULL; int a=0,b=0,c=0;
    if(!parse_u31_strict(p,&e,&a)) return v;
    if(*e!='.') return v; /* require major.minor.patch */
    p=e+1;
    if(!parse_u31_strict(p,&e,&b)) return v;
    if(*e!='.') return v;
    p=e+1;
    if(!parse_u31_strict(p,&e,&c)) return v;
    if(*e!='\0') return v;
    v.major=a; v.minor=b; v.patch=c; v.ok=true;
    return v;
}
static int semver_cmp(SemVer a,SemVer b){ if(a.major!=b.major) return a.major-b.major; if(a.minor!=b.minor) return a.minor-b.minor; return a.patch-b.patch; }

static SemRange semrange_any(void){ SemRange r; memset(&r,0,sizeof(r)); r.any=true; r.ok=true; return r; }
static SemRange semrange_exact(SemVer v){ SemRange r; memset(&r,0,sizeof(r)); r.exact=true; r.has_min=r.has_max=true; r.min=r.max=v; r.max_inclusive=true; r.ok=v.ok; return r; }
static SemRange semrange_parse(const char*want){
    SemRange r; memset(&r,0,sizeof(r));
    if(!want||!*want||strcmp(want,"*")==0||strcmp(want,"latest")==0) return semrange_any();
    size_t n=strlen(want);
    if(n>2 && want[n-1]=='*' && want[n-2]=='.'){
        char buf[128]; if(n-2 >= sizeof(buf)) return r; memcpy(buf,want,n-2); buf[n-2]=0;
        /* parse x.y strictly */
        const char*p=buf; const char*e=NULL; int major=0, minor=0;
        if(!parse_u31_strict(p,&e,&major)) return r;
        if(*e!='.') return r;
        p=e+1;
        if(!parse_u31_strict(p,&e,&minor)) return r;
        if(*e!='\0') return r;
        if(minor==INT_MAX) return r;
        r.has_min=true; r.min=semver_make(major,minor,0);
        r.has_max=true; r.max=semver_make(major,minor+1,0); r.max_inclusive=false; r.ok=true; return r;
    }
    if(want[0]=='^' || want[0]=='~'){
        SemVer wv=semver_parse(want+1); if(!wv.ok) return r;
        r.has_min=true; r.min=wv; r.has_max=true; r.max_inclusive=false; r.ok=true;
        if(want[0]=='~') {
            if(wv.minor==INT_MAX) return r;
            r.max=semver_make(wv.major, wv.minor+1, 0); return r;
        }
        if(wv.major!=0) { if(wv.major==INT_MAX) return r; r.max=semver_make(wv.major+1,0,0); }
        else if(wv.minor!=0) { if(wv.minor==INT_MAX) return r; r.max=semver_make(0,wv.minor+1,0); }
        else { if(wv.patch==INT_MAX) return r; r.max=semver_make(0,0,wv.patch+1); }
        return r;
    }
    if(n>2 && want[0]=='>' && want[1]=='='){
        SemVer wv=semver_parse(want+2); if(!wv.ok) return r;
        r.has_min=true; r.min=wv; r.has_max=false; r.ok=true; return r;
    }
    /* exact */
    SemVer ev=semver_parse(want);
    if(!ev.ok) return r;
    return semrange_exact(ev);
}

static bool semver_match(const char*want,const char*have){
    if(!have||!*have) return false;
    SemRange r = semrange_parse(want);
    if(!r.ok) return false;
    if(r.any) return true;
    SemVer hv=semver_parse(have); if(!hv.ok) return false;
    if(r.has_min && semver_cmp(hv,r.min) < 0) return false;
    if(r.has_max){ int c=semver_cmp(hv,r.max); if(r.max_inclusive ? c>0 : c>=0) return false; }
    return true;
}

static bool semrange_overlap(const SemRange*a,const SemRange*b){
    if(!a->ok || !b->ok) return false;
    if(a->any || b->any) return true;
    /* a.min must be <= b.max */
    if(a->has_min && b->has_max){ int c=semver_cmp(a->min,b->max); if(c>0) return false; if(c==0 && !b->max_inclusive) return false; }
    if(b->has_min && a->has_max){ int c=semver_cmp(b->min,a->max); if(c>0) return false; if(c==0 && !a->max_inclusive) return false; }
    return true;
}

static bool version_constraint_compatible(const char*a,const char*b){
    SemRange ra = semrange_parse(a);
    SemRange rb = semrange_parse(b);
    if(!ra.ok || !rb.ok) {
        /* fail closed for unknown formats, except identical strings */
        return (a&&b&&strcmp(a,b)==0);
    }
    return semrange_overlap(&ra,&rb);
}




typedef struct { const char*name; const char*kind; const char*url; const char*path; } ResolvedRegistry;
static bool resolve_registry(const Manifest*m,const ManifestCDep*d, ResolvedRegistry*out){ memset(out,0,sizeof(*out)); const char*want=(d&&d->registry&&d->registry[0])?d->registry:(m&&m->default_registry&&m->default_registry[0]?m->default_registry:NULL);
    if(want){ for(size_t i=0;i<m->registry_count;i++){ if(m->registries[i].name && strcmp(m->registries[i].name,want)==0){ out->name=m->registries[i].name; out->kind=m->registries[i].kind?m->registries[i].kind:((m->registries[i].path&&m->registries[i].path[0])?"index-file":"index-http"); out->url=m->registries[i].url; out->path=m->registries[i].path; return (out->url&&out->url[0])||(out->path&&out->path[0]); } } }
    if(!want && m->registry_count>0){ /* deterministic fallback: first configured registry */ ManifestRegistry*r=&m->registries[0]; out->name=r->name; out->kind=r->kind?r->kind:((r->path&&r->path[0])?"index-file":"index-http"); out->url=r->url; out->path=r->path; return (out->url&&out->url[0])||(out->path&&out->path[0]); }
    if(m&&m->registry&&m->registry[0]){ out->name="default"; out->kind="index-http"; out->url=m->registry; return true; }
    const char*env=getenv("RELIC_REGISTRY"); if(env&&env[0]){ out->name="env"; if(strncmp(env,"file://",7)==0||env[0]=='/'||env[0]=='.'){ out->kind="index-file"; out->path=env; } else { out->kind="index-http"; out->url=env; } return true; }
    return false; }
static char*cache_root(const Manifest*m){ const char*home=getenv("HOME"); if(home&&home[0]){ char*base=join2(home,".cache/relicc/packages"); (void)plat_mkdir_p(base); return base; } return join2(m->dir?m->dir:".",".relicc/packages"); }
static void sanitize_name(char*out,size_t outsz,const char*in){
    size_t j=0;
    if(!in||!in[0]) in="default";
    for(size_t i=0; in[i] && j+1<outsz; i++){
        char c=in[i];
        if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.') out[j++]=c;
        else out[j++]='_';
    }
    if(j==0) out[j++]='_';
    out[j]=0;
}

static void hex8_of_url(const char*url,char out[17]){
    static const char*hex="0123456789abcdef";
    unsigned char hash[32];
    relic_sha256((const unsigned char*)(url?url:""), url?strlen(url):0, hash);
    for(int i=0;i<8;i++){ out[i*2]=hex[(hash[i]>>4)&0xf]; out[i*2+1]=hex[hash[i]&0xf]; }
    out[16]=0;
}

static bool ensure_git_index(const Manifest*m,const ResolvedRegistry*reg,char*out,size_t outsz,char*err,size_t errsz){
    if(!reg->url||!reg->url[0]){ if(err&&errsz) snprintf(err,errsz,"git registry missing url"); return false; }
    if(has_unsafe_chars(reg->url)){ if(err&&errsz) snprintf(err,errsz,"invalid registry url"); return false; }
    char*cache=cache_root(m);
    char safe[256]; sanitize_name(safe,sizeof(safe),(reg->name&&reg->name[0])?reg->name:"git");
    char urlhex[17]; hex8_of_url(reg->url,urlhex);
    char dir[1400]; snprintf(dir,sizeof(dir),"%s/_index_%s_%s",cache,safe,urlhex);
    if(file_exists(dir)){
        if(is_offline()){ free(cache); snprintf(out,outsz,"%s",dir); return true; }
        char *const argv[]={"git","-C",dir,"pull","--ff-only",NULL};
        int rc=plat_run_process(argv);
        if(rc!=0){ free(cache); if(err&&errsz) snprintf(err,errsz,"failed to update git registry: %s", reg->url); return false; }
    } else {
        if(is_offline()){ free(cache); if(err&&errsz) snprintf(err,errsz,"offline mode: git registry not cached (%s)", reg->url); return false; }
        (void)plat_mkdir_p(cache);
        char *const argv[]={"git","clone","--depth","1",(char*)reg->url,dir,NULL};
        int rc=plat_run_process(argv);
        if(rc!=0 || !file_exists(dir)){ free(cache); if(err&&errsz) snprintf(err,errsz,"failed to fetch git registry: %s", reg->url); return false; }
    }
    free(cache);
    snprintf(out,outsz,"%s",dir);
    return true;
}

static bool load_versions_json(const Manifest*m,const ResolvedRegistry*reg,const ManifestCDep*d,char versions[][128],size_t maxv,size_t*out_n,char*err,size_t errsz){ *out_n=0; char *tmp=plat_make_temp_path(".json"); if(!tmp){ if(err&&errsz) snprintf(err,errsz,"temp file failed"); return false; } bool ok=false; char ferr[512]; ferr[0]=0; const char*kind=reg->kind?reg->kind:"index-http"; char path[2048]; if(strcmp(kind,"index-git")==0||strcmp(kind,"git")==0){ char gitpath[1400]; gitpath[0]=0; if(!ensure_git_index(m,reg,gitpath,sizeof(gitpath),err,errsz)){ plat_unlink(tmp); free(tmp); return false; } snprintf(path,sizeof(path),"%s/v1/packages/%s/versions.json",gitpath,d->name); if(!file_exists(path)) snprintf(path,sizeof(path),"%s/%s/versions.json",gitpath,d->name); ok=fetch_url_to_file(path,tmp,ferr,sizeof(ferr)); }
 else if(strcmp(kind,"index-file")==0||strcmp(kind,"file")==0||(reg->path&&reg->path[0]&&(!reg->url||!reg->url[0]))){ const char*base=(reg->path&&reg->path[0])?reg->path:reg->url; snprintf(path,sizeof(path),"%s/v1/packages/%s/versions.json",base,d->name); if(!file_exists(path)) snprintf(path,sizeof(path),"%s/%s/versions.json",base,d->name); ok=fetch_url_to_file(path,tmp,ferr,sizeof(ferr)); }
 else { const char*base=reg->url?reg->url:""; snprintf(path,sizeof(path),"%s/v1/packages/%s/versions",base,d->name); ok=fetch_url_to_file(path,tmp,ferr,sizeof(ferr)); if(!ok){ snprintf(path,sizeof(path),"%s/v1/packages/%s/versions.json",base,d->name); ok=fetch_url_to_file(path,tmp,ferr,sizeof(ferr)); } }
 if(!ok){ plat_unlink(tmp); free(tmp); return false; } size_t len=0; char*json=fs_read_file(tmp,&len); plat_unlink(tmp); free(tmp); if(!json) return false; const char*p=strstr(json,"\"versions\""); if(!p) p=json; p=strchr(p,'['); if(!p){ free(json); return false; } p++; while(*p && *p!=']' && *out_n<maxv){ while(*p && *p!='\"' && *p!=']') p++; if(*p!= '"') break; p++; const char*e=strchr(p,'"'); if(!e) break; size_t n=(size_t)(e-p); if(n>=127) n=127; memcpy(versions[*out_n],p,n); versions[*out_n][n]=0; (*out_n)++; p=e+1; } free(json); return *out_n>0; }
static bool pick_version(const char*want,char versions[][128],size_t n,char*out,size_t outsz){ SemVer best={0,0,0,false}; out[0]=0; for(size_t i=0;i<n;i++){ if(!semver_match(want,versions[i])) continue; SemVer v=semver_parse(versions[i]); if(!best.ok || (v.ok && semver_cmp(v,best)>0) || (!v.ok && strcmp(versions[i],out)>0)){ best=v; snprintf(out,outsz,"%s",versions[i]); } } return out[0]!=0; }
static bool resolve_meta(const Manifest*m,const ManifestCDep*d,const ResolvedRegistry*reg,const char*ver,char*url_out,size_t urlsz,char*sha_out,size_t shasz,char*err,size_t errsz){ char*tmp=plat_make_temp_path(".json"); if(!tmp){ if(err&&errsz) snprintf(err,errsz,"temp file failed"); return false; } bool ok=false; char ferr[512]; ferr[0]=0; const char*kind=reg->kind?reg->kind:"index-http"; char path[2048]; if(strcmp(kind,"index-git")==0||strcmp(kind,"git")==0){ char gitpath[1400]; gitpath[0]=0; if(!ensure_git_index(m,reg,gitpath,sizeof(gitpath),err,errsz)){ plat_unlink(tmp); free(tmp); return false; } snprintf(path,sizeof(path),"%s/v1/packages/%s/%s/resolve.json",gitpath,d->name,ver); if(!file_exists(path)) snprintf(path,sizeof(path),"%s/%s/%s/resolve.json",gitpath,d->name,ver); ok=fetch_url_to_file(path,tmp,ferr,sizeof(ferr)); }
 else if(strcmp(kind,"index-file")==0||strcmp(kind,"file")==0||(reg->path&&reg->path[0]&&(!reg->url||!reg->url[0]))){ const char*base=(reg->path&&reg->path[0])?reg->path:reg->url; snprintf(path,sizeof(path),"%s/v1/packages/%s/%s/resolve.json",base,d->name,ver); if(!file_exists(path)) snprintf(path,sizeof(path),"%s/%s/%s/resolve.json",base,d->name,ver); ok=fetch_url_to_file(path,tmp,ferr,sizeof(ferr)); }
 else { const char*base=reg->url?reg->url:""; snprintf(path,sizeof(path),"%s/v1/packages/%s/%s/resolve?target=%s",base,d->name,ver,platform_target_name()); ok=fetch_url_to_file(path,tmp,ferr,sizeof(ferr)); if(!ok){ snprintf(path,sizeof(path),"%s/v1/packages/%s/%s/resolve.json",base,d->name,ver); ok=fetch_url_to_file(path,tmp,ferr,sizeof(ferr)); } }
 if(!ok){ plat_unlink(tmp); free(tmp); if(err&&errsz && !err[0]) snprintf(err,errsz,"cannot resolve metadata for %s@%s", d->name, ver); return false; } size_t len=0; char*json=fs_read_file(tmp,&len); plat_unlink(tmp); free(tmp); if(!json){ if(err&&errsz) snprintf(err,errsz,"cannot read resolve metadata"); return false; }
 char schema[64]; schema[0]=0; char rver[128]; rver[0]=0; json_get_string_any(json,"schema",schema,sizeof(schema)); bool has_url=json_get_string_any(json,"url",url_out,urlsz) || json_get_string_any(json,"artifact_url",url_out,urlsz); if(has_url) json_get_string_any(json,"sha256",sha_out,shasz); (void)json_get_string_any(json,"version",rver,sizeof(rver)); free(json);
 if(!has_url){ if(err&&errsz) snprintf(err,errsz,"registry response missing 'url' for %s", d->name); return false; }
 if(!schema[0]){ if(err&&errsz) snprintf(err,errsz,"registry response missing required 'schema' for %s (expected 1)", d->name); return false; }
 if(strcmp(schema,"1")!=0){ if(err&&errsz) snprintf(err,errsz,"unsupported resolve schema '%s' for %s (expected 1)", schema, d->name); return false; }
 if(!sha_out||!sha_out[0]){ if(err&&errsz) snprintf(err,errsz,"registry response missing required 'sha256' for %s", d->name); return false; }
 if(!relic_is_sha256_hex(sha_out)){ if(err&&errsz) snprintf(err,errsz,"invalid sha256 for %s (expected 64 hex chars)", d->name); return false; }
 if(!rver[0]){ if(err&&errsz) snprintf(err,errsz,"registry response missing required 'version' for %s", d->name); return false; }
 return true; }

static void push_flag_path(PkgStrList*args,const char*flag,const char*base,const char*rel){ char buf[1600]; if(!rel||!rel[0]) return; if(rel[0]=='/'||(rel[0]&&rel[1]==':')) snprintf(buf,sizeof(buf),"%s%s",flag,rel); else snprintf(buf,sizeof(buf),"%s%s/%s",flag,base,rel); pkg_strlist_push(args,buf); }
static bool apply_pkg_manifest(const char*pkgdir,PkgStrList*cc,PkgStrList*ld,PkgStrList*binds){ char*mfp=join2(pkgdir,"package.toml"); if(!file_exists(mfp)){ free(mfp); return false; } size_t len=0; char*src=fs_read_file(mfp,&len); free(mfp); if(!src) return false; bool any=false; char schema[64]; schema[0]=0; char*line=src; while(line&&*line){ char*nl=strpbrk(line,"\n\r"); if(nl)*nl=0; while(*line==' '||*line=='\t') line++; if(*line && *line!='#' && *line!='['){ char*eq=strchr(line,'='); if(eq){ *eq=0; char*k=line; char*v=eq+1; char*ke=k+strlen(k); while(ke>k&&(ke[-1]==' '||ke[-1]=='\t')){ke[-1]=0;ke--;} while(*v==' '||*v=='\t') v++; char*ve=v+strlen(v); while(ve>v&&(ve[-1]==' '||ve[-1]=='\t'||ve[-1]=='\r')){ve[-1]=0;ve--;} char sv[1024]; if(parse_str_val(v,sv,sizeof(sv))){ if(strcmp(k,"schema")==0) snprintf(schema,sizeof(schema),"%s",sv); else if(strcmp(k,"bind")==0||strcmp(k,"binds")==0){ push_flag_path(binds,"",pkgdir,sv); any=true; } else if(strcmp(k,"include_dir")==0||strcmp(k,"include_dirs")==0){ push_flag_path(cc,"-I",pkgdir,sv); any=true; } else if(strcmp(k,"lib_dir")==0||strcmp(k,"lib_dirs")==0){ push_flag_path(ld,"-L",pkgdir,sv); any=true; } else if(strcmp(k,"link")==0){ char b[1200]; snprintf(b,sizeof(b),"-l%s",sv); pkg_strlist_push(ld,b); any=true; } } else if(v[0]=='['){ char*p=v+1; while(*p){ while(*p==' '||*p=='\t'||*p==',') p++; if(*p==']'||!*p) break; if(*p=='\"'){ p++; char*e=strchr(p,'"'); if(!e) break; size_t n=(size_t)(e-p); if(n>=sizeof(sv)) n=sizeof(sv)-1; memcpy(sv,p,n); sv[n]=0; if(strcmp(k,"binds")==0){ push_flag_path(binds,"",pkgdir,sv); any=true; } else if(strcmp(k,"include_dirs")==0){ push_flag_path(cc,"-I",pkgdir,sv); any=true; } else if(strcmp(k,"lib_dirs")==0){ push_flag_path(ld,"-L",pkgdir,sv); any=true; } else if(strcmp(k,"link")==0){ char b[1200]; snprintf(b,sizeof(b),"-l%s",sv); pkg_strlist_push(ld,b); any=true; } p=e+1; } else p++; } } else { if(strcmp(k,"schema")==0) snprintf(schema,sizeof(schema),"%s",v); } } }
  if(!nl) break; line=nl+1; }
 free(src); if(schema[0] && strcmp(schema,"1")!=0){ fprintf(stderr,"relicc: error: unsupported package manifest schema '%s' in %s (expected 1)\n", schema,pkgdir); return false; } return any; }
static void apply_registry_package(const char*pkgdir, ManifestCDep*d, PkgStrList*cc, PkgStrList*ld, PkgStrList*binds){ 
    /* package.toml can declare include/lib/link; .rl module binds are discovered via import dirs */
    char*mfp=join2(pkgdir,"package.toml"); bool has_pkg_manifest=file_exists(mfp); free(mfp);
    if(has_pkg_manifest){
        /* apply only non-bind fields from package manifest */
        char*mfp2=join2(pkgdir,"package.toml"); size_t len=0; char*src=fs_read_file(mfp2,&len); free(mfp2);
        if(src){ char schema[64]; schema[0]=0; char*line=src; while(line&&*line){ char*nl=strpbrk(line,"\n\r"); if(nl)*nl=0; while(*line==' '||*line=='\t') line++; if(*line && *line!='#' && *line!='['){ char*eq=strchr(line,'='); if(eq){ *eq=0; char*k=line; char*v=eq+1; char*ke=k+strlen(k); while(ke>k&&(ke[-1]==' '||ke[-1]=='\t')){ke[-1]=0;ke--;} while(*v==' '||*v=='\t') v++; char*ve=v+strlen(v); while(ve>v&&(ve[-1]==' '||ve[-1]=='\t'||ve[-1]=='\r')){ve[-1]=0;ve--;} char sv[1024]; if(parse_str_val(v,sv,sizeof(sv))){ if(strcmp(k,"schema")==0) snprintf(schema,sizeof(schema),"%s",sv); else if(strcmp(k,"include_dir")==0||strcmp(k,"include_dirs")==0){ push_flag_path(cc,"-I",pkgdir,sv);} else if(strcmp(k,"lib_dir")==0||strcmp(k,"lib_dirs")==0){ push_flag_path(ld,"-L",pkgdir,sv);} else if(strcmp(k,"link")==0){ char b[1200]; snprintf(b,sizeof(b),"-l%s",sv); pkg_strlist_push(ld,b);} /* binds intentionally ignored here; module import dirs handle .rl */ } else if(v[0]=='['){ char*p=v+1; while(*p){ while(*p==' '||*p=='\t'||*p==',') p++; if(*p==']'||!*p) break; if(*p=='"'){ p++; char*e=strchr(p,'"'); if(!e) break; size_t n=(size_t)(e-p); if(n>=sizeof(sv)) n=sizeof(sv)-1; memcpy(sv,p,n); sv[n]=0; if(strcmp(k,"include_dirs")==0){ push_flag_path(cc,"-I",pkgdir,sv);} else if(strcmp(k,"lib_dirs")==0){ push_flag_path(ld,"-L",pkgdir,sv);} else if(strcmp(k,"link")==0){ char b[1200]; snprintf(b,sizeof(b),"-l%s",sv); pkg_strlist_push(ld,b);} p=e+1; } else p++; } } else { if(strcmp(k,"schema")==0) snprintf(schema,sizeof(schema),"%s",v); } } } if(!nl) break; line=nl+1; } free(src); if(schema[0] && strcmp(schema,"1")!=0){ fprintf(stderr,"relicc: error: unsupported package manifest schema '%s' in %s (expected 1)\n", schema,pkgdir); }
        }
        return;
    }
    char*inc=join2(pkgdir,"include"); if(file_exists(inc)){ char buf[1200]; snprintf(buf,sizeof(buf),"-I%s",inc); pkg_strlist_push(cc,buf);} free(inc); char*lib=join2(pkgdir,"lib"); if(file_exists(lib)){ char buf[1200]; snprintf(buf,sizeof(buf),"-L%s",lib); pkg_strlist_push(ld,buf);} free(lib);
    /* do not auto-push .rl bind as extra source; add pkgdir to import dirs in caller */
    (void)binds;
    if(d->link.count==0){ /* no default -l for pure relic packages */ } else { for(size_t i=0;i<d->link.count;i++){ char lbuf[1200]; snprintf(lbuf,sizeof(lbuf),"-l%s",d->link.items[i]); pkg_strlist_push(ld,lbuf);} }
}

static bool resolve_and_install_registry_dep(const Manifest*m, ManifestCDep*d, PkgStrList*cc, PkgStrList*ld, PkgStrList*binds, char*err,size_t errsz){
    /* lock-first reuse */
    char*lfp=join2(m->dir?m->dir:".","relic.lock"); LockFile lf; memset(&lf,0,sizeof(lf)); bool have_lock=false; if(file_exists(lfp)) have_lock=read_lockfile(lfp,&lf); free(lfp);
    if(have_lock && lf.schema!=0 && lf.schema!=1){ if(err&&errsz) snprintf(err,errsz,"unsupported lock schema %d (expected 1)", lf.schema); lockfile_free(&lf); return false; }
    const LockDep*ldp = have_lock?lockfile_find(&lf,d->name):NULL;
    if(ldp && ldp->sha256 && ldp->sha256[0] && !relic_is_sha256_hex(ldp->sha256)){
        const char*src=ldp->source?ldp->source:"";
        if(strcmp(src,"path")!=0 && strcmp(src,"git")!=0){ if(err&&errsz) snprintf(err,errsz,"invalid sha256 in lock for '%s' (expected 64 hex chars)", d->name); lockfile_free(&lf); return false; }
    }
    if(is_locked()){
        if(!ldp){ if(err&&errsz) snprintf(err,errsz,"--locked: dependency '%s' not found in relic.lock", d->name); lockfile_free(&lf); return false; }
        if(lf.target && m->target && strcmp(lf.target,m->target)!=0){ if(err&&errsz) snprintf(err,errsz,"--locked: lock target '%s' does not match project target '%s'", lf.target,m->target); lockfile_free(&lf); return false; }
        if(!ldp->resolved_path || !file_exists(ldp->resolved_path)){ if(err&&errsz) snprintf(err,errsz,"--locked: cached package missing for '%s'", d->name); lockfile_free(&lf); return false; }
        if(d->version && d->version[0] && (ldp->resolved_version||ldp->version) && !semver_match(d->version, ldp->resolved_version?ldp->resolved_version:ldp->version)){ if(err&&errsz) snprintf(err,errsz,"--locked: version constraint for '%s' does not match lock", d->name); lockfile_free(&lf); return false; }
        free(d->resolved_url); d->resolved_url=ldp->resolved_url?dupstr(ldp->resolved_url):NULL; free(d->resolved_sha256); d->resolved_sha256=ldp->sha256?dupstr(ldp->sha256):NULL; free(d->resolved_path); d->resolved_path=dupstr(ldp->resolved_path);
        free(d->resolved_version); d->resolved_version=dupstr(ldp->resolved_version?ldp->resolved_version:(ldp->version?ldp->version:""));
        d->has_resolved_size = ldp->has_size; d->resolved_size = ldp->size;
        free(d->requires); d->requires=ldp->requires?dupstr(ldp->requires):NULL;
        if((ldp->resolved_version||ldp->version)){ free(d->version); d->version=dupstr(ldp->resolved_version?ldp->resolved_version:ldp->version); }
        fprintf(stderr,"relicc: note: using locked package %s at %s\n", d->name, ldp->resolved_path);
        apply_registry_package(ldp->resolved_path,d,cc,ld,binds); lockfile_free(&lf); return true;
    }
    if(!is_update() && ldp && ldp->resolved_path && file_exists(ldp->resolved_path)){
        if(!(d->version && d->version[0] && (ldp->resolved_version||ldp->version) && !semver_match(d->version, ldp->resolved_version?ldp->resolved_version:ldp->version))){
            free(d->resolved_url); d->resolved_url=ldp->resolved_url?dupstr(ldp->resolved_url):NULL; free(d->resolved_sha256); d->resolved_sha256=ldp->sha256?dupstr(ldp->sha256):NULL; free(d->resolved_path); d->resolved_path=dupstr(ldp->resolved_path);
            free(d->resolved_version); d->resolved_version=dupstr(ldp->resolved_version?ldp->resolved_version:(ldp->version?ldp->version:""));
            d->has_resolved_size = ldp->has_size; d->resolved_size = ldp->size;
            free(d->requires); d->requires=ldp->requires?dupstr(ldp->requires):NULL;
            if((ldp->resolved_version||ldp->version)){ free(d->version); d->version=dupstr(ldp->resolved_version?ldp->resolved_version:ldp->version); }
            apply_registry_package(ldp->resolved_path,d,cc,ld,binds); lockfile_free(&lf); return true;
        }
    }
    lockfile_free(&lf);

    ResolvedRegistry reg; if(!resolve_registry(m,d,&reg)){ if(err&&errsz) snprintf(err,errsz,"no registry configured for '%s' (set [registries.*], [registry].url, or RELIC_REGISTRY)", d->name); return false; }
    char ver[128]; ver[0]=0;
    const char*want=(d->version&&d->version[0])?d->version:"latest";
    bool is_range = (!want[0]||strcmp(want,"*")==0||strcmp(want,"latest")==0||want[0]=='^'||want[0]=='~'||strchr(want,'*')||(want[0]=='>'&&want[1]=='='));
    if(is_range){ char versions[128][128]; size_t vn=0; if(load_versions_json(m,&reg,d,versions,128,&vn,NULL,0)){ if(!pick_version(want,versions,vn,ver,sizeof(ver))){ if(err&&errsz) snprintf(err,errsz,"no version matching '%s' for %s", want,d->name); return false; } } else { if(strcmp(want,"*")==0||strcmp(want,"latest")==0) snprintf(ver,sizeof(ver),"latest"); else { if(err&&errsz) snprintf(err,errsz,"cannot resolve version range '%s' for %s (missing versions metadata)", want,d->name); return false; } } }
    else snprintf(ver,sizeof(ver),"%s",want);
    free(d->version); d->version=dupstr(ver);

    char url[2048]; url[0]=0; char sha[256]; sha[0]=0; char e2[512]; e2[0]=0;
    if(!resolve_meta(m,d,&reg,ver,url,sizeof(url),sha,sizeof(sha),e2,sizeof(e2))){ if(err&&errsz) snprintf(err,errsz,"%s",e2[0]?e2:"failed to resolve package metadata"); return false; }
    char*cache=cache_root(m); char pkgroot[1200]; snprintf(pkgroot,sizeof(pkgroot),"%s/%s/%s",cache,d->name,ver); (void)plat_mkdir_p(pkgroot);
    char pkgdir[1400]; if(sha[0]) snprintf(pkgdir,sizeof(pkgdir),"%s/%s",pkgroot,sha); else snprintf(pkgdir,sizeof(pkgdir),"%s/pkg",pkgroot);
    size_t artifact_size=0; bool have_artifact_size=false;
    if(!file_exists(pkgdir)){
        char*archive=plat_make_temp_path(".pkg"); if(!archive){ free(cache); if(err&&errsz) snprintf(err,errsz,"temp file failed"); return false; }
        char fe[512]; fe[0]=0; if(!fetch_url_to_file(url,archive,fe,sizeof(fe))){ if(err&&errsz) snprintf(err,errsz,"failed to download package %s: %s", d->name, fe[0]?fe:url); plat_unlink(archive); free(archive); free(cache); return false; }
        if(!sha256_file_matches(archive,sha)){ if(err&&errsz) snprintf(err,errsz,"sha256 mismatch for %s", d->name); plat_unlink(archive); free(archive); free(cache); return false; }
        have_artifact_size = file_size_bytes(archive,&artifact_size);
        (void)plat_mkdir_p(pkgdir); if(!extract_archive(archive,pkgdir)){ if(err&&errsz) snprintf(err,errsz,"failed to extract package for %s", d->name); plat_unlink(archive); free(archive); free(cache); return false; }
        plat_unlink(archive); free(archive);
    } else {
        /* cached: size unknown unless we stored it; leave as 0 */
    }
    free(cache);
    free(d->resolved_url); d->resolved_url=dupstr(url); free(d->resolved_sha256); d->resolved_sha256=dupstr(sha); free(d->resolved_path); d->resolved_path=dupstr(pkgdir);
    free(d->resolved_version); d->resolved_version=dupstr(ver);
    if(have_artifact_size){ d->has_resolved_size=true; d->resolved_size=artifact_size; }
    apply_registry_package(pkgdir,d,cc,ld,binds);
    return true;
}


static bool merge_transitive_dep(Manifest*m, const char*name, const char*version, const char*source, const char*registry, char*err,size_t errsz){
    for(size_t i=0;i<m->c_dep_count;i++){
        ManifestCDep*e=&m->c_deps[i]; if(!e->name||strcmp(e->name,name)!=0) continue;
        const char*es=e->source?e->source:"auto"; const char*ns=source?source:"auto";
        if(strcmp(es,ns)!=0){ if(err&&errsz) snprintf(err,errsz,"transitive dependency conflict for '%s': source '%s' vs '%s'", name, es, ns); return false; }
        const char*er=e->registry?e->registry:""; const char*nr=registry?registry:"";
        if(strcmp(er,nr)!=0){ if(err&&errsz) snprintf(err,errsz,"transitive dependency conflict for '%s': registry '%s' vs '%s'", name, er[0]?er:"(default)", nr[0]?nr:"(default)"); return false; }
        if(!version_constraint_compatible(e->version, version)){ if(err&&errsz) snprintf(err,errsz,"transitive dependency conflict for '%s': version '%s' vs '%s'", name, e->version?e->version:"*", version?version:"*"); return false; }
        /* keep existing; could narrow ranges in future */
        return true;
    }
    ManifestCDep *nd = manifest_get_or_add_cdep(m, name);
    if(!nd){ if(err&&errsz) snprintf(err,errsz,"oom adding dependency '%s'", name); return false; }
    if(version && version[0]){ free(nd->version); nd->version=dupstr(version); }
    if(source && source[0]){ free(nd->source); nd->source=dupstr(source); }
    if(registry && registry[0]){ free(nd->registry); nd->registry=dupstr(registry); }
    return true;
}

static bool load_transitive_deps_from_pkg(const Manifest*m, ManifestCDep*d, char*err,size_t errsz){
    if(!d->resolved_path) return true;
    /* look for relic.toml inside package */
    char*p1=join2(d->resolved_path,"relic.toml");
    char*p2=join2(d->resolved_path,"package/relic.toml");
    const char*mpath = file_exists(p1)?p1:(file_exists(p2)?p2:NULL);
    if(!mpath){ free(p1); free(p2); return true; }
    Manifest dm; manifest_init(&dm);
    char em[512]; em[0]=0;
    bool ok = manifest_load(mpath, &dm, em, sizeof(em));
    if(!ok){ /* ignore unreadable transitive manifest for now */ manifest_free(&dm); free(p1); free(p2); return true; }
    /* record requires graph edges (sorted, comma-separated) */
    /* build simple list */
    char req[1024]; req[0]=0;
    for(size_t i=0;i<dm.c_dep_count;i++){
        ManifestCDep*td=&dm.c_deps[i];
        if(td->path||td->git) continue; /* local/git transitive not supported in registry graph MVP */
        const char*src = td->source?td->source:"auto";
        const char*reg = td->registry?td->registry:(d->registry?d->registry:NULL);
        if(!merge_transitive_dep((Manifest*)m, td->name, td->version, src, reg, err, errsz)){ manifest_free(&dm); free(p1); free(p2); return false; }
        if(td->name && td->name[0]){
            if(req[0]) strncat(req,",",sizeof(req)-strlen(req)-1);
            strncat(req,td->name,sizeof(req)-strlen(req)-1);
        }
    }
    if(req[0]){ free(d->requires); d->requires=dupstr(req); }
    manifest_free(&dm); free(p1); free(p2); return true;
}

static int dep_name_cmp(const void*a,const void*b){
    const ManifestCDep*da=(const ManifestCDep*)a; const ManifestCDep*db=(const ManifestCDep*)b;
    const char*na=da->name?da->name:""; const char*nb=db->name?db->name:""; return strcmp(na,nb);
}

bool pkg_prepare_manifest(Manifest*m, PkgStrList*cc_args, PkgStrList*link_args, PkgStrList*bind_sources, PkgStrList*shim_c_files, char*err,size_t errsz){
    (void)shim_c_files;
    /* deterministic order for resolution */
    /* (keep manifest order stable for root entries; sort only for conflict determinism checks by scanning) */
    /* basic deterministic conflict check (name collisions with incompatible constraints/source/registry) */
    for(size_t i=0;i<m->c_dep_count;i++){
        for(size_t j=i+1;j<m->c_dep_count;j++){
            ManifestCDep*a=&m->c_deps[i], *b=&m->c_deps[j];
            if(!a->name||!b->name||strcmp(a->name,b->name)!=0) continue;
            const char*as=a->source?a->source:"auto"; const char*bs=b->source?b->source:"auto";
            if(strcmp(as,bs)!=0){ if(err&&errsz) snprintf(err,errsz,"dependency conflict for '%s': source '%s' vs '%s'", a->name,as,bs); return false; }
            const char*ar=a->registry?a->registry:""; const char*br=b->registry?b->registry:"";
            if(strcmp(ar,br)!=0){ if(err&&errsz) snprintf(err,errsz,"dependency conflict for '%s': registry '%s' vs '%s'", a->name,ar[0]?ar:"(default)",br[0]?br:"(default)"); return false; }
            if(!version_constraint_compatible(a->version,b->version)){
                if(err&&errsz) snprintf(err,errsz,"dependency conflict for '%s': version '%s' vs '%s'", a->name,a->version?a->version:"*",b->version?b->version:"*");
                return false;
            }
        }
    }
    if(is_locked() && !pkg_validate_lock_for_manifest(m,err,errsz)) return false;

    /* resolve registry-provided deps with simple transitive graph expansion */
    for(size_t i=0;i<m->c_dep_count;i++){
        ManifestCDep*d=&m->c_deps[i];
        bool is_relic=(d->path||d->git||(d->kind&&strcmp(d->kind,"relic")==0));
        if(is_relic) continue;
        bool registry_only = d->source && (strcmp(d->source,"registry")==0 || strcmp(d->source,"official")==0);
        bool source_system = d->source && strcmp(d->source,"system")==0;
        bool source_pathgit = d->source && (strcmp(d->source,"path")==0 || strcmp(d->source,"git")==0);
        bool has_reg = (d->registry&&d->registry[0]) || (m->default_registry&&m->default_registry[0]) || (m->registry&&m->registry[0]) || (getenv("RELIC_REGISTRY")&&getenv("RELIC_REGISTRY")[0]) || m->registry_count>0;
        bool want_registry = registry_only || (!source_system && !source_pathgit && has_reg && (d->source==NULL || strcmp(d->source,"auto")==0 || strcmp(d->source,"registry")==0 || strcmp(d->source,"official")==0));
        if(want_registry){
            if(!resolve_and_install_registry_dep(m,&m->c_deps[i],cc_args,link_args,bind_sources,err,errsz)) return false;
            if(!load_transitive_deps_from_pkg(m,&m->c_deps[i],err,errsz)) return false;
            /* load_transitive_deps_from_pkg may realloc m->c_deps; re-fetch by index next iter */
        }
    }
    /* deterministic final ordering */
    if(m->c_dep_count>1) qsort(m->c_deps, m->c_dep_count, sizeof(ManifestCDep), dep_name_cmp);

    (void)is_update;
    write_lockfile(m);
    return true;
}


