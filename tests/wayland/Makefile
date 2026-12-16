# Helpers for the wayland tests (see README.md).

WL := ../../src/platform/linux/wayland/wl
B := build
CFLAGS := -g -Wall -Wno-unused-parameter -I$(WL) -I$(B)

all: $(B)/dragclient $(B)/seat $(B)/fakeinput.so

$(B):
	mkdir -p $(B)

$(B)/virtual-keyboard-unstable-v1.h: protocol/virtual-keyboard-unstable-v1.xml | $(B)
	wayland-scanner client-header $< $@

$(B)/virtual-keyboard-unstable-v1.c: protocol/virtual-keyboard-unstable-v1.xml | $(B)
	wayland-scanner private-code $< $@

$(B)/dragclient: dragclient.c $(WL)/xdg-shell.c | $(B)
	$(CC) $(CFLAGS) $^ -o $@ -lwayland-client

$(B)/seat: seat.c $(B)/virtual-keyboard-unstable-v1.c $(WL)/virtual-pointer.c $(B)/virtual-keyboard-unstable-v1.h | $(B)
	$(CC) $(CFLAGS) seat.c $(B)/virtual-keyboard-unstable-v1.c $(WL)/virtual-pointer.c -o $@ -lwayland-client -lxkbcommon

$(B)/fakeinput.so: fakeinput.c | $(B)
	$(CC) $(CFLAGS) -shared -fPIC $< -o $@ -ldl

clean:
	rm -rf $(B)

.PHONY: all clean
