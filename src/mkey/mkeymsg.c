#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codec.h"
#include "util.h"
#include "key.h"

void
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
		return mkey_encode(&k, nargs, args);
	}
	if (strcmp(cmd, "decode") == 0)
		return mkey_decode(&k, have_key, nargs, args);
	if (strcmp(cmd, "reply") == 0)
		return mkey_reply(nargs, args);

	usage();
	return 1;
}
