#include <stdint.h>
#include <stddef.h>

#include "cbor.h"

int
cbor_head(cbor_t *c, int *type, uint64_t *value)
{
	if (c->off >= c->len)
		return -1;
	uint8_t hdr = c->p[c->off++];
	int n;
	uint64_t v;
	*type = hdr >> 5;
	uint8_t info = hdr & 0x1f;
	if (info < 24) {
		*value = info;
		return 0;
	}
	switch (info) {
		case 24: n = 1; break;
		case 25: n = 2; break;
		case 26: n = 4; break;
		case 27: n = 8; break;
		default: return -1;
	}
	if (c->off + n > c->len)
		return -1;
	v = 0;
	for (int i = 0; i < n; i++)
		v = (v << 8) | c->p[c->off + i];
	c->off += n;
	*value = v;
	return 0;
}

int
cbor_skip(cbor_t *c)
{
	int type;
	uint64_t value;
	if (cbor_head(c, &type, &value) < 0)
		return -1;
	switch (type) {
		case 0: case 1: case 7:
			return 0;
		case 2: case 3:
			if (c->off + value > c->len)
				return -1;
			c->off += value;
			return 0;
		case 4:
			for (uint64_t i = 0; i < value; i++)
				if (cbor_skip(c) < 0)
					return -1;
			return 0;
		case 5:
			for (uint64_t i = 0; i < value * 2; i++)
				if (cbor_skip(c) < 0)
					return -1;
			return 0;
		case 6:
			return cbor_skip(c);
	}
	return -1;
}

int
cbor_expect_bytes(cbor_t *c, const uint8_t **data, size_t *length)
{
	int type;
	uint64_t value;
	if (cbor_head(c, &type, &value) < 0 || type != 2)
		return -1;
	if (c->off + value > c->len)
		return -1;
	*data = c->p + c->off;
	*length = value;
	c->off += value;
	return 0;
}
