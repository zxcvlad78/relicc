#ifndef RELIC_SHA256_H
#define RELIC_SHA256_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
void relic_sha256(const unsigned char *data, size_t len, unsigned char out[32]);
bool relic_sha256_file_hex(const char *path, char out_hex[65]);
bool relic_is_sha256_hex(const char *s);
#endif
