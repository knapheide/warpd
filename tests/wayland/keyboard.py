#!/usr/bin/env python3
"""
Plays a physical keyboard: every key goes both to the fake evdev device (a
FIFO, see fakeinput.c) and, a moment later, to the compositor through the
seat helper's virtual keyboard, the way a real key reaches the kernel's evdev
readers and libinput.

The kernel only delivers evdev events to readers which have the device open
at that time, so events are only written to the FIFO while some process has
it open. Timestamps use CLOCK_MONOTONIC, which warpd requests via
EVIOCSCLOCKID (the FIFO ignores that ioctl).

usage: keyboard.py <fifo|-> <action>...

  KEY          tap KEY (held for 30ms)
  KEY:SECONDS  hold KEY for SECONDS
  gap:SECONDS  pause after the next key (default 0.25)
  sleep:SECONDS
  shot:NAME    screenshot to $SHOTDIR/NAME.png (needs grim)

A fifo of - plays the keyboard to the compositor only.
"""
import os
import struct
import subprocess
import sys
import time

CODES = {
    'esc': 1, 'u': 22, 'g': 34, 'h': 35, 'j': 36, 'k': 37, 'l': 38,
    'c': 46, 'v': 47, 'n': 49, 'm': 50, 'period': 52, 'slash': 53,
}

EVENT = struct.Struct('llHHi')  # struct input_event on 64-bit Linux
EV_SYN, EV_KEY = 0, 1


def log(msg):
    print('[keyboard] ' + msg, file=sys.stderr, flush=True)


class Evdev:
    def __init__(self, path):
        self.path = os.path.realpath(path)
        self.fd = os.open(self.path, os.O_RDWR | os.O_NONBLOCK)
        self.st = os.stat(self.path)

    def has_reader(self):
        me = os.getpid()
        for pid in os.listdir('/proc'):
            if not pid.isdigit() or int(pid) == me:
                continue
            try:
                for fd in os.listdir('/proc/%s/fd' % pid):
                    link = '/proc/%s/fd/%s' % (pid, fd)
                    try:
                        if os.readlink(link) == self.path and \
                           os.path.samestat(os.stat(link), self.st):
                            return True
                    except OSError:
                        pass
            except OSError:
                pass
        return False

    def key(self, code, value):
        if not self.has_reader():
            return
        t = time.clock_gettime(time.CLOCK_MONOTONIC)
        sec, usec = int(t), int((t % 1) * 1e6)
        os.write(self.fd, EVENT.pack(sec, usec, EV_KEY, code, value) +
                 EVENT.pack(sec, usec, EV_SYN, 0, 0))


def main():
    evdev = None if sys.argv[1] == '-' else Evdev(sys.argv[1])
    seat = open(os.environ['SEAT_FIFO'], 'w')

    def compositor_key(code, value):
        seat.write('key %d %d\n' % (code, value))
        seat.flush()

    gap = 0.25
    for action in sys.argv[2:]:
        if action.startswith('gap:'):
            gap = float(action[4:])
            continue
        if action.startswith('sleep:'):
            time.sleep(float(action[6:]))
            continue
        if action.startswith('shot:'):
            subprocess.run(['grim', os.path.join(os.environ.get('SHOTDIR', '.'),
                                                 action[5:] + '.png')])
            continue

        name, hold = action, 0.03
        if ':' in action:
            name, hold = action.split(':')
            hold = float(hold)
        code = CODES[name]

        for value, pause in ((1, hold), (0, 0)):
            if evdev:
                evdev.key(code, value)
            time.sleep(0.005)  # the compositor sees it a moment later
            compositor_key(code, value)
            time.sleep(pause)

        log(name)
        time.sleep(gap)
        gap = 0.25


if __name__ == '__main__':
    main()
