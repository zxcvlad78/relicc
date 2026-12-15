#ifndef RELIC_PLATFORM_H
#define RELIC_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>

bool plat_file_exists(const char *path);
char *plat_realpath(const char *path); /* malloc'd or NULL */
int plat_mkdir_p(const char *path);
int plat_unlink(const char *path);
char *plat_make_temp_path(const char *suffix); /* malloc'd */
int plat_run_process(char *const argv[]);
char *plat_run_capture(const char *cmd); /* malloc'd */
int plat_run_argv_capture(char *const argv[], const char *stdout_path); /* runs argv, redirects stdout to file */
const char *plat_path_sep(void);
const char *plat_exe_suffix(void);

#endif
