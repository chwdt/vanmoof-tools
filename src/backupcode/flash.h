#ifndef BACKUPCODE_FLASH_H
#define BACKUPCODE_FLASH_H

#include "util.h"

/* --- STM32F4 embedded-flash controller (RM0430) ---------------------------- */
#define FLASH_KEYR (*(volatile uint32_t *)0x40023C04u)
#define FLASH_SR   (*(volatile uint32_t *)0x40023C0Cu)
#define FLASH_CR   (*(volatile uint32_t *)0x40023C10u)
#define FLASH_KEY1 0x45670123u         /* CR unlock sequence, word 1 */
#define FLASH_KEY2 0xCDEF89ABu         /* CR unlock sequence, word 2 */
#define FLASH_SR_BSY   (1u << 16)
#define FLASH_SR_ERR   0xF3u           /* EOP|OPERR|WRPERR|PGAERR|PGPERR|PGSERR */
#define FLASH_CR_PG    (1u << 0)
#define FLASH_CR_SER   (1u << 1)
#define FLASH_CR_SNB   (0x1Fu << 3)    /* sector-number field */
#define FLASH_CR_STRT  (1u << 16)
#define FLASH_CR_PSIZE_X32 (0x2u << 8) /* 32-bit programming; needs Vdd >= 2.7 V */
#define FLASH_CR_LOCK  (1u << 31)

/* independent watchdog: reloading with 0xAAAA is a no-op when it is not
 * running, so it is safe to poke unconditionally while we work. */
#define IWDG_KR (*(volatile uint32_t *)0x40003000u)
#define IWDG_RELOAD 0xAAAAu

void flash_unlock(void);
void flash_erase_sector(uint32_t sector);
void flash_program_words(uint32_t addr, const uint32_t *w, uint32_t words);

#endif
