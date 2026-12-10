/*
 * mkeymsg - compile and decompile VanMoof S3/X3 BLE "backoffice" messages
 * (the AES-encrypted GATT channel on characteristic 0x5505, service
 * 0x5500), as implemented by the CC2642R1F bleware.
 *
 * Wire format, recovered from bleware 2.4.01 (see the vanmoof-s3-decomp
 * repository, bleware/src/provisioning.c, OEM function
 * gatt_handle_backoffice_message_data @ 0x00003E78):
 *
 * Every GATT write to 0x5505 is one fragment of a longer message:
 *
 *   frag[0]          0x00 = continuation, 0x01 = final fragment
 *   frag[1]          cursor: offset in the 0x90-byte reassembly window
 *                    where this fragment's decrypted payload is placed
 *   frag[2..]        payload, (frag_len - 2) & 0xFF bytes, non-zero
 *                    multiple of 16; each 16-byte block is separately
 *                    AES-128-encrypted (ECB) with the manufacturing key
 *                    (M-Key), so the cipher has no cross-block state
 *
 * Live writes observed from the service tool carry one more 2-byte
 * prefix in front of the fragment: the indicate-confirm sequence
 * number, checked and stripped by the central GATT write dispatcher
 * (registry crypto flag bit 3) before the backoffice handler runs. The
 * full GATT write therefore looks like [seq u16][flag][cursor][blocks].
 * `decode` strips the seq prefix when present; `encode` does not add
 * it, because the number only exists in the live connection state.
 *
 * The reassembled plaintext p[] (the firmware reads it at
 * g_backoffice_reassembly + 0x10) is:
 *
 *   p[0..3]          context, echoed back in the reply (free choice;
 *                    captured service-tool traffic labels this field
 *                    "M-ID")
 *   p[4..5]          sub-command, big endian (1..8 used, 9/10 reserved)
 *   p[6]             crc_len; the trailing CRC pair sits at p[crc_len+7],
 *                    so for every well-formed message crc_len equals the
 *                    argument length in bytes
 *   p[7..]           sub-command specific arguments
 *   p[crc_len+7..+8] CRC-16/Modbus (poly 0xA001, seed 0xFFFF, no final
 *                    XOR) over p[0..crc_len+7), stored big endian
 *   (...)            zero padding up to a multiple of 16 bytes, at most
 *                    0x90 total (the reassembly window size)
 *
 * Sub-commands and their arguments:
 *
 *   1  write-record   24 bytes: payload16 | key-id4 | perms4. The key-id
 *                     and perms words are transmitted big endian but
 *                     persisted byte reversed, so wire 01 02 03 04 lands
 *                     as 04 03 02 01. The upsert stamps its own "UKEY"
 *                     record tag; the last wire word is the permission
 *                     mask at record+0x14, not a tag.
 *   2  set-mfg-key    16 bytes: the new M-Key. The module writes it to
 *                     secrets slot 0x7E with tag "MKEY" and a fresh CRC.
 *   3  delete-record  4 bytes: record key, big endian u32.
 *   4  heartbeat      no arguments, always answered with status 0.
 *   5  fwd-async      1 byte forwarded to inter-module command 0x5562.
 *   6  erase-secrets  no arguments, erases the whole 4 KB secrets sector.
 *   7  bulk-import    N * 24 bytes like write-record. N is not in the
 *                     message; the firmware derives it from the final
 *                     fragment's payload length as (len - 9) / 24, so a
 *                     bulk message must be sent as a single fragment.
 *   8  fwd-sync      2 bytes command (BE u16) then data. The forwarded
 *                     byte count is (fragment_len - 2), an OEM quirk: it
 *                     overshoots the data through the CRC and padding, so
 *                     keep the data short and the tail in mind.
 *   9, 0xA           reserved, always answered with status 5.
 *
 * The module answers with a notify on channel 4 (the 0x5505
 * characteristic, 0xF0 bytes long). Its head is:
 *
 *   r[0..3]   context; be warned, byte 1 is (context >> 18), not (>> 16),
 *             a serialisation quirk of the OEM that shifts two bits of
 *             the next byte in and drops context bits 16 and 17 entirely.
 *   r[4..7]   M-ID word (slot 0x7C payload+16), same >> 18 quirk.
 *   r[8]      status: 0=ok, 1=CRC mismatch, 3=unknown sub-command,
 *             4/8/9/10=fwd-sync errors, 5=erase/reserved failure,
 *             6=delete/heartbeat failure, 7=key write failure or bulk
 *             import without room, 8 also = bulk import alloc failure.
 *   r[9..]    untouched reassembly window, a debug echo of the request.
 *
 * The manufacturing key itself is 16 bytes. On a provisioned bike it
 * lives in the external SPI flash secrets sector (base 0x5A000) slot
 * 0x7E, a 32-byte record with a CRC-32 over its first 28 bytes at offset
 * 0x1C. On a factory-fresh module that record's CRC is invalid and the
 * firmware derives a per-device default key in RAM: the BLE MAC as 12
 * ASCII hex characters (printed order, high octet first) followed by the
 * tag "MOOF".
 *
 * Key resolution for this tool: -k first, then -d (an SPI-flash dump,
 * slot 0x7E, falling back to the MAC default when the record CRC fails),
 * then -m (an explicit MAC). encode always needs a key; decode without one
 * can still parse plaintext input. Use `mkeymsg key` to check what was
 * chosen.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <sys/stat.h>

#include <openssl/evp.h>

static const char *progname;

/* Reassembly window / GATT fragment limits from the firmware. */
#define REASM_SIZE	0x90		/* 144-byte window at reasm+0x10	*/
#define AES_BLOCK	16
#define MAX_FRAG_PAYLOAD	0xF8	/* (frag_len - 2) wraps at 0x100	*/
#define MAX_BLOCKS	(MAX_FRAG_PAYLOAD / AES_BLOCK)	/* 15	*/

/* Secrets sector geometry in an SPI-flash dump. */
#define SECRETS_BASE		0x5A000
#define SLOT_BYTES		32
#define MKEY_SLOT		0x7E		/* manufacturing key record	*/
#define MKEY_OFFSET		(SECRETS_BASE + MKEY_SLOT * SLOT_BYTES)
#define MAC_OFFSET		(SECRETS_BASE + 127 * SLOT_BYTES)	/* 0x5AFE0	*/

/* Plaintext field offsets. */
#define OFF_CTX		0		/* 4 context bytes			*/
#define OFF_SUBCMD	4		/* 2 bytes, big endian			*/
#define OFF_CRCLEN	6		/* CRC pair sits at p[crc_len + 7]	*/
#define OFF_ARGS	7		/* arguments start here			*/

static void
usage(void)
{
	fprintf(stderr,
"usage: %s <command> [options] <args>\n"
"\n"
"commands:\n"
"  key     print the manufacturing key that would be used, and its source\n"
"  encode  build an encrypted backoffice message from a spec\n"
"  decode  decrypt and parse fragments, a ciphertext blob or plaintext\n"
"  reply   parse a backoffice reply notify\n"
"\n"
"key options (key, encode, decode):\n"
"  -k <hex>   manufacturing key, 16 bytes in hex\n"
"  -d <dump>  read the key from an SPI-flash dump (slot 0x7E at 0x5AFC0);\n"
"             when that record has no valid CRC (factory-fresh module) the\n"
"             tool falls back to the per-device MAC default from the dump\n"
"             (0x5AFE0, checked for the trailing \"MOOF\" signature)\n"
"  -m <mac>   derive the factory-default key from a BLE MAC address\n"
"             (12 hex digits, separators ignored)\n"
"\n"
"encode options:\n"
"  -c <hex>   context bytes 0..3, echoed in the reply (default 00000000)\n"
"  -b <n>     maximum AES blocks per GATT fragment (default 15 = one write)\n"
"  -q         quiet: print only the fragment hex, one line per fragment\n"
"\n"
"encode specs:\n"
"  heartbeat              sub-command 4, capability / heartbeat probe\n"
"  setmkey:<hex32>        sub-command 2, set a new 16-byte manufacturing key\n"
"  write:<hex48>          sub-command 1, keyed record payload|key-id|perms,\n"
"                         4 bytes each (wire order; both words are stored\n"
"                         byte reversed, the upsert adds its own UKEY tag)\n"
"  delkey:<hex8>          sub-command 3, delete keyed record by BE u32 key\n"
"  fwdasync:<hex2>        sub-command 5, one byte to inter-module cmd 0x5562\n"
"  erase                  sub-command 6, erase the whole 4 KB secrets sector\n"
"  bulk:<hex48>[,...]     sub-command 7, batch keyed-record import, up to 5\n"
"                         records, must be a single fragment\n"
"  fwdsync:<hex4>:<hex>   sub-command 8, forward cmd (BE u16) plus data; the\n"
"                         reply carries the module status\n"
"  raw:<hex4>:<hex>       any sub-command id with raw argument bytes\n"
"\n"
"decode args: one or more message fragments (as written to 0x5505), in\n"
"order. A single argument whose length is a multiple of 16 is treated\n"
"as a raw ciphertext blob. Inputs are hex or base64, auto-detected: a\n"
"pure hex digit string is read as hex, anything else as base64 (JSON\n"
"backslash escapes and whitespace are ignored, padding optional, so a\n"
"captured blob can be pasted straight from a log). Prefix b64: or hex:\n"
"forces a reading; @<file> reads raw bytes from a file. Options:\n"
"  -p          input is plaintext, no decryption\n",
		progname);
	exit(1);
}

/* ---- small helpers ------------------------------------------------ */

static void
fatal(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	fprintf(stderr, "%s: ", progname);
	vfprintf(stderr, fmt, ap);
	fprintf(stderr, "\n");
	va_end(ap);
	exit(1);
}

static void *
xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);

	if (p == NULL)
		fatal("out of memory");
	return p;
}

/* Parse a hex string, ignoring any separators (whitespace, colons,
 * dashes, commas, underscores). Returns a malloc'd buffer and sets
 * *lenp, or NULL when the string contains no hex digits at all.
 * An odd number of hex digits is fatal.
 */
static uint8_t *
hex_decode(const char *s, size_t *lenp)
{
	uint8_t *buf = xmalloc(strlen(s) / 2 + 1);
	size_t n = 0;
	int hi = -1;

	for (; *s; s++) {
		if (!isxdigit((unsigned char)*s))
			continue;
		int v = isdigit((unsigned char)*s) ? *s - '0'
		    : (tolower((unsigned char)*s) - 'a' + 10);
		if (hi < 0) {
			hi = v;
		} else {
			buf[n++] = (uint8_t)((hi << 4) | v);
			hi = -1;
		}
	}
	if (hi >= 0) {
		free(buf);
		fatal("odd number of hex digits");
	}
	if (n == 0) {
		free(buf);
		return NULL;
	}
	*lenp = n;
	return buf;
}

/* Base64 value of c, standard and URL-safe alphabets, or -1. */
static int
b64val(int c)
{
	if (c >= 'A' && c <= 'Z')
		return c - 'A';
	if (c >= 'a' && c <= 'z')
		return c - 'a' + 26;
	if (c >= '0' && c <= '9')
		return c - '0' + 52;
	if (c == '+' || c == '-')
		return 62;
	if (c == '/' || c == '_')
		return 63;
	return -1;
}

/* Decode a base64 string. Backslashes (JSON escapes like \/), whitespace
 * and line wrapping are ignored so pasted capture blobs decode unchanged;
 * padding is optional. Returns a malloc'd buffer and sets *lenp, or NULL
 * when the string is not well-formed base64.
 */
static uint8_t *
base64_decode(const char *s, size_t *lenp)
{
	size_t cap = strlen(s) / 4 * 3 + 4;
	uint8_t *buf = xmalloc(cap);
	int q[4];
	int nq = 0;
	size_t n = 0;
	int saw_pad = 0;

	for (; *s; s++) {
		if (*s == '\\' || isspace((unsigned char)*s))
			continue;
		if (*s == '=') {
			saw_pad = 1;
			break;
		}
		int v = b64val((unsigned char)*s);

		if (v < 0) {
			free(buf);
			return NULL;
		}
		q[nq++] = v;
		if (nq == 4) {
			buf[n++] = (uint8_t)(q[0] << 2 | q[1] >> 4);
			buf[n++] = (uint8_t)(q[1] << 4 | q[2] >> 2);
			buf[n++] = (uint8_t)(q[2] << 6 | q[3]);
			nq = 0;
		}
	}
	if (saw_pad) {
		/* only '=' may follow the first pad, and only in the tail */
		for (; *s; s++) {
			if (*s == '\\' || isspace((unsigned char)*s))
				continue;
			if (*s != '=') {
				free(buf);
				return NULL;
			}
		}
	}
	if (nq == 1) {
		free(buf);
		return NULL;		/* one leftover char is never valid */
	}
	if (nq == 2) {
		buf[n++] = (uint8_t)(q[0] << 2 | q[1] >> 4);
	} else if (nq == 3) {
		buf[n++] = (uint8_t)(q[0] << 2 | q[1] >> 4);
		buf[n++] = (uint8_t)(q[1] << 4 | q[2] >> 2);
	}
	if (n == 0) {
		free(buf);
		return NULL;
	}
	*lenp = n;
	return buf;
}

static uint8_t *
read_file(const char *path, size_t *lenp)
{
	struct stat st;
	uint8_t *buf;

	if (stat(path, &st) != 0)
		fatal("%s: %s", path, strerror(errno));
	buf = xmalloc(st.st_size);
	FILE *f = fopen(path, "rb");
	if (f == NULL)
		fatal("%s: %s", path, strerror(errno));
	if (fread(buf, 1, st.st_size, f) != (size_t)st.st_size)
		fatal("%s: short read", path);
	fclose(f);
	*lenp = st.st_size;
	return buf;
}

/* Load one input argument. Accepted forms:
 *
 *   hex...     a hex string (separators whitespace/:,-_ ignored)
 *   b64:...    base64, forced (use when a blob is also pure hex)
 *   hex:...    hex, forced
 *   hex-or-b64 auto-detected: a string made purely of hex digits (plus
 *              separators) is read as hex; anything else is tried as
 *              base64. That lets a message be pasted straight from a
 *              JSON log: backslash escapes and whitespace are ignored,
 *              so "SLtFHM+" etc. decode unchanged. Padding is optional.
 *   @<file>    raw bytes from a file (decoders get the file verbatim)
 *
 * Returns a malloc'd buffer and sets *lenp, or NULL when nothing decodes.
 */
static uint8_t *
load_input(const char *arg, size_t *lenp)
{
	if (arg[0] == '@')
		return read_file(arg + 1, lenp);
	if (strncasecmp(arg, "b64:", 4) == 0)
		return base64_decode(arg + 4, lenp);
	if (strncasecmp(arg, "hex:", 4) == 0)
		return hex_decode(arg + 4, lenp);

	/* Classify: everything hex (plus separators) means hex, otherwise
	 * let base64 have it. A pure hex digit string like "deadbeef" is
	 * also valid base64, so hex wins there; `b64:` forces the other
	 * reading. */
	int hexlike = 1;

	for (const char *p = arg; *p; p++) {
		unsigned char c = (unsigned char)*p;

		if (isspace(c) || c == '\\')
			continue;
		if (isxdigit(c))
			continue;
		if (strchr(",:-_", c) != NULL)
			continue;
		hexlike = 0;
		break;
	}
	if (hexlike)
		return hex_decode(arg, lenp);

	uint8_t *b = base64_decode(arg, lenp);

	if (b == NULL)
		return hex_decode(arg, lenp);	/* keeps the old error text */
	return b;
}

/* CRC-16/Modbus, reflected poly 0xA001, seed 0xFFFF, no final XOR.
 * Mirrors the bleware helper crc16_modbus @ 0x0002651C. */
static uint16_t
crc16_modbus(const uint8_t *buf, size_t len)
{
	uint16_t crc = 0xffff;

	for (size_t i = 0; i < len; i++) {
		crc ^= buf[i];
		for (int b = 0; b < 8; b++)
			crc = (crc & 1) ? (crc >> 1) ^ 0xa001 : crc >> 1;
	}
	return crc;
}

/* Reflected CRC-32 (poly 0xEDB88320, seed 0xFFFFFFFF, no final XOR),
 * the OEM crc32_le used by the external-flash secrets records. */
static uint32_t
crc32_le(const uint8_t *buf, size_t len)
{
	uint32_t crc = 0xffffffff;

	for (size_t i = 0; i < len; i++) {
		crc ^= buf[i];
		for (int b = 0; b < 8; b++)
			crc = (crc & 1) ? (crc >> 1) ^ 0xedb88320 : crc >> 1;
	}
	return crc;
}

/* AES-128-ECB over whole 16-byte blocks, direction via enc flag. */
static void
aes128_ecb(int enc, const uint8_t key[16], const uint8_t *in, uint8_t *out,
    size_t blocks)
{
	EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
	int outl = 0;

	if (ctx == NULL)
		fatal("EVP_CIPHER_CTX_new failed");
	if (EVP_CipherInit_ex(ctx, EVP_aes_128_ecb(), NULL, key, NULL, enc) != 1)
		fatal("EVP_CipherInit_ex failed");
	EVP_CIPHER_CTX_set_padding(ctx, 0);
	for (size_t i = 0; i < blocks; i++) {
		if (EVP_CipherUpdate(ctx, out + i * AES_BLOCK, &outl,
		    in + i * AES_BLOCK, AES_BLOCK) != 1 || outl != AES_BLOCK)
			fatal("AES %s failed at block %zu",
			    enc ? "encrypt" : "decrypt", i);
	}
	EVP_CIPHER_CTX_free(ctx);
}

static void
hex_line(const char *label, const uint8_t *buf, size_t len)
{
	printf("%s", label);
	for (size_t i = 0; i < len; i++)
		printf("%02x", buf[i]);
	printf("\n");
}

static void
hex_dump(const uint8_t *buf, size_t len)
{
	for (size_t i = 0; i < len; i += 16) {
		printf("  %04zx: ", i);
		for (size_t j = 0; j < 16; j++) {
			if (i + j < len)
				printf("%02x ", buf[i + j]);
			else
				printf("   ");
		}
		printf(" |");
		for (size_t j = 0; j < 16 && i + j < len; j++)
			putchar(isprint(buf[i + j]) ? buf[i + j] : '.');
		printf("|\n");
	}
}

/* ---- key resolution ------------------------------------------------ */

/* The wire key-id word of write-record and bulk-import messages is an
 * opaque record selector: the id a client later claims in the 0x5502
 * handshake and the upsert's lookup key. The firmware attaches no role
 * meaning to it, so the decoder prints ids raw and derives every
 * human label from the permission mask alone (perm_class below).
 * Observed correlations (id 1 carried mask 0x3FE, bike-share
 * invitations rotate id 3 with mask 0x1F4) are exactly that:
 * correlations on one bike, not id semantics.
 */

/* ---- key resolution ------------------------------------------------ */

struct keysrc {
	uint8_t	key[16];
	char		desc[160];
};

/* Fill k with the factory-default M-Key derived from a BLE MAC:
 * 12 ASCII hex digits of the printed address plus the tag "MOOF". */
static void
key_from_mac(struct keysrc *k, const char *dirty)
{
	size_t n;
	uint8_t *raw = hex_decode(dirty, &n);

	if (raw == NULL || n != 6)
		fatal("-m needs a 12-hex-digit MAC address");
	for (size_t i = 0; i < 6; i++)
		sprintf((char *)k->key + i * 2, "%02X", raw[i]);
	memcpy(k->key + 12, "MOOF", 4);
	snprintf(k->desc, sizeof k->desc,
	    "factory default from MAC %02X:%02X:%02X:%02X:%02X:%02X",
	    raw[0], raw[1], raw[2], raw[3], raw[4], raw[5]);
	free(raw);
}

static void
key_from_dump(struct keysrc *k, const char *path)
{
	size_t n;
	uint8_t *dump = read_file(path, &n);

	if (n < MKEY_OFFSET + SLOT_BYTES)
		fatal("%s: too small to hold the secrets sector", path);

	uint8_t *rec = dump + MKEY_OFFSET;
	uint32_t stored = (uint32_t)rec[0x1c] | ((uint32_t)rec[0x1d] << 8) |
	    ((uint32_t)rec[0x1e] << 16) | ((uint32_t)rec[0x1f] << 24);

	if (crc32_le(rec, 0x1c) == stored) {
		memcpy(k->key, rec, 16);
		snprintf(k->desc, sizeof k->desc,
		    "slot 0x%02X of %s (record CRC 0x%08X OK)",
		    MKEY_SLOT, path, stored);
	} else {
		/* Unprovisioned: the firmware derives the MAC default. The
		 * MAC sits further up the sector as 16 ASCII bytes, the
		 * last four of which are the "MOOF" signature. */
		if (n < MAC_OFFSET + 16)
			fatal("%s: M-Key record CRC invalid and the dump is "
			    "too small for the MAC at 0x%X", path,
			    (unsigned)MAC_OFFSET);
		uint8_t *macb = dump + MAC_OFFSET;
		if (memcmp(macb + 12, "MOOF", 4) != 0)
			fatal("%s: M-Key record CRC invalid (unprovisioned) "
			    "and no \"MOOF\" signature at 0x%X", path,
			    (unsigned)MAC_OFFSET);
		memcpy(k->key, macb, 16);
		snprintf(k->desc, sizeof k->desc,
		    "%s is unprovisioned, MAC default from 0x%X", path,
		    (unsigned)MAC_OFFSET);
	}
	free(dump);
}

/* ---- sub-command / status naming ----------------------------------- */

static const char *
subcmd_name(uint16_t subcmd)
{
	switch (subcmd) {
	case 1:		return "write-record";
	case 2:		return "set-mfg-key";
	case 3:		return "delete-record";
	case 4:		return "heartbeat";
	case 5:		return "fwd-async";
	case 6:		return "erase-secrets";
	case 7:		return "bulk-import";
	case 8:		return "fwd-sync";
	case 9:
	case 0xa:	return "reserved";
	default:	return "unknown";
	}
}

static const char *
status_name(uint8_t status)
{
	switch (status) {
	case 0:		return "ok";
	case 1:		return "CRC mismatch";
	case 3:		return "unknown sub-command";
	case 4:		return "fwd-sync error (-3)";
	case 5:		return "erase/reserved/other failure";
	case 6:		return "delete/heartbeat failed";
	case 7:		return "key write failed / bulk import: no room";
	case 8:		return "bulk import alloc failed / fwd-sync error (-1)";
	case 9:		return "fwd-sync error (-2)";
	case 10:	return "fwd-sync error (-4)";
	default:	return "code not produced by firmware";
	}
}

/* Print the set bits of a permission mask, one line per bit, with the
 * meaning each bit carries in the GATT registry. The enforcement is
 * asymmetrical, a firmware bug (security finding S3): the write gate
 * reads the requirement as one byte (entry[0x14]) and compares it
 * against the runtime mask, so only the bits up to 0x80 gate writes;
 * the read gate compares the full requirement u32 (entry+0x10), so
 * 0x100 gates reads for real. Purely an interpretation aid: the mask
 * value itself is printed by the caller as a wire field. */
static void
print_perm_bits(uint32_t m)
{
	static const struct {
		uint32_t	bit;
		const char	*meaning;
	} table[] = {
		{ 0x001,	"unused by any registry entry" },
		{ 0x002,	"backup code / SoC write (0x5503)" },
		{ 0x004,	"lock state machine + alarm (0x5523, 0x5524)" },
		{ 0x008,	"firmware update (0x5511, 0x5512)" },
		{ 0x010,	"unused by any registry entry" },
		{ 0x020,	"unused by any registry entry" },
		{ 0x040,	"unused by any registry entry" },
		{ 0x080,	"lock / unlock command (0x5521)" },
	};
	int printed = 0;

	for (size_t i = 0; i < sizeof table / sizeof table[0]; i++) {
		if (m & table[i].bit) {
			printf("    bit 0x%03X  %s\n", table[i].bit,
			    table[i].meaning);
			printed = 1;
		}
	}
	if (m & 0x100u) {
		printf("    bit 0x100  settings bucket (ride settings, "
		    "wheel, modem, sounds, lights, factory test, logs); "
		    "never enforced on writes (byte-load bug), enforced "
		    "on reads\n");
		printed = 1;
	}
	if (m & 0xfffffe00u) {
		printf("    reserved  :");
		for (int b = 10; b < 32; b++) {
			if (m & (1u << b))
				printf(" 0x%03X", 1u << b);
		}
		printf(" (required by nothing; only the dead 0x5573 entry "
		    "wants 0xFFFFFFFF)\n");
		printed = 1;
	}
	if (!printed)
		printf("    (no permission bits set)\n");
}

/* Classify a permission mask by what it actually grants. The enforced
 * distinctions in the registry are the backup-code bit (0x002), the
 * firmware-update bit (0x008) and the lock-related bits; key ids mean
 * nothing the firmware checks, so this is the only honest basis for
 * a label. */
static const char *
perm_class(uint32_t m)
{
	int backup = (m & 0x002) != 0;
	int update = (m & 0x008) != 0;

	if (m == 0)
		return "no gated rights (dormant)";
	if (m == 0xffffffffu)
		return "everything (the unprovisioned default mask)";
	if (backup && update)
		return "full: backup code and firmware update included";
	if (backup)
		return "partial: backup code, no firmware update";
	if (update)
		return "partial: firmware update, no backup code";
	return "rider: no backup code, no firmware update";
}

/* ---- plaintext parse (decode) -------------------------------------- */

/* Big-endian u32 helper for the wire key-id and mask words. */
static uint32_t
be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	    ((uint32_t)p[2] << 8) | p[3];
}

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

static int
cmd_encode(const struct keysrc *k, int argc, char **argv)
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

static int
cmd_decode(const struct keysrc *k, int have_key, int argc, char **argv)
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

static int
cmd_reply(int argc, char **argv)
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

/* ---- main ---------------------------------------------------------- */

/* Extract key options -k/-d/-m from the argument list, compacting it in
 * place. Returns the new number of arguments; *argv stays NULL
 * terminated. */
static int
eat_key_opts(char **argv, struct keysrc *k, int *have_key)
{
	char **out = argv;

	for (char **a = argv; *a; a++) {
		if (strcmp(*a, "-k") == 0 && a[1]) {
			size_t n;
			uint8_t *key = hex_decode(*++a, &n);

			if (key == NULL || n != 16)
				fatal("-k needs a 16-byte key (32 hex digits)");
			memcpy(k->key, key, 16);
			snprintf(k->desc, sizeof k->desc, "given with -k");
			free(key);
			*have_key = 1;
			continue;
		}
		if (strcmp(*a, "-d") == 0 && a[1]) {
			key_from_dump(k, *++a);
			*have_key = 1;
			continue;
		}
		if (strcmp(*a, "-m") == 0 && a[1]) {
			key_from_mac(k, *++a);
			*have_key = 1;
			continue;
		}
		*out++ = *a;
	}
	*out = NULL;
	return (int)(out - argv);
}

int
main(int argc, char **argv)
{
	progname = argv[0];

	if (argc < 2)
		usage();

	const char *cmd = argv[1];
	char *args[argc];

	memcpy(args, argv + 2, (size_t)(argc - 2) * sizeof *args);
	args[argc - 2] = NULL;

	struct keysrc k;
	int have_key = 0;

	memset(&k, 0, sizeof k);
	int nargs = argc - 2;

	if (strcmp(cmd, "reply") != 0)
		nargs = eat_key_opts(args, &k, &have_key);

	if (strcmp(cmd, "key") == 0) {
		if (!have_key || nargs != 0)
			usage();
		hex_line("mfg key: ", k.key, 16);
		printf("source : %s\n", k.desc);
		return 0;
	}
	if (strcmp(cmd, "encode") == 0) {
		if (!have_key)
			fatal("encode needs a key: -k <hex>, -d <dump> or "
			    "-m <mac>");
		return cmd_encode(&k, nargs, args);
	}
	if (strcmp(cmd, "decode") == 0)
		return cmd_decode(&k, have_key, nargs, args);
	if (strcmp(cmd, "reply") == 0)
		return cmd_reply(nargs, args);

	usage();
	return 1;
}
