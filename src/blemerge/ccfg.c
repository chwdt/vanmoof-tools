#include <stdio.h>

#include "ccfg.h"
#include "flash.h"
#include "util.h"

static const char *
tap_state(uint32_t reg, int shift)
{
	return ((reg >> shift) & 0xff) == TAP_ENABLE ? "enabled" : "disabled";
}

static const char *ccfg_field_name[CCFG_LEN / 4] = {
	"EXT_LF_CLK",		"MODE_CONF_1",		"SIZE_AND_DIS_FLAGS",
	"MODE_CONF",		"VOLT_LOAD_0",		"VOLT_LOAD_1",
	"RTC_OFFSET",		"FREQ_OFFSET",		"IEEE_MAC_0",
	"IEEE_MAC_1",		"IEEE_BLE_0",		"IEEE_BLE_1",
	"BL_CONFIG",		"ERASE_CONF",		"CCFG_TI_OPTIONS",
	"CCFG_TAP_DAP_0",	"CCFG_TAP_DAP_1",	"IMAGE_VALID_CONF",
	"CCFG_PROT_31_0",	"CCFG_PROT_63_32",	"CCFG_PROT_95_64",
	"CCFG_PROT_127_96",
};

static void
dump_ccfg(const uint8_t *page)
{
	unsigned i;

	for (i = 0; i < CCFG_LEN / 4; i++) {
		uint32_t off = CCFG_BASE - BLEBOOT_BASE + i * 4;

		printf("          0x%05x  %-18s 0x%08x\n",
			BLEBOOT_BASE + off, ccfg_field_name[i], rd32(page + off));
	}
}

void
ccfg_report(const uint8_t *boot_page, int verbose)
{
	uint32_t bl_config, erase_conf, ti_options, tap_dap_0, tap_dap_1,
	    image_valid;

	/* ---- CCFG ---- */

	bl_config = rd32(boot_page + (CCFG_BL_CONFIG - BLEBOOT_BASE));
	erase_conf = rd32(boot_page + (CCFG_ERASE_CONF - BLEBOOT_BASE));
	ti_options = rd32(boot_page + (CCFG_TI_OPTIONS - BLEBOOT_BASE));
	tap_dap_0 = rd32(boot_page + (CCFG_TAP_DAP_0 - BLEBOOT_BASE));
	tap_dap_1 = rd32(boot_page + (CCFG_TAP_DAP_1 - BLEBOOT_BASE));
	image_valid = rd32(boot_page + (CCFG_IMAGE_VALID_CONF - BLEBOOT_BASE));

	printf("ccfg    : CCFG_BL_CONFIG        0x%08x  rom serial boot loader %s\n",
		bl_config, ((bl_config >> 24) & 0xff) == TAP_ENABLE ? "enabled" : "disabled");
	printf("          CCFG_ERASE_CONF       0x%08x  chip erase %s, bank erase %s\n",
		erase_conf, (erase_conf >> 8) & 1 ? "enabled" : "DISABLED",
		erase_conf & 1 ? "enabled" : "DISABLED");
	printf("          CCFG_TI_OPTIONS       0x%08x  ti failure analysis %s\n",
		ti_options, tap_state(ti_options, 0));
	printf("          CCFG_TAP_DAP_0        0x%08x  cpu dap %s, pwrprof tap %s, test tap %s\n",
		tap_dap_0, tap_state(tap_dap_0, 16), tap_state(tap_dap_0, 8),
		tap_state(tap_dap_0, 0));
	printf("          CCFG_TAP_DAP_1        0x%08x  pbist2 tap %s, pbist1 tap %s, aon tap %s\n",
		tap_dap_1, tap_state(tap_dap_1, 16), tap_state(tap_dap_1, 8),
		tap_state(tap_dap_1, 0));
	printf("          CCFG_IMAGE_VALID_CONF 0x%08x  rom boots this address\n",
		image_valid);
	printf("          => jtag/xds110 is %s in the input image\n",
		((tap_dap_0 >> 16) & 0xff) == TAP_ENABLE ? "usable" : "locked out");
	if (verbose)
		dump_ccfg(boot_page);
}

void
ccfg_report_keep(const uint8_t *boot_page, int *warnings)
{
	uint32_t tap_dap_0 = rd32(boot_page + (CCFG_TAP_DAP_0 - BLEBOOT_BASE));

	printf("ccfg    : left untouched (-k)\n");
	if (((tap_dap_0 >> 16) & 0xff) != TAP_ENABLE) {
		printf("warning : the merged image locks the debug port again on "
			"the first boot\n");
		(*warnings)++;
	}
}

void
ccfg_apply_unlock(uint8_t *image, const uint8_t *boot_page)
{
	uint32_t ti_options = rd32(boot_page + (CCFG_TI_OPTIONS - BLEBOOT_BASE));
	uint32_t tap_dap_0 = rd32(boot_page + (CCFG_TAP_DAP_0 - BLEBOOT_BASE));
	uint32_t tap_dap_1 = rd32(boot_page + (CCFG_TAP_DAP_1 - BLEBOOT_BASE));

	wr32(image + CCFG_TI_OPTIONS,
		(ti_options & ~0xffu) | (TI_OPTIONS_OPEN & 0xffu));
	wr32(image + CCFG_TAP_DAP_0,
		(tap_dap_0 & 0xff000000u) | (TAP_DAP_OPEN & 0x00ffffffu));
	wr32(image + CCFG_TAP_DAP_1,
		(tap_dap_1 & 0xff000000u) | (TAP_DAP_OPEN & 0x00ffffffu));

	printf("unlock  : CCFG_TI_OPTIONS       0x%08x -> 0x%08x\n",
		ti_options, rd32(image + CCFG_TI_OPTIONS));
	printf("          CCFG_TAP_DAP_0        0x%08x -> 0x%08x\n",
		tap_dap_0, rd32(image + CCFG_TAP_DAP_0));
	printf("          CCFG_TAP_DAP_1        0x%08x -> 0x%08x\n",
		tap_dap_1, rd32(image + CCFG_TAP_DAP_1));
	printf("          => jtag/xds110 stays usable after flashing\n");
}
