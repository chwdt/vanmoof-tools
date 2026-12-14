CC = gcc
LDLIBS = -lz -lcrypto

CFLAGS = -O1 -g -Iinclude

# On macOS, Homebrew's OpenSSL is keg-only: its headers and libraries are not on
# the default search paths, so a plain `-lcrypto` fails to link. Point the
# compiler and linker at the Homebrew prefix. No-op on Linux, where libssl-dev
# installs into the default paths.
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
  OPENSSL_PREFIX := $(shell brew --prefix openssl@3 2>/dev/null || brew --prefix openssl 2>/dev/null)
  ifneq ($(OPENSSL_PREFIX),)
    CFLAGS  += -I$(OPENSSL_PREFIX)/include
    LDFLAGS += -L$(OPENSSL_PREFIX)/lib
  endif
endif

# ARM bare-metal cross toolchain used by the firmware targets (patch-dump,
# ble-patch, backupcode). Override CROSS to use a differently-named toolchain.
CROSS       ?= arm-none-eabi-
ARM_CC      = $(CROSS)gcc
ARM_LD      = $(CROSS)ld
ARM_OBJCOPY = $(CROSS)objcopy
ARM_NM      = $(CROSS)nm

ARM_FLAGS = -Os -mthumb -mcpu=cortex-m4 -mfloat-abi=hard -mfpu=fpv4-sp-d16 \
	-ffreestanding -fno-toplevel-reorder

# backupcode: the three-digit handlebar unlock code to store (decimal 0..999).
BACKUP_CODE ?= 123
# post-build envelope crc/length stamper: reuse crc32's own ware_crc (crc32 -w).
STAMP ?= ./bin/crc32 -w

all: pack unpack crc32 patch patch-dump ble-patch ble-merge mkeymsg

# The tools build on the src/ layout: sources under src/<tool>/,
# objects under obj/<tool>/, binary in bin/. The original target names
# stay valid as aliases.

# src/cbor/ is different: it is a shared module (generic CBOR decoder +
# COSE_Sign1 image parser) linked into unpack rather than a standalone tool.
# unpack links the generic CBOR decoder and the COSE_Sign1 image parser
# from src/cbor/.

CBSRC  = src/cbor
CBOBJS = $(patsubst $(CBSRC)/%.c,obj/cbor/%.o,$(wildcard $(CBSRC)/*.c))

obj/cbor/%.o: $(CBSRC)/%.c $(wildcard $(CBSRC)/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -I$(CBSRC) -c $< -o $@

C32SRC = src/crc32
C32OBJS = $(patsubst $(C32SRC)/%.c,obj/crc32/%.o,$(wildcard $(C32SRC)/*.c))

obj/crc32/%.o: $(C32SRC)/%.c $(wildcard $(C32SRC)/*.h) include/ware.h include/endian_compat.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -I$(C32SRC) -c $< -o $@

bin/crc32: $(C32OBJS)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) -o $@ $(C32OBJS) $(LDLIBS)

crc32: bin/crc32

PKSRC = src/pack
PKOBJS = $(patsubst $(PKSRC)/%.c,obj/pack/%.o,$(wildcard $(PKSRC)/*.c))

obj/pack/%.o: $(PKSRC)/%.c $(wildcard $(PKSRC)/*.h) include/pack.h include/ware.h include/endian_compat.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -I$(PKSRC) -c $< -o $@

bin/pack: $(PKOBJS)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) -o $@ $(PKOBJS) $(LDLIBS)

pack: bin/pack

UPSRC = src/unpack
UPOBJS = $(patsubst $(UPSRC)/%.c,obj/unpack/%.o,$(wildcard $(UPSRC)/*.c))

obj/unpack/%.o: $(UPSRC)/%.c $(wildcard $(UPSRC)/*.h) include/pack.h include/ware.h include/endian_compat.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -I$(CBSRC) -I$(UPSRC) -c $< -o $@

bin/unpack: $(UPOBJS) $(CBOBJS)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) -o $@ $(UPOBJS) $(CBOBJS) $(LDLIBS)

unpack: bin/unpack

PTSRC = src/patch
PTOBJS = $(patsubst $(PTSRC)/%.c,obj/patch/%.o,$(wildcard $(PTSRC)/*.c))

obj/patch/%.o: $(PTSRC)/%.c $(wildcard $(PTSRC)/*.h) include/ware.h include/endian_compat.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -I$(PTSRC) -c $< -o $@

bin/patch: $(PTOBJS)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) -o $@ $(PTOBJS) $(LDLIBS)

patch: bin/patch

PDTSRC = src/patch/target
PDTOBJ = obj/patch-dump/target
PDOBJS = $(patsubst $(PTSRC)/%.c,obj/patch-dump/%.o,$(wildcard $(PTSRC)/*.c))

obj/patch-dump/%.o: $(PTSRC)/%.c $(wildcard $(PTSRC)/*.h) $(PDTOBJ)/dump.hex include/ware.h include/endian_compat.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -I$(PTSRC) -I$(PDTOBJ) -DDUMP -c $< -o $@

$(PDTOBJ)/dump.hex: $(PDTOBJ)/dump.bin
	od -v -An -tx2 $< | sed -e 's/\([0-9a-f][0-9a-f][0-9a-f][0-9a-f]\)/0x\1,/g' >$@

$(PDTOBJ)/dump.bin: $(PDTOBJ)/dump.o
	$(ARM_OBJCOPY) -O binary $< $@

$(PDTOBJ)/dump.o: $(PDTSRC)/dump.c | check-arm
	@mkdir -p $(@D)
	$(ARM_CC) $(ARM_FLAGS) -fPIC -c $< -o $@

bin/patch-dump: $(PDOBJS)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) -o $@ $(PDOBJS) $(LDLIBS)

patch-dump: bin/patch-dump

BPSRC = src/ble-patch
BPTSRC = src/ble-patch/target
BPTOBJ = obj/ble-patch/target
BPOBJS = $(patsubst $(BPSRC)/%.c,obj/ble-patch/%.o,$(wildcard $(BPSRC)/*.c))

$(BPTOBJ)/keys1.hex: $(BPTOBJ)/keys1.bin
	od -v -An -tx2 $< | sed -e 's/\([0-9a-f][0-9a-f][0-9a-f][0-9a-f]\)/0x\1,/g' >$@

$(BPTOBJ)/keys2.hex: $(BPTOBJ)/keys2.bin
	od -v -An -tx2 $< | sed -e 's/\([0-9a-f][0-9a-f][0-9a-f][0-9a-f]\)/0x\1,/g' >$@

$(BPTOBJ)/keys1.bin: $(BPTOBJ)/keys1
	$(ARM_OBJCOPY) -O binary $< $@

$(BPTOBJ)/keys2.bin: $(BPTOBJ)/keys2
	$(ARM_OBJCOPY) -O binary $< $@

$(BPTOBJ)/keys1: $(BPTOBJ)/keys1.o $(BPTSRC)/keys1.ld
	$(ARM_LD) -L$(BPTSRC) -T src/ble-patch/target/keys1.ld -e dump -o $@ $<

$(BPTOBJ)/keys2: $(BPTOBJ)/keys2.o $(BPTSRC)/keys2.ld
	$(ARM_LD) -L$(BPTSRC) -T src/ble-patch/target/keys2.ld -e dump -o $@ $<

$(BPTOBJ)/keys1.o: $(BPTSRC)/keys.c | check-arm
	@mkdir -p $(@D)
	$(ARM_CC) $(ARM_FLAGS) -DVERSION_1_4_1 -c $< -o $@

$(BPTOBJ)/keys2.o: $(BPTSRC)/keys.c | check-arm
	@mkdir -p $(@D)
	$(ARM_CC) $(ARM_FLAGS) -DVERSION_2_4_1 -c $< -o $@

obj/ble-patch/%.o: $(BPSRC)/%.c $(BPTOBJ)/keys1.hex $(BPTOBJ)/keys2.hex include/ware.h include/endian_compat.h
	@mkdir -p $(@D)
	$(eval SYSTEM_PUTCHAR1=$(shell $(ARM_NM) $(BPTOBJ)/keys1 | grep System_putchar | cut -d' ' -f1))
	$(eval SYSTEM_PUTCHAR2=$(shell $(ARM_NM) $(BPTOBJ)/keys2 | grep System_putchar | cut -d' ' -f1))
	$(CC) $(CFLAGS) -I$(BPTOBJ) -DSYSTEM_PUTCHAR1=0x$(SYSTEM_PUTCHAR1) -DSYSTEM_PUTCHAR2=0x$(SYSTEM_PUTCHAR2) -o $@ -c $<

bin/ble-patch: $(BPOBJS)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) -o $@ $(BPOBJS) $(LDLIBS)

ble-patch: bin/ble-patch

MKSRC  = src/mkey
MKOBJS = $(patsubst $(MKSRC)/%.c,obj/mkey/%.o,$(wildcard $(MKSRC)/*.c))

obj/mkey/%.o: $(MKSRC)/%.c $(wildcard $(MKSRC)/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -I$(MKSRC) -c $< -o $@

bin/mkeymsg: $(MKOBJS)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) -o $@ $(MKOBJS) $(LDLIBS)

mkeymsg: bin/mkeymsg

BMSRC  = src/blemerge
BMOBJS = $(patsubst $(BMSRC)/%.c,obj/blemerge/%.o,$(wildcard $(BMSRC)/*.c))

obj/blemerge/%.o: $(BMSRC)/%.c $(wildcard $(BMSRC)/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -I$(BMSRC) -c $< -o $@

bin/ble-merge: $(BMOBJS)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) -o $@ $(BMOBJS) $(LDLIBS)

ble-merge: bin/ble-merge

# backupcode: ARM bare-metal mainware-slot payload, so this block uses the
# cross toolchain and its own linker script (src/backupcode/backupcode.ld).
# BACKUP_CODE is the decimal handlebar code baked into the image.
BCSRC  = src/backupcode
BCOBJS = $(sort $(patsubst $(BCSRC)/%.c,obj/backupcode/%.o,$(wildcard $(BCSRC)/*.c)))

obj/backupcode/%.o: $(BCSRC)/%.c $(wildcard $(BCSRC)/*.h) | check-arm
	@mkdir -p $(@D)
	$(ARM_CC) $(ARM_FLAGS) -DBACKUP_CODE=$(BACKUP_CODE) -c $< -o $@

bin/backupcode.elf: $(BCOBJS) $(BCSRC)/backupcode.ld
	@mkdir -p $(@D)
	$(ARM_LD) -T $(BCSRC)/backupcode.ld -o $@ $(BCOBJS)

bin/backupcode.bin: bin/backupcode.elf crc32
	@mkdir -p $(@D)
	$(ARM_OBJCOPY) -O binary $< $@
	$(STAMP) $@

backupcode.bin: bin/backupcode.bin

# One-shot mainware-slot payload that writes the owner backup code into config
# flash (BLE-dead recovery). Build: `make backupcode.bin BACKUP_CODE=123`, then
# upload backupcode.bin into the mainware slot over Y-modem.
backupcode.o: backupcode.c | check-arm
	$(ARM_CC) $(ARM_FLAGS) -DBACKUP_CODE=$(BACKUP_CODE) -c $< -o $@

backupcode.elf: backupcode.o backupcode.ld
	$(ARM_LD) -T backupcode.ld -o $@ backupcode.o

backupcode.bin: backupcode.elf crc32
	$(ARM_OBJCOPY) -O binary $< $@
	$(STAMP) $@

# Fail early with an actionable message instead of a raw "command not found"
# when the ARM cross toolchain is missing (only needed by the firmware targets).
check-arm:
	@command -v $(ARM_CC) >/dev/null 2>&1 || { echo "error: $(ARM_CC) not found - needed for the firmware targets (patch-dump, ble-patch, backupcode)."; echo "  macOS:         brew install --cask gcc-arm-embedded"; echo "  Debian/Ubuntu: apt install gcc-arm-none-eabi binutils-arm-none-eabi"; exit 1; }

.PHONY: all clean check-arm patch

clean:
	rm -rf bin obj
