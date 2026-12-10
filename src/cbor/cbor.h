#ifndef CBOR_H
#define CBOR_H

#include <stdint.h>
#include <stddef.h>

#define CBOR_TAG_COSE_SIGN1 18

/* Minimal read-only CBOR cursor. p/len are the buffer to decode, off the
 * current position. Every helper returns 0 on success and -1 when the
 * input is truncated or not of the expected shape. */
typedef struct {
	const uint8_t *p;
	size_t len;
	size_t off;
} cbor_t;

/* Read one CBOR head: *type is the major type (0..7), *value the argument
 * (the "additional info" / following bytes as a big-endian integer). */
int cbor_head(cbor_t *c, int *type, uint64_t *value);

/* Skip one complete CBOR item, recursing through arrays, maps and tags. */
int cbor_skip(cbor_t *c);

/* Read a byte-string head and point *data at its contents. */
int cbor_expect_bytes(cbor_t *c, const uint8_t **data, size_t *length);

#endif
