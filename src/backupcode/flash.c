#include "flash.h"

static void
flash_wait(void)
{
	while (FLASH_SR & FLASH_SR_BSY)
		/* busy */;
}

void
flash_unlock(void)
{
	if (FLASH_CR & FLASH_CR_LOCK) {
		FLASH_KEYR = FLASH_KEY1;
		FLASH_KEYR = FLASH_KEY2;
	}
}

void
flash_erase_sector(uint32_t sector)
{
	IWDG_KR = IWDG_RELOAD;
	flash_wait();
	FLASH_SR  = FLASH_SR_ERR;                       /* clear stale errors (w1c) */
	FLASH_CR  = (FLASH_CR & ~FLASH_CR_SNB) | FLASH_CR_PSIZE_X32;
	FLASH_CR |= FLASH_CR_SER | (sector << 3);       /* select sector to erase */
	FLASH_CR |= FLASH_CR_STRT;                       /* start */
	flash_wait();
	FLASH_CR &= ~(FLASH_CR_SER | FLASH_CR_SNB);
	IWDG_KR = IWDG_RELOAD;
}

void
flash_program_words(uint32_t addr, const uint32_t *w, uint32_t words)
{
	uint32_t i;

	flash_wait();
	FLASH_SR  = FLASH_SR_ERR;
	FLASH_CR  = (FLASH_CR & ~0x300u) | FLASH_CR_PSIZE_X32;
	FLASH_CR |= FLASH_CR_PG;
	for (i = 0; i < words; i++) {
		*(volatile uint32_t *)(addr + i * 4) = w[i];   /* the store programs the word */
		flash_wait();
	}
	FLASH_CR &= ~FLASH_CR_PG;
	IWDG_KR = IWDG_RELOAD;
}
