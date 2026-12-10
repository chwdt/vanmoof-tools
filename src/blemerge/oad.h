#ifndef BLEMERGE_OAD_H
#define BLEMERGE_OAD_H

#include <stddef.h>
#include <stdint.h>

/* TI OAD image header ("OAD NVM1"), offsets from the start of bleware. */
#define OAD_MAGIC		"OAD NVM1"
#define OAD_MAGIC_LEN		8
#define OAD_HDR_LEN		0x2cu		/* fixed part		*/
#define OAD_CRC_SKIP		12u		/* CRC starts here	*/
#define OAD_OFF_CRC32		8
#define OAD_OFF_BIMVER		12
#define OAD_OFF_METAVER		13
#define OAD_OFF_TECHTYPE	14
#define OAD_OFF_IMGCPSTAT	16
#define OAD_OFF_CRCSTAT		17
#define OAD_OFF_IMGTYPE		18
#define OAD_OFF_IMGNO		19
#define OAD_OFF_LEN		24
#define OAD_OFF_PRGENTRY	28
#define OAD_OFF_SOFTVER		32
#define OAD_OFF_ENDADDR		36
#define OAD_OFF_SEGMENTS	44		/* segment list starts	*/

#define OAD_SEG_IMAGE		1		/* contiguous image seg	*/

int is_oad_image(const uint8_t *buf, size_t len);

/* Validates the bleware OAD header, prints the "bleware" report and
 * returns the image length; *entry receives the prgEntry word. Hard
 * errors exit the tool, soft problems add to *warnings. */
uint32_t bleware_report(const uint8_t *ware, size_t ware_len,
    const char *ware_path, uint32_t *entry, int *warnings);

#endif
