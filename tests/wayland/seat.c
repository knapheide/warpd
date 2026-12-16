/*
 * Test helper: provides a virtual keyboard and a virtual pointer, so that the
 * headless compositor's seat has both capabilities, and plays the role of
 * the physical devices as seen by the compositor.
 *
 * Reads commands, one per line, from the FIFO named by $SEAT_FIFO:
 *
 *   key <evdev code> <0|1>       key release/press
 *   move <x> <y>                 absolute pointer motion (output pixels)
 *   button <evdev code> <0|1>    pointer button release/press
 *
 * Key events carry CLOCK_MONOTONIC timestamps in milliseconds, as libinput
 * provides for physical keyboards. The keymap is the default xkb keymap, so
 * key codes are evdev codes.
 */
#define _GNU_SOURCE
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include "virtual-keyboard-unstable-v1.h"
#include "virtual-pointer.h"

#define OUTPUT_W 1280
#define OUTPUT_H 720

static struct wl_seat *seat;
static struct zwp_virtual_keyboard_manager_v1 *vkm;
static struct zwlr_virtual_pointer_manager_v1 *vpm;

static void registry_global(void *data, struct wl_registry *r, uint32_t name,
			    const char *iface, uint32_t version)
{
	if (!strcmp(iface, "wl_seat"))
		seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
	else if (!strcmp(iface, "zwp_virtual_keyboard_manager_v1"))
		vkm = wl_registry_bind(r, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
	else if (!strcmp(iface, "zwlr_virtual_pointer_manager_v1"))
		vpm = wl_registry_bind(r, name, &zwlr_virtual_pointer_manager_v1_interface, 1);
}

static void registry_global_remove(void *data, struct wl_registry *r, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};

static uint32_t now_ms()
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

int main()
{
	struct wl_display *dpy;
	struct zwp_virtual_keyboard_v1 *kbd;
	struct zwlr_virtual_pointer_v1 *ptr;
	struct xkb_context *ctx;
	struct xkb_keymap *keymap;
	struct xkb_rule_names names = {0};
	struct pollfd pfds[2];
	const char *fifo = getenv("SEAT_FIFO");
	char *keymap_str;
	size_t keymap_sz;
	FILE *cmds;
	int fd;

	if (!fifo) {
		fprintf(stderr, "SEAT_FIFO is not set\n");
		return 1;
	}

	if (!(dpy = wl_display_connect(NULL))) {
		fprintf(stderr, "cannot connect to wayland display\n");
		return 1;
	}

	wl_registry_add_listener(wl_display_get_registry(dpy), &registry_listener, NULL);
	wl_display_roundtrip(dpy);

	if (!seat || !vkm || !vpm) {
		fprintf(stderr, "compositor lacks virtual keyboard/pointer support\n");
		return 1;
	}

	ctx = xkb_context_new(0);
	keymap = xkb_keymap_new_from_names(ctx, &names, 0);
	keymap_str = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
	keymap_sz = strlen(keymap_str) + 1;

	fd = memfd_create("keymap", 0);
	if (fd < 0 || write(fd, keymap_str, keymap_sz) != (ssize_t)keymap_sz) {
		perror("keymap");
		return 1;
	}

	kbd = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(vkm, seat);
	zwp_virtual_keyboard_v1_keymap(kbd, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, keymap_sz);
	ptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(vpm, seat);
	wl_display_flush(dpy);

	/* r+ so that the FIFO never reports EOF when a writer goes away. */
	if (!(cmds = fopen(fifo, "r+"))) {
		perror(fifo);
		return 1;
	}

	/* Unbuffered, so that poll() sees every command not yet read. */
	setvbuf(cmds, NULL, _IONBF, 0);

	pfds[0].fd = wl_display_get_fd(dpy);
	pfds[0].events = POLLIN;
	pfds[1].fd = fileno(cmds);
	pfds[1].events = POLLIN;

	while (1) {
		char line[128];
		int a, b;

		wl_display_flush(dpy);

		if (poll(pfds, 2, -1) < 0)
			break;

		if ((pfds[0].revents & POLLIN) && wl_display_dispatch(dpy) == -1)
			break;

		if (!(pfds[1].revents & POLLIN) || !fgets(line, sizeof line, cmds))
			continue;

		if (sscanf(line, "key %d %d", &a, &b) == 2) {
			zwp_virtual_keyboard_v1_key(kbd, now_ms(), a, b);
		} else if (sscanf(line, "move %d %d", &a, &b) == 2) {
			zwlr_virtual_pointer_v1_motion_absolute(ptr, now_ms(),
								wl_fixed_from_int(a),
								wl_fixed_from_int(b),
								wl_fixed_from_int(OUTPUT_W),
								wl_fixed_from_int(OUTPUT_H));
			zwlr_virtual_pointer_v1_frame(ptr);
		} else if (sscanf(line, "button %d %d", &a, &b) == 2) {
			zwlr_virtual_pointer_v1_button(ptr, now_ms(), a, b);
			zwlr_virtual_pointer_v1_frame(ptr);
		} else {
			fprintf(stderr, "seat: bad command: %s", line);
		}

		wl_display_roundtrip(dpy);
	}

	return 0;
}
