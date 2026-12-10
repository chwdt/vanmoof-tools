#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "codec.h"
#include "util.h"
#include "key.h"

/* ---- encode -------------------------------------------------------- */

struct spec {
	uint16_t	subcmd;
	uint8_t		args[REASM_SIZE];
	size_t		arglen;
	int		is_bulk;
	int		is_fwdsync;
};

/* Parse `want` bytes of hex from s, fatal on a different length. */
static void
spec_hex(const char *s, const char *what, size_t want, uint8_t *dst)
{
	size_t n;
	uint8_t *b = hex_decode(s, &n);

	if (b == NULL)
		fatal("%s: no hex digits found", what);
	if (n != want)
		fatal("%s: expected %zu bytes (%zu hex digits), got %zu",
		    what, want, want * 2, n);
	memcpy(dst, b, want);
	free(b);
}

static void
parse_spec(const char *str, struct spec *sp)
{
	memset(sp, 0, sizeof *sp);

	const char *colon = strchr(str, ':');
	size_t nlen = colon ? (size_t)(colon - str) : strlen(str);
	char name[16];

	if (nlen == 0 || nlen >= sizeof name)
		fatal("unknown spec \"%s\"", str);
	memcpy(name, str, nlen);
	name[nlen] = '\0';
	const char *arg = colon ? colon + 1 : "";

	if (strcmp(name, "heartbeat") == 0 || strcmp(name, "noop") == 0) {
		sp->subcmd = 4;
	} else if (strcmp(name, "erase") == 0) {
		sp->subcmd = 6;
	} else if (strcmp(name, "setmkey") == 0) {
		sp->subcmd = 2;
		spec_hex(arg, "setmkey key", 16, sp->args);
		sp->arglen = 16;
	} else if (strcmp(name, "write") == 0) {
		sp->subcmd = 1;
		spec_hex(arg, "write record", 24, sp->args);
		sp->arglen = 24;
	} else if (strcmp(name, "delkey") == 0) {
		sp->subcmd = 3;
		spec_hex(arg, "delkey key", 4, sp->args);
		sp->arglen = 4;
	} else if (strcmp(name, "fwdasync") == 0) {
		sp->subcmd = 5;
		spec_hex(arg, "fwdasync byte", 1, sp->args);
		sp->arglen = 1;
	} else if (strcmp(name, "bulk") == 0) {
		sp->subcmd = 7;
		sp->is_bulk = 1;
		const char *p = arg;
		for (;;) {
			const char *comma = strchr(p, ',');
			size_t l = comma ? (size_t)(comma - p) : strlen(p);

			if (l == 0)
				fatal("bulk: empty record spec");
			if (sp->arglen + 24 > REASM_SIZE - 9)
				fatal("bulk: at most %d records fit",
				    (REASM_SIZE - 9) / 24);
			char rec[84];

			if (l >= sizeof rec)
				fatal("bulk: record spec too long");
			memcpy(rec, p, l);
			rec[l] = '\0';
			spec_hex(rec, "bulk record", 24, sp->args + sp->arglen);
			sp->arglen += 24;
			if (!comma)
				break;
			p = comma + 1;
		}
	} else if (strcmp(name, "fwdsync") == 0) {
		sp->subcmd = 8;
		sp->is_fwdsync = 1;
		const char *c2 = strchr(arg, ':');

		if (c2 == NULL || c2 == arg)
			fatal("fwdsync: syntax fwdsync:<cmd 4 hex>:<data hex>");
		size_t l = (size_t)(c2 - arg);
		char cmdhex[16];

		if (l >= sizeof cmdhex)
			fatal("fwdsync: command spec too long");
		memcpy(cmdhex, arg, l);
		cmdhex[l] = '\0';
		spec_hex(cmdhex, "fwdsync command", 2, sp->args);

		size_t dlen = 0;
		uint8_t *data = NULL;

		if (c2[1] != '\0') {
			data = hex_decode(c2 + 1, &dlen);
			if (data == NULL)
				fatal("fwdsync: bad data hex");
			if (data && 2 + dlen > REASM_SIZE - 9)
				fatal("fwdsync: data too long for one message");
		}
		if (data && dlen)
			memcpy(sp->args + 2, data, dlen);
		sp->arglen = 2 + (data ? dlen : 0);
		free(data);
	} else if (strcmp(name, "raw") == 0) {
		const char *c2 = strchr(arg, ':');

		if (c2 == NULL || c2 == arg)
			fatal("raw: syntax raw:<subcmd 4 hex>:<args hex>");
		size_t l = (size_t)(c2 - arg);

		if (l != 4)
			fatal("raw: sub-command must be 2 bytes (4 hex digits)");
		char schex[8];

		memcpy(schex, arg, 4);
		schex[4] = '\0';
		uint8_t sc[2];

		spec_hex(schex, "raw sub-command", 2, sc);
		sp->subcmd = (uint16_t)(sc[0] << 8 | sc[1]);

		uint8_t *data = NULL;
		size_t dlen = 0;

		if (c2[1] != '\0') {
			data = hex_decode(c2 + 1, &dlen);
			if (data == NULL)
				fatal("raw: bad argument hex");
			if (dlen > REASM_SIZE - 9)
				fatal("raw: arguments too long");
		}
		if (data && dlen)
			memcpy(sp->args, data, dlen);
		sp->arglen = data ? dlen : 0;
		free(data);
	} else {
		fatal("unknown spec \"%s\"", name);
	}

	if (sp->is_bulk && (sp->arglen % 24) != 0)
		fatal("bulk: arguments must be a multiple of 24 bytes");
}

int
mkey_encode(const struct keysrc *k, int argc, char **argv)
{
	const char *ctxhex = "00000000";
	int maxblocks = MAX_BLOCKS;
	int quiet = 0;
	const char *spec = NULL;

	for (int i = 0; i < argc; i++) {
		if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
			ctxhex = argv[++i];
		} else if (strcmp(argv[i], "-b") == 0 && i + 1 < argc) {
			maxblocks = atoi(argv[++i]);
		} else if (strcmp(argv[i], "-q") == 0) {
			quiet = 1;
		} else if (argv[i][0] == '-' && argv[i][1] != '\0') {
			fatal("unknown option %s", argv[i]);
		} else {
			spec = argv[i];
		}
	}
	if (spec == NULL)
		usage();
	if (maxblocks < 1 || maxblocks > MAX_BLOCKS)
		fatal("-b must be 1..%d", MAX_BLOCKS);

	struct spec sp;

	parse_spec(spec, &sp);

	size_t ctxlen;
	uint8_t *ctx = hex_decode(ctxhex, &ctxlen);

	if (ctx == NULL || ctxlen != 4)
		fatal("-c needs 4 context bytes (8 hex digits)");

	/* Build the plaintext: 7-byte header plus arguments plus the CRC
	 * pair, then zero-pad to a block boundary inside the window. */
	size_t meaningful = OFF_ARGS + sp.arglen + 2;
	size_t total = (meaningful + AES_BLOCK - 1) & ~(size_t)(AES_BLOCK - 1);

	if (total > REASM_SIZE)
		fatal("message does not fit the 0x%X-byte window (%zu bytes "
		    "needed)", REASM_SIZE, meaningful);

	uint8_t p[REASM_SIZE] = { 0 };

	memcpy(p + OFF_CTX, ctx, 4);
	p[OFF_SUBCMD] = (uint8_t)(sp.subcmd >> 8);
	p[OFF_SUBCMD + 1] = (uint8_t)(sp.subcmd & 0xff);
	p[OFF_CRCLEN] = (uint8_t)sp.arglen;	/* CRC pair at arglen + 7 */
	memcpy(p + OFF_ARGS, sp.args, sp.arglen);

	uint16_t crc = crc16_modbus(p, OFF_ARGS + sp.arglen);

	p[OFF_ARGS + sp.arglen] = (uint8_t)(crc >> 8);
	p[OFF_ARGS + sp.arglen + 1] = (uint8_t)(crc & 0xff);

	if (sp.is_bulk) {
		size_t n = sp.arglen / 24;

		if ((total - 9) / 24 != n)
			fatal("internal: padding breaks the bulk record-count "
			    "formula (%zu vs %zu)", (total - 9) / 24, n);
	}

	/* Encrypt, then cut fragments. */
	aes128_ecb(1, k->key, p, p, total / AES_BLOCK);
	free(ctx);

	size_t blocks = total / AES_BLOCK;
	size_t nfrags = (blocks + maxblocks - 1) / maxblocks;

	if (nfrags > 1 && sp.is_bulk)
		fprintf(stderr, "%s: warning: bulk-import must be a single "
		    "fragment (the record count is derived from the final "
		    "fragment length)\n", progname);
	if (nfrags > 1 && sp.is_fwdsync)
		fprintf(stderr, "%s: warning: fwd-sync derives the forwarded "
		    "byte count from the final fragment length too\n",
		    progname);

	if (!quiet) {
		printf("sub-command : %u (%s)\n", sp.subcmd,
		    subcmd_name(sp.subcmd));
		printf("key source  : %s\n", k->desc);
		printf("size        : %zu bytes block-aligned, %zu "
		    "fragment%s\n", total, nfrags, nfrags == 1 ? "" : "s");
	}

	for (size_t f = 0; f < nfrags; f++) {
		size_t off = f * (size_t)maxblocks * AES_BLOCK;
		size_t bstop = blocks - f * (size_t)maxblocks;

		if (bstop > (size_t)maxblocks)
			bstop = maxblocks;
		size_t plen = bstop * AES_BLOCK;
		int final = (f == nfrags - 1);

		uint8_t frag[2 + MAX_FRAG_PAYLOAD];

		frag[0] = final ? 1 : 0;
		frag[1] = (uint8_t)off;
		memcpy(frag + 2, p + off, plen);

		if (quiet) {
			hex_line("", frag, 2 + plen);
		} else {
			char label[64];

			snprintf(label, sizeof label,
			    "write %zu/%zu (flag %d, cursor 0x%02zX): ",
			    f + 1, nfrags, final, off);
			hex_line(label, frag, 2 + plen);
		}
	}
	return 0;
}

