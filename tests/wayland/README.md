# Wayland tests

End-to-end tests for warpd's Wayland backend. Each test starts a headless
sway session, a test client and fake input devices, drives warpd with
simulated key presses and checks what the client and warpd's protocol trace
show.

They cover dragging with warpd's drag mode while the application under the
pointer runs a drag-and-drop session (as browsers do when dragging tabs):
keys must keep reaching warpd, the drag must follow the pointer and be
droppable, and the session must stay usable afterwards. They also cover
oneshot clicks, e.g. that a right click opening a context menu happens after
warpd has released the keyboard.

## Running

Build warpd, then run the tests from anywhere:

    make DISABLE_X=1
    tests/wayland/run.sh

or

    make DISABLE_X=1 test-wayland

Run a subset by passing name substrings, e.g. `tests/wayland/run.sh drag`.
`WARPD=/path/to/warpd` tests another binary, `KEEP=1` keeps each test's
directory (sway, client and keyboard logs, warpd's `WAYLAND_DEBUG` trace).

A full run takes about a minute. Tests don't need root and don't touch the
running session: each one gets its own sway instance with a private
`XDG_RUNTIME_DIR`.

### Requirements

sway, python3, a C compiler, wayland-scanner, and the libwayland-client and
xkbcommon development files. With Nix:

    nix-shell -p sway python3 wayland wayland-scanner libxkbcommon pkg-config

### Firefox

`firefox.sh` drags a tab in a real Firefox (native Wayland) the same way.
It's slower and needs Firefox, so it isn't part of `run.sh`:

    FIREFOX=/path/to/firefox tests/wayland/firefox.sh

With grim installed it saves screenshots of the tab strip to
`./firefox-shots`.

## How it works

- `dragclient.c`: a window which starts a drag-and-drop session when the left
  button is pressed on it, like a browser's tab strip, and accepts drops. A
  right button press opens a popup with a grab, like a context menu. It logs
  pointer, keyboard, drag and popup events.
- `seat.c`: a virtual keyboard and pointer, so the headless seat has both, and
  the way tests send input through the compositor (commands on a FIFO).
- `keyboard.py`: plays a physical keyboard. Each key goes to the compositor
  (through `seat`) and to a fake evdev device, which is a FIFO written with
  `struct input_event` records. Like the kernel, it only writes to the device
  while something has it open.
- `fakeinput.c`: an `LD_PRELOAD` shim for warpd which redirects `/dev/input`
  to the test's FIFOs, makes them look like keyboards, hides sysfs, and can
  make device opens slow (`FAKE_OPEN_DELAY_MS`) or log them.
- After a test, a click with the seat's pointer checks that the session is
  still usable (`probe_click` in `lib.sh`).

`protocol/virtual-keyboard-unstable-v1.xml` is the virtual keyboard protocol
(MIT licensed, see its copyright notice).
