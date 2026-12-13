#ifndef WARPD_EVDEV_H
#define WARPD_EVDEV_H

#include <stddef.h>
#include <stdint.h>

/*
 * Open every readable keyboard in /dev/input (non-blocking). Returns the
 * number of descriptors stored in fds. nr_denied receives the number of
 * devices which could not be opened due to insufficient permissions.
 */
size_t evdev_open_keyboards(int *fds, size_t max, int *nr_denied);

/* Drain all pending key events from fd, calling cb for each press/release. */
void evdev_read_keys(int fd, void (*cb)(uint8_t code, uint8_t pressed));

#endif
