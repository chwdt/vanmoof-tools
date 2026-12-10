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

/* The wire key-id word of write-record and bulk-import messages is an
 * opaque record selector: the id a client later claims in the 0x5502
 * handshake and the upsert's lookup key. The firmware attaches no role
 * meaning to it, so the decoder prints ids raw and derives every
 * human label from the permission mask alone (perm_class below).
 * Observed correlations (id 1 carried mask 0x3FE, bike-share
 * invitations rotate id 3 with mask 0x1F4) are exactly that:
 * correlations on one bike, not id semantics.
 */

#ifndef MKEYMSG_CODEC_H
#define MKEYMSG_CODEC_H

#include <stdint.h>
#include <stddef.h>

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

/* Protocol naming and mask interpretation (mkey_codec.c). */
const char *subcmd_name(uint16_t subcmd);
const char *status_name(uint8_t status);
void        print_perm_bits(uint32_t m);
const char *perm_class(uint32_t m);

/* Command entry points (mkey_encode.c / mkey_decode.c). */
struct keysrc;
int mkey_encode(const struct keysrc *k, int argc, char **argv);
int mkey_decode(const struct keysrc *k, int have_key, int argc, char **argv);
int mkey_reply(int argc, char **argv);

#endif /* MKEYMSG_CODEC_H */
