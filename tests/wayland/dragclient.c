/*
 * Test client: a toplevel window which, like a browser's tab strip, starts a
 * drag-and-drop session (wl_data_device.start_drag) when the left button is
 * pressed on it, and accepts drops onto itself.
 *
 * Everything relevant is logged to stderr, one event per line, for the test
 * scripts to check.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <wayland-client.h>
#include "xdg-shell.h"

#define BTN_LEFT 272

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct wl_data_device_manager *ddm;
static struct xdg_wm_base *wm;
static struct wl_surface *surface;
static struct wl_data_device *data_device;
static struct wl_data_offer *current_offer;
static struct wl_buffer *buffer;
static const int width = 800, height = 600;

static void noop() {}

/* Drag source */

static void source_send(void *data, struct wl_data_source *src, const char *mime, int fd)
{
	if (write(fd, "tab", 3) < 0)
		perror("write");
	close(fd);
}

static void source_drop_performed(void *data, struct wl_data_source *src)
{
	fprintf(stderr, "source dnd_drop_performed\n");
}

static void source_finished(void *data, struct wl_data_source *src)
{
	fprintf(stderr, "source dnd_finished\n");
}

static void source_cancelled(void *data, struct wl_data_source *src)
{
	fprintf(stderr, "source cancelled\n");
	wl_data_source_destroy(src);
}

static const struct wl_data_source_listener source_listener = {
	.target = noop,
	.send = source_send,
	.cancelled = source_cancelled,
	.dnd_drop_performed = source_drop_performed,
	.dnd_finished = source_finished,
	.action = noop,
};

/* Drop target */

static const struct wl_data_offer_listener offer_listener = {
	.offer = noop,
	.source_actions = noop,
	.action = noop,
};

static void dd_data_offer(void *data, struct wl_data_device *dev, struct wl_data_offer *offer)
{
	wl_data_offer_add_listener(offer, &offer_listener, NULL);
}

static void dd_enter(void *data, struct wl_data_device *dev, uint32_t serial,
		     struct wl_surface *s, wl_fixed_t x, wl_fixed_t y,
		     struct wl_data_offer *offer)
{
	fprintf(stderr, "dnd enter %d %d\n", wl_fixed_to_int(x), wl_fixed_to_int(y));
	current_offer = offer;
	wl_data_offer_accept(offer, serial, "text/x-test-tab");
	wl_data_offer_set_actions(offer, WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE,
				  WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE);
}

static void dd_leave(void *data, struct wl_data_device *dev)
{
	fprintf(stderr, "dnd leave\n");
}

static void dd_motion(void *data, struct wl_data_device *dev, uint32_t time,
		      wl_fixed_t x, wl_fixed_t y)
{
	fprintf(stderr, "dnd motion %d %d\n", wl_fixed_to_int(x), wl_fixed_to_int(y));
}

static void dd_drop(void *data, struct wl_data_device *dev)
{
	fprintf(stderr, "dnd drop\n");
	if (current_offer) {
		wl_data_offer_finish(current_offer);
		wl_data_offer_destroy(current_offer);
		current_offer = NULL;
	}
}

static const struct wl_data_device_listener dd_listener = {
	.data_offer = dd_data_offer,
	.enter = dd_enter,
	.leave = dd_leave,
	.motion = dd_motion,
	.drop = dd_drop,
	.selection = noop,
};

/* Pointer */

static void pointer_enter(void *data, struct wl_pointer *p, uint32_t serial,
			  struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{
	fprintf(stderr, "pointer enter %d %d\n", wl_fixed_to_int(x), wl_fixed_to_int(y));
}

static void pointer_button(void *data, struct wl_pointer *p, uint32_t serial,
			   uint32_t time, uint32_t button, uint32_t state)
{
	fprintf(stderr, "button %u %u\n", button, state);

	if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_PRESSED) {
		struct wl_data_source *src = wl_data_device_manager_create_data_source(ddm);

		wl_data_source_add_listener(src, &source_listener, NULL);
		wl_data_source_offer(src, "text/x-test-tab");
		wl_data_source_set_actions(src, WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE);
		wl_data_device_start_drag(data_device, src, surface, NULL, serial);
		fprintf(stderr, "start_drag\n");
	}
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_enter,
	.leave = noop,
	.motion = noop,
	.button = pointer_button,
	.axis = noop,
	.frame = noop,
	.axis_source = noop,
	.axis_stop = noop,
	.axis_discrete = noop,
};

/* Keyboard */

static void keyboard_enter(void *data, struct wl_keyboard *k, uint32_t serial,
			   struct wl_surface *s, struct wl_array *keys)
{
	fprintf(stderr, "keyboard enter\n");
}

static void keyboard_leave(void *data, struct wl_keyboard *k, uint32_t serial,
			   struct wl_surface *s)
{
	fprintf(stderr, "keyboard leave\n");
}

static void keyboard_key(void *data, struct wl_keyboard *k, uint32_t serial,
			 uint32_t time, uint32_t key, uint32_t state)
{
	fprintf(stderr, "key %u %u\n", key, state);
}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = noop,
	.enter = keyboard_enter,
	.leave = keyboard_leave,
	.key = keyboard_key,
	.modifiers = noop,
	.repeat_info = noop,
};

/* Shell */

static void wm_ping(void *data, struct xdg_wm_base *w, uint32_t serial)
{
	xdg_wm_base_pong(w, serial);
}

static const struct xdg_wm_base_listener wm_listener = { .ping = wm_ping };

static void xdg_surface_configure(void *data, struct xdg_surface *xs, uint32_t serial)
{
	xdg_surface_ack_configure(xs, serial);
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_commit(surface);
}

static const struct xdg_surface_listener xdg_surface_listener = {
	.configure = xdg_surface_configure,
};

static void registry_global(void *data, struct wl_registry *r, uint32_t name,
			    const char *iface, uint32_t version)
{
	if (!strcmp(iface, "wl_compositor"))
		compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, "wl_shm"))
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, "wl_seat"))
		seat = wl_registry_bind(r, name, &wl_seat_interface, 5);
	else if (!strcmp(iface, "wl_data_device_manager"))
		ddm = wl_registry_bind(r, name, &wl_data_device_manager_interface, 3);
	else if (!strcmp(iface, "xdg_wm_base"))
		wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = noop,
};

int main()
{
	struct wl_display *dpy;
	struct wl_shm_pool *pool;
	struct xdg_surface *xs;
	struct xdg_toplevel *toplevel;
	uint32_t *pixels;
	int fd, i;

	setvbuf(stderr, NULL, _IOLBF, 0);

	if (!(dpy = wl_display_connect(NULL))) {
		fprintf(stderr, "cannot connect to wayland display\n");
		return 1;
	}

	wl_registry_add_listener(wl_display_get_registry(dpy), &registry_listener, NULL);
	wl_display_roundtrip(dpy);

	if (!compositor || !shm || !seat || !ddm || !wm) {
		fprintf(stderr, "missing wayland globals\n");
		return 1;
	}

	xdg_wm_base_add_listener(wm, &wm_listener, NULL);
	wl_pointer_add_listener(wl_seat_get_pointer(seat), &pointer_listener, NULL);
	wl_keyboard_add_listener(wl_seat_get_keyboard(seat), &keyboard_listener, NULL);
	data_device = wl_data_device_manager_get_data_device(ddm, seat);
	wl_data_device_add_listener(data_device, &dd_listener, NULL);

	fd = memfd_create("buffer", 0);
	if (fd < 0 || ftruncate(fd, width * height * 4) < 0) {
		perror("buffer");
		return 1;
	}
	pixels = mmap(NULL, width * height * 4, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	for (i = 0; i < width * height; i++)
		pixels[i] = 0xff336699;
	pool = wl_shm_create_pool(shm, fd, width * height * 4);
	buffer = wl_shm_pool_create_buffer(pool, 0, width, height, width * 4, WL_SHM_FORMAT_ARGB8888);

	surface = wl_compositor_create_surface(compositor);
	xs = xdg_wm_base_get_xdg_surface(wm, surface);
	xdg_surface_add_listener(xs, &xdg_surface_listener, NULL);
	toplevel = xdg_surface_get_toplevel(xs);
	xdg_toplevel_set_title(toplevel, "dragclient");
	wl_surface_commit(surface);

	while (wl_display_dispatch(dpy) != -1)
		;

	return 0;
}
