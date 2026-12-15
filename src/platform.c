#define _GNU_SOURCE
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#include <io.h>
#include <direct.h>
#include <sys/stat.h>
#ifndef R_OK
#define R_OK 4
#endif
#ifndef F_OK
#define F_OK 0
#endif

bool plat_file_exists(const char *path) { return _access(path, 0) == 0; }
char *plat_realpath(const char *path) {
    char buf[4096];
    if (!_fullpath(buf, path, sizeof(buf))) return _strdup(path);
    return _strdup(buf);
}
int plat_mkdir_p(const char *path) {
    if (!path || !*path) return -1;
    char tmp[4096]; strncpy(tmp, path, sizeof(tmp)-1); tmp[sizeof(tmp)-1]=0;
    size_t len = strlen(tmp);
    for (size_t i=0;i<len;i++) if (tmp[i]=='/') tmp[i]='\\';
    for (size_t i=1;i<=len;i++) {
        if (tmp[i]=='\\' || tmp[i]=='\0') {
            char c = tmp[i]; tmp[i]=0;
            if (strlen(tmp) > 0 && !(strlen(tmp)==2 && tmp[1]==':')) {
                _mkdir(tmp);
            }
            tmp[i]=c;
        }
    }
    return 0;
}
int plat_unlink(const char *path) { return _unlink(path); }
char *plat_make_temp_path(const char *suffix) {
    char tmpdir[MAX_PATH];
    DWORD n = GetTempPathA((DWORD)sizeof(tmpdir), tmpdir);
    if (n == 0 || n >= sizeof(tmpdir)) strcpy(tmpdir, ".");
    char name[MAX_PATH];
    if (!GetTempFileNameA(tmpdir, "rlc", 0, name)) return NULL;
    /* GetTempFileNameA creates file; append suffix by renaming */
    size_t need = strlen(name) + strlen(suffix) + 1;
    char *out = (char*)malloc(need);
    if (!out) { DeleteFileA(name); return NULL; }
    snprintf(out, need, "%s%s", name, suffix);
    /* replace: remove original, create new empty file at out path */
    DeleteFileA(name);
    FILE *f = fopen(out, "wb");
    if (!f) { free(out); return NULL; }
    fclose(f);
    return out;
}
int plat_run_process(char *const argv[]) {
    if (!argv || !argv[0]) return -1;
    /* _spawnvp expects const char* const* */
    intptr_t rc = _spawnvp(_P_WAIT, argv[0], (const char* const*)argv);
    if (rc == -1) { perror("_spawnvp"); return -1; }
    return (int)rc;
}
char *plat_run_capture(const char *cmd) {
    FILE *p = _popen(cmd, "r");
    if (!p) return NULL;
    size_t cap=0,len=0; char *buf=NULL; int ch;
    while ((ch=fgetc(p))!=EOF) {
        if (len+2>cap) { size_t nc=cap?cap*2:256; char *nb=(char*)realloc(buf,nc); if(!nb){ free(buf); _pclose(p); return NULL; } buf=nb; cap=nc; }
        buf[len++]=(char)ch;
    }
    if (buf) buf[len]=0;
    int rc = _pclose(p);
    if (rc != 0) { free(buf); return NULL; }
    return buf;
}
int plat_run_argv_capture(char *const argv[], const char *stdout_path) {
    if (!argv || !argv[0] || !stdout_path) return -1;
    SECURITY_ATTRIBUTES sa; memset(&sa,0,sizeof(sa)); sa.nLength=sizeof(sa); sa.bInheritHandle=TRUE;
    HANDLE hOut = CreateFileA(stdout_path, GENERIC_WRITE, FILE_SHARE_READ|FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hOut == INVALID_HANDLE_VALUE) return -1;
    /* build command line */
    char cmd[32768]; size_t off=0;
    for (int i=0; argv[i]; i++) {
        int need_quote = strchr(argv[i],' ') || strchr(argv[i],'\t') || strchr(argv[i],'"');
        if (off + strlen(argv[i]) + 4 >= sizeof(cmd)) { CloseHandle(hOut); return -1; }
        if (i) cmd[off++]=' ';
        if (need_quote) cmd[off++]='"';
        for (const char *p=argv[i]; *p; p++) { if (*p=='"') { cmd[off++]='\\'; cmd[off++]='"'; } else cmd[off++]=*p; }
        if (need_quote) cmd[off++]='"';
        cmd[off]=0;
    }
    STARTUPINFOA si; PROCESS_INFORMATION pi; memset(&si,0,sizeof(si)); memset(&pi,0,sizeof(pi));
    si.cb = sizeof(si); si.dwFlags |= STARTF_USESTDHANDLES;
    si.hStdOutput = hOut; si.hStdError = GetStdHandle(STD_ERROR_HANDLE); si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    CloseHandle(hOut);
    if (!ok) return -1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code=1; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return (int)code;
}
const char *plat_path_sep(void) { return "\\"; }
const char *plat_exe_suffix(void) { return ".exe"; }

#else
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <limits.h>
#include <fcntl.h>

bool plat_file_exists(const char *path) { return access(path, R_OK) == 0; }
char *plat_realpath(const char *path) {
    char *r = realpath(path, NULL);
    if (!r) return strdup(path);
    return r;
}
int plat_mkdir_p(const char *path) {
    if (!path || !*path) return -1;
    char tmp[4096]; strncpy(tmp, path, sizeof(tmp)-1); tmp[sizeof(tmp)-1]=0;
    size_t len = strlen(tmp);
    if (len == 0) return -1;
    if (tmp[len-1] == '/') tmp[len-1] = 0;
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}
int plat_unlink(const char *path) { return unlink(path); }
char *plat_make_temp_path(const char *suffix) {
    const char *tmp=getenv("TMPDIR"); if(!tmp||!*tmp) tmp="/tmp";
    size_t n=strlen(tmp)+32+strlen(suffix); char *buf=(char*)malloc(n); if(!buf) return NULL;
    snprintf(buf,n,"%s/relicc-XXXXXX%s", tmp, suffix);
    int fd=mkstemps(buf,(int)strlen(suffix)); if(fd<0){ free(buf); return NULL; } close(fd); return buf;
}
int plat_run_process(char *const argv[]) {
    pid_t pid=fork(); if(pid<0){ perror("fork"); return -1; }
    if(pid==0){ execvp(argv[0],argv); perror("execvp"); _exit(127); }
    int status=0; if(waitpid(pid,&status,0)<0){ perror("waitpid"); return -1; }
    if(WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}
char *plat_run_capture(const char *cmd) {
    FILE *p = popen(cmd, "r");
    if (!p) return NULL;
    size_t cap=0,len=0; char *buf=NULL; int ch;
    while ((ch=fgetc(p))!=EOF) {
        if (len+2>cap) { size_t nc=cap?cap*2:256; char *nb=(char*)realloc(buf,nc); if(!nb){ free(buf); pclose(p); return NULL; } buf=nb; cap=nc; }
        buf[len++]=(char)ch;
    }
    if (buf) buf[len]=0;
    int rc = pclose(p);
    if (rc != 0) { free(buf); return NULL; }
    return buf;
}
int plat_run_argv_capture(char *const argv[], const char *stdout_path) {
    if (!argv || !argv[0] || !stdout_path) return -1;
    pid_t pid=fork();
    if(pid<0) return -1;
    if(pid==0){
        int fd = open(stdout_path, O_WRONLY|O_CREAT|O_TRUNC, 0644);
        if (fd < 0) _exit(127);
        dup2(fd, STDOUT_FILENO);
        close(fd);
        execvp(argv[0], argv);
        _exit(127);
    }
    int status=0; if(waitpid(pid,&status,0)<0) return -1;
    if(WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}
const char *plat_path_sep(void) { return "/"; }
const char *plat_exe_suffix(void) { return ""; }
#endif
