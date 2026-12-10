#include <stdio.h>
#include <stdint.h>

#include "hexout.h"

/* Upper 16 address bits of the last emitted record; -1 forces an
 * extended linear address record before the first data record. */
static int hex_ela = -1;

void
hex_record(FILE *f, uint8_t type, uint16_t addr, const uint8_t *data, uint8_t len)
{
	uint8_t sum = len + (addr >> 8) + (addr & 0xff) + type;
	unsigned i;

	fprintf(f, ":%02X%04X%02X", len, addr, type);
	for (i = 0; i < len; i++) {
		fprintf(f, "%02X", data[i]);
		sum += data[i];
	}
	fprintf(f, "%02X\n", (uint8_t)-sum);
}

void
hex_region(FILE *f, const uint8_t *image, uint32_t start, uint32_t end)
{
	uint32_t addr;

	for (addr = start; addr < end; ) {
		uint32_t n = end - addr;

		if (n > 16)
			n = 16;
		if ((int)(addr >> 16) != hex_ela) {
			uint8_t ela[2];

			hex_ela = addr >> 16;
			ela[0] = hex_ela >> 8;
			ela[1] = hex_ela & 0xff;
			hex_record(f, 0x04, 0, ela, 2);
		}
		hex_record(f, 0x00, addr & 0xffff, image + addr, n);
		addr += n;
	}
}
