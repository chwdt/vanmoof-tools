#include <stdio.h>
#include <stdint.h>

#include "codec.h"

/* ---- sub-command / status naming ----------------------------------- */

const char *
subcmd_name(uint16_t subcmd)
{
	switch (subcmd) {
	case 1:		return "write-record";
	case 2:		return "set-mfg-key";
	case 3:		return "delete-record";
	case 4:		return "heartbeat";
	case 5:		return "fwd-async";
	case 6:		return "erase-secrets";
	case 7:		return "bulk-import";
	case 8:		return "fwd-sync";
	case 9:
	case 0xa:	return "reserved";
	default:	return "unknown";
	}
}

const char *
status_name(uint8_t status)
{
	switch (status) {
	case 0:		return "ok";
	case 1:		return "CRC mismatch";
	case 3:		return "unknown sub-command";
	case 4:		return "fwd-sync error (-3)";
	case 5:		return "erase/reserved/other failure";
	case 6:		return "delete/heartbeat failed";
	case 7:		return "key write failed / bulk import: no room";
	case 8:		return "bulk import alloc failed / fwd-sync error (-1)";
	case 9:		return "fwd-sync error (-2)";
	case 10:	return "fwd-sync error (-4)";
	default:	return "code not produced by firmware";
	}
}

/* Print the set bits of a permission mask, one line per bit, with the
 * meaning each bit carries in the GATT registry. The enforcement is
 * asymmetrical, a firmware bug (security finding S3): the write gate
 * reads the requirement as one byte (entry[0x14]) and compares it
 * against the runtime mask, so only the bits up to 0x80 gate writes;
 * the read gate compares the full requirement u32 (entry+0x10), so
 * 0x100 gates reads for real. Purely an interpretation aid: the mask
 * value itself is printed by the caller as a wire field. */
void
print_perm_bits(uint32_t m)
{
	static const struct {
		uint32_t	bit;
		const char	*meaning;
	} table[] = {
		{ 0x001,	"unused by any registry entry" },
		{ 0x002,	"backup code / SoC write (0x5503)" },
		{ 0x004,	"lock state machine + alarm (0x5523, 0x5524)" },
		{ 0x008,	"firmware update (0x5511, 0x5512)" },
		{ 0x010,	"unused by any registry entry" },
		{ 0x020,	"unused by any registry entry" },
		{ 0x040,	"unused by any registry entry" },
		{ 0x080,	"lock / unlock command (0x5521)" },
	};
	int printed = 0;

	for (size_t i = 0; i < sizeof table / sizeof table[0]; i++) {
		if (m & table[i].bit) {
			printf("    bit 0x%03X  %s\n", table[i].bit,
			    table[i].meaning);
			printed = 1;
		}
	}
	if (m & 0x100u) {
		printf("    bit 0x100  settings bucket (ride settings, "
		    "wheel, modem, sounds, lights, factory test, logs); "
		    "never enforced on writes (byte-load bug), enforced "
		    "on reads\n");
		printed = 1;
	}
	if (m & 0xfffffe00u) {
		printf("    reserved  :");
		for (int b = 10; b < 32; b++) {
			if (m & (1u << b))
				printf(" 0x%03X", 1u << b);
		}
		printf(" (required by nothing; only the dead 0x5573 entry "
		    "wants 0xFFFFFFFF)\n");
		printed = 1;
	}
	if (!printed)
		printf("    (no permission bits set)\n");
}

/* Classify a permission mask by what it actually grants. The enforced
 * distinctions in the registry are the backup-code bit (0x002), the
 * firmware-update bit (0x008) and the lock-related bits; key ids mean
 * nothing the firmware checks, so this is the only honest basis for
 * a label. */
const char *
perm_class(uint32_t m)
{
	int backup = (m & 0x002) != 0;
	int update = (m & 0x008) != 0;

	if (m == 0)
		return "no gated rights (dormant)";
	if (m == 0xffffffffu)
		return "everything (the unprovisioned default mask)";
	if (backup && update)
		return "full: backup code and firmware update included";
	if (backup)
		return "partial: backup code, no firmware update";
	if (update)
		return "partial: firmware update, no backup code";
	return "rider: no backup code, no firmware update";
}

