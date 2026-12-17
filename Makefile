# SPDX-License-Identifier: 0BSD
# Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>

PREFIX ?= /usr
BINDIR ?= $(PREFIX)/bin
MANDIR ?= $(PREFIX)/share/man
LICENSEDIR ?= $(PREFIX)/share/licenses/curvenet

CC ?= clang
CFLAGS ?= -O2
WARN_CFLAGS = -Wall -Wextra -Werror -std=c99
LDFLAGS ?=

NCURSES_CFLAGS != pkg-config --cflags ncursesw 2>/dev/null || echo "-DNCURSES_WIDECHAR"
NCURSES_LIBS != pkg-config --libs ncursesw 2>/dev/null || echo "-lncursesw"

ALL_CFLAGS = $(CFLAGS) $(WARN_CFLAGS)

OBJS_NET_COMMON = src/rfkill.o src/net_sys.o src/wpa_ctrl.o src/firewall.o
OBJS_BT_COMMON  = src/rfkill.o src/bt_mgmt.o src/bt_backend.o
OBJS_TUI_COMMON = src/tui_common.o

BINS = curvenet netui curvebt bttui

.PHONY: all check install uninstall clean

all: $(BINS)

src/rfkill.o: src/rfkill.c src/rfkill.h
	$(CC) $(ALL_CFLAGS) -c -o $@ src/rfkill.c

src/net_sys.o: src/net_sys.c src/net_sys.h src/rfkill.h
	$(CC) $(ALL_CFLAGS) -c -o $@ src/net_sys.c

src/wpa_ctrl.o: src/wpa_ctrl.c src/wpa_ctrl.h
	$(CC) $(ALL_CFLAGS) -c -o $@ src/wpa_ctrl.c

src/firewall.o: src/firewall.c src/firewall.h
	$(CC) $(ALL_CFLAGS) -c -o $@ src/firewall.c

src/bt_mgmt.o: src/bt_mgmt.c src/bt_mgmt.h src/rfkill.h
	$(CC) $(ALL_CFLAGS) -c -o $@ src/bt_mgmt.c

src/bt_backend.o: src/bt_backend.c src/bt_backend.h src/bt_mgmt.h src/rfkill.h
	$(CC) $(ALL_CFLAGS) -c -o $@ src/bt_backend.c

src/tui_common.o: src/tui_common.c src/tui_common.h
	$(CC) $(ALL_CFLAGS) $(NCURSES_CFLAGS) -c -o $@ src/tui_common.c

src/curvenet_cli.o: src/curvenet_cli.c src/net_sys.h src/rfkill.h src/wpa_ctrl.h src/firewall.h
	$(CC) $(ALL_CFLAGS) -c -o $@ src/curvenet_cli.c

src/netui_main.o: src/netui_main.c src/net_sys.h src/rfkill.h src/wpa_ctrl.h src/firewall.h src/tui_common.h
	$(CC) $(ALL_CFLAGS) $(NCURSES_CFLAGS) -c -o $@ src/netui_main.c

src/curvebt_cli.o: src/curvebt_cli.c src/bt_backend.h src/bt_mgmt.h src/rfkill.h
	$(CC) $(ALL_CFLAGS) -c -o $@ src/curvebt_cli.c

src/bttui_main.o: src/bttui_main.c src/bt_backend.h src/bt_mgmt.h src/rfkill.h src/tui_common.h
	$(CC) $(ALL_CFLAGS) $(NCURSES_CFLAGS) -c -o $@ src/bttui_main.c

curvenet: $(OBJS_NET_COMMON) src/curvenet_cli.o
	$(CC) $(LDFLAGS) -o $@ $(OBJS_NET_COMMON) src/curvenet_cli.o

netui: $(OBJS_NET_COMMON) $(OBJS_TUI_COMMON) src/netui_main.o
	$(CC) $(LDFLAGS) -o $@ $(OBJS_NET_COMMON) $(OBJS_TUI_COMMON) src/netui_main.o $(NCURSES_LIBS)

curvebt: $(OBJS_BT_COMMON) src/curvebt_cli.o
	$(CC) $(LDFLAGS) -o $@ $(OBJS_BT_COMMON) src/curvebt_cli.o

bttui: $(OBJS_BT_COMMON) $(OBJS_TUI_COMMON) src/bttui_main.o
	$(CC) $(LDFLAGS) -o $@ $(OBJS_BT_COMMON) $(OBJS_TUI_COMMON) src/bttui_main.o $(NCURSES_LIBS)

check: all
	python3 tests/test_curvenet.py
	if command -v mandoc >/dev/null 2>&1; then \
		mandoc -Tlint -Wwarning man/netui.1 man/bttui.1 man/curvenet.1 man/curvebt.1; \
	fi

install: all
	install -Dm755 curvenet "$(DESTDIR)$(BINDIR)/curvenet"
	install -Dm755 netui "$(DESTDIR)$(BINDIR)/netui"
	install -Dm755 curvebt "$(DESTDIR)$(BINDIR)/curvebt"
	install -Dm755 bttui "$(DESTDIR)$(BINDIR)/bttui"
	install -Dm644 man/curvenet.1 "$(DESTDIR)$(MANDIR)/man1/curvenet.1"
	install -Dm644 man/netui.1 "$(DESTDIR)$(MANDIR)/man1/netui.1"
	install -Dm644 man/curvebt.1 "$(DESTDIR)$(MANDIR)/man1/curvebt.1"
	install -Dm644 man/bttui.1 "$(DESTDIR)$(MANDIR)/man1/bttui.1"
	install -Dm644 LICENSE "$(DESTDIR)$(LICENSEDIR)/LICENSE"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/curvenet" \
		"$(DESTDIR)$(BINDIR)/netui" \
		"$(DESTDIR)$(BINDIR)/curvebt" \
		"$(DESTDIR)$(BINDIR)/bttui" \
		"$(DESTDIR)$(MANDIR)/man1/curvenet.1" \
		"$(DESTDIR)$(MANDIR)/man1/netui.1" \
		"$(DESTDIR)$(MANDIR)/man1/curvebt.1" \
		"$(DESTDIR)$(MANDIR)/man1/bttui.1" \
		"$(DESTDIR)$(LICENSEDIR)/LICENSE"

clean:
	rm -f $(BINS) src/*.o
