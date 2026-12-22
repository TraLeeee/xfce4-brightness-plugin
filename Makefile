PKGS   = libxfce4panel-2.0 libxfconf-0 gtk+-3.0 gdk-x11-3.0 x11 xrandr
CFLAGS ?= -O2 -g
CFLAGS += -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type -fPIC $(shell pkg-config --cflags $(PKGS))
LIBS   = $(shell pkg-config --libs $(PKGS)) -lm

libbrightness.so: brightness.c
	$(CC) $(CFLAGS) -shared -o $@ $< $(LDFLAGS) $(LIBS)

# Loads the plugin in a normal window, without installing it.
tests/harness: tests/harness.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS) $(shell pkg-config --libs gmodule-2.0)

# Includes brightness.c, with a fake clock and a fake screen.
tests/schedule: tests/schedule.c brightness.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f libbrightness.so tests/harness tests/schedule
.PHONY: clean
