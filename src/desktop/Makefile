WORK      ?= $(HOME)/linux-os
GUISYS    ?= $(WORK)/gui_sys
GUIHOST   ?= $(WORK)/gui_host
XTOOLS    ?= $(WORK)/xtools
OUT_DIR   ?= $(WORK)/desktop_bin
GEN_DIR   ?= $(OUT_DIR)/gen

CC        := $(XTOOLS)/bin/x86_64-linux-musl-gcc
PKGCFG    := $(GUIHOST)/bin/x86_64-linux-musl-pkg-config
SCANNER   := $(GUIHOST)/bin/wayland-scanner
STRIP     := $(XTOOLS)/bin/x86_64-linux-musl-strip

XDG_XML   ?= $(GUISYS)/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
LAYER_XML ?= $(WORK)/gui_build/wlroots/wlroots-0.18.2/protocol/wlr-layer-shell-unstable-v1.xml

CFLAGS    := -std=c11 -Os -Wall -Wextra -Werror -DWLR_USE_UNSTABLE \
             -I. -I$(GEN_DIR) -I$(GUISYS)/usr/include
LDFLAGS   := -L$(GUISYS)/usr/lib -Wl,-rpath,/usr/lib -Wl,-rpath-link,$(GUISYS)/usr/lib

WM_CFLAGS   := $(CFLAGS) -D_GNU_SOURCE $(shell $(PKGCFG) --cflags wlroots-0.18 wayland-server xkbcommon pixman-1 libinput 2>/dev/null)
WM_LIBS     := $(shell $(PKGCFG) --libs wlroots-0.18 wayland-server xkbcommon pixman-1 libinput 2>/dev/null)

UI_CFLAGS   := $(CFLAGS) -D_POSIX_C_SOURCE=200809L $(shell $(PKGCFG) --cflags wayland-client cairo xkbcommon 2>/dev/null)
BAR_LIBS    := $(shell $(PKGCFG) --libs wayland-client cairo 2>/dev/null)
LAUNCH_LIBS := $(shell $(PKGCFG) --libs wayland-client cairo xkbcommon 2>/dev/null)

PROTO_HDRS := $(GEN_DIR)/xdg-shell-protocol.h \
              $(GEN_DIR)/xdg-shell-client-protocol.h \
              $(GEN_DIR)/wlr-layer-shell-unstable-v1-protocol.h \
              $(GEN_DIR)/wlr-layer-shell-unstable-v1-client-protocol.h

PROTO_SRCS := $(GEN_DIR)/xdg-shell-client-protocol.c \
              $(GEN_DIR)/wlr-layer-shell-unstable-v1-client-protocol.c

.PHONY: all clean dirs

all: dirs $(PROTO_HDRS) $(PROTO_SRCS) \
     $(OUT_DIR)/zyreca-wm \
     $(OUT_DIR)/zyreca-bar \
     $(OUT_DIR)/zyreca-dock \
     $(OUT_DIR)/zyreca-launcher

dirs:
	mkdir -p $(OUT_DIR) $(GEN_DIR)

$(GEN_DIR)/xdg-shell-protocol.h: $(XDG_XML)
	$(SCANNER) server-header $< $@

$(GEN_DIR)/xdg-shell-client-protocol.h: $(XDG_XML)
	$(SCANNER) client-header $< $@

$(GEN_DIR)/xdg-shell-client-protocol.c: $(XDG_XML)
	$(SCANNER) private-code $< $@

$(GEN_DIR)/wlr-layer-shell-unstable-v1-protocol.h: $(LAYER_XML)
	$(SCANNER) server-header $< $@

$(GEN_DIR)/wlr-layer-shell-unstable-v1-client-protocol.h: $(LAYER_XML)
	$(SCANNER) client-header $< $@

$(GEN_DIR)/wlr-layer-shell-unstable-v1-client-protocol.c: $(LAYER_XML)
	$(SCANNER) private-code $< $@

$(OUT_DIR)/zyreca-wm: zyreca-wm.c zyreca_theme.h $(GEN_DIR)/xdg-shell-protocol.h $(GEN_DIR)/wlr-layer-shell-unstable-v1-protocol.h
	$(CC) $(WM_CFLAGS) $< -o $@ $(LDFLAGS) $(WM_LIBS) -lm
	$(STRIP) --strip-unneeded $@

$(OUT_DIR)/zyreca-bar: zyreca-bar.c zyreca_theme.h $(PROTO_HDRS) $(PROTO_SRCS)
	$(CC) $(UI_CFLAGS) $< $(PROTO_SRCS) -o $@ $(LDFLAGS) $(BAR_LIBS) -lm
	$(STRIP) --strip-unneeded $@

$(OUT_DIR)/zyreca-dock: zyreca-dock.c zyreca_theme.h $(PROTO_HDRS) $(PROTO_SRCS)
	$(CC) $(UI_CFLAGS) $< $(PROTO_SRCS) -o $@ $(LDFLAGS) $(BAR_LIBS) -lm
	$(STRIP) --strip-unneeded $@

$(OUT_DIR)/zyreca-launcher: zyreca-launcher.c zyreca_theme.h $(PROTO_HDRS) $(PROTO_SRCS)
	$(CC) $(UI_CFLAGS) $< $(PROTO_SRCS) -o $@ $(LDFLAGS) $(LAUNCH_LIBS) -lm
	$(STRIP) --strip-unneeded $@

clean:
	rm -rf $(OUT_DIR)
