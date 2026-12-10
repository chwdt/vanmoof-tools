#ifndef BLEMERGE_CCFG_H
#define BLEMERGE_CCFG_H

#include <stdint.h>

/* CCFG (Customer Configuration), 88 bytes at the very end of flash.
 * Absolute flash addresses, i.e. indexes into the merged image. */
#define CCFG_BASE			0x57fa8u
#define CCFG_LEN			0x58u
#define CCFG_BL_CONFIG			0x57fd8u
#define CCFG_ERASE_CONF			0x57fdcu
#define CCFG_TI_OPTIONS			0x57fe0u
#define CCFG_TAP_DAP_0			0x57fe4u
#define CCFG_TAP_DAP_1			0x57fe8u
#define CCFG_IMAGE_VALID_CONF		0x57fecu

/* A TAP-enable field is on only for this exact value. */
#define TAP_ENABLE			0xc5u

/* Unlocked CCFG words - identical to what keys.c writes at runtime. */
#define TI_OPTIONS_OPEN			0xffffffc5u
#define TAP_DAP_OPEN			0xffc5c5c5u

/* Prints the "ccfg" report for the input boot page; with verbose set a
 * full field-by-field dump follows. */
void ccfg_report(const uint8_t *boot_page, int verbose);

/* -k mode: reports that the CCFG is left untouched and warns when the
 * input image would re-lock the debug port. */
void ccfg_report_keep(const uint8_t *boot_page, int *warnings);

/* Clears the OEM debug lock in the merged image and prints the
 * "unlock" report with before/after values. */
void ccfg_apply_unlock(uint8_t *image, const uint8_t *boot_page);

#endif
