# patch option deep-dives

Detailed write-ups for the `patch` options: the SIM prefix check,
where the modem talks to, what it reports, and what the bike believes
about its own wheels. The tool overview, the usage line and the full
option list live in the [README](../README.md#patch).

### Accepting any SIM card (`-s`)

The mainware ships with a **SIM lock**. `sim_iccid_check` (`0x08026da4`), which runs
every time the modem state machine recycles through POWEROFF, compares the first 10
digits of the SIM's ICCID (read with `AT+CCID`) against the VanMoof Vodafone-NL batch
prefix `8931440400`. Put any other SIM in the bike and the check fails, which raises
error flag bit 24 (reported as **matrix code 56**) and logs:

```
Wrong iccid, sim
iccid 8931086000123456789
```

`-s` turns the "prefix matched" branch into an unconditional one, so the error flag is
never raised and the `Wrong iccid` line is never logged:

```
08026dbe    movs    r2, #10
08026dc2    bl      bounded_strncmp
08026dc6    cbz     r0, 08026df0    ->  b.n 08026df0
08026dc8    ...                         raise bit 24, log "Wrong iccid"
08026df0    ...                         tail: always log "iccid %s"
```

That is a single halfword, `0xb198` -> `0xe013`. The comparison itself still runs and
the tail still logs the real ICCID, so `gsminfo` and the debug console stay truthful.

Note that this only removes the *check*. The SIM PIN entry in the provisioning table is
still the empty string, so use a SIM with its PIN disabled, and the APN is still
`m2m.vanmoof.com` unless you also pass `-a` (see [Setting the APN and backend hosts](#setting-the-apn-and-backend-hosts-a-b-u)). The backend endpoints
(`ublox1.vanmoof.com`) are gone anyway, so in practice `-s` plus `-a` frees the modem
for your own SIM and your own use, not the original phone-home service.

### Setting the APN and backend hosts (`-a`, `-b`, `-u`)

The PDP-context APN is hardcoded in the modem provisioning table `g_pModemProvision`
at `0x0804bb40`, whose entry `[1]` points at the string `m2m.vanmoof.com` at
`0x0804bb2e`. Three routines walk that table: `modem_build_cpin` (entry `[0]`, the SIM
PIN, still the empty string at `0x080412a8`), `modem_build_upsd_apn`, which formats
`AT+UPSD=0,1,"<APN>"`, and `modem_handle_upsd`, which reads the APN back and requires
it to echo entry `[1]`, else the CTX_ACTIVATE step fails and no data session ever comes
up.

`-a <apn>` overwrites the string in place. The slot holds 15 characters plus its NUL
and three unreferenced padding bytes before the pointer table - 18 bytes total, of
which nothing but the table entry at `0x0804bb44` (pointing at the string's first byte)
is referenced - so anything up to 17 characters fits without touching the table; longer
APNs are rejected. The replacement is NUL-terminated and zero-padded, and the verify
step refuses to patch anything that does not still read `m2m.vanmoof.com` there.

```sh
patch -s -a internet.t-mobile mainware_1.09.03.bin
```

Only the APN string moves. Registration, SMS receive (the `TrackingOn`, `TrackingOff`,
`ping` and `makeNoise` anti-theft commands arrive over plain SMS and need no data
session), the AssistNow config checks (`ublox1.vanmoof.com` at `0x0804bbd0`, port
`46434` and the `PBNjh0V46Eev8CcfS4LPJg` token at `0x0804bbe3`) and the HTTP endpoints
(`bikecomm.vanmoof.com` at `0x0804bba5`, port `443` at `0x0804bba1`, paths `/upload`
and `/bike-message`) stay as
VanMoof shipped them. To send data somewhere else you can replace the two backend
hostnames with the same scheme:

- `-b <host>` replaces `bikecomm.vanmoof.com` at `0x0804bba5`, the AT+UHTTP host the
  `/upload` and `/bike-message` POSTs (port `443`) go to. The string is 20 characters
  and its NUL is followed directly by the `+UULOC:` URC string; nothing references
  the interior, so up to **20 characters** fit in place. A full-length replacement
  terminates on the original NUL, a shorter one brings its own and is zero-padded to
  the end of the slot.
- `-u <host>` replaces `ublox1.vanmoof.com` at `0x0804bbd0`, the AssistNow host
  (`AT+UGAOP="...",46434`, token at `0x0804bbe3`) behind the HTTP data collection.
  The string is 18 characters and its NUL is followed directly by the token, same
  rules, so up to **18 characters** fit in place.

```sh
patch -s -a internet.t-mobile -b bikes.example.com -u gps.example.com mainware_1.09.03.bin
```

All three replacements are verified against the exact original bytes before anything
is written, and both verify steps refuse to patch a file that already carries a
replacement. What still stays as VanMoof shipped it: the port strings (`443` at
`0x0804bba1`, `46434` at `0x0804bbfa`), the paths, the token, and the wire formats - if
your own endpoints need different values for those, they live in the same rodata blob
around `0x0804bba5` and have the same verify-then-patch shape.

### The other two SIM error flags (`-n`, `-c`)

`sim_iccid_check` is the actual lock, but `modem_sim_state_machine` raises two more
SIM-related error flags. These are genuine hardware faults rather than a lock, so they
are separate opt-in flags.

`-n` (**no SIM present**, error flag bit 22, matrix code **54**) removes the SIM-detect
gate. The whole POWERON state is gated on the SIM-present pin **PE10**: when it reads
low the firmware raises bit 22 and drops straight back to IDLE, so the modem never
powers up and no AT command is ever sent.

```
080345dc    mov.w   r1, #0x400          PE10
080345e0    bl      HAL_GPIO_ReadPin
080345e6    cbnz    r0, 080345fa    ->  b.n 080345fa
080345e8    ...                         raise bit 22
080345f2    strb    r5, [r4]            sm[0] = 0, back to IDLE
080345fa    bl      modem_step_poweron
```

One halfword, `0xb940` -> `0xe008`. The POWERON path is then always taken, so neither
the error flag nor the IDLE abort is reached. This is what a SIM adapter or a
third-party card that does not close the holder's detect switch needs.

`-c` (**cannot read SIM**, error flag bit 25, matrix code **57**) removes the error flag
raised when the AT init sequence cannot read the SIM and the one retry has already been
used:

```
080346d2    bl      log_print_timestamp_prefix
080346d8    ldr     r0, ="Cannot read SIM"
080346da    blx     r3
080346de    mov.w   r1, #0x2000000
080346e2    bl      state_flags_set ->  nop ; nop
080346e6    b.n     080346cc            on to POWEROFF either way
```

Only the flag write goes away. The `Cannot read SIM` log line still prints, so the debug
console still tells you the SIM was unreadable, and the state machine still recycles
through POWEROFF exactly as before.

The two flags are meant to be combined. With `-n` and no card in the bike at all, the
modem now powers up, fails to find a SIM and recycles through POWEROFF instead of
staying idle, which costs a little power and is exactly the noise `-c` silences. If you
have simply removed the SIM for good, `-n -c` keeps the dashboard quiet; if you want the
modem left powered down entirely, do not use `-n`.

### Error 21 with a charge limiter (`-e`)

Error 21 is a **charging-stalled** detector. `status_process` watches the charge
current at `ctx+0x40E` (the `I` value the console's battery dump prints) and, if it
stays at or below 10 for two checks 10 seconds apart, logs
`Possible error 21. Check again in 10 seconds` and then raises low-word bit 21, which
the LED matrix draws as **21**. The whole check is gated on the state of charge at
`ctx+0x40C`:

```
080291f4    ldrsh.w r2, [r3, #0x40c]    state of charge, percent
080291f8    cmp     r2, #89
080291fa    bgt.n   080290fe        ->  SOC >= 90, pack is full, skip the check
080291fc    ldrsh.w r2, [r3, #0x40e]    charge current
08029200    cmn.w   r2, #32000          invalid reading, skip
0802920a    cmp     r2, #10             no current flowing?
```

Stock firmware therefore only exempts a pack at **90% or above**. If you use an
external charge limiter to stop at 75% to be kinder to the cells, the bike ends up
sitting below that gate with no current flowing, which is precisely the stalled-charge
signature the check looks for, and error 21 appears about 20 seconds later.

`-e <soc>` lowers the compare to `<soc> - 1`, so the pack is exempt from `<soc>`
upwards instead of from 90 upwards. For a limiter set to 75%:

```sh
patch -e 75 mainware_1.09.03.bin
```

That is one byte, `cmp r2, #89` -> `cmp r2, #74`. Nothing else in the check changes:
below the threshold a genuinely stalled charge is still caught and still reported.

Two things to keep in mind:

- **Set the value at or below where your limiter actually cuts off.** A limiter that
  stops at 70% still trips error 21 if you patched the threshold to 75, because 70 is
  below the new gate. When in doubt go lower.
- **The recovery path sits inside the same gated block.** `state_flags_clear` for bit 21
  is the `else` branch of the same `if`, and there is exactly one set site and one clear
  site in the whole image, so above the threshold an already-raised error 21 is no
  longer cleared automatically. In practice it clears on the way up, while current is
  still flowing below the threshold.

### Disabling the modem completely (`-g`)

`-s`, `-n` and `-c` all keep the modem running. `-g` stops it coming up at all.

POWERON is the only path that ever brings the module up: the power rails, the level
shifter, the reset release and the PWR_KEY pulse all live inside `modem_step_poweron`.
It is reached through the SIM-detect gate, which on a low pin raises error flag bit 22
and parks the state machine back in IDLE. `-g` forces that outcome unconditionally, and
skips the error flag on the way:

```
080345e0    bl      HAL_GPIO_ReadPin
080345e4    mov     r5, r0        ->  movs r5, #0
080345e6    cbnz    r0, 080345fa  ->  b.n 080345f2
080345e8    ...                       raise bit 22 (skipped)
080345f2    strb    r5, [r4]          sm[0] = r5, back to IDLE
080345fa    bl      modem_step_poweron
```

Zeroing r5 and branching straight to the store parks the machine in IDLE on every tick
whatever the pin reads. `modem_step_poweron` is never called, so the rails are never
enabled and not one AT command is sent: no registration, no SMS, no HTTP, no location
reporting, and no "no SIM present" error either.

`-g` and `-n` rewrite the same gate in opposite directions and the tool refuses the
combination. `-s` and `-c` are harmless alongside `-g` but pointless, since neither of
the code paths they touch is ever reached.

`-e 90` reproduces the stock behaviour and is a no-op. `-e 1` effectively disables the
check altogether, since the state of charge is never below 1%.

### Wheel size on X3 / X4 (`-w`)

The wheel diameter is a single config byte at `ctx+0x10B`: **0 = 24 inch**, **1 = 28
inch**. Two things read it, both live:

- the wheel-pulse handler, which scales speed by **192** (24 inch) or **228** (28 inch)
  and advances the odometer every **312** or **264** pulses;
- the boot path, which drives the **wheel-size select pin** (mask `0x08`) from it.

**Nothing derives it from the bike model.** There is no S3/S4/X3/X4 mapping anywhere in
the image: the model byte at `ctx+0x145` that `-m` patches is completely independent of
the wheel byte. The only two writers of `ctx+0x10B` in the whole image are
`settings_factory_reset`, which stores a hard **28 inch** on a full wipe, and the BLE
`0x5564` handler.

In 1.9 the `wheelsize` console command was removed. The strings `wheelsize`,
`wheel 24..28` and `Wheel: %s` are all gone from the image, while `CMD_BLE_STATE_WHEEL_SIZE`
and `Error wheel size: 0..1` are still there. So the console can still *show* the wheel
size in its status dump, but the only remaining way to *set* it is over BLE.

The practical consequence: an **X3 or X4 that gets factory reset comes up believing it
has 28 inch wheels**, and reads roughly 19% fast on both speed (228/192) and distance
(312/264).

`-w` forces the byte at boot, the same way `-m` forces the model, so it holds regardless
of what is in the persisted config:

```
0803ef74    ldrb.w  r2, [r4,#0x10b]  ->  movs   r2, #<wheel>
0803ef78    ands.w  r2, r2, #1       ->  strb.w r2, [r4,#0x10b]
0803ef7c    it      ne               ->  movs   r1, #8
0803ef7e    movne   r2, #1           ->  nop
0803ef80    movs    r1, #8           ->  nop ; nop
0803ef82    mov     r0, sl               (unchanged)
0803ef84    bl      HAL_GPIO_WritePin    (unchanged)
```

The read-and-normalise that fed the select pin becomes a store of the wanted index, so
`ctx+0x10B` is forced on every boot and the select pin is still driven from it.

A second patch covers the factory-reset default so a full wipe cannot put 28 inch back.
`settings_factory_reset` zeroes the whole config block and then stores its `mode`
argument, which is 1 on that path, into the wheel byte. For `-w 28` that store is
already correct and is left alone; for `-w 24` it becomes a `nop.w` and the zero from
the memset survives.

```sh
patch -w 24 mainware_1.09.03.bin     # X3 / X4
patch -w 28 mainware_1.09.03.bin     # S3 / S4, same as stock
```

Since the patch forces the byte at every boot, a wheel size written over BLE `0x5564`
will be overwritten on the next start. That is the same trade-off `-m` makes for the
model byte.
