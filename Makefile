# make                 build the plugin
# make check           tests that need no screen and no monitor
# make install         install it; packagers add DESTDIR=...
# make uninstall
# make pot             collect the texts to translate into po/
#
# Translations: put LANG.po files into po/. They are built and installed with the plugin.

PKG_CONFIG ?= pkg-config
PKGS        = libxfce4panel-2.0 libxfconf-0 gtk+-3.0 gdk-x11-3.0 x11 xrandr
PANEL_MIN   = 4.16.0
DOMAIN      = xfce4-brightness-plugin

# The panel loads plugins only from its own directories, so ask it where they are.
PREFIX     ?= $(shell $(PKG_CONFIG) --variable=prefix libxfce4panel-2.0)
LIBDIR     ?= $(shell $(PKG_CONFIG) --variable=libdir libxfce4panel-2.0)
DATADIR    ?= $(PREFIX)/share
LOCALEDIR  ?= $(DATADIR)/locale
PLUGINDIR   = $(LIBDIR)/xfce4/panel/plugins
DESKTOPDIR  = $(DATADIR)/xfce4/panel/plugins

CFLAGS     ?= -O2 -g
PKG_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(PKGS))
LIBS       := $(shell $(PKG_CONFIG) --libs $(PKGS)) -lm
DEFS        = -DGETTEXT_PACKAGE='"$(DOMAIN)"' -DLOCALEDIR='"$(LOCALEDIR)"'
ALL_CFLAGS  = -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type -fPIC -fvisibility=hidden \
              $(PKG_CFLAGS) $(DEFS) $(CPPFLAGS) $(CFLAGS)

SRC = $(wildcard src/*.c)
OBJ = $(SRC:src/%.c=build/%.o)
MO  = $(patsubst po/%.po,build/po/%.mo,$(wildcard po/*.po))

all: libbrightness.so $(MO)

libbrightness.so: $(OBJ)
	$(CC) $(ALL_CFLAGS) -shared -o $@ $(OBJ) $(LDFLAGS) $(LIBS)

build/%.o: src/%.c | deps
	@mkdir -p build
	$(CC) $(ALL_CFLAGS) -MMD -MP -c -o $@ $<

-include $(OBJ:.o=.d)

build/po/%.mo: po/%.po
	@mkdir -p build/po
	msgfmt -o $@ $<

# Say what is missing in plain words, before the compiler fails on a header.
deps:
	@$(PKG_CONFIG) --print-errors --exists $(PKGS)
	@$(PKG_CONFIG) --atleast-version=$(PANEL_MIN) libxfce4panel-2.0 || { \
	  echo "xfce4-panel $(PANEL_MIN) or newer is needed, this is $$($(PKG_CONFIG) --modversion libxfce4panel-2.0)."; exit 1; }

install: all
	install -Dm755 libbrightness.so $(DESTDIR)$(PLUGINDIR)/libbrightness.so
	install -Dm644 brightness.desktop $(DESTDIR)$(DESKTOPDIR)/brightness.desktop
	@for mo in $(MO); do lang=$$(basename $$mo .mo); \
	  echo install -Dm644 $$mo $(DESTDIR)$(LOCALEDIR)/$$lang/LC_MESSAGES/$(DOMAIN).mo; \
	  install -Dm644 $$mo $(DESTDIR)$(LOCALEDIR)/$$lang/LC_MESSAGES/$(DOMAIN).mo || exit 1; done

uninstall: deps
	rm -f $(DESTDIR)$(PLUGINDIR)/libbrightness.so $(DESTDIR)$(DESKTOPDIR)/brightness.desktop
	rm -f $(DESTDIR)$(LOCALEDIR)/*/LC_MESSAGES/$(DOMAIN).mo

pot:
	xgettext --from-code=UTF-8 -k_ --add-comments --package-name=$(DOMAIN) -o po/$(DOMAIN).pot $(SRC)

# ---------- tests ----------

TEST_CFLAGS = $(filter-out -fvisibility=hidden,$(ALL_CFLAGS)) -Isrc

# Brightness, bus lookup and night light, with a fake ddcutil, a fake /sys and a fake screen.
tests/unit: tests/unit.c tests/fake-display.c build/monitor.o build/connector.o build/edid.o build/night.o
	$(CC) $(TEST_CFLAGS) -o $@ $^ $(LDFLAGS) $(LIBS)

# The whole plugin with a fake clock and a fake screen. Needs a display, changes no colours.
tests/schedule: tests/schedule.c tests/fake-display.c $(filter-out build/display-x11.o,$(OBJ))
	$(CC) $(TEST_CFLAGS) -o $@ $^ $(LDFLAGS) $(LIBS)

# Loads the plugin in a normal window, without installing it.
tests/harness: tests/harness.c | deps
	$(CC) $(TEST_CFLAGS) -o $@ $< $(LDFLAGS) $(LIBS) $(shell $(PKG_CONFIG) --libs gmodule-2.0)

check: tests/unit
	./tests/unit

clean:
	rm -rf build libbrightness.so tests/unit tests/harness tests/schedule

.PHONY: all deps install uninstall pot check clean
