#ifndef BLEMERGE_HEXOUT_H
#define BLEMERGE_HEXOUT_H

#include <stdio.h>
#include <stdint.h>

/* Intel HEX output. Record emission: hex_record writes one record of
 * the given type, hex_region writes a flat address range as 16-byte
 * type 00 records, inserting extended linear address (type 04) records
 * whenever the upper 16 address bits change. */
void hex_record(FILE *f, uint8_t type, uint16_t addr, const uint8_t *data,
    uint8_t len);
void hex_region(FILE *f, const uint8_t *image, uint32_t start, uint32_t end);

#endif
