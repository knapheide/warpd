#!/usr/bin/env bash
#
# Wayland tests for warpd, run in headless sway sessions (see README.md).
#
#   ./run.sh [name-substring...]
#
# Set WARPD to test another binary (default: ../../bin/warpd), KEEP=1 to keep
# each test's directory (logs, protocol traces).

set -u
. "$(dirname "$0")/lib.sh"

NR_PASS=0
NR_FAIL=0
FAILED=()

# check <description> <command...>
check()
{
	local desc=$1
	shift

	if "$@"; then
		echo "    ok    $desc"
	else
		echo "    FAIL  $desc"
		CURRENT_FAILED=1
	fi
}

eq() { [ "$1" = "$2" ] || { echo "          expected '$2', got '$1'"; return 1; }; }
ge() { [ "$1" -ge "$2" ] || { echo "          expected >= $2, got $1"; return 1; }; }
lt() { [ "$1" -lt "$2" ] || { echo "          expected < $2, got $1"; return 1; }; }

# The pointer moved during the drag (first and last drag motion differ).
dragged() { local x; x=($(drag_motion_x)); [ "${#x[@]}" -eq 2 ] && [ "${x[0]}" != "${x[1]}" ]; }

warning_printed() { grep -q "could not open a keyboard" "$T/warpd.log"; }

#
# Tests
#

# The basic case: pick up, move, drop. Before the evdev fallback, keys
# stopped reaching warpd once the client started a drag, and the session hung.
test_drag_and_drop()
{
	warpd_move 400 300
	warpd_start
	keys l:0.2 v l:0.3 v esc

	check "warpd exits" warpd_exited
	check "one drag" eq "$(client_count '^start_drag')" 1
	check "dropped" eq "$(client_count '^dnd drop')" 1
	check "pointer moved during the drag" dragged
	check "clicks still work" probe_click
}

# warpd's overlay surfaces must not take pointer input, or the drag focus
# flips between the client and warpd's cursor box on every move.
test_no_drag_focus_flicker()
{
	warpd_move 400 300
	warpd_start
	keys l:0.2 v l:0.3 v esc

	check "warpd exits" warpd_exited
	check "one drag enter" eq "$(client_count '^dnd enter')" 1
	check "one drag leave" eq "$(client_count '^dnd leave')" 1
}

# A key pressed right after the drag key must not be lost, even if the
# devices are slow to open.
test_move_immediately_after_drag_key()
{
	export FAKE_OPEN_DELAY_MS=150
	warpd_move 400 300
	warpd_start
	keys l:0.2 gap:0 v l:0.4 v esc

	check "warpd exits" warpd_exited
	check "dropped" eq "$(client_count '^dnd drop')" 1
	check "pointer moved during the drag" dragged
	unset FAKE_OPEN_DELAY_MS
}

test_two_drags()
{
	warpd_move 400 300
	warpd_start
	keys l:0.2 v l:0.2 v h:0.2 v j:0.2 v esc

	check "warpd exits" warpd_exited
	check "two drags" eq "$(client_count '^start_drag')" 2
	check "two drops" eq "$(client_count '^dnd drop')" 2
	check "clicks still work" probe_click
}

test_repeated_drag_key()
{
	warpd_move 400 300
	warpd_start
	keys l:0.2 gap:0 v l:0.2 gap:0 v gap:0 v l:0.2 v esc

	check "warpd exits" warpd_exited
	check "two drags" eq "$(client_count '^start_drag')" 2
	check "two drops" eq "$(client_count '^dnd drop')" 2
	check "clicks still work" probe_click
}

# Grid mode during a drag: keyboard focus doesn't arrive during a drag, so
# warpd must not wait for it, and the drag key must still drop afterwards.
test_grid_mode_mid_drag()
{
	warpd_move 400 300
	warpd_start
	keys l:0.2 v l:0.2 g u c l:0.2 v esc

	check "warpd exits" warpd_exited
	check "one drag" eq "$(client_count '^start_drag')" 1
	check "dropped" eq "$(client_count '^dnd drop')" 1
	check "clicks still work" probe_click
}

# Returning from grid mode used to forget the drag, so the next drag key
# pressed the button a second time. Sway then considered the button held
# forever and no click reached any window anymore, even after warpd exited.
test_no_stuck_button_after_mode_switch()
{
	warpd_move 400 300
	warpd_start
	keys l:0.2 v l:0.2 g c v l:0.2 v esc

	check "warpd exits" warpd_exited
	check "every press released" eq "$(warpd_buttons)" "1 0 1 0"
	check "clicks still work" probe_click
}

test_exit_during_drag()
{
	warpd_move 400 300
	warpd_start
	keys l:0.2 v l:0.2 g c esc

	check "warpd exits" warpd_exited
	check "dropped" eq "$(client_count '^dnd drop')" 1
	check "clicks still work" probe_click
}

# Holding the button without a drag-and-drop session: both wayland and evdev
# deliver keys, each must be handled once.
test_hold_without_dnd()
{
	warpd_move 50 50
	warpd_start
	keys l:0.2 gap:0 v l:0.25 v l:0.2 esc

	check "warpd exits" warpd_exited
	check "one press, one release" eq "$(warpd_buttons)" "1 0"
}

# Opening the devices must not delay startup.
test_startup_not_delayed_by_slow_devices()
{
	local t0 t1 i

	export FAKE_OPEN_DELAY_MS=300
	warpd_move 400 300
	t0=$(date +%s%N)
	WAYLAND_DEBUG=1 LD_PRELOAD=$B/fakeinput.so "$WARPD" --normal > "$T/warpd.log" 2>&1 &
	WARPD_PID=$!
	for i in $(seq 300); do
		grep -q 'wl_keyboard@[0-9]*\.enter' "$T/warpd.log" && break
		sleep 0.01
	done
	t1=$(date +%s%N)
	unset FAKE_OPEN_DELAY_MS

	check "keyboard focus within 300ms (4 devices taking 300ms each)" lt $(((t1 - t0) / 1000000)) 300
	keys esc
	check "warpd exits" warpd_exited
}

# Pressing the drag key while the devices are still being opened.
test_drag_while_devices_opening()
{
	export FAKE_OPEN_DELAY_MS=1500
	warpd_move 400 300
	warpd_start
	keys gap:0 l gap:0 v l:0.6 v esc
	unset FAKE_OPEN_DELAY_MS

	check "warpd exits" warpd_exited
	check "dropped" eq "$(client_count '^dnd drop')" 1
	check "clicks still work" probe_click
}

test_move_does_not_open_devices()
{
	warpd_move 400 300

	check "no device opened" eq "$(cat "$T/device-opens.log" 2> /dev/null | wc -l)" 0
}

# Pointer position discovery at startup, and clicks reaching the window under
# the pointer rather than warpd's cursor box.
test_click_after_start()
{
	local pos mark

	for pos in "400 300" "700 500"; do
		warpd_move $pos
		mark=$(wc -l < "$T/client.log")
		warpd_start
		keys m esc
		check "warpd exits ($pos)" warpd_exited
		check "click reaches the client ($pos)" \
			eq "$(tail -n +$((mark + 1)) "$T/client.log" | grep -c '^button 272 1')" 1
	done
}

# The oneshot right button opens context menus: warpd releases the keyboard
# before it clicks, so the menu opens in a window which has keyboard focus,
# like after a physical click, and isn't disturbed by warpd exiting
# afterwards. (Vivaldi on sway closed its menu when warpd exited after the
# click.)
test_oneshot_right_click_releases_keyboard_first()
{
	warpd_move 400 300
	warpd_start
	keys slash
	check "warpd exits" warpd_exited
	sleep 0.5

	check "keyboard focus back before the click" eq \
		"$(grep -E '^(keyboard (enter|leave)|button 273 1)' "$T/client.log" |
			grep -B1 '^button 273 1' | head -1)" "keyboard enter"
	check "menu opened" eq "$(client_count '^popup configure')" 1
	check "menu still open" eq "$(client_count '^popup done')" 0
	check "one press, one release" eq "$(warpd_buttons)" "1 0"
}

# The other oneshot buttons still wait for a second click.
test_oneshot_left_double_click()
{
	warpd_move 50 50
	warpd_start
	keys gap:0.1 n n
	check "warpd exits" warpd_exited

	check "two clicks" eq "$(warpd_buttons)" "1 0 1 0"
}

# Without readable keyboards warpd warns. (The drag then can't be ended from
# the keyboard: a known limitation.)
test_warning_without_keyboard()
{
	warpd_move 400 300
	warpd_start
	keys l:0.2 v l:0.2 v esc
	warpd_exited

	check "warning printed" warning_printed
}

#
# Runner
#

devices_for()
{
	case $1 in
	test_startup_not_delayed_by_slow_devices) echo 4 ;;
	test_warning_without_keyboard) echo 0 ;;
	*) echo 1 ;;
	esac
}

main()
{
	local tests t pattern selected

	if [ ! -x "$WARPD" ]; then
		echo "$WARPD not found, build warpd first (make)" >&2
		exit 2
	fi
	for t in sway python3; do
		command -v $t > /dev/null || { echo "$t is required" >&2; exit 2; }
	done
	make -s -C "$HERE" || exit 2

	tests=$(declare -F | awk '{print $3}' | grep '^test_')

	for t in $tests; do
		if [ $# -gt 0 ]; then
			selected=
			for pattern in "$@"; do
				[[ $t == *$pattern* ]] && selected=1
			done
			[ -n "$selected" ] || continue
		fi

		echo "${t#test_}"
		CURRENT_FAILED=
		session_start "$(devices_for "$t")" || { CURRENT_FAILED=1; }
		[ -z "$CURRENT_FAILED" ] && $t
		session_stop

		if [ -n "$CURRENT_FAILED" ]; then
			NR_FAIL=$((NR_FAIL + 1))
			FAILED+=("${t#test_}")
		else
			NR_PASS=$((NR_PASS + 1))
		fi
	done

	echo
	echo "$NR_PASS passed, $NR_FAIL failed"
	[ $NR_FAIL -eq 0 ] || { printf '  %s\n' "${FAILED[@]}"; exit 1; }
}

main "$@"
