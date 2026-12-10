# The 0x5505 backoffice protocol

The wire format of the VanMoof S3/X3 backoffice channel, as implemented
by the CC2642R1F bleware (1.4.01 and 2.4.01 share the design; addresses
below are 1.4.01). Tooling: `mkeymsg` (manual in [mkeymsg.md](mkeymsg.md)).

## Framing

Every GATT write to characteristic `0x5505` is one fragment of a
longer message:

```
frag[0]     0x00 = continuation, 0x01 = final fragment
frag[1]     cursor: offset in the 0x90-byte reassembly window where
            this fragment's decrypted payload lands
frag[2..]   payload, (frag_len - 2) & 0xFF bytes, a non-zero multiple
            of 16, each 16-byte block independently AES-128-encrypted
            (ECB, no cross-block state) with the manufacturing key
```

Fragments that overflow the window are logged and dropped. Only the
final fragment triggers the dispatch.

Writes captured from the real app carry two more bytes in front of the
fragment: the indicate-confirm sequence number (registry crypto flag
bit 3, checked against `indicate_seq_peek` and stripped) before the
backoffice handler runs. The full GATT write from the app therefore
looks like `[seq u16][flag][cursor][blocks]`.

## Plaintext layout

The reassembled plaintext `p[]` (the firmware reads it at
`g_backoffice_reassembly + 0x10`):

```
p[0..3]           context, echoed in the reply (the app's M-ID field)
p[4..5]           sub-command, big endian
p[6]              crc_len; the trailing CRC pair sits at p[crc_len+7],
                  so in every well-formed message crc_len equals the
                  argument length
p[7..]            arguments
p[crc_len+7..+8]  CRC-16/Modbus (poly 0xA001, seed 0xFFFF, no final
                  XOR) over p[0..crc_len+7), stored big endian
rest              zero padding to a multiple of 16, at most 0x90 total
```

Nothing past the CRC pair is checked by the dispatch, so padding
content is free; the service tool pads with the pad count (15 bytes of
`0x0f` in a 48-byte message), zeros work exactly as well.

## Sub-commands

| id | name | arguments and firmware behaviour |
| :-- | :-- | :-- |
| 1 | write-record | 24 bytes, see below; upserts a keyed record. The key-id and mask words are transmitted big endian and stored byte reversed; the upsert stamps tag "UKEY". Existing key id is overwritten in place, otherwise the first free slot in [0, 0x7B] is claimed |
| 2 | set-mfg-key | 16 bytes: the new MKEY. Written to slot 0x7E with tag "MKEY" and a fresh CRC |
| 3 | delete-record | 4 bytes: key id, big endian u32. Matching slot scrubbed to 0xFF |
| 4 | heartbeat | none; always answered with status 0 |
| 5 | fwd-async | 1 byte forwarded to inter-module command 0x5562 |
| 6 | erase-secrets | none; erases the whole 4 KB secrets sector |
| 7 | bulk-import | N times 24 bytes like write-record. The count N is derived from the final fragment's payload length as (len - 9) / 24, so bulk messages must be single-fragment |
| 8 | fwd-sync | 2 bytes command (BE u16) plus data, forwarded synchronously to the peer module; the forwarded length is (fragment length - 2), an OEM quirk that runs through CRC and padding |
| 9, 0xA | reserved | always answered with status 5 |

Write-record and bulk-import arguments:

```
bytes 0..15   credential secret, the record's key material
bytes 16..19  key id, big endian (the 0x5502 handshake claim word)
bytes 20..23  permission mask, big endian
```

## The reply

Sent as a `0xF0`-byte notify on the same characteristic (notify channel
4):

```
r[0..3]   context; byte 1 is (context >> 18), not (>> 16), an OEM
          serialisation quirk that shifts in two bits of the next byte
          and drops context bits 16 and 17 entirely
r[4..7]   the M-ID word (slot 0x7C payload+16), same >> 18 quirk
r[8]      status, see below
r[9..]    untouched reassembly window, a debug echo of the request
```

Status codes: 0 ok, 1 CRC mismatch, 3 unknown sub-command, 4 fwd-sync
error -3, 5 erase or reserved failure, 6 delete or heartbeat failure,
7 key write failure or bulk import without room, 8 bulk import
allocation failure or fwd-sync error -1, 9 fwd-sync error -2, 10
fwd-sync error -4.

## The manufacturing key

16 bytes, read from the M-Key record at secrets slot `0x7E`
(external flash `0x5AFC0`), a 32-byte record with a CRC-32 over its
28-byte payload at +0x1C (reflected poly 0xEDB88320, seed 0xFFFFFFFF,
no final XOR). On a factory-fresh bike that record's CRC is invalid and
the firmware synthesises a per-device fallback in RAM: the BLE MAC as
12 ASCII hex characters (printed order) plus the tag "MOOF".

## Authentication and key ids

After provisioning, a client authenticates through the `0x5502`
handshake: read the 2-byte challenge on `0x5501`, answer with 20 bytes
(16-byte challenge response encrypted with the credential secret as
an AES-128 key, plus the 4-byte key id of the credential being
claimed). On success the record's secret becomes the connection's
session key and the record's permission mask becomes the runtime
permission mask for GATT access.

The key id is an opaque record selector: the word claimed in the
handshake and the upsert's lookup key. It is not a slot index (records
for ids 1, 2 and 3 sit in slots 0, 1 and 2 on the observed bike), and
the firmware attaches no role names to it; ids circulate in the clear
during the handshake. Names like BikeComm, Sharing or Workshop are app
feature names and are not verified key ids.

Observed on live bikes: id 0 is the synthesised OWNER_PERMS fallback
(mask 0xFFFFFFFF), id 1 carried the richest mask seen (0x3FE), id 2 a
record with mask 0, and id 3 is the slot getBikeMessages invitations
rotated (mask 0x1F4 seen). None of that is id semantics, so tooling
derives every human label from the permission mask (class, bit meanings)
and prints ids raw: without a record's mask there is nothing to say
about what an id can do.

## Permission bits

Each GATT registry entry (11 services, 67 characteristics, 28 bytes
each) carries two requirement masks: write at entry `+0x14`, read at
entry `+0x10`. Enforcement is asymmetrical (decomp security finding
S3): the write gate loads the requirement as a single byte, so only
bits up to `0x80` gate writes; the read gate compares the full u32
against the 32-bit runtime mask, so `0x100` gates reads for real.

| bit | gates on writes | gates on reads | function |
| :-- | :-- | :-- | :-- |
| 0x001 | nothing | nothing | unused |
| 0x002 | 0x5503 | nothing | backup code / state of charge |
| 0x004 | 0x5523, 0x5524 | same | lock state machine + alarm |
| 0x008 | 0x5511, 0x5512 | 0x5513 | firmware update (OAD) |
| 0x010 | nothing | nothing | unused |
| 0x020 | nothing | nothing | unused |
| 0x040 | nothing | nothing | unused |
| 0x080 | 0x5521 | 0x5521 | lock / unlock command |
| 0x100 | about 27 characters, never enforced | nearly every data characteristic | settings bucket: ride settings, wheel size, modem, sounds, lights, factory test, logs |
| 0x200+ | nothing | nothing | reserved; only the dead, never-enumerated 0x5573 entry demands 0xFFFFFFFF |

Read mask 0 (readable by anyone): `0x5501` (the challenge itself),
`0x5502`, `0x5505` (the backoffice channel) and `0x5552` (TRNG fill).
Telemetry (`0x5541`..`0x5551`) needs `0x100` to read.

Observed masks and practical rights:

| mask | seen on | rights |
| :-- | :-- | :-- |
| 0xFFFFFFFF | synthesised OWNER_PERMS default | everything the byte-truncated gates can check |
| 0x3FE | owner app credential | full ride: backup code, lock, alarm, settings, firmware update |
| 0x1F4 | bike-share invitation | full rider minus backup code and firmware update |
| 0 | dormant record | only the characteristics the byte bug leaves ungated |

The difference between owner and share is exactly two bits: `0x002`
and `0x008`.

## Delivery context

The `getBikeMessages` API endpoint returns these messages
base64-encoded (pure ciphertext blocks, no framing); the app adds the
indicate-sequence bytes, flag and cursor when writing to `0x5505`.
The upshot for tooling: an API blob decodes with `-k` alone, and
`mkeymsg encode` output needs the live connection's sequence bytes
prepended to become a valid write.