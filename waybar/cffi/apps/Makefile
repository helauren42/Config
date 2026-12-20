# Needs gtk3 and json-glib. After `make`, restart waybar: a reload (SIGUSR2)
# keeps the old build loaded.
PKGS = gtk+-3.0 json-glib-1.0
CFLAGS += -O2 -Wall -Wextra -fPIC $(shell pkg-config --cflags $(PKGS))
LDLIBS += $(shell pkg-config --libs $(PKGS))

apps.so: apps.c waybar_cffi_module.h
	$(CC) $(CFLAGS) -shared -o $@.tmp $< $(LDLIBS)
	mv $@.tmp $@

clean:
	rm -f apps.so apps.so.tmp
.PHONY: clean
