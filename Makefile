CFLAGS ?= -O2 -g
override CFLAGS += -std=c11 -Wall -Wextra -Wpedantic -D_POSIX_C_SOURCE=200809L -Iinclude
.PHONY: all clean test
all: server messenger
server: src/server.c src/net.c include/net.h
	$(CC) $(CFLAGS) $(filter %.c,$^) -pthread $$(pkg-config --cflags --libs glib-2.0) -o $@
messenger: src/client.c src/protocol.c include/protocol.h src/net.c include/net.h
	$(CC) $(CFLAGS) $(filter %.c,$^) $(patsubst -I%,-isystem %,$(shell pkg-config --cflags 'gtk4 >= 4.10')) $$(pkg-config --libs gtk4) -o $@
test: server
	python3 tests/integration.py
clean:
	$(RM) server messenger gui-check

.PHONY: test-gui test-gui-headless
gui-check: tests/gui.c src/client.c src/net.c src/protocol.c include/net.h include/protocol.h Makefile
	$(CC) $(CFLAGS) tests/gui.c src/net.c src/protocol.c $(patsubst -I%,-isystem %,$(shell pkg-config --cflags 'gtk4 >= 4.10')) $$(pkg-config --libs gtk4) -o gui-check

GUI_TEST = env GTK_A11Y=none GSK_RENDERER=cairo python3 tests/run_gui.py
test-gui: server gui-check
ifneq ($(strip $(DISPLAY)$(WAYLAND_DISPLAY)),)
	$(GUI_TEST)
else
	$(MAKE) test-gui-headless
endif

test-gui-headless: server gui-check
	xvfb-run -a dbus-run-session -- env GDK_BACKEND=x11 $(GUI_TEST)
