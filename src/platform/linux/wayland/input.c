/*
 * keyd - A key remapping daemon.
 *
 * © 2019 Raheman Vaiya (see also: LICENSE).
 */
#include <time.h>
#include <pthread.h>
#include "wayland.h"
#include "evdev.h"

static struct input_event input_queue[32];
static size_t input_queue_sz;

static uint8_t x_active_mods = 0;

static void noop() {}
struct keymap_entry keymap[256] = {0};

static void update_mods(uint8_t code, uint8_t pressed)
{
	const char *name = way_input_lookup_name(code, 0);

	if (!name)
		return;

	if (strstr(name, "Control") == name) {
		if (pressed)
			x_active_mods |= PLATFORM_MOD_CONTROL;
		else
			x_active_mods &= ~PLATFORM_MOD_CONTROL;
	}

	if (strstr(name, "Shift") == name) {
		if (pressed)
			x_active_mods |= PLATFORM_MOD_SHIFT;
		else
			x_active_mods &= ~PLATFORM_MOD_SHIFT;
	}

	if (strstr(name, "Super") == name) {
		if (pressed)
			x_active_mods |= PLATFORM_MOD_META;
		else
			x_active_mods &= ~PLATFORM_MOD_META;
	}

	if (strstr(name, "Alt") == name) {
		if (pressed)
			x_active_mods |= PLATFORM_MOD_ALT;
		else
			x_active_mods &= ~PLATFORM_MOD_ALT;
	}
}

static uint32_t input_queue_time[32];

/* Timestamp of the last wayland key event handed out by way_input_next_event(). */
static uint32_t last_event_time;
static int last_event_time_valid;

static void queue_key(uint8_t code, uint8_t pressed, uint32_t time)
{
	struct input_event *ev;

	if (input_queue_sz >= sizeof input_queue / sizeof input_queue[0])
		return;

	input_queue_time[input_queue_sz] = time;
	ev = &input_queue[input_queue_sz++];

	update_mods(code, pressed);

	ev->code = code;
	ev->pressed = pressed;
	ev->mods = x_active_mods;
}

/*
 * Evdev fallback for drags.
 *
 * Wayland has no global keyboard access, so warpd normally reads keys through
 * the keyboard focus of its own layer surface. If a client starts a
 * drag-and-drop session while warpd holds a mouse button down (e.g. dragging
 * a tab in Firefox), wlroots based compositors route keyboard input to the
 * drag grab, which discards it. warpd would never see the key that releases
 * the button, the drag would never end, and the seat would be stuck.
 *
 * To avoid this, keys are read directly from the evdev keyboard devices for
 * as long as warpd holds a button, and wl_keyboard key events are ignored in
 * the meantime so that no key is processed twice. Wayland key codes are evdev
 * codes, so events can be used as they are. The devices are not grabbed
 * (warpd's surface has keyboard focus anyway). This requires read access to
 * /dev/input/event* (usually membership in the 'input' group).
 *
 * Opening the devices can take a while, so they are opened in a background
 * thread as soon as an interactive mode starts, and kept open. They aren't
 * read while idle. When a button is pressed, the wayland key event which
 * triggered it marks the hand-off (by timestamp): later keys are taken from
 * evdev, and wayland events after it are ignored. If the devices are still
 * being opened at that point, we wait for them, and the hand-off happens
 * when they are ready instead, so keys pressed meanwhile still arrive over
 * wayland.
 */

#define MAX_EVDEV_DEVICES 32

/* Written by the opener thread, only read after evdev_wait(). */
static int evdev_fds[MAX_EVDEV_DEVICES];
static size_t nr_evdev_fds;
static int evdev_nr_denied;

static int evdev_initialized;
static int evdev_ready;
static pthread_t evdev_thread;

static int evdev_active;
static int evdev_stop_pending;
static uint32_t evdev_cutoff;

/*
 * Keys currently held according to evdev. When the button is released we
 * keep reading from evdev until these are released too, otherwise their
 * release (and possibly a late copy of the press, e.g. of the key which
 * ended the drag) would arrive over wayland and be processed a second time.
 */
static uint8_t evdev_down[256];
static int nr_evdev_down;

static uint32_t now_ms()
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void *evdev_open_thread(void *arg)
{
	nr_evdev_fds = evdev_open_keyboards(evdev_fds, MAX_EVDEV_DEVICES, &evdev_nr_denied);
	return NULL;
}

/* Start opening the devices in the background (once). */
static void init_evdev()
{
	if (evdev_initialized)
		return;

	evdev_initialized = 1;

	if (pthread_create(&evdev_thread, NULL, evdev_open_thread, NULL) != 0) {
		evdev_open_thread(NULL);
		evdev_ready = 1;
	}
}

/* Wait for the devices to be opened. Returns 1 if we had to wait. */
static int evdev_wait()
{
	init_evdev();

	if (evdev_ready)
		return 0;

	pthread_join(evdev_thread, NULL);
	evdev_ready = 1;
	return 1;
}

static void evdev_deactivate()
{
	evdev_active = 0;
	evdev_stop_pending = 0;
	nr_evdev_down = 0;
	memset(evdev_down, 0, sizeof evdev_down);
}

/* Whether a key event happened after the hand-off to evdev. */
static int after_cutoff(uint32_t time)
{
	return (int32_t)(time - evdev_cutoff) > 0;
}

static void queue_evdev_key(uint8_t code, uint8_t pressed, uint32_t time)
{
	/* Before the hand-off: handled over wayland. */
	if (!after_cutoff(time))
		return;

	if (pressed && !evdev_down[code])
		nr_evdev_down++;
	else if (!pressed && evdev_down[code])
		nr_evdev_down--;

	evdev_down[code] = pressed;
	queue_key(code, pressed, time);
}

static void evdev_read_all()
{
	size_t i;

	if (!evdev_active)
		return;

	for (i = 0; i < nr_evdev_fds; i++)
		evdev_read_keys(evdev_fds[i], queue_evdev_key);

	if (evdev_stop_pending && !nr_evdev_down)
		evdev_deactivate();
}

void way_evdev_start()
{
	static int warned = 0;
	uint32_t now = now_ms();
	int waited;
	size_t i, n;

	if (evdev_active) {
		evdev_stop_pending = 0;
		return;
	}

	waited = evdev_wait();

	if (!nr_evdev_fds) {
		if (!warned) {
			fprintf(stderr,
				"wayland: could not open a keyboard in /dev/input%s, "
				"keys may be lost while a drag (e.g. of a browser tab) is in progress\n",
				evdev_nr_denied ? " (permission denied, consider adding yourself to the 'input' group)" : "");
			warned = 1;
		}
		return;
	}

	/*
	 * Take everything after the key which triggered the button press from
	 * evdev. Fall back to the current time if there is no such key or its
	 * timestamp isn't comparable (e.g. a virtual keyboard), or if we had to
	 * wait for the devices (keys pressed while waiting aren't in evdev, they
	 * arrive over wayland).
	 */
	if (waited)
		evdev_cutoff = now_ms();
	else if (last_event_time_valid && (uint32_t)(now - last_event_time) < 5000)
		evdev_cutoff = last_event_time;
	else
		evdev_cutoff = now;

	/* Drop queued wayland events which evdev will deliver again. */
	for (i = 0, n = 0; i < input_queue_sz; i++) {
		if (after_cutoff(input_queue_time[i]))
			continue;
		input_queue[n] = input_queue[i];
		input_queue_time[n] = input_queue_time[i];
		n++;
	}
	input_queue_sz = n;

	evdev_active = 1;
	evdev_read_all();
}

void way_evdev_stop()
{
	if (!evdev_active)
		return;

	evdev_stop_pending = 1;
	evdev_read_all();
}


static void handle_key(void *data,
		       struct wl_keyboard *wl_keyboard,
		       uint32_t serial,
		       uint32_t time, uint32_t code, uint32_t state)
{
	/* Keys after the hand-off are read from evdev (see above). */
	if (evdev_active && after_cutoff(time))
		return;

	queue_key(code, state, time);
}

static void handle_keymap(void *data,
			  struct wl_keyboard *wl_keyboard,
			  uint32_t format, int32_t fd, uint32_t size)
{
	size_t i;
	char *buf;
	struct xkb_context *ctx;
	struct xkb_keymap *xkbmap;
	struct xkb_state *xkbstate;

	assert(format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1);

	buf = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	assert(buf);

	ctx = xkb_context_new(0);
	assert(ctx);

	xkbmap = xkb_keymap_new_from_string(ctx, buf, XKB_KEYMAP_FORMAT_TEXT_V1, 0);

	assert(xkbmap);
	xkbstate = xkb_state_new(xkbmap);
	assert(xkbstate);

	for (i = 0; i < 248; i++) {
		const xkb_keysym_t *syms;
		if (xkb_keymap_key_get_syms_by_level(xkbmap, i+8,
						     xkb_state_key_get_layout(xkbstate, i+8),
						     0, &syms)) {
			xkb_keysym_get_name(syms[0], keymap[i].name, sizeof keymap[i].name);
		}

		if (xkb_keymap_key_get_syms_by_level(xkbmap, i+8,
						     xkb_state_key_get_layout(xkbstate, i+8),
						     1,
						     &syms)) {
			xkb_keysym_get_name(syms[0], keymap[i].shifted_name, sizeof keymap[i].shifted_name);
		}
	}
	xkb_state_unref(xkbstate);
	xkb_keymap_unref(xkbmap);
	xkb_context_unref(ctx);
}

static int input_grabbed = 0;
static void handle_enter(void *data,
			 struct wl_keyboard *wl_keyboard,
			 uint32_t serial,
			 struct wl_surface *surface,
			 struct wl_array *keys)
{
	input_grabbed = 1;
}

static void handle_leave(void *data,
			 struct wl_keyboard *wl_keyboard,
			 uint32_t serial,
			 struct wl_surface *surface)
{
	input_grabbed = 0;
}


static struct wl_keyboard_listener wl_keyboard_listener = {
	.key = handle_key,
	.keymap = handle_keymap,
	.enter = handle_enter,
	.leave = handle_leave,
	.modifiers = noop,
	.repeat_info = noop,
};

static struct surface *input_surface = NULL;
/*
 * *Note*: Wayland does not allow for global input handlers.
 * Input events can only be captured by a focused window :(.
 */
void way_input_grab_keyboard()
{
	/* Before input is grabbed, see the evdev fallback above. */
	init_evdev();

	input_surface = create_surface(&screens[0], -1, -1, 1, 1, 1);

	wl_display_flush(wl.dpy);
	input_grabbed = 0;

	if (!evdev_active) {
		while (!input_grabbed)
			wl_display_dispatch(wl.dpy);
		return;
	}

	/*
	 * While a button is held a drag may be in progress, in which case the
	 * compositor withholds keyboard focus until the drag ends. Keys are
	 * coming from evdev, so don't wait for focus indefinitely.
	 */
	struct timespec start, now;
	struct pollfd pfd = { .fd = wl_display_get_fd(wl.dpy), .events = POLLIN };

	clock_gettime(CLOCK_MONOTONIC, &start);
	while (!input_grabbed) {
		long elapsed;

		wl_display_dispatch_pending(wl.dpy);
		wl_display_flush(wl.dpy);

		clock_gettime(CLOCK_MONOTONIC, &now);
		elapsed = (now.tv_sec - start.tv_sec) * 1000 +
			  (now.tv_nsec - start.tv_nsec) / 1000000;
		if (input_grabbed || elapsed >= 200)
			break;

		if (poll(&pfd, 1, 200 - elapsed) > 0)
			wl_display_dispatch(wl.dpy);
	}
}

void way_input_ungrab_keyboard()
{
	destroy_surface(input_surface);

	/* See way_input_grab_keyboard(), focus may never have arrived. */
	while (!input_grabbed && !evdev_active)
		wl_display_dispatch(wl.dpy);

	input_surface = NULL;
}


struct input_event *way_input_next_event(int timeout)
{
	static struct input_event ev;

	struct pollfd pfds[1 + MAX_EVDEV_DEVICES];
	size_t i;

	while (1) {
		size_t nfds = 1;

		wl_display_flush(wl.dpy);
		wl_display_dispatch_pending(wl.dpy);

		evdev_read_all();

		if (input_queue_sz) {
			input_queue_sz--;
			ev = input_queue[0];
			last_event_time = input_queue_time[0];
			last_event_time_valid = !evdev_active;
			memcpy(input_queue, input_queue+1, sizeof(struct input_event)*input_queue_sz);
			memmove(input_queue_time, input_queue_time+1, sizeof(input_queue_time[0])*input_queue_sz);

			return &ev;
		}

		pfds[0].fd = wl_display_get_fd(wl.dpy);
		pfds[0].events = POLLIN;
		for (i = 0; evdev_active && i < nr_evdev_fds; i++) {
			pfds[nfds].fd = evdev_fds[i];
			pfds[nfds].events = POLLIN;
			nfds++;
		}

		if (!poll(pfds, nfds, timeout ? timeout : -1))
			return NULL;

		/* Drop devices which have gone away (e.g. unplugged keyboards). */
		for (i = nfds - 1; i > 0; i--) {
			if (pfds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
				close(evdev_fds[i-1]);
				evdev_fds[i-1] = evdev_fds[--nr_evdev_fds];
			}
		}

		if (evdev_active && !nr_evdev_fds)
			evdev_deactivate();

		if (pfds[0].revents & POLLIN)
			wl_display_dispatch(wl.dpy);
	}
}

void init_input()
{
	wl_keyboard_add_listener(wl_seat_get_keyboard(wl.seat), &wl_keyboard_listener, NULL);
}
