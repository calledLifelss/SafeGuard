PKGS = gtk+-3.0 gio-unix-2.0 libsystemd ayatana-appindicator3-0.1
CFLAGS ?= -O2 -g
CFLAGS += -std=gnu11 -Wall -Wextra -Wformat=2 -Wno-unused-parameter
CPPFLAGS += $(shell pkg-config --cflags $(PKGS))
LDLIBS += $(shell pkg-config --libs $(PKGS))
BIN = $(HOME)/.local/bin
DATA = $(HOME)/.local/share
UNITS = $(HOME)/.config/systemd/user

.PHONY: all install enable uninstall clean test
all: safeguard

safeguard: main.o ui.o groups.o memory.o
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

main.o ui.o groups.o memory.o tests.o: guard.h
ui.o main.o: ui.h
ui.o: theme.h

tests: tests.o groups.o memory.o

test: safeguard tests
	./tests
	./safeguard --status
	desktop-file-validate safeguard.desktop

install: safeguard
	install -Dm755 safeguard "$(BIN)/safeguard"
	install -Dm644 safeguard.svg "$(DATA)/icons/hicolor/scalable/apps/safeguard.svg"
	install -Dm644 safeguard.service "$(UNITS)/safeguard.service"
	install -d "$(DATA)/applications"
	sed 's|^Exec=safeguard|Exec="$(BIN)/safeguard"|' safeguard.desktop > "$(DATA)/applications/safeguard.desktop"
	systemctl --user daemon-reload

enable: install
	systemctl --user enable --now safeguard.service

uninstall:
	systemctl --user disable --now safeguard.service
	"$(BIN)/safeguard" --restore
	rm -f "$(BIN)/safeguard" "$(UNITS)/safeguard.service" "$(DATA)/applications/safeguard.desktop" "$(DATA)/icons/hicolor/scalable/apps/safeguard.svg"
	systemctl --user daemon-reload

clean:
	rm -f safeguard tests *.o
