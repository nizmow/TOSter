CROSS_COMPILE ?= m68k-atari-mintelf-
CC := $(CROSS_COMPILE)gcc
BUILD_DIR ?= build
CFLAGS ?= -O2 -Wall -Wextra
APP_FLAGS := -std=gnu11 -m68000

.PHONY: all clean
.DEFAULT_GOAL := all

all: $(BUILD_DIR)/toster.prg

$(BUILD_DIR)/toster.prg: src/main.c Makefile
	mkdir -p "$(@D)"
	$(CC) $(CPPFLAGS) $(CFLAGS) $(APP_FLAGS) $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

clean:
	rm -rf "$(BUILD_DIR)"
