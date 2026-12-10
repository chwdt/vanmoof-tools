# Memory offsets

Offset maps for the two controllers: what lives where in the main
controller's (STM32F413) internal flash and SRAM, and in the BLE
controller's (CC2642R1F) ROM, flash and SRAM. All addresses were
recovered from the decompiled firmware images; if a table entry is
missing, the address has not been identified yet.

## Offsets in smart controller internal flash:

```
0x08000000: stm32 boot loader
0x08008000: bike config A
0x0800c000: bike config B
0x08010000: shifterware image
0x08020000: mainware image
0x08060000: shadow image
0x080a0000: motorware image
0x080c0000: batteryware image
0x080e0000: bmsboot image
```

## Offsets in smart controller internal SRAM:

```
0x20000a00: Bike state/config
   from FLASH at 0x8008000 or 0x800c000, 0xc0 bytes
   + 0x0f4: Sound bitmask [1] low
   + 0x0f8: Sound bitmask [1] medium
   + 0x0fc: Sound bitmask [1] high
   + 0x100: Backup code
   + 0x102: Lux low
   + 0x105: Volume low
   + 0x106: Volume medium
   + 0x107: Volume high
   + 0x108: Shift mode: AUTO/MANUAL
   + 0x109: Region
   + 0x10a: Unit system
   + 0x10b: Wheel motor type
   + 0x10c: Light mode
   + 0x10e: Shift up EU (3 x uint16_t)
   + 0x114: Shift up US (3 x uint16_t)
   + 0x11a: Shift up JP (3 x uint16_t)
   + 0x120: Shift up OFFROAD (3 x uint16_t)
   + 0x126: Shift down EU (3 x uint16_t)
   + 0x12c: Shift down US (3 x uint16_t)
   + 0x132: Shift down JP (3 x uint16_t)
   + 0x138: Shift down OFFROAD (3 x uint16_t)
   + 0x140: Mainware version
   + 0x144: Region lock
   + 0x145: Model: Bit0: 0=ES3, 1=ES4; Bit1: 1=E-Shifter, Bit2: 1=Display
   + 0x146: Custom soc
   + 0x147: HW revision
   + 0x1c0: CRC32 over FLASH data

   Motor support settings (from mainware):
   + 0x2c6: Motor percent power level 0
   + 0x2c8: Motor speed limit power level 0
   + 0x2ca: Motor percent power level 1
   + 0x2cc: Motor speed limit power level 1
   + 0x2ce: Motor percent power level 2
   + 0x2d0: Motor speed limit power level 2
   + 0x2d2: Motor percent power level 3
   + 0x2d4: Motor speed limit power level 3
   + 0x2d6: Motor percent power level 4
   + 0x2d8: Motor speed limit power level 4
   + 0x2d6: Motor percent power level 5
   + 0x2d8: Motor speed limit power level 5

   from EEPROM, 0x3c bytes
   + 0x310: Alarm state
   + 0x311: Play lock sound
   + 0x312: Remote locked
   + 0x313: Logging APP/Serial
   + 0x314: Shipping
   + 0x315: Cached BMS soc
   + 0x316: Power level + Boost
   + 0x317: Alarm enable/disable
   + 0x318: Horn file index
   + 0x31c: Odometer: km * 10
   + 0x320: Timestamp bell button
   + 0x324: Timestamp boost button
   + 0x328: Timestamp GSM check
   + 0x32c: Firmware update order (6 bytes)
   + 0x332: BMS soc override
   + 0x333: BLE sleep request
   + 0x334: Shifter retries
   + 0x336: Shifter firmware version
   + 0x338: Shifter total shifts
   + 0x33c: GSM tracking heartbeat
   + 0x340: Kicklock state
   + 0x341: Battery state
   + 0x342: BMS firmware version
   + 0x344: Wake counter
   + 0x348: CRC32 over EEPROM data

   Bike state
   + 0x34c: BLE debug flag
   + 0x34d: GSM debug flag
   + 0x34e: Shift debug flag
   + 0x34f: BMS debug flag
   + 0x358: Loop count actual
   + 0x35c: Loop count min
   + 0x360: Loop count max
   + 0x364: Motor error
   + 0x366: Motor speed
   + 0x368: Motor I
   + 0x36a: Motor m_tmp
   + 0x36c: Motor d_tmp
   + 0x36e: Motor wlsp
   + 0x370: Motor Ubat
   + 0x372: Motor Pdsp
   + 0x374: Motor Pdtrg
   + 0x376: Motor io
   + 0x388: Motor firmware version
   + 0x38c: BLE firmware version
   + 0x390: BLE MAC address (6 bytes)
   + 0x396: BMS ESN (18 bytes)
   + 0x3a8: Debug password (16 bytes)
   + 0x3ba: Lipo version
   + 0x3c0: Error flags (2 x uint32_t)
   + 0x3cc: Speed 1
   + 0x3ce: Speed 2
   + 0x3d1: Power level (init from 0x316 & 0x7f)
   + 0x3d2: Power level (copy, init from 0x316 & 0x7f)
   + 0x3d3: Ride change
   + 0x3e0: Lipo state
   + 0x3e4: Powerbank soc
   + 0x3e6: Powerbank serial number (4 bytes)
   + 0x3ea: Powerbank serial version (3 bytes)
   + 0x3ed: Powerbank soh
   + 0x3ee: Powerbank noc
   + 0x3f1: Powerbank present
   + 0x3f8: GSM type pointer

   Battery state
   + 0x402: Type
   + 0x406: Error flags
   + 0x408: Temperature	(&deg;C/100)
   + 0x40a: Voltage (mV)
   + 0x40c: State of charge (%)
   + 0x40e: Current (mA)
   + 0x412: Discharging flag
   + 0x414: Testmode flag
   + 0x416: HW version
   + 0x418: SW version
   + 0x41a: Serial number (14 bytes)
   + 0x428: Manufacture date (3 bytes)
   + 0x42c: cap_nominal
   + 0x42e: cap_full
   + 0x430: cap_remain
   + 0x432: health
   + 0x434: cycle_count
   + 0x438: cell_voltage (10 x mV)
   + 0x44c: tp1
   + 0x44e: tp2
   + 0x450: mos_tmp
   + 0x454: u_max
   + 0x456: u_min
   + 0x45a: Boot loader version
   + 0x462: fsr
   + 0x490: dotp
   + 0x492: dutp
   + 0x494: cotp
   + 0x496: cutp
   + 0x498: docp1
   + 0x49a: docp2
   + 0x49c: cocp1
   + 0x49e: cocp2
   + 0x4a0: ovp1
   + 0x4a2: ovp2
   + 0x4a4: uvp1
   + 0x4a6: uvp2
   + 0x4a8: pdocp
   + 0x4aa: pdscp
   + 0x4ac: motp
   + 0xac scp
```
`[1]` [bitmask](vanmoof_sx3_sound_bitmask.md)

## Offsets in BLE controller internal ROM:

```
10000000: TI ROM boot loader
10007000: TI ROM ble5stack
1002b400: TI ROM tirtos7

50001000: FCFG1
500012e8: FCFG1::MAC_BLE_0
500012ec: FCFG1::MAC_BLE_1

50003000: CCFG (mirrored from FLASH 56000)
```

## Offsets in BLE controller internal FLASH:

```
00000000: bleware.bin

00056000: boot loader
00057f38: boot loader version: "BVERApr 23 2020"
00057f48: boot loader version: "14:10:12"

00057fa8: CCFG (Customer configuration) Mirrored at CCFG 50004fa8
00057fd8: CCFG::BL_CONFIG (ROM serial boot loader, 0xc5 in bits 31:24 enables it)
00057fdc: CCFG::ERASE_CONF (chip erase / bank erase)
00057fe0: CCFG::CCFG_TI_OPTIONS (TI failure analysis)
00057fe4: CCFG::CCFG_TAP_DAP_0 (CPU DAP, PWRPROF TAP, TEST TAP)
00057fe8: CCFG::CCFG_TAP_DAP_1 (PBIST2 TAP, PBIST1 TAP, AON TAP)
00057fec: CCFG::IMAGE_VALID_CONF -> 56000 (boot loader entry)
```

## Offsets in BLE controller internal SRAM:

```
2000a3dc: Memory location of UKEY, when used in BLE protocol (1.4.1)
2000a3fc: Memory location of MKEY, when used in BLE protocol (1.4.1)

2000cec8: Memory location of UKEY, when used in BLE protocol (2.4.1)
2000cee8: Memory location of MKEY, when used in BLE protocol (2.4.1)
```
