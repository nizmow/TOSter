CROSS_COMPILE ?= m68k-atari-mintelf-
CC := $(CROSS_COMPILE)gcc
BUILD_DIR ?= build
OBJ_DIR := $(BUILD_DIR)/obj
CFLAGS ?= -O2 -Wall -Wextra
APP_FLAGS := -std=gnu11 -m68000 -MMD -MP
APP_LDLIBS := -lgem

SRCS := \
	src/main.c \
	src/timing.c \
	src/output.c \
	src/ui.c \
	src/bench.c \
	src/report.c \
	src/bench_memory.c

OBJS := $(patsubst src/%.c,$(OBJ_DIR)/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)

.PHONY: all clean st-image
.DEFAULT_GOAL := all

all: $(BUILD_DIR)/toster.prg

$(OBJ_DIR)/%.o: src/%.c Makefile
	mkdir -p "$(@D)"
	$(CC) $(CPPFLAGS) $(CFLAGS) $(APP_FLAGS) -c -o "$@" "$<"

$(BUILD_DIR)/toster.prg: $(OBJS) Makefile
	mkdir -p "$(@D)"
	$(CC) $(CFLAGS) $(APP_FLAGS) $(LDFLAGS) -o "$@" $(OBJS) $(LDLIBS) $(APP_LDLIBS)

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

-include $(DEPS)
