#include <stdio.h>
#include <string.h>

#include "flash.h"
#include "ccfg.h"
#include "util.h"

/* The boot loader is the last flash page. Accept either the bare page
 * or a full 352 KB flash dump, in which case the page is sliced out. */
const uint8_t *
bleboot_page(const uint8_t *buf, size_t len)
{
	if (len == PAGE_SIZE)
		return buf;
	if (len == FLASH_SIZE)
		return buf + BLEBOOT_BASE;
	return NULL;
}

void
bleboot_report(const uint8_t *boot_page, size_t boot_len, const char *boot_path,
    int *warnings)
{
	uint32_t sp, pc, image_valid;

	/* ---- bleboot ---- */

	sp = rd32(boot_page);
	pc = rd32(boot_page + 4);
	image_valid = rd32(boot_page + (CCFG_IMAGE_VALID_CONF - BLEBOOT_BASE));

	printf("bleboot : %s\n", boot_path);
	if (boot_len == FLASH_SIZE)
		printf("          full flash dump, using the last page\n");
	printf("          %u B, flash 0x%08x..0x%08x, sp 0x%08x, reset 0x%08x\n",
		PAGE_SIZE, BLEBOOT_BASE, BLEBOOT_BASE + PAGE_SIZE - 1, sp, pc);
	if (memcmp(boot_page + (BVER_BASE - BLEBOOT_BASE), "BVER", 4) == 0)
		printf("          version \"%.11s %.8s\"\n",
			boot_page + (BVER_BASE - BLEBOOT_BASE) + 4,
			boot_page + (BVER_TIME - BLEBOOT_BASE));
	if ((sp & 0xfff00000u) != 0x20000000u || pc < BLEBOOT_BASE ||
	    pc >= BLEBOOT_BASE + PAGE_SIZE) {
		printf("warning : the page does not start with a plausible CC2642R1F "
			"vector table\n");
		(*warnings)++;
	}
	if (image_valid != BLEBOOT_BASE) {
		printf("warning : IMAGE_VALID_CONF is 0x%08x, the ROM will not boot "
			"0x%05x\n", image_valid, BLEBOOT_BASE);
		(*warnings)++;
	}
}
