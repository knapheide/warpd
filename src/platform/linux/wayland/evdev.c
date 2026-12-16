/*
 * warpd - A modal keyboard-driven pointing system.
 *
 * Minimal evdev keyboard reader, kept separate from the rest of the wayland
 * code because <linux/input.h> defines a struct input_event which clashes
 * with warpd's own.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/ioctl.h>
#include <linux/input.h>

#include "evdev.h"

#define test_bit(bit, array) ((array)[(bit) / 8] & (1 << ((bit) % 8)))

static int is_keyboard(int fd)
{
	uint8_t evbits[(EV_MAX + 7) / 8] = {0};
	uint8_t keybits[(KEY_MAX + 7) / 8] = {0};

	if (ioctl(fd, EVIOCGBIT(0, sizeof evbits), evbits) < 0 ||
	    !test_bit(EV_KEY, evbits))
		return 0;

	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keybits), keybits) < 0)
		return 0;

	return test_bit(KEY_A, keybits) && test_bit(KEY_ESC, keybits);
}

/*
 * Check the key capabilities exported in sysfs, so that devices which aren't
 * keyboards don't have to be opened (opening some devices is slow). Returns
 * -1 if the information isn't available.
 */
static int sysfs_is_keyboard(const char *name)
{
	char path[300];
	char buf[1024];
	char *last;
	unsigned long bits;
	FILE *fh;

	snprintf(path, sizeof path, "/sys/class/input/%s/device/capabilities/key", name);
	if (!(fh = fopen(path, "r")))
		return -1;

	if (!fgets(buf, sizeof buf, fh)) {
		fclose(fh);
		return -1;
	}
	fclose(fh);

	/* Space separated hex words, most significant first. */
	buf[strcspn(buf, "\n")] = 0;
	last = strrchr(buf, ' ');
	last = last ? last + 1 : buf;
	bits = strtoul(last, NULL, 16);

	return (bits & (1UL << KEY_A)) && (bits & (1UL << KEY_ESC));
}

size_t evdev_open_keyboards(int *fds, size_t max, int *nr_denied)
{
	size_t n = 0;
	DIR *dir;
	struct dirent *ent;

	*nr_denied = 0;

	if (!(dir = opendir("/dev/input")))
		return 0;

	while ((ent = readdir(dir)) && n < max) {
		char path[300];
		int fd;

		if (strncmp(ent->d_name, "event", 5))
			continue;

		if (sysfs_is_keyboard(ent->d_name) == 0)
			continue;

		snprintf(path, sizeof path, "/dev/input/%s", ent->d_name);
		fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) {
			if (errno == EACCES || errno == EPERM)
				(*nr_denied)++;
			continue;
		}

		if (is_keyboard(fd)) {
			/*
			 * Use the clock wayland key timestamps are based on
			 * (libinput uses CLOCK_MONOTONIC), so the two can be
			 * compared.
			 */
			int clk = CLOCK_MONOTONIC;
			ioctl(fd, EVIOCSCLOCKID, &clk);

			fds[n++] = fd;
		} else {
			close(fd);
		}
	}

	closedir(dir);
	return n;
}

#ifndef input_event_sec
#define input_event_sec time.tv_sec
#define input_event_usec time.tv_usec
#endif

void evdev_read_keys(int fd, void (*cb)(uint8_t code, uint8_t pressed, uint32_t time))
{
	struct input_event ev[64];
	ssize_t n;
	size_t i;

	while ((n = read(fd, ev, sizeof ev)) > 0) {
		for (i = 0; i < (size_t)n / sizeof ev[0]; i++) {
			/* Skip autorepeat: wayland clients don't receive it either. */
			if (ev[i].type == EV_KEY && ev[i].code < 256 && ev[i].value != 2)
				cb(ev[i].code, ev[i].value,
				   (uint32_t)(ev[i].input_event_sec * 1000 +
					      ev[i].input_event_usec / 1000));
		}
	}
}
