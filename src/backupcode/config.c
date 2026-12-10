#include "config.h"

uint32_t
crc32_mpeg2(uint32_t crc, const volatile uint32_t *p, uint32_t words)
{
	uint32_t i, b;

	for (i = 0; i < words; i++) {
		crc ^= p[i];
		for (b = 0; b < 32; b++) {
			if (crc & 0x80000000u)
				crc = (crc << 1) ^ 0x04C11DB7u;
			else
				crc <<= 1;
		}
	}
	return crc;
}

int
bank_valid(uint32_t bank)
{
	return crc32_mpeg2(0xFFFFFFFFu, (const volatile uint32_t *)bank, RECORD_WORDS) == 0;
}

int
banks_differ(uint32_t a, uint32_t b)
{
	const volatile uint32_t *pa = (const volatile uint32_t *)a;
	const volatile uint32_t *pb = (const volatile uint32_t *)b;
	uint32_t i;

	for (i = 0; i < RECORD_WORDS; i++)
		if (pa[i] != pb[i])
			return 1;
	return 0;
}
