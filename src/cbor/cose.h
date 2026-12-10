#ifndef COSE_H
#define COSE_H

#include <sys/stat.h>

/* Unpack a COSE_Sign1-signed CBOR firmware image (nRF91 modem updates):
 * verifies the COSE structure, prints the manifest, hashes the
 * to-be-signed bytes and writes (or with list_only only lists) the
 * firmware segments as segment-<addr>.bin files into the current
 * directory.
 *
 * Returns 0 on success, 1 when the file is COSE-shaped but malformed, and
 * -1 when it is something else (caller falls back to the pack format).
 * fd is positioned at 0 and left anywhere. */
int cose_unpack(int fd, const struct stat *st, const char *packfile,
	int list_only, int human_sizes, const char *progname);

#endif
