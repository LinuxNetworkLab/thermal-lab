APP_ID  := io.github.linuxnetworklab.ThermalLab
TARGET  := thermal-lab
PREFIX  ?= /usr/local
DESTDIR ?=

CC      ?= gcc
PKG_CFG := pkg-config
CFLAGS  := -O2 -Wall -Wextra -std=c11 $(shell $(PKG_CFG) --cflags gtk4 libadwaita-1)
LDFLAGS := $(shell $(PKG_CFG) --libs gtk4 libadwaita-1) -lm -ldl

SRCS    := src/main.c src/sensors.c src/config.c
BUILD   := build/$(TARGET)

.PHONY: all clean install install-user uninstall-user validate

all: $(BUILD)

$(BUILD): $(SRCS) src/sensors.h src/config.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDFLAGS)

install: $(BUILD)
	install -Dm755 $(BUILD) $(DESTDIR)$(PREFIX)/bin/$(TARGET)
	install -Dm644 data/$(APP_ID).desktop $(DESTDIR)$(PREFIX)/share/applications/$(APP_ID).desktop
	install -Dm644 data/$(APP_ID).metainfo.xml $(DESTDIR)$(PREFIX)/share/metainfo/$(APP_ID).metainfo.xml
	install -Dm644 data/icons/hicolor/scalable/apps/$(APP_ID).svg $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/$(APP_ID).svg

install-user: $(BUILD)
	install -Dm755 $(BUILD) $(HOME)/.local/bin/$(TARGET)
	sed 's|^Exec=.*|Exec=$(HOME)/.local/bin/$(TARGET)|' data/$(APP_ID).desktop > /tmp/$(APP_ID).desktop
	install -Dm644 /tmp/$(APP_ID).desktop $(HOME)/.local/share/applications/$(APP_ID).desktop
	rm -f /tmp/$(APP_ID).desktop
	install -Dm644 data/icons/hicolor/scalable/apps/$(APP_ID).svg $(HOME)/.local/share/icons/hicolor/scalable/apps/$(APP_ID).svg
	-update-desktop-database $(HOME)/.local/share/applications 2>/dev/null || true
	-gtk4-update-icon-cache -f $(HOME)/.local/share/icons/hicolor 2>/dev/null || true

uninstall-user:
	rm -f $(HOME)/.local/bin/$(TARGET)
	rm -f $(HOME)/.local/share/applications/$(APP_ID).desktop
	rm -f $(HOME)/.local/share/icons/hicolor/scalable/apps/$(APP_ID).svg

validate:
	desktop-file-validate data/$(APP_ID).desktop
	appstreamcli validate --no-net data/$(APP_ID).metainfo.xml

clean:
	rm -rf build
