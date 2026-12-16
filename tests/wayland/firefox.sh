#!/usr/bin/env bash
#
# Optional end-to-end test with a real browser: drag a Firefox tab along the
# tab strip with warpd, in a headless sway session.
#
#   ./firefox.sh
#
# Set FIREFOX to the firefox binary (default: firefox in PATH). If grim is
# installed, screenshots of the tab strip during and after the drag are saved
# to $OUT (default: ./firefox-shots).

set -u
. "$(dirname "$0")/lib.sh"

FIREFOX=${FIREFOX:-firefox}
OUT=${OUT:-$PWD/firefox-shots}
FAILED=

check()
{
	local desc=$1
	shift
	if "$@"; then echo "    ok    $desc"; else echo "    FAIL  $desc"; FAILED=1; fi
}

command -v "$FIREFOX" > /dev/null || { echo "firefox not found (set FIREFOX)" >&2; exit 2; }
[ -x "$WARPD" ] || { echo "$WARPD not found, build warpd first (make)" >&2; exit 2; }
make -s -C "$HERE" || exit 2

session_start 1 0 || exit 1
trap session_stop EXIT

mkdir -p "$T/profile"
cat > "$T/profile/user.js" << 'PREFS'
user_pref("browser.shell.checkDefaultBrowser", false);
user_pref("browser.startup.homepage_override.mstone", "ignore");
user_pref("browser.aboutwelcome.enabled", false);
user_pref("browser.preonboarding.enabled", false);
user_pref("browser.sessionstore.resume_from_crash", false);
user_pref("browser.tabs.warnOnClose", false);
user_pref("datareporting.policy.dataSubmissionEnabled", false);
user_pref("datareporting.policy.dataSubmissionPolicyBypassNotification", true);
user_pref("toolkit.telemetry.reportingpolicy.firstRun", false);
user_pref("termsofuse.bypassNotification", true);
user_pref("termsofuse.acceptedVersion", 999);
user_pref("termsofuse.acceptedDate", "1700000000000");
user_pref("sidebar.revamp", false);
user_pref("sidebar.verticalTabs", false);
user_pref("app.update.enabled", false);
PREFS

for t in Alpha Beta Gamma; do
	echo "<title>$t</title><body style='font:80px sans-serif'>$t</body>" > "$T/$t.html"
done

echo "starting firefox"
WAYLAND_DEBUG=1 MOZ_ENABLE_WAYLAND=1 "$FIREFOX" --no-remote --profile "$T/profile" \
	"file://$T/Alpha.html" "file://$T/Beta.html" "file://$T/Gamma.html" > "$T/firefox.log" 2>&1 &
PIDS+=($!)

for i in $(seq 60); do
	grep -q 'xdg_toplevel@[0-9]*\.configure' "$T/firefox.log" && break
	sleep 0.5
done
sleep 5

shot()
{
	command -v grim > /dev/null && mkdir -p "$OUT" && grim -g "0,0 1280x50" "$OUT/$1.png"
}

# The first tab is at the left of the tab strip (y ~ 22 at 1280x720).
warpd_move 120 22
warpd_start
SHOTDIR=$OUT keys l gap:0 v l:0.4 sleep:0.2 v sleep:0.5 esc &
KEYS=$!
sleep 1.0
shot during-drag
wait $KEYS
sleep 0.5
shot after-drop

echo "firefox_tab_drag"
check "warpd exits" warpd_exited
check "firefox started a drag" grep -q 'wl_data_device@[0-9]*\.start_drag' "$T/firefox.log"
check "drop delivered to firefox" grep -q 'wl_data_device@[0-9]*\.drop()' "$T/firefox.log"
command -v grim > /dev/null && echo "    screenshots: $OUT"

[ -z "$FAILED" ]
