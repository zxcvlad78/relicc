#ifndef RELIC_MANIFEST_H
#define RELIC_MANIFEST_H

#include <stddef.h>
#include <stdbool.h>

typedef struct { char **items; size_t count; size_t cap; } ManifestStrList;

typedef struct {
    char *name;
    char *version;     /* optional, informational / pkg-config min version */
    char *header;      /* optional: single C header to bind (compat) */
    ManifestStrList headers;     /* optional: multiple C headers to bind */
    char *pkg_config;  /* optional: pkg-config package name */
    ManifestStrList link;        /* -l names */
    ManifestStrList include_dirs;/* -I dirs */
    ManifestStrList lib_dirs;    /* -L dirs */
    ManifestStrList cflags;      /* extra compile flags */
    ManifestStrList ldflags;     /* extra link flags */
    /* Relic crate source (for [dependencies]) */
    char *path;        /* local path dependency */
    char *git;         /* git repository */
    char *rev;
    char *tag;
    char *branch;
    char *kind;        /* "c" or "relic" (optional) */
    char *source;      /* auto|system|registry|git|path */
    char *registry;    /* registry name (for source=registry/auto) */
    /* resolved (runtime, for lockfile) */
    char *resolved_url;
    char *resolved_sha256;
    char *resolved_path;
    char *resolved_version;
    char *requires; /* comma-separated dependency names (graph edges) */
    size_t resolved_size;
    bool has_resolved_size;
} ManifestCDep;

typedef struct {
    char *name;
    char *kind;   /* index-http | index-file | index-git | api */
    char *url;
    char *path;
    char *ref;
    int priority; /* lower = earlier */
} ManifestRegistry;

typedef struct {
    char *name;
    char *version;
    char *type;
    char *entry;       /* default src/main.rl */
    char *target;      /* native|c */
    char *cc;
    char *registry;    /* legacy default registry URL */
    char *default_registry; /* registry name */
    ManifestStrList cflags;
    ManifestStrList ldflags;

    ManifestCDep *c_deps;
    size_t c_dep_count;
    size_t c_dep_cap;

    ManifestRegistry *registries;
    size_t registry_count;
    size_t registry_cap;

    char *path; /* manifest path */
    char *dir;  /* manifest directory */
} Manifest;

void manifest_init(Manifest *m);
void manifest_free(Manifest *m);
bool manifest_load(const char *path, Manifest *m, char *err, size_t errsz);
/* Find relic.toml starting from start_dir (or cwd) upward. Returns malloc'd path or NULL. */
char *manifest_find(const char *start_dir);
/* Save manifest back (used by add). */
bool manifest_save(const Manifest *m, char *err, size_t errsz);
/* Add/update a C dep. */
ManifestCDep *manifest_get_or_add_cdep(Manifest *m, const char *name);

void manifest_strlist_push(ManifestStrList *l, const char *s);
bool manifest_strlist_has(ManifestStrList *l, const char *s);

#endif
