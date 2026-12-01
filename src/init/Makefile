CC := musl-gcc
CFLAGS := -static -Os -Wall -Wextra -Werror
OUT_DIR ?= .

TARGETS := $(OUT_DIR)/stage1_init $(OUT_DIR)/init $(OUT_DIR)/osctl $(OUT_DIR)/zyreca-bios-boot

.PHONY: all clean

all: $(TARGETS)

$(OUT_DIR)/stage1_init: stage1_init.c
	$(CC) $(CFLAGS) -o $@ $<
	strip $@

$(OUT_DIR)/init: init.c ipc.h
	$(CC) $(CFLAGS) -o $@ init.c
	strip $@

$(OUT_DIR)/osctl: osctl.c ipc.h
	$(CC) $(CFLAGS) -o $@ osctl.c
	strip $@

$(OUT_DIR)/zyreca-bios-boot: zyreca_bios_boot.c
	$(CC) $(CFLAGS) -o $@ zyreca_bios_boot.c
	strip $@

clean:
	rm -f $(TARGETS)
