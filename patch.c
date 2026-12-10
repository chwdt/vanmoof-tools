#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdint.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/mman.h>

#include "endian_compat.h"

#include "ware.h"

static char *progname;

static void
usage(void)
{
	fprintf(stderr, "usage: %s [-v] [-f <fake-version>] [-m <model>] [-w <wheel>] [-e <soc>] [-g] [-n] [-s] [-c] [-a <apn>] [-b <bikecomm-host>] [-u <ublox-host>] [-o <outfile>] <binfile>\n\n", progname);
	fprintf(stderr, "Options:\n");
	fprintf(stderr, "-o <outfile>:\twrite the patched image to <outfile> and leave <binfile> untouched\n");
	fprintf(stderr, "-v:\t\tverbose output\n\n");
	fprintf(stderr, "Change options:\n");
	fprintf(stderr, "-f <1.0.0>:\tSet version\tFormat: <major>.<minor>.<patch>\n");
	fprintf(stderr, "-m <3,1,1>:\tSet Model\tFormat: <model (3|4)>,<shifter (0|1)>,<display (0|1)>\n");
	fprintf(stderr, "-w <28>:\tSet Wheelsize\tFormat: <inch (24|28)> - 24 for X3/X4, 28 for S3/S4\n");
	fprintf(stderr, "\nInhibit errors:\n");
	fprintf(stderr, "-e <1..90>\t(error 21) State Of Charge in %% -> set to 80 if powersupply voltage is lowered\n");
	fprintf(stderr, "-g:\t\t(error 54-58) disable the GSM modem completely (the -n, -s and -c patches are not applied)\n");
	fprintf(stderr, "-n:\t\t(error 54) do not flag if no SIM is detected\n");
	fprintf(stderr, "-s:\t\t(error 56) disable ICCID check and accept any SIM card\n");
	fprintf(stderr, "-c:\t\t(error 57) do not flag an unreadable SIM as an error\n\n");
	fprintf(stderr, "Expert options:\n");
	fprintf(stderr, "-a <apn>:\tmax 17 chars, replaces m2m.vanmoof.com (access point name)\n");
	fprintf(stderr, "-b <hostname>:\tmax 20 chars, replaces bikecomm.vanmoof.com (HTTP backend)\n");
	fprintf(stderr, "-u <hostname>:\tmax 18 chars, replaces ublox1.vanmoof.com (AssistNow)\n");
	exit(1);
}

typedef struct {
	const char* name;
	off_t offset;
	size_t size;
	const uint16_t *expect;
	const uint16_t *patch;
} patch_t;

static const uint16_t exp_cmp_r3_2[] = {
	0x2b02		/*	cmp	r3, #2			*/
};

static const uint16_t rpl_cmp_r3_3[] = {
	0x2b03		/*	cmp	r3, #3			*/
};

static const uint16_t exp_cmp_r3_4[] = {
	0x2b04		/*	cmp	r3, #4			*/
};

static const uint16_t rpl_cmp_r3_5[] = {
	0x2b05		/*	cmp	r3, #5			*/
};

static const uint16_t exp_region_1_9_3[] = {
	0xbf08,		/*	it	eq			*/
	0xf884, 0x9109	/*	strb.eq.w r9, [r4,#0x109]	*/
};

static const uint16_t rpl_region_1_9_3[] = {
	0xbf00,		/*	nop				*/
	0xbf00,		/*	nop				*/
	0xbf00		/*	nop				*/
};

static const uint16_t exp_power_button_1_9_3[] = {
	0x3301,		/*	adds	r3, #1			*/
	0xb2db,		/*	uxtb	r3, r3			*/
	0x2b04,		/*	cmp	r3, #4			*/
	0xbf88,		/*	it	hi			*/
	0x2300,		/*	mov.hi	r3, #0			*/
};

static const uint16_t rpl_power_button_1_9_3[] = {
	0x4901,		/*	ldr	r1, [pc,#4]		*/
	0x4788,		/*	blx	r1			*/
	0xe001,		/*	b.n	<pc+4>			*/
	0x0029, 0x0802	/*	addr	0x08020028+1		*/
};

static const uint16_t exp_power_level_inc[] = {
	0xffff, 0xffff, 0xffff, 0xffff,
	0xffff, 0xffff, 0xffff, 0xffff,
	0xffff, 0xffff, 0xffff
};

static const uint16_t rpl_power_level_inc[] = {
	0x3301,		/*	adds	r3, #1			*/
	0xf897, 0x2109,	/*	ldrb.w	r2, [r7,#0x109]		*/
	0x2a03,		/*	cmp	r2, #3			*/
	0xd101,		/*	bne.n	<pInc+0xc>		*/
	0x2b05,		/*	cmp	r3, #5			*/
	0xe000,		/*	b.n	<pInc+0xe>		*/
	0x2b04,		/*	cmp	r3, #4			*/
	0xbf88,		/*	it	hi			*/
	0x2300,		/*	mov.hi	r3, #0			*/
	0x4770		/*	bx	lr			*/
};

#ifdef DUMP

static const uint16_t exp_dump[] = {
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 0060 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 0070 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 0080 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 0090 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 00a0 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 00b0 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 00c0 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 00d0 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 00e0 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 00f0 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 0100 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 0110 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 0120 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 0130 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 0140 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 0150 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 0160 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 0170 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 0180 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 0190 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 01a0 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 01b0 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 01c0 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 01d0 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 01e0 */
	0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, /* 01f0 */
};

static const uint16_t rpl_dump_1_9_3[] = {
#include "dump.hex"
};

static const uint16_t exp_help_1_9_3[] = {
	0x5e05, 0x0803
};

static const uint16_t rpl_help_1_9_3[] = {
	0x0061, 0x0802
};

static const uint16_t exp_help_text_1_9_3[] = {
	0x5400, 0x6968, 0x2073, 0x6574, 0x736b, 0x0074	/* "\0This tekst\0" */
};

static const uint16_t rpl_help_text_1_9_3[] = {
	0x4800, 0x6c65, 0x2f70, 0x7564, 0x706d, 0x0000	/* "\0Help/dump\0\0" */
};


#endif /* DUMP */

static const uint16_t exp_version_1_9_3[] = {
	0x03f4, 0x0109
};

static uint16_t rpl_version_any[] = {
	0x00f4, 0x0000
};

static uint16_t exp_model_06[] = {
	0x2306		/*	movs	r3, #6			*/
};

static uint16_t rpl_model_any[] = {
	0x2300		/*	movs	r3, #0			*/
};

static const uint16_t exp_wheel_boot_1_9_3[] = {
	0xf894, 0x210b,	/*	ldrb.w	r2, [r4,#0x10b]		*/
	0xf012, 0x0201,	/*	ands.w	r2, r2, #1		*/
	0xbf18,		/*	it	ne			*/
	0x2201,		/*	movne	r2, #1			*/
	0x2108		/*	movs	r1, #8			*/
};

static uint16_t rpl_wheel_boot_any[] = {
	0x2200,		/*	movs	r2, #<wheel>		*/
	0xf884, 0x210b,	/*	strb.w	r2, [r4,#0x10b]		*/
	0x2108,		/*	movs	r1, #8			*/
	0xbf00,		/*	nop				*/
	0xbf00,		/*	nop				*/
	0xbf00		/*	nop				*/
};

static const uint16_t exp_wheel_reset_1_9_3[] = {
	0xf884, 0x610b	/*	strb.w	r6, [r4,#0x10b]		*/
};

static uint16_t rpl_wheel_reset_any[] = {
	0xf884, 0x610b	/*	strb.w r6 (28) / nop.w (24)	*/
};

static const uint16_t exp_sim_iccid_1_9_3[] = {
	0xb198		/*	cbz	r0, <log iccid>		*/
};

static const uint16_t rpl_sim_iccid_1_9_3[] = {
	0xe013		/*	b.n	<log iccid>		*/
};

static uint16_t exp_error21_1_9_3[] = {
	0x2a59		/*	cmp	r2, #89			*/
};

static uint16_t rpl_error21_any[] = {
	0x2a00		/*	cmp	r2, #<soc - 1>		*/
};

static const uint16_t exp_sim_detect_1_9_3[] = {
	0xb940		/*	cbnz	r0, <power on>		*/
};

static const uint16_t rpl_sim_detect_1_9_3[] = {
	0xe008		/*	b.n	<power on>		*/
};

static const uint16_t exp_modem_off_1_9_3[] = {
	0x4605,		/*	mov	r5, r0			*/
	0xb940		/*	cbnz	r0, <power on>		*/
};

static const uint16_t rpl_modem_off_1_9_3[] = {
	0x2500,		/*	movs	r5, #0			*/
	0xe004		/*	b.n	<back to idle>		*/
};

static const uint16_t exp_sim_read_1_9_3[] = {
	0xf7f1, 0xffeb	/*	bl	state_flags_set		*/
};

static const uint16_t rpl_sim_read_1_9_3[] = {
	0xbf00,		/*	nop				*/
	0xbf00		/*	nop				*/
};

#define N_ARRAY(a) (sizeof(a) / sizeof(a[0]))

/* Patch region 3 not allowed from BLE */
static const patch_t patch_region_ble_1_9_3 = {
	"Region 3 from BLE",
	0x0803a876,
	N_ARRAY(rpl_cmp_r3_3),
	exp_cmp_r3_2,
	rpl_cmp_r3_3,
};

/* Patch power level 5 not allowed from BLE */
static const patch_t patch_power_ble_1_9_3 = {
	"Power 5 from BLE",
	0x0803a7ca,
	N_ARRAY(rpl_cmp_r3_5),
	exp_cmp_r3_4,
	rpl_cmp_r3_5,
};

/* Patch power level 5 reset to 4 during boot */
static const patch_t patch_power_1_9_3 = {
	"Power 5 at startup",
	0x0803ef0a,
	N_ARRAY(rpl_cmp_r3_5),
	exp_cmp_r3_4,
	rpl_cmp_r3_5,
};

/* Patch region 3 reset to region 1 during boot */
static const patch_t patch_region_1_9_3 = {
	"Region 3 at startup",
	0x0803ef00,
	N_ARRAY(rpl_region_1_9_3),
	exp_region_1_9_3,
	rpl_region_1_9_3
};

/* Patch cycling of power level 5 not allowed */
static const patch_t patch_power_button_1_9_3 = {
	"Power 5 handle bar",
	0x08027fb2,
	N_ARRAY(rpl_power_button_1_9_3),
	exp_power_button_1_9_3,
	rpl_power_button_1_9_3
};

/* Increment function for power level cycling patch */
static const patch_t patch_power_level_inc = {
	"Power 5 handle bar helper",
	0x08020028,
	N_ARRAY(rpl_power_level_inc),
	exp_power_level_inc,
	rpl_power_level_inc
};

#ifdef DUMP

static const patch_t patch_dump_1_9_3 = {
	"Dump FLASH function",
	0x08020060,
	N_ARRAY(rpl_dump_1_9_3),
	exp_dump,
	rpl_dump_1_9_3
};

static const patch_t patch_help_1_9_3 = {
	"Hijack help command",
	0x0804e05c,
	N_ARRAY(rpl_help_1_9_3),
	exp_help_1_9_3,
	rpl_help_1_9_3
};

static const patch_t patch_help_text_1_9_3 = {
	"Hijack help text",
	0x0804dbb0,
	N_ARRAY(rpl_help_text_1_9_3),
	exp_help_text_1_9_3,
	rpl_help_text_1_9_3
};

#endif /* DUMP */

static const patch_t patch_version_head_1_9_3 = {
	"Fixup header version",
	0x08020004,
	N_ARRAY(rpl_version_any),
	exp_version_1_9_3,
	rpl_version_any
};

static const patch_t patch_version_1_9_3 = {
	"Fixup mainware version",
	0x0803f0f0,
	N_ARRAY(rpl_version_any),
	exp_version_1_9_3,
	rpl_version_any
};

static const patch_t patch_model0_1_9_3 = {
	"Patch bike model: 0",
	0x0803ebd8,
	N_ARRAY(rpl_model_any),
	exp_model_06,
	rpl_model_any
};

static const patch_t patch_model1_1_9_3 = {
	"Patch bike model: 1",
	0x0803ef3c,
	N_ARRAY(rpl_model_any),
	exp_model_06,
	rpl_model_any
};

/*
 * Patch the SIM lock so any SIM card is accepted.
 *
 * sim_iccid_check (0x08026da4, run at the modem POWEROFF recycle) compares the
 * SIM's ICCID against the VanMoof Vodafone-NL batch prefix "8931440400" over 10
 * digits. On mismatch it raises error flag bit 24 ("wrong ICCID", reported as
 * matrix code 56) and logs "Wrong iccid, <sim|no sim>":
 *
 *	08026dbe	movs	r2, #10
 *	08026dc2	bl	bounded_strncmp
 *	08026dc6	cbz	r0, 08026df0	<- 0 = prefix matched, skip the error
 *	08026dc8	...			   raise bit 24, log "Wrong iccid"
 *	08026df0	...			   tail: always log "iccid %s"
 *
 * Turning that conditional branch into an unconditional one takes the
 * prefix-matched path unconditionally, so the error flag is never raised. The
 * compare itself still runs and the tail still logs the actual ICCID, so
 * `gsminfo` and the log stay truthful.
 */
static const patch_t patch_sim_iccid_1_9_3 = {
	"SIM ICCID check",
	0x08026dc6,
	N_ARRAY(rpl_sim_iccid_1_9_3),
	exp_sim_iccid_1_9_3,
	rpl_sim_iccid_1_9_3
};

/*
 * Force the wheel size (24 inch = X3/X4, 28 inch = S3/S4).
 *
 * The wheel diameter is a single config byte at ctx+0x10B: 0 = 24 inch,
 * 1 = 28 inch. Two things consume it, both live:
 *
 *   - the wheel-pulse handler scales speed by 192 (24 inch) or 228 (28 inch)
 *     and advances the odometer every 312 or 264 pulses;
 *   - the boot path drives the wheel-size select pin (mask 0x08) from it.
 *
 * Nothing derives it from the bike model. The `wheelsize` console command that
 * used to set it was removed in 1.9 (its strings are gone from the image), so
 * the only writers left are settings_factory_reset, which stores a hard 28 inch
 * on a full wipe, and the BLE 0x5564 handler. An X3/X4 that gets factory reset
 * therefore comes up believing it has 28 inch wheels and reads about 19% fast
 * on both speed and distance.
 *
 * The boot patch replaces the read-and-normalise that feeds the select pin with
 * a store of the wanted index, so ctx+0x10B is forced on every boot no matter
 * what is in the persisted config, and the select pin still gets driven:
 *
 *	0803ef74	ldrb.w	r2, [r4,#0x10b]	   ->  movs   r2, #<wheel>
 *	0803ef78	ands.w	r2, r2, #1	   ->  strb.w r2, [r4,#0x10b]
 *	0803ef7c	it	ne		   ->  movs   r1, #8
 *	0803ef7e	movne	r2, #1		   ->  nop
 *	0803ef80	movs	r1, #8		   ->  nop ; nop
 *	0803ef82	mov	r0, sl		       (unchanged)
 *	0803ef84	bl	HAL_GPIO_WritePin      (unchanged)
 */
static const patch_t patch_wheel_boot_1_9_3 = {
	"Wheel size at startup",
	0x0803ef74,
	N_ARRAY(rpl_wheel_boot_any),
	exp_wheel_boot_1_9_3,
	rpl_wheel_boot_any
};

/*
 * The matching factory-reset default, so a full wipe cannot put 28 inch back.
 *
 * settings_factory_reset memsets the whole config block to zero first and then
 * stores the mode argument, which is 1 on that path, into the wheel byte:
 *
 *	0803ebc8	movs	r2, #0xd0
 *	0803ebce	bl	memset		   cfg = 0, so wheel byte = 0 = 24 inch
 *	0803ebe0	strb.w	r6, [r4,#0x10b]	   r6 = mode = 1 = 28 inch
 *
 * For 28 inch the stock store is already right and setup_wheel_patches leaves
 * it alone. For 24 inch the store becomes a nop and the zero from the memset
 * survives, which is why this needs no immediate of its own.
 */
static const patch_t patch_wheel_reset_1_9_3 = {
	"Wheel size at factory reset",
	0x0803ebe0,
	N_ARRAY(rpl_wheel_reset_any),
	exp_wheel_reset_1_9_3,
	rpl_wheel_reset_any
};

/*
 * Raise the SOC below which "error 21" is looked for.
 *
 * status_process watches the charge current (ctx+0x40E, the console's "I") while
 * the pack is not yet nearly full. If the current stays <= 10 for two checks 10
 * seconds apart it logs "Possible error 21. Check again in 10 seconds" and then
 * raises low-word bit 21, which the matrix draws as error 21. The whole check is
 * gated on the state of charge at ctx+0x40C:
 *
 *	080291f4	ldrsh.w	r2, [r3, #0x40c]   state of charge, percent
 *	080291f8	cmp	r2, #89
 *	080291fa	bgt.n	080290fe	<- SOC >= 90, pack is full, skip
 *	080291fc	ldrsh.w	r2, [r3, #0x40e]   charge current
 *	08029200	cmn.w	r2, #32000	   invalid reading, skip
 *	0802920a	cmp	r2, #10		   no current flowing?
 *
 * So stock firmware only exempts a pack at 90% or above. An external charge
 * limiter that stops at, say, 75% leaves the bike sitting below that gate with
 * no current flowing, which is exactly the "charging has stalled" signature the
 * check is looking for, and error 21 follows about 20 seconds later.
 *
 * Lowering the compare to <soc - 1> exempts the pack from <soc> upwards instead.
 * The immediate is filled in by setup_error21_patches. Note that the recovery
 * path (state_flags_clear) sits inside the same gated block, so pick a value at
 * or below where the limiter actually cuts off: the flag is cleared on the way
 * up while current is still flowing.
 */
static const patch_t patch_error21_1_9_3 = {
	"Error 21 SOC gate",
	0x080291f8,
	N_ARRAY(rpl_error21_any),
	exp_error21_1_9_3,
	rpl_error21_any
};

/*
 * Patch the SIM-detect gate so the modem powers on without a detected SIM.
 *
 * modem_sim_state_machine gates the whole POWERON state on the SIM-present pin
 * (PE10). When it reads low there is no AT traffic at all: the firmware raises
 * error flag bit 22 ("no SIM present", matrix code 54) and drops straight back
 * to IDLE, so the modem never powers up:
 *
 *	080345dc	mov.w	r1, #0x400	   PE10
 *	080345e0	bl	HAL_GPIO_ReadPin
 *	080345e6	cbnz	r0, 080345fa	<- SIM detected, run POWERON
 *	080345e8	...			   raise bit 22
 *	080345f2	strb	r5, [r4]	   sm[0] = 0, back to IDLE
 *	080345fa	bl	modem_step_poweron
 *
 * Making that branch unconditional always takes the POWERON path, so neither
 * the error flag nor the IDLE abort is reached. This is what a SIM adapter or
 * a third-party card that does not close the holder's detect switch needs.
 * With no card in the bike at all the modem now powers up, fails to read a SIM
 * and recycles through POWEROFF, which is what PATCHSET_FLAG_SIMREAD silences.
 */
static const patch_t patch_sim_detect_1_9_3 = {
	"SIM detect gate",
	0x080345e6,
	N_ARRAY(rpl_sim_detect_1_9_3),
	exp_sim_detect_1_9_3,
	rpl_sim_detect_1_9_3
};

/*
 * Disable the modem completely, SIM inserted or not.
 *
 * POWERON is the only path that ever brings the module up: the power rails, the
 * level shifter, the reset release and the PWR_KEY pulse all live inside
 * modem_step_poweron. It is reached through the SIM-detect gate, which on a low
 * pin raises error flag bit 22 and parks the state machine back in IDLE:
 *
 *	080345e0	bl	HAL_GPIO_ReadPin
 *	080345e4	mov	r5, r0		<- movs r5, #0
 *	080345e6	cbnz	r0, 080345fa	<- b.n 080345f2
 *	080345e8	...			   raise bit 22 (skipped)
 *	080345f2	strb	r5, [r4]	   sm[0] = r5, back to IDLE
 *	080345fa	bl	modem_step_poweron
 *
 * Forcing r5 to zero and branching straight to the store parks the machine in
 * IDLE on every tick whatever the pin reads, without going through the error
 * path, so no "no SIM present" flag is raised either. modem_step_poweron is
 * never called, so the rails are never enabled and not one AT command is sent:
 * no registration, no SMS, no HTTP, no location reporting.
 *
 * Note this is the same gate PATCHSET_FLAG_SIMDET forces the other way, and
 * with the modem parked in IDLE nothing the SIM, SIMDET and SIMREAD patches
 * touch can ever run, so main() drops those flags when MODEMOFF is set.
 */
static const patch_t patch_modem_off_1_9_3 = {
	"Modem disabled",
	0x080345e4,
	N_ARRAY(rpl_modem_off_1_9_3),
	exp_modem_off_1_9_3,
	rpl_modem_off_1_9_3
};

/*
 * Patch out the "Cannot read SIM" error flag.
 *
 * When the AT init sequence cannot read the SIM (AT+CPIN/AT+CCID fail) and the
 * retry has already been used, modem_sim_state_machine logs "Cannot read SIM"
 * and raises error flag bit 25 (matrix code 57):
 *
 *	080346d2	bl	log_print_timestamp_prefix
 *	080346d8	ldr	r0, ="Cannot read SIM"
 *	080346da	blx	r3
 *	080346de	mov.w	r1, #0x2000000
 *	080346e2	bl	state_flags_set	<- NOP'd out
 *	080346e6	b.n	080346cc	   on to POWEROFF either way
 *
 * Only the flag write is removed. The log line still prints, so the debug
 * console still tells you the SIM was unreadable, and the state machine still
 * recycles through POWEROFF exactly as before.
 */
static const patch_t patch_sim_read_1_9_3 = {
	"Cannot read SIM flag",
	0x080346e2,
	N_ARRAY(rpl_sim_read_1_9_3),
	exp_sim_read_1_9_3,
	rpl_sim_read_1_9_3
};

/*
 * Replace the PDP-context APN so the modem can be revived with a non-VanMoof
 * SIM.
 *
 * The APN lives in the modem provision table g_pModemProvision (flash
 * 0804bb40) as entry [1], a pointer to the string "m2m.vanmoof.com" at
 * 0804bb2e. Three modem.c routines walk that table:
 *
 *	modem_build_cpin (08034f90)	provision[0] -> AT+CPIN="%s" (empty: a
 *					PIN-locked SIM fails, use a SIM with
 *					the PIN disabled).
 *	modem_build_upsd_apn (08035074)	provision[1] -> AT+UPSD=0,1,"<APN>".
 *	modem_handle_upsd (08035300)	reads AT+UPSD? back and verifies the APN
 *					echos provision[1], else the CTX_ACTIVATE
 *					step fails and the PDP context never
 *					comes up.
 *
 * The string slot at 0804bb2e holds 15 characters plus its NUL, followed by
 * three 0x00 padding bytes before the pointer table at 0804bb40 - 18 bytes
 * total, nothing else references the tail (the empty string the other table
 * entries point at lives at 080412a8). So up to a 17-character APN fits
 * in place, one NUL plus zero padding behind it, without touching the table.
 *
 * Only the APN moves. Network registration, SMS receive (the TrackingOn/
 * TrackingOff/ping/makeNoise anti-theft commands) and the ICCID check are
 * independent; combine with -s to also drop the "wrong ICCID" error flag for
 * a non-VanMoof SIM.
 */
static const uint16_t exp_apn_1_9_3[] = {
	0x326d,		/*	"m2"			*/
	0x2e6d,		/*	"m."			*/
	0x6176,		/*	"va"			*/
	0x6d6e,		/*	"nm"			*/
	0x6f6f,		/*	"oo"			*/
	0x2e66,		/*	"f."			*/
	0x6f63,		/*	"co"			*/
	0x006d,		/*	"m\0"			*/
	0x0000		/*	"padding		*/
};

static uint16_t rpl_apn_any[] = {
	0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0000, 0x0000, 0x0000
};

#define APN_MAX_LENGTH		17
#define BIKECOMM_MAX_LENGTH	20
#define UBLOX_MAX_LENGTH	18

/*
 * Fill a replacement halfword array in place from a replacement string.
 * Every slot ends at the original string's own NUL, which is never
 * overwritten: a replacement as long as the maximum relies on that NUL, a
 * shorter one brings its own behind it and is zero-padded to the slot end.
 */
static void setup_string_patches(const char *what, const char *str,
	uint16_t *rpl, size_t words, size_t max_length)
{
	size_t len = strlen(str);

	if (len == 0) {
		fprintf(stderr, "%s: %s must not be empty\n", progname, what);
		exit(1);
	}

	if (len > max_length) {
		fprintf(stderr, "%s: %s '%s' is %zu characters, only %zu fit in the slot\n",
			progname, what, str, len, max_length);
		exit(1);
	}

	for (size_t i = 0; i < len; i++) {
		if ((str[i] < 0x20) || (str[i] > 0x7e)) {
			fprintf(stderr, "%s: %s must be printable ASCII\n", progname, what);
			exit(1);
		}
	}

	for (size_t i = 0; i < words; i++) {
		uint8_t b0 = (2*i     < len) ? (uint8_t)str[2*i + 0] : 0;
		uint8_t b1 = (2*i + 1 < len) ? (uint8_t)str[2*i + 1] : 0;
		rpl[i] = (uint16_t)((b1 << 8) | b0);
	}
}

static void setup_apn_patches(const char *apn, int verbose)
{
	setup_string_patches("APN", apn, rpl_apn_any, N_ARRAY(rpl_apn_any), APN_MAX_LENGTH);

	if (verbose) {
		printf("%s: patch APN to '%s'\n", progname, apn);
	}
}

static const patch_t patch_apn_1_9_3 = {
	"Modem APN",
	0x0804bb2e,
	N_ARRAY(rpl_apn_any),
	exp_apn_1_9_3,
	rpl_apn_any
};

/*
 * Replace the AssistNow / data-collection backend host ublox1.vanmoof.com
 * (AT+UGAOP host, port 46434, the token at 0804bbe3, and the AT+UHTTPC
 * /bike-message endpoint, see docs/modem.md of the mainware decomp).
 *
 * The string sits at 0804bbd0, 18 characters plus its NUL, with the AssistNow
 * token starting right behind it - nothing but the string start is referenced
 * - so up to 18 characters fit in place; a full-length replacement terminates
 * on the original NUL, a shorter one writes its own.
 */
static const uint16_t exp_ublox_1_9_3[] = {
	0x6275,		/*	"ub"			*/
	0x6f6c,		/*	"lo"			*/
	0x3178,		/*	"x1"			*/
	0x762e,		/*	".v"			*/
	0x6e61,		/*	"an"			*/
	0x6f6d,		/*	"mo"			*/
	0x666f,		/*	"of"			*/
	0x632e,		/*	".c"			*/
	0x6d6f		/*	"om"			*/
};

static uint16_t rpl_ublox_any[] = {
	0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0000, 0x0000, 0x0000
};

static void setup_ublox_patches(const char *host, int verbose)
{
	setup_string_patches("ublox host", host, rpl_ublox_any, N_ARRAY(rpl_ublox_any), UBLOX_MAX_LENGTH);

	if (verbose) {
		printf("%s: patch ublox host to '%s'\n", progname, host);
	}
}

static const patch_t patch_ublox_1_9_3 = {
	"Modem ublox host",
	0x0804bbd0,
	N_ARRAY(rpl_ublox_any),
	exp_ublox_1_9_3,
	rpl_ublox_any
};

/*
 * Replace the HTTP backend host bikecomm.vanmoof.com (the AT+UHTTP host the
 * /upload and /bike-message POSTs go to, port 443).
 *
 * The string sits at 0804bba5, 20 characters plus its NUL, with the "+UULOC:"
 * URC string starting right behind it - nothing but the string start is
 * referenced - so up to 20 characters fit in place under the same rules.
 */
static const uint16_t exp_bikecomm_1_9_3[] = {
	0x6962,		/*	"bi"			*/
	0x656b,		/*	"ke"			*/
	0x6f63,		/*	"co"			*/
	0x6d6d,		/*	"mm"			*/
	0x762e,		/*	".v"			*/
	0x6e61,		/*	"an"			*/
	0x6f6d,		/*	"mo"			*/
	0x666f,		/*	"of"			*/
	0x632e,		/*	".c"			*/
	0x6d6f		/*	"om"			*/
};

static uint16_t rpl_bikecomm_any[] = {
	0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0000, 0x0000, 0x0000, 0x0000
};

static void setup_bikecomm_patches(const char *host, int verbose)
{
	setup_string_patches("bikecomm host", host, rpl_bikecomm_any, N_ARRAY(rpl_bikecomm_any), BIKECOMM_MAX_LENGTH);

	if (verbose) {
		printf("%s: patch bikecomm host to '%s'\n", progname, host);
	}
}

static const patch_t patch_bikecomm_1_9_3 = {
	"Modem bikecomm host",
	0x0804bba5,
	N_ARRAY(rpl_bikecomm_any),
	exp_bikecomm_1_9_3,
	rpl_bikecomm_any
};

static const patch_t *patches_1_9_3[] = {
	&patch_region_ble_1_9_3,
	&patch_power_ble_1_9_3,
	&patch_power_1_9_3,
	&patch_region_1_9_3,
	&patch_power_button_1_9_3,
	&patch_power_level_inc,
#ifdef DUMP
	&patch_help_1_9_3,
	&patch_help_text_1_9_3,
	&patch_dump_1_9_3,
#endif /* DUMP */
};

static const patch_t *version_1_9_3[] = {
	&patch_version_head_1_9_3,
	&patch_version_1_9_3
};

static const patch_t *model_1_9_3[] = {
	&patch_model0_1_9_3,
	&patch_model1_1_9_3
};

static const patch_t *sim_1_9_3[] = {
	&patch_sim_iccid_1_9_3
};

static const patch_t *modemoff_1_9_3[] = {
	&patch_modem_off_1_9_3
};

static const patch_t *apn_1_9_3[] = {
	&patch_apn_1_9_3
};

static const patch_t *ublox_1_9_3[] = {
	&patch_ublox_1_9_3
};

static const patch_t *bikecomm_1_9_3[] = {
	&patch_bikecomm_1_9_3
};

static const patch_t *wheel_1_9_3[] = {
	&patch_wheel_boot_1_9_3,
	&patch_wheel_reset_1_9_3
};

static const patch_t *error21_1_9_3[] = {
	&patch_error21_1_9_3
};

static const patch_t *simdet_1_9_3[] = {
	&patch_sim_detect_1_9_3
};

static const patch_t *simread_1_9_3[] = {
	&patch_sim_read_1_9_3
};

typedef struct {
	const char *date;
	const char *time;
	uint32_t flags;
	size_t n_patches;
	const patch_t **patches;
	size_t n_version_patches;
	const patch_t **version_patches;
	size_t n_model_patches;
	const patch_t **model_patches;
	size_t n_sim_patches;
	const patch_t **sim_patches;
	size_t n_simdet_patches;
	const patch_t **simdet_patches;
	size_t n_simread_patches;
	const patch_t **simread_patches;
	size_t n_error21_patches;
	const patch_t **error21_patches;
	size_t n_wheel_patches;
	const patch_t **wheel_patches;
	size_t n_modemoff_patches;
	const patch_t **modemoff_patches;
	size_t n_apn_patches;
	const patch_t **apn_patches;
	size_t n_ublox_patches;
	const patch_t **ublox_patches;
	size_t n_bikecomm_patches;
	const patch_t **bikecomm_patches;
} patchset_t;

#define PATCHSET_FLAG_VERSION	(1 << 0)
#define PATCHSET_FLAG_MODEL	(1 << 1)
#define PATCHSET_FLAG_SIM	(1 << 2)
#define PATCHSET_FLAG_SIMDET	(1 << 3)
#define PATCHSET_FLAG_SIMREAD	(1 << 4)
#define PATCHSET_FLAG_ERROR21	(1 << 5)
#define PATCHSET_FLAG_WHEEL	(1 << 6)
#define PATCHSET_FLAG_MODEMOFF	(1 << 7)
#define PATCHSET_FLAG_APN	(1 << 8)
#define PATCHSET_FLAG_UBLOX	(1 << 9)
#define PATCHSET_FLAG_BIKECOMM	(1 << 10)

#define MODEM_PATCH_MASK	(PATCHSET_FLAG_SIM | PATCHSET_FLAG_SIMDET | \
				 PATCHSET_FLAG_SIMREAD)

static patchset_t patchset_1_9_3 = {
	"Apr 30 2025",
	"10:30:52",
	0,
	N_ARRAY(patches_1_9_3),
	patches_1_9_3,
	N_ARRAY(version_1_9_3),
	version_1_9_3,
	N_ARRAY(model_1_9_3),
	model_1_9_3,
	N_ARRAY(sim_1_9_3),
	sim_1_9_3,
	N_ARRAY(simdet_1_9_3),
	simdet_1_9_3,
	N_ARRAY(simread_1_9_3),
	simread_1_9_3,
	N_ARRAY(error21_1_9_3),
	error21_1_9_3,
	N_ARRAY(wheel_1_9_3),
	wheel_1_9_3,
	N_ARRAY(modemoff_1_9_3),
	modemoff_1_9_3,
	N_ARRAY(apn_1_9_3),
	apn_1_9_3,
	N_ARRAY(ublox_1_9_3),
	ublox_1_9_3,
	N_ARRAY(bikecomm_1_9_3),
	bikecomm_1_9_3,
};

static void setup_version_patches(const char *fake_version, int verbose)
{
	uint8_t major_version = 0, minor_version = 0, patch_version = 0;
	char *end;

	const char *p = fake_version;
	major_version = strtoul(p, &end, 10);
	if ((end == p) || (*end != '.')) {
		fprintf(stderr, "%s: can't parse version '%s'\n", progname, fake_version);
		exit(1);
	}
	p = end + 1;
	minor_version = strtoul(p, &end, 10);
	if ((end == p) || (*end != '.')) {
		fprintf(stderr, "%s: can't parse version '%s'\n", progname, fake_version);
		exit(1);
	}
	p = end + 1;
	patch_version = strtoul(p, &end, 10);
	if ((end == p) || (*end != '\0')) {
		fprintf(stderr, "%s: can't parse version '%s'\n", progname, fake_version);
		exit(1);
	}

	rpl_version_any[0] |= (patch_version << 8);
	rpl_version_any[1] = (major_version << 8) | minor_version;

	if (verbose) {
		printf("%s: patch version to %u.%u.%u\n", progname, major_version, minor_version, patch_version);
	}
}

static void setup_model_patches(const char *model, int verbose)
{
	int model_no = 3, shifter = 1, display = 1;
	uint8_t model_byte;
	char *end;

	const char *p = model;
	model_no = strtoul(p, &end, 10);
	if ((end == p) || (*end != ',')) {
		fprintf(stderr, "%s: can't parse model '%s'\n", progname, model);
		exit(1);
	}
	p = end + 1;
	shifter = strtoul(p, &end, 10);
	if ((end == p) || (*end != ',')) {
		fprintf(stderr, "%s: can't parse model '%s'\n", progname, model);
		exit(1);
	}
	p = end + 1;
	display = strtoul(p, &end, 10);
	if ((end == p) || (*end != '\0')) {
		fprintf(stderr, "%s: can't parse model '%s'\n", progname, model);
		exit(1);
	}

	if (model_no != 3 && model_no != 4) {
		fprintf(stderr, "%s: can't parse model '%s': model must be 3 or 4\n", progname, model);
		exit(1);
	}
	if (shifter != 0 && shifter != 1) {
		fprintf(stderr, "%s: can't parse model '%s': shifter must be 0 or 1\n", progname, model);
		exit(1);
	}
	if (display != 0 && display != 1) {
		fprintf(stderr, "%s: can't parse model '%s': display must be 0 or 1\n", progname, model);
		exit(1);
	}

	model_byte = 0;
	if (model_no == 4) {
		model_byte |= 1;
	}
	if (shifter) {
		model_byte |= 2;
	}
	if (display) {
		model_byte |= 4;
	}

	rpl_model_any[0] |= model_byte;

	if (verbose) {
		printf("%s: patch model to %s with%s shifter with%s display\n", progname,
		       model_byte & 1 ? "ES4" : "ES3", model_byte & 2 ? "" : "out", model_byte & 4 ? "" : "out");
	}
}

static void setup_wheel_patches(const char *wheel, int verbose)
{
	unsigned long inch;
	char *end;

	inch = strtoul(wheel, &end, 10);
	if ((end == wheel) || (*end != '\0')) {
		fprintf(stderr, "%s: can't parse wheel '%s'\n", progname, wheel);
		exit(1);
	}

	if (inch != 24 && inch != 28) {
		fprintf(stderr, "%s: can't parse wheel '%s': must be 24 or 28\n", progname, wheel);
		exit(1);
	}

	if (inch == 28) {
		rpl_wheel_boot_any[0] |= 1;
	} else {
		/* settings_factory_reset zeroes the config block before the
		 * store, so dropping the store leaves the 24 inch index. */
		rpl_wheel_reset_any[0] = 0xf3af;	/* nop.w */
		rpl_wheel_reset_any[1] = 0x8000;
	}

	if (verbose) {
		printf("%s: patch wheel size to %lu inch\n", progname, inch);
	}
}

static void setup_error21_patches(const char *soc, int verbose)
{
	unsigned long threshold;
	char *end;

	threshold = strtoul(soc, &end, 10);
	if ((end == soc) || (*end != '\0')) {
		fprintf(stderr, "%s: can't parse SOC '%s'\n", progname, soc);
		exit(1);
	}

	/* 90 is the stock gate; the immediate is the SOC below which the check
	 * still runs, so anything above 90 could not inhibit anything. */
	if (threshold < 1 || threshold > 90) {
		fprintf(stderr, "%s: can't parse SOC '%s': must be 1..90\n", progname, soc);
		exit(1);
	}

	rpl_error21_any[0] |= (uint16_t)(threshold - 1);

	if (verbose) {
		printf("%s: inhibit error 21 from %lu%% SOC upwards\n", progname, threshold);
	}
}

static const uint32_t crc_poly = 0x4c11db7;
static const uint32_t initial_crc = 0xffffffff;

static uint32_t crc32_calculate(uint32_t crc, const void *data, size_t length)
{
	const uint32_t *p = data;
	size_t i, b;

	for (i = 0; i < length; i += sizeof(uint32_t)) {
		crc ^= *p++;
		for (b = 0; b < 32; b++) {
			if (crc & (1 << 31))
				crc = (crc << 1) ^ crc_poly;
			else
				crc <<= 1;
		}
	}

	return crc;
}

static uint32_t ware_crc(uint32_t crc, const vanmoof_ware_t *ware, const void *data, size_t length)
{
	vanmoof_ware_t tmp;

	memcpy(&tmp, ware, sizeof(tmp));
	tmp.crc = 0xffffffff;
	tmp.length = 0xffffffff;

	crc = crc32_calculate(crc, &tmp, sizeof(tmp));

	crc = crc32_calculate(crc, data + sizeof(tmp), length - sizeof(tmp));

	return crc;
}

static int verify_patch(const char *filename, const void *data, const patch_t *patch, int verbose)
{
	uint32_t offset = patch->offset - MAINWARE_OFFSET;
	const uint16_t* inst = data + offset;

	for (size_t i = 0; i < patch->size; i++) {
		if (inst[i] != patch->expect[i]) {
			fprintf(stderr, "%s: patch \"%s\": @0x%08llx: inst[%zu] 0x%04x != expected 0x%04x\n",
				filename, patch->name, (unsigned long long)patch->offset, i, inst[i], patch->expect[i]);
			return -1;
		}
	}

	if (verbose) {
		printf("%s: verify \"%s\": @0x%08llx [%zu]: OK\n", progname, patch->name, (unsigned long long)patch->offset, patch->size);
	}
	return 0;
}

static int verify_expected(const char *filename, const void *data, const patchset_t *set, int verbose)
{
	int expect_ok = 1;

	for (size_t i = 0; i < set->n_patches; i++) {
		if (verify_patch(filename, data, set->patches[i], verbose) != 0) {
			expect_ok = 0;
		}
	}

	if (set->flags & PATCHSET_FLAG_VERSION) {
		for (size_t i = 0; i < set->n_version_patches; i++) {
			if (verify_patch(filename, data, set->version_patches[i], verbose) != 0) {
				expect_ok = 0;
			}
		}
	}

	if (set->flags & PATCHSET_FLAG_MODEL) {
		for (size_t i = 0; i < set->n_model_patches; i++) {
			if (verify_patch(filename, data, set->model_patches[i], verbose) != 0) {
				expect_ok = 0;
			}
		}
	}

	if (set->flags & PATCHSET_FLAG_SIM) {
		for (size_t i = 0; i < set->n_sim_patches; i++) {
			if (verify_patch(filename, data, set->sim_patches[i], verbose) != 0) {
				expect_ok = 0;
			}
		}
	}

	if (set->flags & PATCHSET_FLAG_SIMDET) {
		for (size_t i = 0; i < set->n_simdet_patches; i++) {
			if (verify_patch(filename, data, set->simdet_patches[i], verbose) != 0) {
				expect_ok = 0;
			}
		}
	}

	if (set->flags & PATCHSET_FLAG_SIMREAD) {
		for (size_t i = 0; i < set->n_simread_patches; i++) {
			if (verify_patch(filename, data, set->simread_patches[i], verbose) != 0) {
				expect_ok = 0;
			}
		}
	}

	if (set->flags & PATCHSET_FLAG_ERROR21) {
		for (size_t i = 0; i < set->n_error21_patches; i++) {
			if (verify_patch(filename, data, set->error21_patches[i], verbose) != 0) {
				expect_ok = 0;
			}
		}
	}

	if (set->flags & PATCHSET_FLAG_WHEEL) {
		for (size_t i = 0; i < set->n_wheel_patches; i++) {
			if (verify_patch(filename, data, set->wheel_patches[i], verbose) != 0) {
				expect_ok = 0;
			}
		}
	}

	if (set->flags & PATCHSET_FLAG_MODEMOFF) {
		for (size_t i = 0; i < set->n_modemoff_patches; i++) {
			if (verify_patch(filename, data, set->modemoff_patches[i], verbose) != 0) {
				expect_ok = 0;
			}
		}
	}

	if (set->flags & PATCHSET_FLAG_APN) {
		for (size_t i = 0; i < set->n_apn_patches; i++) {
			if (verify_patch(filename, data, set->apn_patches[i], verbose) != 0) {
				expect_ok = 0;
			}
		}
	}

	if (set->flags & PATCHSET_FLAG_UBLOX) {
		for (size_t i = 0; i < set->n_ublox_patches; i++) {
			if (verify_patch(filename, data, set->ublox_patches[i], verbose) != 0) {
				expect_ok = 0;
			}
		}
	}

	if (set->flags & PATCHSET_FLAG_BIKECOMM) {
		for (size_t i = 0; i < set->n_bikecomm_patches; i++) {
			if (verify_patch(filename, data, set->bikecomm_patches[i], verbose) != 0) {
				expect_ok = 0;
			}
		}
	}

	return expect_ok;
}

static void apply_patch(void *data, const patch_t *patch, int verbose)
{
	uint32_t offset = patch->offset - MAINWARE_OFFSET;
	uint16_t* inst = data + offset;

	for (size_t i = 0; i < patch->size; i++) {
		inst[i] = patch->patch[i];
	}

	if (verbose) {
		printf("%s: apply \"%s\": @0x%08llx [%zu]\n", progname, patch->name, (unsigned long long)patch->offset, patch->size);
	}
}

static void apply_patches(void *data, const patchset_t *set, int verbose)
{
	for (size_t i = 0; i < set->n_patches; i++) {
		apply_patch(data, set->patches[i], verbose);
	}

	if (set->flags & PATCHSET_FLAG_VERSION) {
		for (size_t i = 0; i < set->n_version_patches; i++) {
			apply_patch(data, set->version_patches[i], verbose);
		}
	}

	if (set->flags & PATCHSET_FLAG_MODEL) {
		for (size_t i = 0; i < set->n_model_patches; i++) {
			apply_patch(data, set->model_patches[i], verbose);
		}
	}

	if (set->flags & PATCHSET_FLAG_SIM) {
		for (size_t i = 0; i < set->n_sim_patches; i++) {
			apply_patch(data, set->sim_patches[i], verbose);
		}
	}

	if (set->flags & PATCHSET_FLAG_SIMDET) {
		for (size_t i = 0; i < set->n_simdet_patches; i++) {
			apply_patch(data, set->simdet_patches[i], verbose);
		}
	}

	if (set->flags & PATCHSET_FLAG_SIMREAD) {
		for (size_t i = 0; i < set->n_simread_patches; i++) {
			apply_patch(data, set->simread_patches[i], verbose);
		}
	}

	if (set->flags & PATCHSET_FLAG_ERROR21) {
		for (size_t i = 0; i < set->n_error21_patches; i++) {
			apply_patch(data, set->error21_patches[i], verbose);
		}
	}

	if (set->flags & PATCHSET_FLAG_WHEEL) {
		for (size_t i = 0; i < set->n_wheel_patches; i++) {
			apply_patch(data, set->wheel_patches[i], verbose);
		}
	}

	if (set->flags & PATCHSET_FLAG_MODEMOFF) {
		for (size_t i = 0; i < set->n_modemoff_patches; i++) {
			apply_patch(data, set->modemoff_patches[i], verbose);
		}
	}

	if (set->flags & PATCHSET_FLAG_APN) {
		for (size_t i = 0; i < set->n_apn_patches; i++) {
			apply_patch(data, set->apn_patches[i], verbose);
		}
	}

	if (set->flags & PATCHSET_FLAG_UBLOX) {
		for (size_t i = 0; i < set->n_ublox_patches; i++) {
			apply_patch(data, set->ublox_patches[i], verbose);
		}
	}

	if (set->flags & PATCHSET_FLAG_BIKECOMM) {
		for (size_t i = 0; i < set->n_bikecomm_patches; i++) {
			apply_patch(data, set->bikecomm_patches[i], verbose);
		}
	}
}

/*
 * Copy size bytes from in_fd to out_fd, so the patch can mmap and modify the
 * copy instead of the original and leave <binfile> untouched (-o <outfile>).
 */
static void copy_to_output(int in_fd, int out_fd, const char *filename,
	const char *outfile, off_t size)
{
	char buf[16384];
	off_t copied = 0;

	while (copied < size) {
		ssize_t n = read(in_fd, buf, sizeof(buf));

		if (n < 0) {
			fprintf(stderr, "%s: read(%s): %s\n", progname, filename, strerror(errno));
			exit(1);
		}
		if (n == 0) {
			fprintf(stderr, "%s: %s: short read\n", progname, filename);
			exit(1);
		}

		ssize_t written = 0;
		while (written < n) {
			ssize_t w = write(out_fd, buf + written, n - written);

			if (w < 0) {
				fprintf(stderr, "%s: write(%s): %s\n", progname, outfile, strerror(errno));
				exit(1);
			}
			written += w;
		}

		copied += n;
	}
}

int main(int argc, char** argv)
{
	char *fake_version = NULL;
	char *model = NULL;
	char *error21_soc = NULL;
	char *wheel = NULL;
	char *apn = NULL;
	char *ublox_host = NULL;
	char *bikecomm_host = NULL;
	char *outfile = NULL;
	uint32_t flags = 0;
	int verbose = 0;
	int opt;

	progname = strrchr(argv[0], '/');
	if (progname)
		progname++;
	else
		progname = argv[0];

	while ((opt = getopt(argc, argv, "a:b:ce:f:gm:no:su:vw:")) != -1) {
		switch (opt) {
			case 'a':
				apn = optarg;
				break;
			case 'b':
				bikecomm_host = optarg;
				break;
			case 'c':
				flags |= PATCHSET_FLAG_SIMREAD;
				break;
			case 'g':
				flags |= PATCHSET_FLAG_MODEMOFF;
				break;
			case 'e':
				error21_soc = optarg;
				break;
			case 'f':
				fake_version = optarg;
				break;
			case 'm':
				model = optarg;
				break;
			case 'n':
				flags |= PATCHSET_FLAG_SIMDET;
				break;
			case 'o':
				outfile = optarg;
				break;
			case 's':
				flags |= PATCHSET_FLAG_SIM;
				break;
			case 'u':
				ublox_host = optarg;
				break;
			case 'v':
				verbose++;
				break;
			case 'w':
				wheel = optarg;
				break;
			default:
				usage();
		}
	}

	if (optind >= argc) {
		usage();
	}

	/*
	 * With the modem disabled nothing the SIM, SIMDET and SIMREAD patches
	 * touch can ever run, and -g and -n rewrite the same SIM-detect gate
	 * in opposite directions, so -g wins and the others are not applied.
	 */
	if ((flags & PATCHSET_FLAG_MODEMOFF) && (flags & MODEM_PATCH_MASK)) {
		fprintf(stderr, "%s: note: -g set, the -s, -n and -c patches are not applied\n", progname);
		flags &= ~MODEM_PATCH_MASK;
	}

	char *filename = argv[optind];

	if (fake_version) {
		setup_version_patches(fake_version, verbose);
		flags |= PATCHSET_FLAG_VERSION;
	}

	if (model) {
		setup_model_patches(model, verbose);
		flags |= PATCHSET_FLAG_MODEL;
	}

	if (error21_soc) {
		setup_error21_patches(error21_soc, verbose);
		flags |= PATCHSET_FLAG_ERROR21;
	}

	if (wheel) {
		setup_wheel_patches(wheel, verbose);
		flags |= PATCHSET_FLAG_WHEEL;
	}

	if (apn) {
		setup_apn_patches(apn, verbose);
		flags |= PATCHSET_FLAG_APN;
	}

	if (ublox_host) {
		setup_ublox_patches(ublox_host, verbose);
		flags |= PATCHSET_FLAG_UBLOX;
	}

	if (bikecomm_host) {
		setup_bikecomm_patches(bikecomm_host, verbose);
		flags |= PATCHSET_FLAG_BIKECOMM;
	}

	int fd = open(filename, outfile ? O_RDONLY : O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "%s: open(%s): %s\n", progname, filename, strerror(errno));
		exit(1);
	}

	struct stat st;
	if (fstat(fd, &st) < 0) {
		fprintf(stderr, "%s: stat(%s): %s\n", progname, filename, strerror(errno));
		exit(1);
	}

	int map_fd = fd;

	if (outfile) {
		/* Do not create the copy before knowing it is a ware file. */
		vanmoof_ware_t probe;

		if (pread(fd, &probe, sizeof(probe), 0) != sizeof(probe)) {
			fprintf(stderr, "%s: read(%s): %s\n", progname, filename, strerror(errno));
			exit(1);
		}
		if (le32toh(probe.magic) != WARE_MAGIC) {
			fprintf(stderr, "%s: Not a vanmoof ware file\n", filename);
			exit(1);
		}

		map_fd = open(outfile, O_RDWR | O_CREAT, 0666);
		if (map_fd < 0) {
			fprintf(stderr, "%s: open(%s): %s\n", progname, outfile, strerror(errno));
			exit(1);
		}

		/* -o leaves the input untouched, also when both name the same
		 * file: compare the inodes before the copy empties anything. */
		struct stat ost;
		if (fstat(map_fd, &ost) < 0) {
			fprintf(stderr, "%s: stat(%s): %s\n", progname, outfile, strerror(errno));
			exit(1);
		}
		if ((ost.st_dev == st.st_dev) && (ost.st_ino == st.st_ino)) {
			fprintf(stderr, "%s: -o %s: refusing to overwrite the input file\n", progname, outfile);
			exit(1);
		}
		if (ftruncate(map_fd, 0) < 0) {
			fprintf(stderr, "%s: truncate(%s): %s\n", progname, outfile, strerror(errno));
			exit(1);
		}

		copy_to_output(fd, map_fd, filename, outfile, st.st_size);
	}

	void *data = mmap(NULL, st.st_size, PROT_READ|PROT_WRITE, MAP_SHARED, map_fd, 0);
	if (data == (void *)-1) {
		fprintf(stderr, "%s: mmap(%s): %s\n", progname, outfile ? outfile : filename, strerror(errno));
		exit(1);
	}

	close(fd);
	if (map_fd != fd) {
		close(map_fd);
	}

	vanmoof_ware_t ware;
	memcpy(&ware, data, sizeof(ware));

	if (le32toh(ware.magic) == WARE_MAGIC) {
		printf("%s: vanmoof ware magic OK\n", filename);
		printf("%s: vanmoof ware version %08x\n", filename,
			((uint32_t)ware.version[3] << 24) | (ware.version[2] << 16) |
			(ware.version[1] << 8) | ware.version[0]);
		printf("%s: vanmoof ware CRC 0x%08x\n", filename, le32toh(ware.crc));
		printf("%s: vanmoof ware length 0x%08x\n", filename, le32toh(ware.length));

		uint32_t length = le32toh(ware.length);
		if (length > st.st_size) {
			printf("%s: vanmoof ware length 0x%08x extends beyond file size 0x%08llx\n",
				filename, length, (unsigned long long)st.st_size);
			exit(1);
		}

		uint32_t crc = ware_crc(initial_crc, &ware, data, length);

		printf("%s: CRC 0x%08x %s\n", filename, crc, crc == le32toh(ware.crc) ? "OK" : "FAIL");

		if (crc != le32toh(ware.crc))
			exit(1);

		switch ((ware.version[3] << 24) | (ware.version[2] << 16) | (ware.version[1] << 8) | ware.version[0]) {
		case 0x010903f4:
			patchset_1_9_3.flags = flags;
			if ((le32toh(ware.crc) == 0x76c1ab9d) && (length == 0x0002fcc8)) {
				if (verify_expected(filename, data, &patchset_1_9_3, verbose)) {
					apply_patches(data, &patchset_1_9_3, verbose);

					memcpy(&ware, data, sizeof(ware));

					memset(ware.date, 0xff, sizeof(ware.date));
					memset(ware.time, 0xff, sizeof(ware.time));

					strcpy(ware.date, patchset_1_9_3.date);
					strcpy(ware.time, patchset_1_9_3.time);

					crc = ware_crc(initial_crc, &ware, data, length);

					ware.crc = htole32(crc);
					ware.length = htole32(length);

					memcpy(data, &ware, sizeof(ware));
				} else {
					fprintf(stderr, "%s: Code to patch does not match original\n", filename);
					exit(1);
				}
			} else {
				fprintf(stderr, "%s: CRC or length do not match original\n", filename);
				exit(1);
			}
			break;

		default:
			fprintf(stderr, "%s: No patch for this version available, yet\n", progname);
			exit(1);
		}
	} else {
		fprintf(stderr, "%s: Not a vanmoof ware file\n", filename);
		exit(1);
	}

	munmap(data, st.st_size);

	if (outfile) {
		printf("%s: patched image written to %s\n", progname, outfile);
	}

	return 0;
}
