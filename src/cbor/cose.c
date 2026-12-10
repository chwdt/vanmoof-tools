#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <sys/mman.h>

#include <openssl/evp.h>
#include <openssl/sha.h>    /* SHA256_DIGEST_LENGTH */

#include "cbor.h"
#include "cose.h"

static void
format_size_h(uint32_t bytes, char *buf, size_t bufsize, int human)
{
	if (!human) {
		snprintf(buf, bufsize, "0x%08x", bytes);
		return;
	}
	if (bytes >= 1024U * 1024U) {
		snprintf(buf, bufsize, "%.2f MiB", bytes / (1024.0 * 1024.0));
	} else if (bytes >= 1024U) {
		snprintf(buf, bufsize, "%.2f KiB", bytes / 1024.0);
	} else {
		snprintf(buf, bufsize, "%u B", bytes);
	}
}

int
cose_unpack(int fd, const struct stat *st, const char *packfile, int list_only, int human, const char *progname)
{
	uint8_t *data;
	cbor_t top, inner, manifest, descriptor;
	int type;
	uint64_t v;
	const uint8_t *protected_p, *payload_p, *desc_p;
	size_t protected_len, payload_len, desc_len, signature_len, cbor_end;
	int alg = 0;

	data = mmap(NULL, st->st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	if (data == MAP_FAILED) {
		fprintf(stderr, "%s: mmap(%s): %s\n", progname, packfile, strerror(errno));
		return -1;
	}

	top.p = data;
	top.len = st->st_size;
	top.off = 0;

	if (cbor_head(&top, &type, &v) < 0 || type != 6 || v != CBOR_TAG_COSE_SIGN1)
		goto not_cose;
	if (cbor_head(&top, &type, &v) < 0 || type != 4 || v != 4)
		goto not_cose;
	if (cbor_expect_bytes(&top, &protected_p, &protected_len) < 0)
		goto not_cose;
	if (cbor_skip(&top) < 0)
		goto not_cose;
	if (cbor_expect_bytes(&top, &payload_p, &payload_len) < 0)
		goto not_cose;
	if (cbor_head(&top, &type, &v) < 0 || type != 2)
		goto not_cose;
	signature_len = v;
	if (top.off + signature_len > top.len)
		goto not_cose;
	top.off += signature_len;
	cbor_end = top.off;

	inner.p = protected_p;
	inner.len = protected_len;
	inner.off = 0;
	if (cbor_head(&inner, &type, &v) == 0 && type == 5) {
		uint64_t entries = v;
		for (uint64_t i = 0; i < entries; i++) {
			int kt, vt;
			uint64_t kv, vv;
			if (cbor_head(&inner, &kt, &kv) < 0)
				break;
			if (kt == 0 && kv == 1) {
				if (cbor_head(&inner, &vt, &vv) < 0)
					break;
				if (vt == 1)
					alg = -1 - (int)vv;
				else if (vt == 0)
					alg = (int)vv;
			} else {
				if (cbor_skip(&inner) < 0)
					break;
			}
		}
	}

	manifest.p = payload_p;
	manifest.len = payload_len;
	manifest.off = 0;
	if (cbor_head(&manifest, &type, &v) < 0 || type != 4 || v < 4) {
		fprintf(stderr, "%s: %s: COSE payload is not a manifest array\n", progname, packfile);
		munmap(data, st->st_size);
		return 1;
	}
	cbor_skip(&manifest);
	cbor_skip(&manifest);
	cbor_skip(&manifest);
	if (cbor_expect_bytes(&manifest, &desc_p, &desc_len) < 0) {
		fprintf(stderr, "%s: %s: manifest descriptor not found\n", progname, packfile);
		munmap(data, st->st_size);
		return 1;
	}

	descriptor.p = desc_p;
	descriptor.len = desc_len;
	descriptor.off = 0;
	if (cbor_head(&descriptor, &type, &v) < 0 || type != 4 || v == 0 || (v & 1)) {
		fprintf(stderr, "%s: %s: descriptor is not a paired array\n", progname, packfile);
		munmap(data, st->st_size);
		return 1;
	}
	uint64_t pairs = v / 2;

	const char *alg_name = "";
	size_t alg_sig_len = 0;
	switch (alg) {
		case -37: alg_name = " (PS256, RSA-PSS w/ SHA-256)"; alg_sig_len = 256; break;
		case -7:  alg_name = " (ES256, ECDSA w/ SHA-256)";   alg_sig_len = 64;  break;
	}

	printf("%s: %s: COSE_Sign1, payload %zu bytes, signature %zu bytes, alg %d%s\n",
		progname, packfile, payload_len, signature_len, alg, alg_name);
	if (alg_sig_len && signature_len != alg_sig_len) {
		printf("%s: signature length %zu does not match alg %d (expected %zu)\n",
			progname, signature_len, alg, alg_sig_len);
	}

	{
		EVP_MD_CTX *ctx = EVP_MD_CTX_new();
		uint8_t tbs[SHA256_DIGEST_LENGTH];
		uint8_t hdr[9];
		size_t hlen;

		EVP_DigestInit_ex(ctx, EVP_sha256(), NULL);
		EVP_DigestUpdate(ctx, (const uint8_t *)"\x84\x6aSignature1", 12);

		hlen = 0;
		if (protected_len < 24) {
			hdr[hlen++] = 0x40 | (uint8_t)protected_len;
		} else if (protected_len < 256) {
			hdr[hlen++] = 0x58;
			hdr[hlen++] = (uint8_t)protected_len;
		} else {
			hdr[hlen++] = 0x59;
			hdr[hlen++] = (uint8_t)(protected_len >> 8);
			hdr[hlen++] = (uint8_t)(protected_len & 0xff);
		}
		EVP_DigestUpdate(ctx, hdr, hlen);
		EVP_DigestUpdate(ctx, protected_p, protected_len);

		EVP_DigestUpdate(ctx, (const uint8_t *)"\x40", 1);

		hlen = 0;
		if (payload_len < 24) {
			hdr[hlen++] = 0x40 | (uint8_t)payload_len;
		} else if (payload_len < 256) {
			hdr[hlen++] = 0x58;
			hdr[hlen++] = (uint8_t)payload_len;
		} else {
			hdr[hlen++] = 0x59;
			hdr[hlen++] = (uint8_t)(payload_len >> 8);
			hdr[hlen++] = (uint8_t)(payload_len & 0xff);
		}
		EVP_DigestUpdate(ctx, hdr, hlen);
		EVP_DigestUpdate(ctx, payload_p, payload_len);

		EVP_DigestFinal_ex(ctx, tbs, NULL);
		EVP_MD_CTX_free(ctx);

		printf("%s: to-be-signed SHA256: ", progname);
		for (int k = 0; k < SHA256_DIGEST_LENGTH; k++)
			printf("%02x", tbs[k]);
		printf("\n%s: signature: cannot verify (no modem public key available)\n", progname);
	}

	size_t seg_off = cbor_end;
	for (uint64_t i = 0; i < pairs; i++) {
		uint64_t addr, length;
		if (cbor_head(&descriptor, &type, &addr) < 0 || type != 0)
			goto bad_desc;
		if (cbor_head(&descriptor, &type, &length) < 0 || type != 0)
			goto bad_desc;
		if (seg_off + length > (size_t)st->st_size) {
			fprintf(stderr, "%s: %s: segment %" PRIu64 " extends beyond end of file\n",
				progname, packfile, i);
			munmap(data, st->st_size);
			return 1;
		}

		char filename[64];
		snprintf(filename, sizeof(filename), "segment-%08" PRIx64 ".bin", addr);

		const char *region;
		if (addr >= 0x20000000 && addr < 0x20040000)
			region = "nRF91 SRAM (modem installer)";
		else if (addr >= 0x59600000 && addr < 0x59700000)
			region = "nRF91 modem CTRL-AP";
		else if (addr < 0x10000000)
			region = "nRF91 modem flash";
		else
			region = "unknown";

		char len_buf[32];
		format_size_h(length, len_buf, sizeof(len_buf), human);
		printf("file: %s, addr 0x%08" PRIx64 ", offset 0x%08zx, length %s  [%s]\n",
			filename, addr, seg_off, len_buf, region);

		if (!list_only) {
			int out = open(filename, O_WRONLY|O_CREAT|O_TRUNC, 0666);
			if (out < 0) {
				fprintf(stderr, "%s: open(%s): %s\n", progname, filename, strerror(errno));
				munmap(data, st->st_size);
				return 1;
			}
			size_t total = 0;
			while (total < length) {
				ssize_t w = write(out, data + seg_off + total, length - total);
				if (w <= 0) {
					fprintf(stderr, "%s: write(%s): %s\n", progname, filename, strerror(errno));
					close(out);
					munmap(data, st->st_size);
					return 1;
				}
				total += w;
			}
			close(out);
		}

		seg_off += length;
	}

	if (seg_off != (size_t)st->st_size) {
		printf("%s: %s: %zu trailing bytes after last segment\n",
			progname, packfile, (size_t)st->st_size - seg_off);
	}

	munmap(data, st->st_size);
	return 0;

bad_desc:
	fprintf(stderr, "%s: %s: bad descriptor entry\n", progname, packfile);
	munmap(data, st->st_size);
	return 1;

not_cose:
	munmap(data, st->st_size);
	return -1;
}
