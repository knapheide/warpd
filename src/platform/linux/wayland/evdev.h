#ifndef WARPD_EVDEV_H
#define WARPD_EVDEV_H

#include <stddef.h>
#include <stdint.h>

/*
 * Open every readable keyboard in /dev/input (non-blocking, with
 * CLOCK_MONOTONIC timestamps). Returns the
 * number of descriptors stored in fds. nr_denied receives the number of
 * devices which could not be opened due to insufficient permissions.
 */
size_t evdev_open_keyboards(int *fds, size_t max, int *nr_denied);

/*
 * Drain all pending key events from fd, calling cb for each press/release.
 * time is in milliseconds (CLOCK_MONOTONIC, truncated to 32 bits, like
 * wayland key timestamps).
 */
void evdev_read_keys(int fd, void (*cb)(uint8_t code, uint8_t pressed, uint32_t time));

#endif
