#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include <zlib.h>

#include "oad.h"
#include "flash.h"
#include "util.h"

int
is_oad_image(const uint8_t *buf, size_t len)
{
	return len >= OAD_HDR_LEN && memcmp(buf, OAD_MAGIC, OAD_MAGIC_LEN) == 0;
}

/* Walk the OAD segment list the way the BIM's bim_oad_find_image_addr()
 * does: 12-byte descriptors from offset 44, advance by the length word,
 * stop on the contiguous-image segment and report its load address. */
static int
oad_image_address(const uint8_t *buf, uint32_t img_len, uint32_t *addr)
{
	uint32_t offset = OAD_OFF_SEGMENTS;

	while (offset + 12 <= img_len) {
		uint32_t seg_len = rd32(buf + offset + 4);

		if (buf[offset] == OAD_SEG_IMAGE) {
			*addr = rd32(buf + offset + 8);
			return 1;
		}
		if (seg_len == 0)
			break;
		offset += seg_len;
	}
	return 0;
}

uint32_t
bleware_report(const uint8_t *ware, size_t ware_len, const char *ware_path,
    uint32_t *entry, int *warnings)
{
	uint32_t img_len, img_crc, calc_crc, end_addr, load_addr;
	int launches;

	/* ---- bleware ---- */

	img_len = rd32(ware + OAD_OFF_LEN);
	img_crc = rd32(ware + OAD_OFF_CRC32);
	*entry = rd32(ware + OAD_OFF_PRGENTRY);
	end_addr = rd32(ware + OAD_OFF_ENDADDR);

	if (img_len < OAD_HDR_LEN || img_len > ware_len) {
		fprintf(stderr, "%s: %s: header length 0x%x does not fit the file "
			"(0x%zx) - truncated or corrupt image\n",
			progname, ware_path, img_len, ware_len);
		exit(1);
	}
	if (img_len > BLEBOOT_BASE) {
		fprintf(stderr, "%s: %s: image is 0x%x bytes and would overlap the "
			"boot loader at 0x%05x\n",
			progname, ware_path, img_len, BLEBOOT_BASE);
		exit(1);
	}
	if (!oad_image_address(ware, img_len, &load_addr)) {
		printf("warning : %s: no contiguous-image segment in the OAD header, "
			"assuming load address 0x00000000\n", ware_path);
		load_addr = BLEWARE_BASE;
		(*warnings)++;
	}
	if (load_addr != BLEWARE_BASE) {
		fprintf(stderr, "%s: %s: image segment loads at 0x%08x, not 0x%05x - "
			"this is not a bleware slot image\n",
			progname, ware_path, load_addr, BLEWARE_BASE);
		exit(1);
	}

	calc_crc = crc32(0L, ware + OAD_CRC_SKIP, img_len - OAD_CRC_SKIP);

	printf("bleware : %s\n", ware_path);
	printf("          OAD NVM1, %u B (0x%x), version %u.%02u.%02u, image type 0x%02x\n",
		img_len, img_len, ware[OAD_OFF_SOFTVER + 1], ware[OAD_OFF_SOFTVER + 2],
		ware[OAD_OFF_SOFTVER + 3], ware[OAD_OFF_IMGTYPE]);
	printf("          crc32 0x%08x over [0x0c..0x%x)  %s\n",
		img_crc, img_len, img_crc == calc_crc ? "ok" : "MISMATCH");
	printf("          flash 0x%08x..0x%08x, entry 0x%08x\n",
		BLEWARE_BASE, BLEWARE_BASE + img_len - 1, *entry);

	if (img_crc != calc_crc) {
		printf("warning : computed crc32 is 0x%08x - the image body does not "
			"match its header\n", calc_crc);
		printf("          (the BIM's quick scan does not re-check the crc, so it "
			"still boots, but\n");
		printf("           an OTA update of this image would be rejected)\n");
		(*warnings)++;
	}
	if (img_len != ware_len)
		printf("note    : %zu trailing byte(s) past the header length are not "
			"copied\n", ware_len - img_len);
	if (end_addr != img_len - 1)
		printf("note    : header end address is 0x%08x, image length implies "
			"0x%08x\n", end_addr, img_len - 1);

	/* The BIM's quick scan launches the first internal-flash slot whose
	 * header passes these four tests - this is the path that boots a
	 * freshly programmed chip, before any external flash is involved. */
	launches = ware[OAD_OFF_BIMVER] == 3 && ware[OAD_OFF_METAVER] == 1 &&
		(ware[OAD_OFF_IMGTYPE] == 1 || ware[OAD_OFF_IMGTYPE] == 3 ||
		 ware[OAD_OFF_IMGTYPE] == 7) &&
		ware[OAD_OFF_CRCSTAT] != 0xfc;

	printf("          bim %u, meta %u, copy status 0x%02x, crc status 0x%02x -> %s\n",
		ware[OAD_OFF_BIMVER], ware[OAD_OFF_METAVER], ware[OAD_OFF_IMGCPSTAT],
		ware[OAD_OFF_CRCSTAT],
		launches ? "boot loader launches this image" :
			   "BOOT LOADER SKIPS THIS IMAGE");
	if (!launches) {
		printf("warning : the boot loader's quick scan rejects this header "
			"(it wants bim 3,\n");
		printf("          meta 1, image type 1/3/7 and a crc status other "
			"than 0xfc)\n");
		(*warnings)++;
	}

	return img_len;
}
