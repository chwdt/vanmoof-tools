# ble-merge

Merging the BLE MCU's two images into one flashable file, with the debug
lock lifted from the CCFG on the way - and the experimental `ble-patch -m`
workflow that gives a replacement BLE chip the MAC address of the chip it
replaces. The usage line and a short overview live in the
[README](../README.md#ble-merge).

### What the merge writes

Both images are copied byte for byte. The only bytes that change are three CCFG
words in the last page:

| Address | Field | VanMoof | ble-merge |
| :-- | :-- | :-- | :-- |
| 0x57fe0 | `CCFG_TI_OPTIONS` | 0xffffff00 | 0xffffffc5 |
| 0x57fe4 | `CCFG_TAP_DAP_0` | 0xff000000 | 0xffc5c5c5 |
| 0x57fe8 | `CCFG_TAP_DAP_1` | 0xff000000 | 0xffc5c5c5 |

These are the same values the `dump ccfg` command of `ble-patch` writes at
runtime, so a patched bleware recognises its own marker and never rewrites the
boot loader page.

### The debug lock, and why `0xc5` unlocks it

A TAP is enabled only by the exact value `0xc5`. VanMoof ships `0x00` in every
TAP field, which turns off the CPU DAP (and with it JTAG/cJTAG debugging), the
power profiler and test TAPs, the PBIST and AON TAPs, and TI's failure-analysis
unlock. `CCFG_BL_CONFIG` is `0x00ffffff`, so `BOOTLOADER_ENABLE` is `0x00` and
the ROM serial boot loader is disabled as well - there is no serial backdoor
either. An XDS110 still sees the ICEPick router on a locked chip, but the CPU TAP
never comes up and CCS/UniFlash stops at:

```
IcePick_C: Error connecting to the target: (Error -241 @ 0x0) A router subpath
could not be accessed. A security error has probably occurred.
```

`CCFG_ERASE_CONF` stays `0xffffffff`, so chip erase and bank erase remain
enabled. That is why a forced mass erase still gets through on a locked chip,
and it is the only way back in. Programming the factory CCFG unchanged locks the
chip again on the first boot; that is what `-k` does, and the tool warns when it
is about to hand you such an image.

### Options

- `-k`: Keep the CCFG exactly as it is in `<blebootfile>`, i.e. reproduce the
  factory flash including the debug lock.
- `-v`: Also print all 22 CCFG fields by name.
- `-x`: Write Intel HEX instead of a raw binary (implied by a `.hex` output file
  name). The HEX covers only the two occupied ranges, so the erased gap between
  them is not programmed.

Both input files are recognised by content, so their order on the command line
does not matter. `<blebootfile>` may also be a full 352 KB flash dump, in which
case its last page is used. With no `<outfile>` nothing is written and the tool
only reports what it found - a quick way to check whether some `bleboot` image
locks the debug port.

### Flashing it

The raw binary carries no addresses and is meant to be programmed from
`0x00000000`, which is where SmartRF Flash Programmer 2 puts a `.bin` by default.
In its *Program* page pick the merged file, *Program*: "Entire source file", *Verify*: "Readback".

The CCFG is part of the image, so the programmer writes the unlocked values with
everything else; there is no separate CCFG step and no need to keep the old page.

### Caveats

- The BIM boots the freshly programmed image through its *quick scan*, which
  only checks the OAD header fields (`bimVer` 3, `metaVer` 1, image type 1/3/7,
  crc status other than `0xfc`) and then jumps to `prgEntry`. It does **not**
  re-verify the CRC32 on that path, so a self-built bleware boots even if its
  CRC is stale. `ble-merge` reports the CRC anyway, because an OTA update of
  the same image would be rejected.
- Before the quick scan the BIM runs a full scan over the **external** SPI NOR
  flash. A staged OAD image that is still marked pending there is promoted into
  internal flash and launched, overwriting what you just programmed. If the
  module comes back with a locked chip that might be the reason.
- `bleboot` verifies a CRC32, not a signature, so nothing here needs re-signing.
- Neither the bleware nor the boot loader code is modified; if you want the
  factory-identical flash, use `-k`.

### Experimental: moving the MAC address to CCFG (`-m`)

A `ble-patch` option that pairs with this tool: the new MAC address has to end
up in the CCFG page, and that page is flashed together with the boot loader
image `ble-merge` builds.

When a BLE chip is replaced, the bike stops matching the MAC address stored for
it in the VanMoof backend. The CC2642R1F cannot change its primary address,
it is factory programmed read-only into FCFG1 at `0x500012e8`, but it does have
a customer programmable **secondary** address in CCFG at `0x50004fd0`
(`IEEE_BLE_0`/`IEEE_BLE_1`), and CCFG lives in the last flash page, so it can be
written together with the boot loader.

`-m` rewrites every literal reference to the FCFG1 register into a reference to
the CCFG one, so the replacement chip reports the address of the chip it
replaces. In bleware 2.4.01 there are eight such references; the firmware
already carries one reference to the CCFG register (next to the FCFG1 one, in
what looks like TI's own primary/secondary address selection), which is left
alone. The OAD CRC-32 is recomputed afterwards, so the boot loader accepts the
result - `bleboot` verifies a CRC-32 and never a signature, on either its
quick-scan or its full-scan path, so the stale ECDSA signature in the image
header does not need renewing for a JTAG-flashed image.

Because the patch keys off a register literal rather than hardcoded offsets, it
works on any bleware version. If the file is not one of the two versions the
dump patchset knows, `-m` applies the MAC patch alone and leaves everything else
untouched:

```
$ ble-patch -m bleware_2.4.01.bin
ble-patch: EXPERIMENTAL: taking the BLE MAC address from CCFG instead of FCFG1
bleware_2.4.01.bin: mac source: 8 reference(s) 0x500012e8 -> 0x50004fd0 in [0x00000090..0x00035b2c)
```

Note that on a version the dump patchset does know, `-m` is applied **in
addition** to it - the file gets the debug console patch as well, which is
`ble-patch`'s normal job.

**This is only half the job.** The address itself still has to be programmed
into the CCFG field, or the radio comes up as `ff:ff:ff:ff:ff:ff`.

#### Option 1

```
cp bleboot_1.0.1.bin bleboot_f88a5e4f1337.bin
MAC=f8:8a:5e:4f:13:37
printf "$(echo $MAC | awk -F: '{for (i=6;i>=1;i--) printf "\\x%s", $i}')\xff\xff" |
    dd of=bleboot_f88a5e4f1337.bin bs=1 seek=$((0x1fd0)) conv=notrunc
```

Use `ble-merge` afterwards with the patched bootloader and flash the file onto
the chip.

#### Option 2

Flash the image but afterwards change the secondary MAC manually in SmartRF
Flash Programmer 2.
