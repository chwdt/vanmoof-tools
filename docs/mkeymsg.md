# mkeymsg manual

Builds and decodes the VanMoof S3/X3 backoffice messages: the AES
encrypted GATT channel on characteristic `0x5505` (service `0x5500`),
the channel the bike uses for key and credential provisioning. Build it
with `make mkeymsg`. The wire format itself is documented in
[mkeymsg-protocol.md](mkeymsg-protocol.md); this file is about how to drive the tool.

Every example in this manual uses the demo key
`000102030405060708090a0b0c0d0e0f` so each one can be re-run and
verified locally. Never put a real key in a script or log you share.

## Commands

```
mkeymsg key     resolve and print the manufacturing key and its source
mkeymsg encode  build an encrypted message from a spec
mkeymsg decode  decrypt and parse fragments, a ciphertext blob or plaintext
mkeymsg reply   parse a status reply notify
```

## Key resolution

The manufacturing key (M-Key) is 16 bytes. Provide it in one of three
ways, checked in this order:

- `-k <hex>`: the key in hex (32 digits).
- `-d <dump>`: read it from an SPI-flash dump. The tool reads the
  M-Key record at slot `0x7E` (offset `0x5AFC0`) and verifies the
  record's CRC-32; when the record is invalid because the bike is
  factory fresh, the per-device fallback key is derived from the MAC
  instead (offset `0x5AFE0`, validated by the trailing "MOOF" tag).
- `-m <mac>`: derive that same fallback key from an explicit BLE MAC
  address (12 hex digits, separators ignored). The fallback key is the
  MAC as 12 ASCII hex characters plus the tag "MOOF".

`mkeymsg key` shows what would be used and where it came from, useful
to check a dump before encoding anything with it.

```
$ mkeymsg key -d dump.bin
mfg key: 000102030405060708090A0B0C0D0E0F
source : slot 0x7E of dump.bin (record CRC 0x........ OK)
```

## Encoding messages

The general form:

```
mkeymsg encode [options] <-k key | -d dump | -m mac> <spec>
```

Options:

- `-c <hex>`: the four context bytes echoed back in the reply
  (default `00000000`). Use them to correlate request and reply.
- `-b <n>`: maximum AES blocks per GATT fragment, 1 to 15. The default
  15 packs the whole message into a single write, which is what the
  sub-commands that derive lengths from the final fragment require
  (bulk-import always, fwd-sync in practice).
- `-q`: quiet output, one hex line per GATT write, ready to paste or
  pipe. Without it the tool prints a summary (sub-command, context,
  CRC, sizes) plus every write line.

What the output means on the bench: each line is one complete write to
`0x5505`: `[flag][cursor][ciphertext blocks]`. When writing live you
must put the connection's two-byte indicate-confirm sequence number in
front (the app does this; the number lives only in the connection
state, so `encode` cannot know it). With one fragment, prepend the seq
bytes to the single line; with several fragments, prepend the seq to
each write. Decode strips it automatically when present.

The rest of this section is the spec reference. Each sub-command heads
a section with syntax, the argument layout the bike expects, and a
verified example.

### heartbeat (sub-command 4)

No arguments. Capability and heartbeat probe, always answered with
status 0. Useful as the first message after reconnecting BLE and to
confirm the key is right: a reply with status 0 means decrypt, framing
and CRC all agreed.

```
$ mkeymsg encode -q -c 11223344 -k 000102030405060708090a0b0c0d0e0f heartbeat
01001bb27d61bde056941201bc88c6a183f9
```

### setmkey (sub-command 2)

`setmkey:<32 hex>` sets a new 16-byte manufacturing key. The module
writes it to secrets slot `0x7E` with tag "MKEY" and a fresh CRC.
Everything previously unanswerable with the old key stays that way:
know the new key before you send this, or the channel is dark after
the next reboot.

```
$ mkeymsg encode -q -c 11223344 -k $KEY setmkey:11223344556677889900aabbccddeeff
0100ab33ed5f89124be8e193fc0e0368b172572df2368ad3099af1ef63c455ebfe1c
```

### write (sub-command 1)

`write:<48 hex>` provisions one keyed credential record, 24 bytes of
arguments in this wire order:

| bytes | field |
| :-- | :-- |
| 0..15 | credential secret (16 bytes, becomes the record's key material) |
| 16..19 | key id, big endian (the word a client later claims in the 0x5502 handshake) |
| 20..23 | permission mask, big endian (see the bit table in [mkeymsg-protocol.md](mkeymsg-protocol.md)) |

The bike stores the key id and mask words byte reversed and stamps its
own "UKEY" record tag. If a record with the same key id exists it is
overwritten in place, otherwise the first free (CRC invalid) slot in
the keys region is taken. Key ids carry no role meaning the firmware
enforces; what the credential can do comes entirely from the mask.

```
$ mkeymsg encode -q -c 11223344 -k $KEY write:cafebabecafebabecafebabecafebabe00000007000001f4
010076df7a56e085ea37b791f7f02951d6706b01b13ef7a0427ceadbf868292c4ea4d41f92006e5a48c20022f08b56001bb1
```

That example provisions key id 7 with mask `0x1F4`, which classifies as
"rider: no backup code, no firmware update". To grant yourself a
credential, pick an unused key id or overwrite an existing one and use
the mask of your choice; `0x3FE` matches the mask observed on the owner
app's credential.

### delkey (sub-command 3)

`delkey:<8 hex>` deletes the keyed record whose key id equals the big
endian u32. The matching slot is scrubbed to `0xFF`.

```
$ mkeymsg encode -q -c 11223344 -k $KEY delkey:00000002
01009fb448816a96c4485ab15767e6c058f5
```

### fwdasync (sub-command 5)

`fwdasync:<2 hex>` forwards a single byte to inter-module bus command
`0x5562` (alarm arm state). The bike answers status 0.

```
$ mkeymsg encode -q -c 11223344 -k $KEY fwdasync:01
010058355fe9fdd612a96069f20f469d8d2f
```

### erase (sub-command 6)

`erase` wipes the entire 4 KB secrets sector: auth key, all UKEY
credentials, the M-ID record. The bike answers status 0 and the
firmware synthesises the default OWNER_PERMS record until something is
provisioned again. Handle with care; this is the fastest way to lock
yourself out of a provisioned bike.

```
$ mkeymsg encode -q -c 11223344 -k $KEY erase
01003c4d33d214cc05e19dd4bf9c73725540
```

### bulk (sub-command 7)

`bulk:<48 hex>[,<48 hex> ...]` imports several keyed records in one
message, each in the same `write` layout. One to five records fit the
0x90-byte reassembly window. The firmware derives the record count
from the final fragment's length, so a bulk message must be a single
fragment; the tool refuses `-b` values that would split it.

```
$ mkeymsg encode -q -c 11223344 -k $KEY \
    bulk:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa00000003000001f4,bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb00000004000001f4
0100692dd029276136768f14effbb8c17b3673369e568c12846b7257319ca531859ff17f002cedecdf956132f7b50c66d911bb67df35e5b0114540eed136724b8007
```

### fwdsync (sub-command 8)

`fwdsync:<4 hex>:<data hex>` forwards a 16-bit command (big endian)
plus data synchronously to a peer module and reports its status in
the reply. Note the firmware's forwarded length formula:
`(fragment length - 2)` bytes from the data offset, which overshoots
the data through the CRC and padding, so keep the data short and
expect trailing bytes on the bus.

```
$ mkeymsg encode -q -c 11223344 -k $KEY fwdsync:5580:0102
010017f028f5c02a1b7d39e1875a7f98b6fd
```

### raw (sub-command anything)

`raw:<4 hex>:<data hex>` builds any sub-command id with raw argument
bytes, for experimenting with the reserved ids or future sub-commands.

```
$ mkeymsg encode -q -c 11223344 -k $KEY raw:0009:
01002bbc860588c760323a7ac79e8253358e
```

### Verifying what you built

Pipe any encode output back through `decode` (a one-fragment message
decodes as-is):

```
$ mkeymsg decode -k $KEY 01001bb27d61bde056941201bc88c6a183f9 | tail -4
  sub-cmd  : 4 (0x0004, heartbeat)
  crc_len  : 0 (CRC pair at index 7)
  crc      : calc 0xB70E, stored 0xB70E [OK]
  args     : none expected
```

A `[OK]` CRC means the built message decrypts and parses under your
key. To turn a quoted fragment into base64:

```
mkeymsg encode -q -k $KEY heartbeat | xxd -r -p | base64
```

## Decoding messages

```
mkeymsg decode [key options] [-p] <input> [input ...]
```

Accepts, auto-detected:

- one or more fragments (`[flag][cursor][blocks]`) in arrival order;
  the tool decrypts each block, assembles the reassembly window and
  parses the result
- a single raw ciphertext blob (length a multiple of 16)
- a captured full write including the two indicate-sequence bytes
  (they are recognised and stripped)
- `-p` to parse plaintext without key or decryption

Hex and base64 inputs are both accepted (see below). The output prints
the assembled plaintext as a hex dump, the field values (context,
sub-command, crc_len, CRC verdict) and the sub-command specific
arguments, including the key-id label and the meaning of every set
permission bit.

```
$ mkeymsg decode -k 000102030405060708090a0b0c0d0e0f AQB233pW4IXqN7eR9/ApUdZwawGxPvegQnzq2/hoKSxOpNQfkgBuWkjCACLwi1YAG7E=
fragment 1: flag 1, cursor 0x00, 48 bytes in 3 blocks
plaintext (48 bytes):
  0000: 11 22 33 44 00 01 18 ca fe ba be ca fe ba be ca  |."3D............|
  0010: fe ba be ca fe ba be 00 00 00 07 00 00 01 f4 97  |................|
  0020: 76 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00  |v...............|
  context  : 0x11223344
  sub-cmd  : 1 (0x0001, write-record)
  crc_len  : 24 (CRC pair at index 31)
  crc      : calc 0x9776, stored 0x9776 [OK]
  fields (wire order, 24 bytes):
    payload : cafebabecafebabecafebabecafebabe
    key-id  : 00000007
    perms   : 000001f4
  interpretation:
    key-id u32  : 0x00000007 (persisted byte reversed; any role is not encoded in the id)
    perm u32    : 0x000001F4 (persists byte reversed at record +0x14; the upsert stamps its own UKEY tag)
    bit 0x004  lock state machine + alarm (0x5523, 0x5524)
    bit 0x100  settings bucket (ride settings, wheel, modem, sounds, lights, factory test, logs); never enforced on writes (byte-load bug), enforced on reads
    class       : rider: no backup code, no firmware update
```

The `fields` block restates the message exactly as it sits on the wire
after decryption; the `interpretation` block is the human reading of
those values (bit meanings and mask class). The unused bits 0x010,
0x020 and 0x040 and the lock bit 0x080 are printed as well, elided
above for brevity; masks that reach above 0x100 also list the reserved
range.

### Input formats

A message can be pasted as hex or base64, auto-detected: a string made
only of hex digits (and separators like `:`, `,`, `-`, `_` and
whitespace) is read as hex; anything else is tried as base64. Base64
may be line wrapped, JSON backslash escaped (`\/`), and unpadded, so
captured API blobs decode unchanged. Prefix `b64:` or `hex:` to force
one reading (rare: a base64 blob that happens to consist only of hex
digit characters). `@<file>` reads raw bytes from a file.

These two decode identically:

```
mkeymsg decode -k 000102030405060708090a0b0c0d0e0f 0100a6f585df19ed08590dae48de9025a552
mkeymsg decode -k 000102030405060708090a0b0c0d0e0f "AQCm9YXfGe0IWQ2uSN6QJaVS"
```

## Parsing a reply

```
mkeymsg reply <hex or base64>
```

The bike notifies the result on the same characteristic: context (with
the OEM's `>> 18` serialisation quirk), the M-ID word, one status byte,
then the untouched reassembly window as a debug echo. The tool
reconstructs the context word, names the status code (0 ok, 1 CRC
mismatch, 3 unknown sub-command, 4/8/9/10 forward errors, 5 erase or
reserved failure, 6 delete or heartbeat failure, 7 key write failure
or room shortage) and flags the tail.

```
$ mkeymsg reply 000000440000000300
backoffice reply (9 bytes):
  0000: 00 00 00 44 00 00 00 03 00   |...D...<.|
  context : 0x00000044
  M-ID    : 0x00000003
  status  : 0 (ok)
```

Cross-check the context bytes against what you passed to
`encode -c`: they come back in the reply (through the quirk), so any
mismatch means you are looking at someone else's answer.
