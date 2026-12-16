/*
 * LD_PRELOAD shim which lets the tests feed warpd's evdev fallback without
 * root and without touching the real /dev/input:
 *
 * - /dev/input is redirected to $FAKE_INPUT_DIR, which holds FIFOs standing
 *   in for evdev devices (the tests write struct input_event records to them).
 * - EVIOCGBIT on a FIFO reports every capability, i.e. a keyboard.
 * - /sys/class/input is hidden, so warpd falls back to opening and checking
 *   each device instead of trusting the real machine's sysfs.
 * - $FAKE_OPEN_DELAY_MS delays each device open (some real devices are slow
 *   to open).
 * - Each device open is appended to $FAKE_INPUT_LOG, if set.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <linux/input.h>

#define DEV_INPUT "/dev/input"
#define SYS_INPUT "/sys/class/input/"

static const char *redirect(const char *path, char *buf, size_t sz)
{
	const char *dir = getenv("FAKE_INPUT_DIR");
	size_t n = strlen(DEV_INPUT);

	if (!dir || strncmp(path, DEV_INPUT, n) || (path[n] && path[n] != '/'))
		return path;

	snprintf(buf, sz, "%s%s", dir, path + n);
	return buf;
}

static int is_device(const char *path)
{
	return !strncmp(path, DEV_INPUT "/event", strlen(DEV_INPUT "/event"));
}

static void before_device_open(const char *path)
{
	const char *delay = getenv("FAKE_OPEN_DELAY_MS");
	const char *log = getenv("FAKE_INPUT_LOG");

	if (delay)
		usleep(atoi(delay) * 1000);

	if (log) {
		FILE *fh = fopen(log, "a");
		if (fh) {
			fprintf(fh, "%s\n", path);
			fclose(fh);
		}
	}
}

static int do_open(const char *sym, const char *path, int flags, int mode)
{
	int (*real)(const char *, int, ...) = dlsym(RTLD_NEXT, sym);
	char buf[4096];

	if (is_device(path))
		before_device_open(path);

	return real(redirect(path, buf, sizeof buf), flags, mode);
}

int open(const char *path, int flags, ...)
{
	va_list ap;
	int mode;

	va_start(ap, flags);
	mode = va_arg(ap, int);
	va_end(ap);

	return do_open("open", path, flags, mode);
}

int open64(const char *path, int flags, ...)
{
	va_list ap;
	int mode;

	va_start(ap, flags);
	mode = va_arg(ap, int);
	va_end(ap);

	return do_open("open64", path, flags, mode);
}

DIR *opendir(const char *path)
{
	DIR *(*real)(const char *) = dlsym(RTLD_NEXT, "opendir");
	char buf[4096];

	return real(redirect(path, buf, sizeof buf));
}

FILE *fopen(const char *path, const char *mode)
{
	FILE *(*real)(const char *, const char *) = dlsym(RTLD_NEXT, "fopen");

	if (!strncmp(path, SYS_INPUT, strlen(SYS_INPUT))) {
		errno = ENOENT;
		return NULL;
	}

	return real(path, mode);
}

int ioctl(int fd, unsigned long req, ...)
{
	int (*real)(int, unsigned long, ...) = dlsym(RTLD_NEXT, "ioctl");
	struct stat st;
	va_list ap;
	void *arg;

	va_start(ap, req);
	arg = va_arg(ap, void *);
	va_end(ap);

	/* EVIOCGBIT(ev, len) on a FIFO: report every bit set. */
	if (_IOC_TYPE(req) == 'E' && (_IOC_NR(req) & ~EV_MAX) == 0x20 &&
	    fstat(fd, &st) == 0 && S_ISFIFO(st.st_mode)) {
		memset(arg, 0xff, _IOC_SIZE(req));
		return 0;
	}

	return real(fd, req, arg);
}
