#ifndef BACKUPCODE_CONFIG_H
#define BACKUPCODE_CONFIG_H

#include "util.h"

/* --- config banks (their own 16 KB sectors on the STM32F413) --------------- */
#define CONFIG_BANK_A   0x08008000u   /* flash sector 2 */
#define CONFIG_BANK_B   0x0800C000u   /* flash sector 3 */
#define CONFIG_SECTOR_A 2u
#define CONFIG_SECTOR_B 3u
#define RECORD_WORDS    0x34u         /* 0xD0 bytes: 0x33 data words + 1 CRC word */

/*
 * MPEG-2 CRC-32 (poly 0x04C11DB7, init 0xFFFFFFFF, no reflection, over
 * little-endian 32-bit words) -- exactly the STM32 hardware CRC unit the
 * firmware uses, and the same algorithm as vanmoof-tools crc32.c
 * (crc32_calculate). Storing crc(0xFFFFFFFF, w, 0x33) in w[0x33] makes a fresh
 * CRC over all 0x34 words read 0, which is the loader's record check.
 */
uint32_t crc32_mpeg2(uint32_t crc, const volatile uint32_t *p, uint32_t words);

/* A config bank is valid iff the MPEG-2 CRC over all 0x34 words is 0. */
int bank_valid(uint32_t bank);

/* The dual banks are meant to be identical copies -- return 1 if any of the
 * 0x34 record words differ between them. */
int banks_differ(uint32_t a, uint32_t b);

#endif
