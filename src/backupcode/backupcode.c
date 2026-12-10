/*
 * backupcode.c -- one-shot mainware-slot payload that writes the owner
 * "backup code" (the three-digit handlebar unlock combination) straight into
 * the smart controller's internal config flash.
 *
 * Purpose: recovery for a bike whose BLE chip has died. The backup code is
 * normally programmed over Bluetooth (CMD_BLE_SECURITY_BACKUP_CODE); with a
 * dead BLE chip there is no way to (re)set it, so a locked bike can no
 * longer be unlocked at the handlebar. This payload sets a known code
 * directly.
 *
 * This is NOT a protection bypass. Uploading it requires opening the bike and
 * driving the smart controller's serial bootloader -- the same physical access
 * that lets you read the BLE unlock key out of the SPI flash and unlock the
 * bike that way. It only exists for the case where the BLE chip is gone.
 *
 * ---------------------------------------------------------------------------
 * How it runs
 *   muco-boot (the STM32 first-stage loader at 0x08000000) validates the
 *   mainware slot with an MPEG-2 CRC-32 over the image only -- no signature.
 *   So a self-built image with a valid VanMoof envelope + CRC boots as
 *   "mainware". This file *is* that image: a 0x28-byte 0xAA55AA55 envelope at
 *   the slot base, the real Cortex-M vector table 0x200 in, then the code.
 *   Finalise the envelope crc/length after objcopy (see the Makefile /
 *   patch_image_header.py); muco-boot then loads SP + reset vector and jumps.
 *
 * Internal flash map (STM32F413VGT6, from the mainware decomp):
 *   0x08000000  muco-boot            0x08008000  bike config bank A (sector 2)
 *   0x0800C000  bike config bank B   0x08010000  shifterware
 *   0x08020000  mainware  <- us      0x08060000  shadow
 * The two config banks are their own 16 KB sectors, independent of the
 * mainware slot: overwriting mainware with this payload does not touch them,
 * and re-flashing the real mainware afterwards does not erase them. The code
 * we write therefore survives the round-trip.
 *
 * What it does
 *   Read config bank A (fall back to bank B) as the 0xD0-byte config record,
 *   verify its self-checking MPEG-2 CRC-32 -- and compare the two redundant
 *   banks against each other, warning if they disagree or one is invalid --
 *   then patch ONLY the backup_code half-word, recompute the record CRC, and
 *   rewrite both banks (which also heals the divergence). Every other
 *   setting (region, model/e-shifter/display bits, hw revision, volumes,
 *   assist curves, dark threshold) is preserved byte-for-byte. It then prints
 *   the result on muco-boot's console UART (USART1, 115200) and waits for ESC;
 *   pressing ESC system-resets back into muco-boot (whose own ESC-to-shell then
 *   lets you re-upload the real mainware) -- the new code is already stored in
 *   config flash and the real firmware picks it up on next boot.
 *
 * Config record layout (0x34 words = 0xD0 bytes, mirrors the OEM
 * config_persist_dual_bank record; ctx offsets in the decomp / README):
 *   w[0]  ctx+0xF4  sound group low       w[1]  ctx+0xF8  sound group medium
 *   w[2]  ctx+0xFC  sound group high
 *   w[3]  ctx+0x100 (dark_lux << 16) | backup_code   <- only the low half set
 *   w[4..0x32]      volumes / region / model / assist tables / ...
 *   w[0x33] ctx+0x1C0  MPEG-2 CRC-32 over w[0..0x32]; a fresh CRC over all
 *                      0x34 words then reads 0 (the loader's integrity check).
 *
 * Choose the code at build time (plain decimal 0..999, the number you enter
 * at the handlebar): `make backupcode.bin BACKUP_CODE=123`.
 *
 * Caveats: not yet verified on hardware. Assumes a bike that currently boots
 * (so bank A or B holds a valid record) -- if both banks fail CRC it writes
 * nothing. Assumes muco-boot leaves flash lockable/unlockable (we KEY-unlock
 * ourselves). The window watchdog is not serviced; the whole operation is
 * well under a second, and the independent watchdog is reloaded across it.
 */

#include "util.h"
#include "config.h"
#include "flash.h"
#include "uart.h"

/* The unlock code to store: the decimal handlebar combination, 0..999
 * (stored value == d0 + d1*10 + d2*100, i.e. just the number). */
#ifndef BACKUP_CODE
#define BACKUP_CODE 123
#endif
#if (BACKUP_CODE) < 0 || (BACKUP_CODE) > 999
#error "BACKUP_CODE must be a decimal 0..999"
#endif
#if (BACKUP_CODE) == 255
#warning "BACKUP_CODE 255 (0x00FF) is the firmware's 'code not set' sentinel"
#endif

/* system control block: AIRCR SYSRESETREQ -- reset the CPU back into muco-boot. */
#define SCB_AIRCR (*(volatile uint32_t *)0xE000ED0Cu)
#define SCB_AIRCR_SYSRESET 0x05FA0004u   /* VECTKEY 0x5FA | SYSRESETREQ (bit2) */

void reset_handler(void)
{
	uint32_t rec[RECORD_WORDS];
	const volatile uint32_t *src;
	int a_ok, b_ok, differ, wrote = 0;
	uint32_t i;

	/* muco-boot's vector table is still active; keep IRQs off across the
	 * flash operation so a stray interrupt can't vector into the loader. */
	__asm__ volatile ("cpsid i" ::: "memory");

	/* Capture the pre-write bank state: each bank's validity, and whether the
	 * two copies (which are supposed to be identical) disagree. */
	a_ok   = bank_valid(CONFIG_BANK_A);
	b_ok   = bank_valid(CONFIG_BANK_B);
	differ = banks_differ(CONFIG_BANK_A, CONFIG_BANK_B);

	if (a_ok)
		src = (const volatile uint32_t *)CONFIG_BANK_A;
	else if (b_ok)
		src = (const volatile uint32_t *)CONFIG_BANK_B;
	else
		src = 0;   /* no trustworthy record to preserve -- do nothing */

	/* Write only when it isn't already exactly right (both banks valid,
	 * identical, code already ours). This stops the reset-loop below from
	 * erasing/reprogramming flash on every pass while the operator catches the
	 * boot loader. */
	if (src && !(a_ok && b_ok && !differ &&
	             (uint16_t)(src[3] & 0xFFFFu) == (uint16_t)(BACKUP_CODE))) {
		for (i = 0; i < RECORD_WORDS; i++)
			rec[i] = src[i];

		/* w[3] = (dark_threshold_lux << 16) | backup_code; touch only the
		 * low half so the auto-light threshold is preserved. */
		rec[3] = (rec[3] & 0xFFFF0000u) | ((uint32_t)(BACKUP_CODE) & 0xFFFFu);

		/* refresh the record's self-checking CRC over w[0..0x32]. */
		rec[RECORD_WORDS - 1] = crc32_mpeg2(0xFFFFFFFFu, rec, RECORD_WORDS - 1);

		flash_unlock();
		flash_erase_sector(CONFIG_SECTOR_A);
		flash_program_words(CONFIG_BANK_A, rec, RECORD_WORDS);
		flash_erase_sector(CONFIG_SECTOR_B);
		flash_program_words(CONFIG_BANK_B, rec, RECORD_WORDS);
		wrote = 1;
	}

	/* Report the outcome on muco-boot's console UART (still up from the
	 * bootloader session the operator used to upload us). */
	USART1_CR1 |= USART_CR1_UE | USART_CR1_TE | USART_CR1_RE;   /* ensure TX+RX on */
	uart_puts("\r\n");
	if (src) {
		/* Surface an unhealthy pre-existing config: the banks are redundant
		 * copies, so a mismatch (or one invalid bank) means they were already
		 * inconsistent. We based on bank A (the bank the firmware trusts first)
		 * and rewrote both, which also restores consistency. */
		if (wrote && a_ok && b_ok && differ)
			uart_puts("backupcode: WARNING config banks A and B differed "
				  "-- based on bank A\r\n");
		else if (wrote && (!a_ok || !b_ok))
			uart_puts("backupcode: one config bank was invalid "
				  "-- healed from the other\r\n");
		uart_puts("backupcode: backup code ");
		uart_put_u16((uint16_t)(BACKUP_CODE));
		uart_puts(wrote ? " set in config flash (banks A+B)\r\n"
				: " already set in config flash\r\n");
	} else {
		uart_puts("backupcode: no valid config record in either bank "
			  "-- nothing written\r\n");
	}
	uart_puts("backupcode: done. Press (or hold) ESC to reboot into the boot "
		  "loader, then re-upload the real mainware.\r\n");

	/* This image occupies the mainware slot, so the boot loader can only be
	 * reached by resetting -- muco-boot's ESC-to-shell runs right after reset,
	 * not while we're running. Wait for the operator to press ESC, then
	 * system-reset into muco-boot; holding ESC lets muco-boot catch it and stay
	 * in its shell. Feed the watchdog meanwhile. */
	for (;;) {
		IWDG_KR = IWDG_RELOAD;
		if ((USART1_SR & USART_SR_RXNE) && (uint8_t)USART1_DR == KEY_ESC) {
			uart_puts("backupcode: resetting...\r\n");
			uart_flush();
			__asm__ volatile ("dsb" ::: "memory");
			SCB_AIRCR = SCB_AIRCR_SYSRESET;
		}
	}
}

static void hang(void)
{
	for (;;)
		/* trap */;
}

/* --- image envelope + vector table ---------------------------------------- */

/* VanMoof application "ware" envelope at the slot base (vanmoof_ware_t, see
 * ware.h). magic + version are fixed here; crc and length are stamped after
 * objcopy (left as 0xFFFFFFFF, which is also how the CRC pass blanks them). */
__attribute__((section(".envelope"), used))
static const struct {
	uint32_t magic;
	uint8_t  version[4];
	uint32_t crc;
	uint32_t length;
	char     date[12];
	char     time[12];
} envelope = {
	0xAA55AA55u,             /* WARE_MAGIC */
	{ 0xF4, 0x01, 0x00, 0x00 }, /* type MAIN (0xF4), version 0.0.1 */
	0xFFFFFFFFu,             /* crc    -- patched post-build */
	0xFFFFFFFFu,             /* length -- patched post-build */
	__DATE__,
	__TIME__,
};

/* Cortex-M vector table, placed by the linker at slot+0x200 where muco-boot
 * expects it. Only the first two slots matter to the loader (SP + reset). */
typedef void (*vector_t)(void);
__attribute__((section(".isr_vector"), used))
static const vector_t vectors[] = {
	(vector_t)0x20037000u,   /* initial SP (OEM mainware value) */
	reset_handler,           /* reset */
	hang,                    /* NMI            */
	hang,                    /* HardFault      */
	hang,                    /* MemManage      */
	hang,                    /* BusFault       */
	hang,                    /* UsageFault     */
	0, 0, 0, 0,              /* reserved       */
	hang,                    /* SVCall         */
	hang,                    /* DebugMonitor   */
	0,                       /* reserved       */
	hang,                    /* PendSV         */
	hang,                    /* SysTick        */
};
