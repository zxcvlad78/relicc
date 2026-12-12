#ifndef RELIC_FS_H
#define RELIC_FS_H

#include <stddef.h>
#include <stdbool.h>

char *fs_read_file(const char *path, size_t *out_len);
bool fs_has_ext(const char *path, const char *ext);
const char *fs_basename(const char *path);

#endif
