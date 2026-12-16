# Helpers for run.sh: each test runs in its own headless sway session.
#
# Nothing here touches the user's session: the compositor gets a private
# XDG_RUNTIME_DIR, and WAYLAND_DISPLAY/SWAYSOCK are replaced.

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
B=$HERE/build
WARPD_PID=
WARPD=${WARPD:-$ROOT/bin/warpd}

# Start sway, the seat helper and the test client.
#
#   session_start [nr_devices] [client]
#
# nr_devices fake evdev keyboards are created (default 1, 0 for none). client
# is 0 to start without the test client.
session_start()
{
	local nr_devices=${1:-1} client=${2:-1} i

	T=$(mktemp -d "${TMPDIR:-/tmp}/warpd-test.XXXXXX")
	PIDS=()

	unset WAYLAND_DISPLAY WAYLAND_SOCKET SWAYSOCK I3SOCK DISPLAY
	export XDG_RUNTIME_DIR=$T/run
	mkdir -m 700 "$XDG_RUNTIME_DIR"
	export WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman

	printf '%s\n' \
		'xwayland disable' \
		'output HEADLESS-1 resolution 1280x720' \
		'default_border none' > "$T/sway.cfg"

	sway -c "$T/sway.cfg" > "$T/sway.log" 2>&1 &
	PIDS+=($!)

	for i in $(seq 100); do
		ls "$XDG_RUNTIME_DIR"/wayland-? > /dev/null 2>&1 && break
		sleep 0.05
	done
	export WAYLAND_DISPLAY=$(basename "$(ls "$XDG_RUNTIME_DIR"/wayland-? 2> /dev/null | head -1)")
	if [ -z "$WAYLAND_DISPLAY" ]; then
		echo "sway failed to start:" >&2
		cat "$T/sway.log" >&2
		return 1
	fi

	export SEAT_FIFO=$T/seat.fifo
	mkfifo "$SEAT_FIFO"
	"$B/seat" > "$T/seat.log" 2>&1 &
	PIDS+=($!)
	sleep 0.5

	export FAKE_INPUT_DIR=$T/input FAKE_INPUT_LOG=$T/device-opens.log
	mkdir "$FAKE_INPUT_DIR"
	for ((i = 0; i < nr_devices; i++)); do
		mkfifo "$FAKE_INPUT_DIR/event$i"
	done

	if [ "$client" = 1 ]; then
		"$B/dragclient" 2> "$T/client.log" &
		PIDS+=($!)
		sleep 1
	fi
}

session_stop()
{
	[ -n "${WARPD_PID:-}" ] && kill "$WARPD_PID" 2> /dev/null
	kill "${PIDS[@]}" 2> /dev/null
	wait 2> /dev/null
	WARPD_PID=

	if [ -n "${KEEP:-}" ]; then
		echo "    (kept $T)"
	else
		rm -rf "$T"
	fi
}

# warpd --move, through the shim (so device opens are logged).
warpd_move()
{
	LD_PRELOAD=$B/fakeinput.so "$WARPD" --move "$1 $2"
	sleep 0.3
}

# Start warpd in normal mode with a protocol trace in $T/warpd.log.
warpd_start()
{
	WAYLAND_DEBUG=1 LD_PRELOAD=$B/fakeinput.so "$WARPD" "$@" --normal > "$T/warpd.log" 2>&1 &
	WARPD_PID=$!
	sleep 0.7
}

# Wait for warpd to exit. Fails (and kills it) if it is still running.
warpd_exited()
{
	local i

	for i in $(seq 20); do
		kill -0 "$WARPD_PID" 2> /dev/null || { WARPD_PID=; return 0; }
		sleep 0.1
	done

	kill "$WARPD_PID" 2> /dev/null
	wait "$WARPD_PID" 2> /dev/null
	WARPD_PID=
	return 1
}

# Play keys (see keyboard.py) to the compositor and the first fake device.
keys()
{
	local dev=$FAKE_INPUT_DIR/event0

	[ -p "$dev" ] || dev=-
	python3 "$HERE/keyboard.py" "$dev" "$@" 2>> "$T/keyboard.log"
}

seat()
{
	echo "$*" > "$SEAT_FIFO"
}

# Number of client log lines matching an extended regex.
client_count()
{
	grep -cE "$1" "$T/client.log"
}

# x coordinates of the first and last drag motion events seen by the client.
drag_motion_x()
{
	grep '^dnd motion' "$T/client.log" | sed -n '1p;$p' | cut -d' ' -f3 | tr '\n' ' '
}

# Buttons warpd sent through its virtual pointer, e.g. "1 0" for a press and
# a release.
warpd_buttons()
{
	grep -oE 'zwlr_virtual_pointer_v1@[0-9]+\.button\([^)]*\)' "$T/warpd.log" |
		grep -oE '[01]\)$' | tr -d ')' | tr '\n' ' ' | sed 's/ $//'
}

# Click on the client with the seat's pointer and check that the click
# arrives, i.e. that the session is still usable.
probe_click()
{
	local mark

	mark=$(wc -l < "$T/client.log")
	seat move 500 400
	seat button 272 1
	seat button 272 0
	sleep 0.3
	tail -n +"$((mark + 1))" "$T/client.log" | grep -q '^button 272 1'
}
