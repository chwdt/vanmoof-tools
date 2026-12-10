#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <sys/stat.h>

#include "util.h"

/* fatal-style messages all print through progname, defined here so the
 * whole binary keeps one global for it. */
const char *progname = "";

uint32_t
rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
	       (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

void
wr32(uint8_t *p, uint32_t v)
{
	p[0] = v & 0xff;
	p[1] = (v >> 8) & 0xff;
	p[2] = (v >> 16) & 0xff;
	p[3] = (v >> 24) & 0xff;
}

uint8_t *
read_file(const char *path, size_t *lenp)
{
	struct stat st;
	uint8_t *buf;
	size_t total;
	ssize_t n;
	int fd;

	fd = open(path, O_RDONLY);
	if (fd < 0) {
		fprintf(stderr, "%s: open(%s): %s\n", progname, path, strerror(errno));
		exit(1);
	}
	if (fstat(fd, &st) < 0) {
		fprintf(stderr, "%s: fstat(%s): %s\n", progname, path, strerror(errno));
		exit(1);
	}
	if (st.st_size == 0) {
		fprintf(stderr, "%s: %s: empty file\n", progname, path);
		exit(1);
	}

	buf = malloc(st.st_size);
	if (buf == NULL) {
		fprintf(stderr, "%s: malloc(%zu): Out of memory\n", progname,
			(size_t)st.st_size);
		exit(1);
	}

	total = 0;
	while (total < (size_t)st.st_size) {
		n = read(fd, buf + total, st.st_size - total);
		if (n <= 0) {
			fprintf(stderr, "%s: read(%s): %s\n", progname, path,
				n < 0 ? strerror(errno) : "short read");
			exit(1);
		}
		total += n;
	}
	close(fd);

	*lenp = total;
	return buf;
}
