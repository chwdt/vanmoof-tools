#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>

#include "codec.h"
#include "util.h"
#include "key.h"

/* Big-endian u32 helper for the wire key-id and mask words. */
static uint32_t
be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	    ((uint32_t)p[2] << 8) | p[3];
}

/* ---- plaintext parse (decode) -------------------------------------- */

/* a points at the first argument byte; arglen is p[6]; plen_final is
 * the payload length of the final fragment (what the firmware
 * computes its record and forward counts from). Output is split into
 * the fields exactly as they sit on the wire, followed by an
 * interpretation block: nothing the firmware itself decides, just the
 * human reading of those values. */
static void
print_args(uint16_t subcmd, const uint8_t *a, size_t plen_final,
    unsigned arglen)
{
	uint32_t k32, p32;

	switch (subcmd) {
	case 1:
		if (arglen < 24) {
			printf("  fields    : (truncated: %u of 24 bytes)\n",
			    arglen);
			break;
		}
		k32 = be32(a + 16);
		p32 = be32(a + 20);
		printf("  fields (wire order, 24 bytes):\n");
		hex_line("    payload : ", a, 16);
		hex_line("    key-id  : ", a + 16, 4);
		hex_line("    perms   : ", a + 20, 4);
		printf("  interpretation:\n");
		printf("    key-id u32  : 0x%08X (persisted byte reversed; "
		    "any role is not encoded in the id)\n", k32);
		printf("    perm u32    : 0x%08X (persists byte reversed at "
		    "record +0x14; the upsert stamps its own UKEY tag)\n",
		    p32);
		print_perm_bits(p32);
		printf("    class       : %s\n", perm_class(p32));
		break;
	case 2:
		printf("  fields (wire order, %u bytes):\n", arglen);
		hex_line("    new mkey : ", a, arglen < 16 ? arglen : 16);
		printf("  interpretation:\n");
		printf("    replaces the slot 0x7E manufacturing key (tag "
		    "MKEY, fresh CRC); anyone holding only the old key is "
		    "locked out of this channel after the next reboot\n");
		break;
	case 3:
		printf("  fields (wire order, 4 bytes):\n");
		hex_line("    key     : ", a, 4);
		printf("  interpretation:\n");
		printf("    key-id u32  : 0x%08X (the record claimed by "
		    "this id is scrubbed; its mask was never part of this "
		    "message)\n", be32(a));
		break;
	case 4:
		printf("  fields    : none expected\n");
		break;
	case 5:
		printf("  fields (wire order, 1 byte):\n");
		hex_line("    byte    : ", a, 1);
		printf("  interpretation:\n");
		printf("    forwarded to inter-module command 0x5562 "
		    "(alarm arm state)\n");
		break;
	case 6:
		printf("  fields    : none\n");
		printf("  interpretation:\n");
		printf("    erases the whole 4 KB secrets sector; the "
		    "firmware synthesises the default OWNER_PERMS record "
		    "until something is provisioned again\n");
		break;
	case 7: {
		size_t n = (plen_final - 9) / 24;

		printf("  fields    : %zu records at 24 bytes each (record "
		    "count derived by the firmware from the final fragment "
		    "length %zu; crc_len says %u bytes = %zu records)\n",
		    n, plen_final, arglen, ((size_t)arglen + 23) / 24);
		for (size_t i = 0; i < n; i++) {
			const uint8_t *r = a + i * 24;

			printf("  record %zu, fields (wire order, 24 bytes):\n",
			    i);
			hex_line("    payload : ", r, 16);
			hex_line("    key-id  : ", r + 16, 4);
			hex_line("    perms   : ", r + 20, 4);
		}
		printf("  interpretation:\n");
		for (size_t i = 0; i < n; i++) {
			const uint8_t *r = a + i * 24;
			uint32_t mask = be32(r + 20);

			if ((i + 1) * 24 > arglen) {
				printf("    record %zu   : beyond the "
				    "CRC-protected area (read as padding)\n",
				    i);
				break;
			}
			printf("    record %zu key-id u32: 0x%08X, perm "
			    "u32 0x%08X, %s\n", i, be32(r + 16), mask,
			    perm_class(mask));
		}
		break;
	}
	case 8:
		printf("  fields (wire order, %u bytes):\n", arglen);
		hex_line("    cmd     : ", a, arglen < 2 ? arglen : 2);
		if (arglen > 2)
			hex_line("    data    : ", a + 2, arglen - 2);
		printf("  interpretation:\n");
		printf("    module cmd  : 0x%04X\n", (a[0] << 8) | a[1]);
		printf("    forward len : %zu bytes starting at the data "
		    "offset, straight through CRC and padding (OEM "
		    "quirk)\n", plen_final - 2);
		break;
	default:
		printf("  fields (wire order, %u bytes, unknown sub-command):\n",
		    arglen);
		hex_line("    args    : ", a, arglen);
		break;
	}
}

static void
parse_plaintext(const uint8_t *p, size_t assumed_len, size_t plen_final)
{
	uint32_t ctx = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	    ((uint32_t)p[2] << 8) | p[3];
	uint16_t subcmd = (uint16_t)(p[OFF_SUBCMD] << 8 | p[OFF_SUBCMD + 1]);
	unsigned crc_len = p[OFF_CRCLEN];

	printf("plaintext (%zu bytes):", assumed_len);
	if (assumed_len != plen_final)
		printf(" final fragment carried %zu bytes", plen_final);
	printf("\n");
	hex_dump(p, assumed_len);

	printf("  context  : 0x%08X\n", ctx);
	printf("  sub-cmd  : %u (0x%04X, %s)\n", subcmd, subcmd,
	    subcmd_name(subcmd));
	printf("  crc_len  : %u (CRC pair at index %u)\n",
	    crc_len, crc_len + 7);

	if (crc_len + OFF_ARGS + 2 > REASM_SIZE) {
		printf("  crc      : NOT CHECKABLE, anchor %u exceeds the "
		    "0x%X-byte window (corrupt message or wrong key?)\n",
		    crc_len + 7, REASM_SIZE);
		return;
	}
	if (crc_len + OFF_ARGS + 2 > assumed_len) {
		printf("  crc      : anchor %u lies beyond the assembled data "
		    "(%zu bytes)\n", crc_len + 7, assumed_len);
		return;
	}

	uint16_t calc = crc16_modbus(p, crc_len + 7);
	uint16_t want = (uint16_t)(p[crc_len + 7] << 8 | p[crc_len + 8]);

	printf("  crc      : calc 0x%04X, stored 0x%04X [%s]\n",
	    calc, want, calc == want ? "OK" : "MISMATCH");
	print_args(subcmd, p + OFF_ARGS, plen_final, crc_len);
}

/* ---- decode -------------------------------------------------------- */

/* Decide whether buf looks like a single GATT fragment: length 2 mod 16,
 * flag byte 0 or 1, payload a non-zero multiple of 16, cursor in range.
 * Anything else is treated as a raw ciphertext blob. */
static int
looks_like_fragment(const uint8_t *buf, size_t len)
{
	if (len < 2 + AES_BLOCK || (len % AES_BLOCK) != 2)
		return 0;
	if (buf[0] > 1)
		return 0;
	if (buf[1] + (len - 2) > REASM_SIZE)
		return 0;
	return 1;
}

int
mkey_decode(const struct keysrc *k, int have_key, int argc, char **argv)
{
	int plaintext_mode = 0;
	char *ins[32];
	int nin = 0;

	for (int i = 0; i < argc; i++) {
		if (strcmp(argv[i], "-p") == 0)
			plaintext_mode = 1;
		else {
			if ((unsigned)nin >= sizeof ins / sizeof ins[0])
				fatal("too many fragments");
			ins[nin++] = argv[i];
		}
	}
	if (nin == 0)
		usage();
	if (!plaintext_mode && !have_key)
		fatal("decode needs a key (-k, -d or -m); use -p for "
		    "plaintext input");

	uint8_t window[REASM_SIZE];
	memset(window, 0, sizeof window);
	size_t filled = 0;
	size_t plen_final = 0;
	int nfinal = 0;
	int rejected = 0;

	for (int i = 0; i < nin; i++) {
		size_t len;
		uint8_t *buf = load_input(ins[i], &len);

		if (buf == NULL)
			fatal("input %d: no hex digits", i + 1);

		/* Live writes carry the indicate-confirm sequence u16 in
		 * front of the fragment; the central dispatcher checks and
		 * strips it before the backoffice handler. Do the same. */
		if (!plaintext_mode && (len % AES_BLOCK) == 4 &&
		    looks_like_fragment(buf + 2, len - 2)) {
			printf("fragment %d: indicate-seq 0x%02X%02X "
			    "(stripped by the dispatcher)\n",
			    i + 1, buf[0], buf[1]);
			memmove(buf, buf + 2, len - 2);
			len -= 2;
		}

		int as_fragment;

		if (plaintext_mode) {
			if (nin > 1)
				fatal("plaintext mode takes exactly one "
				    "input blob");
			as_fragment = 0;
		} else if (i > 0) {
			if (!looks_like_fragment(buf, len))
				fatal("input %d: every input but the first "
				    "must be a fragment", i + 1);
			as_fragment = 1;
		} else {
			as_fragment = looks_like_fragment(buf, len);
		}

		if (as_fragment) {
			size_t plen = len - 2;

			printf("fragment %d: flag %d, cursor 0x%02X, %zu bytes "
			    "in %zu blocks\n", i + 1, buf[0], buf[1], plen,
			    plen / AES_BLOCK);
			if (buf[1] + plen > REASM_SIZE) {
				printf("  rejected by the firmware: exceeds the "
				    "0x%X-byte window, whole write dropped\n",
				    REASM_SIZE);
				rejected = 1;
				free(buf);
				continue;
			}
			memcpy(window + buf[1], buf + 2, plen);
			/* decrypt straight into the window */
			aes128_ecb(0, k->key, buf + 2, window + buf[1],
			    plen / AES_BLOCK);
			if (buf[0] == 1) {
				nfinal++;
				plen_final = plen;
			}
			if (buf[1] + plen > filled)
				filled = buf[1] + plen;
		} else {
			/* Raw ciphertext blob (or plaintext in -p mode). */
			if (len == 0)
				fatal("input: empty");
			if (len > REASM_SIZE)
				fatal("input exceeds the 0x%X-byte window",
				    REASM_SIZE);
			if (plaintext_mode) {
				memcpy(window, buf, len);
				printf("plaintext input (%zu bytes)\n", len);
			} else {
				if (len % AES_BLOCK)
					fatal("ciphertext must be a multiple "
					    "of 16 bytes (got %zu)", len);
				aes128_ecb(0, k->key, buf, window,
				    len / AES_BLOCK);
				printf("ciphertext blob (%zu bytes), decrypted"
				    "\n", len);
			}
			filled = len;
			plen_final = len;
			nfinal = 1;
		}
		free(buf);
	}

	if (nfinal == 0)
		printf("note: no final fragment (flag 1); the firmware would "
		    "keep waiting instead of dispatching\n");
	else if (nfinal > 1)
		printf("note: %d final fragments; only the last would "
		    "dispatch in practice\n", nfinal);
	(void)rejected;

	parse_plaintext(window, filled, plen_final);
	return 0;
}

/* ---- reply --------------------------------------------------------- */

/* Un-serialise a reply word as written by the OEM. Bytes are (w >> 24),
 * (w >> 18), (w >> 8), w; bits 16 and 17 of the original never reach the
 * reply. Returns -1 when the overlapping bits 24/25 disagree, which means
 * these four bytes are not an OEM-serialised word. */
static int
reply_word(const uint8_t *r, uint32_t *out)
{
	if ((r[0] & 3) != (r[1] >> 6))
		return -1;
	*out = ((uint32_t)r[0] << 24) | ((uint32_t)(r[1] & 0x3f) << 18) |
	    ((uint32_t)r[2] << 8) | r[3];
	return 0;
}

int
mkey_reply(int argc, char **argv)
{
	if (argc != 1)
		usage();

	size_t len;
	uint8_t *r = load_input(argv[0], &len);

	if (r == NULL)
		fatal("no hex digits found");
	if (len < 9)
		fatal("reply notify carries at least 9 bytes, got %zu", len);
	if (len > 0x100)
		fatal("reply is notified as 0xF0 bytes, got %zu", len);

	printf("backoffice reply (%zu bytes%s):\n", len,
	    len == 0xf0 ? ", channel 4 notify on 0x5505" : "");
	hex_dump(r, len);

	uint32_t w;

	if (reply_word(r, &w) == 0)
		printf("  context : 0x%08X (bits 16/17 not transmitted)\n", w);
	else
		printf("  context : bytes 0..3 do not match the OEM >> 18 "
		    "serialisation (not a well-formed reply?)\n");
	if (reply_word(r + 4, &w) == 0)
		printf("  M-ID    : 0x%08X (slot 0x7C payload+16)\n", w);
	else
		printf("  M-ID    : bytes 4..7 do not match the OEM >> 18 "
		    "serialisation\n");
	printf("  status  : %u (%s)\n", r[8], status_name(r[8]));
	if (len > 9)
		printf("  tail    : bytes 9..%zu are a debug echo of the "
		    "request left in the reassembly window\n", len - 1);
	free(r);
	return 0;
}

