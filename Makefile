CROSS_COMPILE ?= m68k-atari-mintelf-
CC := $(CROSS_COMPILE)gcc
BUILD_DIR ?= build
CFLAGS ?= -O2 -Wall -Wextra
APP_FLAGS := -std=gnu11 -m68000

.PHONY: all clean st-image
.DEFAULT_GOAL := all

all: $(BUILD_DIR)/toster.prg

$(BUILD_DIR)/toster.prg: src/main.c Makefile
	mkdir -p "$(@D)"
	$(CC) $(CPPFLAGS) $(CFLAGS) $(APP_FLAGS) $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

ST_IMAGE ?= $(BUILD_DIR)/toster.st
MFORMAT ?= mformat
MCOPY ?= mcopy

st-image: $(ST_IMAGE)

$(ST_IMAGE): $(BUILD_DIR)/toster.prg Makefile
	mkdir -p "$(@D)"
	rm -f "$@.tmp"
	truncate -s 737280 "$@.tmp"
	$(MFORMAT) -i "$@.tmp" -f 720 ::
	$(MCOPY) -i "$@.tmp" "$<" ::TOSTER.PRG
	mv "$@.tmp" "$@"

clean:
	rm -rf "$(BUILD_DIR)"
