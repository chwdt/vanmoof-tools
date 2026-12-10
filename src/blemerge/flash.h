#ifndef BLEMERGE_FLASH_H
#define BLEMERGE_FLASH_H

#include <stddef.h>
#include <stdint.h>

/* CC2642R1F flash geometry. */
#define FLASH_SIZE		0x58000u	/* 352 KB main flash	*/
#define PAGE_SIZE		0x2000u		/* 8 KB erase page	*/
#define BLEWARE_BASE		0x00000u
#define BLEBOOT_BASE		0x56000u	/* last page		*/

/* BVER block, inside the boot loader page. */
#define BVER_BASE		0x57f38u	/* "BVER" + build date	*/
#define BVER_TIME		0x57f48u	/* build time		*/

/* The boot loader is the last flash page. Accept either the bare page
 * or a full 352 KB flash dump, in which case the page is sliced out. */
const uint8_t *bleboot_page(const uint8_t *buf, size_t len);

/* Prints the "bleboot" report: vector table, BVER build string, and the
 * IMAGE_VALID_CONF sanity warning. */
void bleboot_report(const uint8_t *boot_page, size_t boot_len,
    const char *boot_path, int *warnings);

#endif
