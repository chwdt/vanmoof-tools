#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <strings.h>
#include <stdarg.h>
#include <sys/stat.h>

#include <openssl/evp.h>

#include "util.h"

/* fatal() prints through progname, defined here so the whole binary
 * keeps one global for it. */
const char *progname = "";

/* ---- small helpers ------------------------------------------------ */

void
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

void *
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
uint8_t *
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
uint8_t *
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

uint8_t *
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
uint8_t *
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
uint16_t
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
uint32_t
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
void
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
		if (EVP_CipherUpdate(ctx, out + i * 16, &outl,
		    in + i * 16, 16) != 1 || outl != 16)
			fatal("AES %s failed at block %zu",
			    enc ? "encrypt" : "decrypt", i);
	}
	EVP_CIPHER_CTX_free(ctx);
}

void
hex_line(const char *label, const uint8_t *buf, size_t len)
{
	printf("%s", label);
	for (size_t i = 0; i < len; i++)
		printf("%02x", buf[i]);
	printf("\n");
}

void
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

