/*
 * ble-merge - build one flashable CC2642R1F image out of a bleware +
 * bleboot pair, with the CCFG debug lock removed.
 *
 * The VanMoof S3/X3 BLE module (TI CC2642R1F, 352 KB internal flash)
 * keeps its two images in two separate places:
 *
 *   0x00000000  bleware - TI "OAD NVM1" application image: OAD header
 *                         at offset 0, vector table at prgEntry (0x90)
 *   0x00056000  bleboot - the BIM (TI Boot Image Manager), the last
 *                         8 KB page; the 88-byte CCFG sits at its end
 *                         at 0x00057FA8
 *
 * A programmer talking to a mass-erased chip (SmartRF Flash Programmer
 * 2, UniFlash, OpenOCD) wants a single image, so this tool lays both
 * out in one 352 KB flat image - 0xFF everywhere else - and writes it
 * as raw binary or Intel HEX.
 *
 * While doing that it clears the OEM debug lock in the CCFG. VanMoof
 * ships CCFG_TAP_DAP_0 = CCFG_TAP_DAP_1 = 0xFF000000 and
 * CCFG_TI_OPTIONS = 0xFFFFFF00: every TAP-enable field is 0x00 and
 * only the value 0xC5 enables a TAP, so the CPU DAP is off and an
 * XDS110 gets no further than the ICEPick router ("A router subpath
 * could not be accessed. A security error has probably occurred.").
 * Flashing that CCFG back would lock the part again the moment it
 * boots, so ble-merge writes the unlocked values instead - the very
 * same ones ble-patch's `dump ccfg` command writes at runtime
 * (0xFFFFFFC5 / 0xFFC5C5C5 / 0xFFC5C5C5), so a patched bleware
 * recognises its own marker and leaves the boot loader page alone.
 *
 * Nothing else is touched: both images are copied byte for byte.
 */

#define _POSIX_C_SOURCE 200809L	/* getopt, optind */

#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <errno.h>
#include <unistd.h>
#include <string.h>

#include "util.h"
#include "flash.h"
#include "oad.h"
#include "ccfg.h"
#include "hexout.h"

static void
usage(void)
{
	fprintf(stderr, "usage: %s [-k] [-v] [-x] <blewarefile> <blebootfile> [<outfile>]\n",
		progname);
	exit(1);
}

int
main(int argc, char **argv)
{
	const char *ware_path, *boot_path, *out_path;
	const uint8_t *boot_page;
	uint8_t *ware, *boot, *image;
	size_t ware_len, boot_len;
	uint32_t img_len, entry;
	int keep_ccfg = 0, verbose = 0, want_hex = 0, warnings = 0;
	int c;
	FILE *out;

	progname = strrchr(argv[0], '/');
	if (progname)
		progname++;
	else
		progname = argv[0];

	while ((c = getopt(argc, argv, "kvx")) != -1) {
		switch (c) {
		case 'k':
			keep_ccfg = 1;
			break;
		case 'v':
			verbose = 1;
			break;
		case 'x':
			want_hex = 1;
			break;
		default:
			usage();
		}
	}
	argc -= optind;
	argv += optind;

	if (argc < 2 || argc > 3)
		usage();

	ware_path = argv[0];
	boot_path = argv[1];
	out_path = argc > 2 ? argv[2] : NULL;

	if (out_path != NULL) {
		const char *dot = strrchr(out_path, '.');

		if (dot != NULL && strcmp(dot, ".hex") == 0)
			want_hex = 1;
	}

	ware = read_file(ware_path, &ware_len);
	boot = read_file(boot_path, &boot_len);

	/* Be forgiving about the order of the two input files: swap them if
	 * the pair only makes sense the other way round. */
	if ((!is_oad_image(ware, ware_len) || bleboot_page(boot, boot_len) == NULL) &&
	    is_oad_image(boot, boot_len) && bleboot_page(ware, ware_len) != NULL) {
		const char *tmp_path = ware_path;
		uint8_t *tmp = ware;
		size_t tmp_len = ware_len;

		ware = boot;
		ware_len = boot_len;
		ware_path = boot_path;
		boot = tmp;
		boot_len = tmp_len;
		boot_path = tmp_path;
		printf("note    : arguments swapped - %s is the bleware\n", ware_path);
	}

	if (!is_oad_image(ware, ware_len)) {
		fprintf(stderr, "%s: %s: not a TI OAD image (no \"%s\" magic)\n",
			progname, ware_path, OAD_MAGIC);
		exit(1);
	}

	boot_page = bleboot_page(boot, boot_len);
	if (boot_page == NULL) {
		fprintf(stderr, "%s: %s: %zu bytes, expected an 8192-byte boot loader "
			"page or a %u-byte full flash dump\n",
			progname, boot_path, boot_len, FLASH_SIZE);
		exit(1);
	}

	img_len = bleware_report(ware, ware_len, ware_path, &entry, &warnings);

	bleboot_report(boot_page, boot_len, boot_path, &warnings);

	ccfg_report(boot_page, verbose);

	/* ---- merge ---- */

	image = malloc(FLASH_SIZE);
	if (image == NULL) {
		fprintf(stderr, "%s: malloc(%u): Out of memory\n", progname, FLASH_SIZE);
		exit(1);
	}
	memset(image, 0xff, FLASH_SIZE);
	memcpy(image + BLEWARE_BASE, ware, img_len);
	memcpy(image + BLEBOOT_BASE, boot_page, PAGE_SIZE);

	if (keep_ccfg)
		ccfg_report_keep(boot_page, &warnings);
	else
		ccfg_apply_unlock(image, boot_page);

	/* ---- output ---- */

	if (out_path == NULL) {
		printf("output  : none - pass an output file to write the merged image\n");
		if (warnings)
			printf("done    : %d warning(s)\n", warnings);
		return 0;
	}

	out = fopen(out_path, want_hex ? "w" : "wb");
	if (out == NULL) {
		fprintf(stderr, "%s: fopen(%s): %s\n", progname, out_path, strerror(errno));
		exit(1);
	}

	if (want_hex) {
		hex_region(out, image, BLEWARE_BASE, BLEWARE_BASE + img_len);
		hex_region(out, image, BLEBOOT_BASE, FLASH_SIZE);
		hex_record(out, 0x01, 0, NULL, 0);
		printf("output  : %s, intel hex, 0x%08x..0x%08x + 0x%08x..0x%08x\n",
			out_path, BLEWARE_BASE, BLEWARE_BASE + img_len - 1,
			BLEBOOT_BASE, FLASH_SIZE - 1);
	} else {
		if (fwrite(image, 1, FLASH_SIZE, out) != FLASH_SIZE) {
			fprintf(stderr, "%s: fwrite(%s): %s\n", progname, out_path,
				strerror(errno));
			exit(1);
		}
		printf("output  : %s, raw binary, %u B (0x%x), load at 0x00000000\n",
			out_path, FLASH_SIZE, FLASH_SIZE);
	}

	if (fclose(out) != 0) {
		fprintf(stderr, "%s: fclose(%s): %s\n", progname, out_path, strerror(errno));
		exit(1);
	}

	if (warnings)
		printf("done    : %d warning(s)\n", warnings);

	return 0;
}
