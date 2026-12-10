#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "codec.h"
#include "util.h"
#include "key.h"

/* Extract key options -k/-d/-m from the argument list, compacting it in
 * place. Returns the new number of arguments; *argv stays NULL
 * terminated. */
int
eat_key_opts(char **argv, struct keysrc *k, int *have_key)
{
	char **out = argv;

	for (char **a = argv; *a; a++) {
		if (strcmp(*a, "-k") == 0 && a[1]) {
			size_t n;
			uint8_t *key = hex_decode(*++a, &n);

			if (key == NULL || n != 16)
				fatal("-k needs a 16-byte key (32 hex digits)");
			memcpy(k->key, key, 16);
			snprintf(k->desc, sizeof k->desc, "given with -k");
			free(key);
			*have_key = 1;
			continue;
		}
		if (strcmp(*a, "-d") == 0 && a[1]) {
			key_from_dump(k, *++a);
			*have_key = 1;
			continue;
		}
		if (strcmp(*a, "-m") == 0 && a[1]) {
			key_from_mac(k, *++a);
			*have_key = 1;
			continue;
		}
		*out++ = *a;
	}
	*out = NULL;
	return (int)(out - argv);
}

/* ---- key resolution ------------------------------------------------ */


/* Fill k with the factory-default M-Key derived from a BLE MAC:
 * 12 ASCII hex digits of the printed address plus the tag "MOOF". */
void
key_from_mac(struct keysrc *k, const char *dirty)
{
	size_t n;
	uint8_t *raw = hex_decode(dirty, &n);

	if (raw == NULL || n != 6)
		fatal("-m needs a 12-hex-digit MAC address");
	for (size_t i = 0; i < 6; i++)
		sprintf((char *)k->key + i * 2, "%02X", raw[i]);
	memcpy(k->key + 12, "MOOF", 4);
	snprintf(k->desc, sizeof k->desc,
	    "factory default from MAC %02X:%02X:%02X:%02X:%02X:%02X",
	    raw[0], raw[1], raw[2], raw[3], raw[4], raw[5]);
	free(raw);
}

void
key_from_dump(struct keysrc *k, const char *path)
{
	size_t n;
	uint8_t *dump = read_file(path, &n);

	if (n < MKEY_OFFSET + SLOT_BYTES)
		fatal("%s: too small to hold the secrets sector", path);

	uint8_t *rec = dump + MKEY_OFFSET;
	uint32_t stored = (uint32_t)rec[0x1c] | ((uint32_t)rec[0x1d] << 8) |
	    ((uint32_t)rec[0x1e] << 16) | ((uint32_t)rec[0x1f] << 24);

	if (crc32_le(rec, 0x1c) == stored) {
		memcpy(k->key, rec, 16);
		snprintf(k->desc, sizeof k->desc,
		    "slot 0x%02X of %s (record CRC 0x%08X OK)",
		    MKEY_SLOT, path, stored);
	} else {
		/* Unprovisioned: the firmware derives the MAC default. The
		 * MAC sits further up the sector as 16 ASCII bytes, the
		 * last four of which are the "MOOF" signature. */
		if (n < MAC_OFFSET + 16)
			fatal("%s: M-Key record CRC invalid and the dump is "
			    "too small for the MAC at 0x%X", path,
			    (unsigned)MAC_OFFSET);
		uint8_t *macb = dump + MAC_OFFSET;
		if (memcmp(macb + 12, "MOOF", 4) != 0)
			fatal("%s: M-Key record CRC invalid (unprovisioned) "
			    "and no \"MOOF\" signature at 0x%X", path,
			    (unsigned)MAC_OFFSET);
		memcpy(k->key, macb, 16);
		snprintf(k->desc, sizeof k->desc,
		    "%s is unprovisioned, MAC default from 0x%X", path,
		    (unsigned)MAC_OFFSET);
	}
	free(dump);
}

