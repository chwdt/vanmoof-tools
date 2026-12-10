#ifndef BLEMERGE_UTIL_H
#define BLEMERGE_UTIL_H

#include <stddef.h>
#include <stdint.h>

extern const char *progname;

uint32_t rd32(const uint8_t *p);
void wr32(uint8_t *p, uint32_t v);
uint8_t *read_file(const char *path, size_t *lenp);

#endif
