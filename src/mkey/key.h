#ifndef MKEYMSG_KEY_H
#define MKEYMSG_KEY_H

#include <stdint.h>

/* The resolved manufacturing key plus a human-readable provenance. */
struct keysrc {
	uint8_t	key[16];
	char	desc[160];
};

void key_from_mac(struct keysrc *k, const char *dirty);
void key_from_dump(struct keysrc *k, const char *path);

/* Extract -k/-d/-m from argv in place, compacting the list. Returns
 * the new argument count; *argv stays NULL terminated. */
int  eat_key_opts(char **argv, struct keysrc *k, int *have_key);

#endif /* MKEYMSG_KEY_H */
