#!/usr/bin/env bash
# iOS simulator smoke run (macOS with Xcode only).
#
#   tools/mobile/ios_smoke.sh <app> <bundle-id> <mode>      mode: hello | smoke | game
#
# Creates its own simulator device "widgetbox-test" (newest available iOS runtime, newest iPhone
# device type), boots it, installs <app> (a .app directory built for iphonesimulator), launches it
# with its console attached (a launch that never starts the app is retried, up to 3 times) and
# waits for its log markers, in the console output or, as a
# fallback, in the device's unified log (simctl spawn <udid> log stream, filtered to the app's
# process). On exit it shuts down and deletes ONLY the device it created, identified by UDID, and
# reports whether that worked. Other simulators are never listed for action, shut down, erased or
# deleted.
#
#   hello   waits for "wb::App: first frame".
#   smoke   drives widgetbox_mobile_smoke (tests/mobile/smoke_app.cpp): "WB_SMOKE frames=10", the
#           system settings at startup ("WB_SMOKE settings text-scale=1.00 reduced-motion=0
#           appearance=..." on the new device: Dynamic Type Large, reduced motion off) and
#           "WB_SMOKE dock-ready" (its dock space laid out), "WB_SMOKE textedit-ready" (its
#           TextEdit laid out and painted), "WB_SMOKE code-ready" (its Lua TextEdit painted with
#           the code module's highlighting), then
#           launches Settings (the app is suspended: "lifecycle=DidEnterBackground suspended=1"),
#           then relaunches the app ("frame-after-resume"), then terminates it. With
#           WB_SMOKE_EXTENDED=1 (run.cmake -DEXTENDED=ON; CI only on a manual round) the extended
#           steps follow: idle (the app again, with --wb-smoke-idle: its frame count at rest,
#           "idle-rest frames=<n>", then 5 s with no frame drawn: no "idle-frame" line). simctl
#           has no tap driver (simctl io records the screen; it injects no input), so the
#           Android script's tap and its "idle-input" and "idle-redrawn" markers are not checked
#           here. Then the system picker (the app again, with --wb-smoke-picker: it presents
#           an Open document picker, "picker-presented=1", and after 1 s cancels it itself
#           through the native module's test hook, "picker-cancelled=1"; picking a real file and
#           writing to it is a manual per-release step). Then VoiceOver's elements (the app
#           again, with --wb-smoke-a11y: it forces the screen reader on through its test hook
#           and, two frames after its accessibility tree exists, reads SDL's view's real
#           accessibilityElements back: "a11y-elements=<n> first="<label>" tap=<0|1>"; the step
#           requires n >= 3 and tap=1, an element labelled "Tap"). Without it the script says the
#           extended steps were skipped.
#   game    runs widgetbox_game_ui (examples/game_ui) with WB_GAME_UI_ARGS="--headless --tour
#           --exit" (SIMCTL_CHILD_ passes it into the simulator; iOS launches apps without
#           arguments, so the app reads its flags from there): its headless tour, the context
#           painting into draw data with no GPU (the iOS CI is headless; the iOS build has no
#           Vulkan), "game-ui-ready renderer=headless", each "game-tour <step>" line of the headless
#           tour (no lifecycle or resize step: no window) and "game-ui-exit code=0".
#           "game-ui-check-failed", "game-ui-exit code=<n != 0>" or a .wbtheme diagnostic fails the
#           run at once.
#
# WB_IOS_SMOKE_HEADLESS=1 launches the apps with WIDGETBOX_APP_HEADLESS=1 (SIMCTL_CHILD_ passes it
# into the simulator): the App's headless mode, which runs the UIKit window, layout, painting into
# draw data and the lifecycle but creates no renderer. CI sets it because the hosted runner's
# simulator has no GPU that SDL_GPU Metal accepts ("Device does not meet the hardware requirements
# for SDL_GPU Metal"). Every marker below is printed in headless mode too. The default is GPU
# rendering; Metal rendering on iOS is then not verified by CI (the manual checklist has not been run yet).
#
# Tap, keyboard, rotation, Back and the long-press dock drag have no simctl driver: they are
# manual on iOS (see the mobile guide). Environment: WB_SMOKE_WORKDIR (default: a new temporary
# directory; holds app.log, stream.log and bootstatus.log).
set -euo pipefail

usage() { echo "usage: $0 <app> <bundle-id> hello|smoke|game" >&2; exit 2; }
[[ $# -eq 3 ]] || usage
APP=$1
BUNDLE=$2
MODE=$3
[[ $MODE == hello || $MODE == smoke || $MODE == game ]] || usage
[[ -d $APP ]] || { echo "ios smoke: no such app bundle: $APP" >&2; exit 2; }

NAME=widgetbox-test
MARKER_TIMEOUT=60
BOOT_TIMEOUT=300
WORKDIR=${WB_SMOKE_WORKDIR:-$(mktemp -d "${TMPDIR:-/tmp}/wb-ios-smoke.XXXXXX")}
mkdir -p "$WORKDIR"
LOG=$WORKDIR/app.log
STREAM_LOG=$WORKDIR/stream.log

say() { echo "ios smoke: $*"; }
die() { echo "ios smoke: FAIL: $*" >&2; exit 1; }

# bounded <seconds> <command...>: runs the command, killed by SIGALRM after <seconds> (macOS has
# no timeout(1); perl is part of the system).
bounded() {
    local secs=$1
    shift
    perl -e 'alarm shift; exec @ARGV or exit 127' "$secs" "$@"
}
# simctl <command...>: one bounded xcrun simctl call (120 s). A failure prints a FAIL line naming
# the command before set -e ends the run.
simctl() {
    local rc=0
    bounded 120 xcrun simctl "$@" || rc=$?
    ((rc == 0)) || echo "ios smoke: FAIL: xcrun simctl $* exited with $rc" >&2
    return "$rc"
}

command -v xcrun >/dev/null 2>&1 || die "xcrun not found (this script needs macOS with Xcode)"

# --- Teardown: shuts down and deletes only the device this run created -----------------------------
UDID=
LAUNCH_PID=
STREAM_PID=
teardown() {
    local status=$? out rc
    set +e
    if [[ -n $LAUNCH_PID ]]; then kill "$LAUNCH_PID" 2>/dev/null; fi
    if [[ -n $STREAM_PID ]]; then kill "$STREAM_PID" 2>/dev/null; fi
    if [[ -n $UDID ]]; then
        # A device that is not booted refuses the shutdown: that is not a failure.
        bounded 60 xcrun simctl shutdown "$UDID" >/dev/null 2>&1
        out=$(bounded 60 xcrun simctl delete "$UDID" 2>&1)
        rc=$?
        if ((rc == 0)); then
            say "device $UDID shut down and deleted"
        else
            echo "ios smoke: warning: could not delete device $UDID (exit $rc): $out" >&2
            echo "ios smoke: delete it with: xcrun simctl delete $UDID" >&2
            ((status != 0)) || status=1
        fi
    fi
    exit "$status"
}
trap teardown EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

# --- Runtime and device type -----------------------------------------------------------------------
# The newest available iOS runtime (highest version), and in it the newest iPhone device type: the
# highest minRuntimeVersion (from 'simctl list devicetypes -j'), then the highest model number in
# its name ("iPhone 17 Pro" -> 17), then the shortest name (the base model). The listing order is
# not relied on. Prints "<runtime identifier> <device type identifier>".
simctl list devicetypes -j >"$WORKDIR/devicetypes.json" || die "cannot read 'simctl list devicetypes -j'"
pick=$(simctl list runtimes -j | python3 -I -c '
import json, re, sys
def version(v):
    return tuple(int(p) if p.isdigit() else 0 for p in str(v or "0").split("."))
with open(sys.argv[1]) as f:
    min_runtime = {t.get("identifier"): int(t.get("minRuntimeVersion") or 0)
                   for t in json.load(f).get("devicetypes", [])}
def phone_key(t):
    name = t.get("name", "")
    m = re.search(r"iPhone (\d+)", name)
    return (min_runtime.get(t.get("identifier"), 0), int(m.group(1)) if m else 0, -len(name))
runtimes = [r for r in json.load(sys.stdin).get("runtimes", [])
            if r.get("isAvailable") and r.get("platform", "iOS") == "iOS"
            and ".iOS-" in r.get("identifier", "")]
for r in sorted(runtimes, key=lambda r: version(r.get("version")), reverse=True):
    phones = [t for t in r.get("supportedDeviceTypes", [])
              if t.get("productFamily") == "iPhone" or "iPhone" in t.get("identifier", "")]
    if phones:
        print(r["identifier"], max(phones, key=phone_key)["identifier"])
        break
' "$WORKDIR/devicetypes.json") || die "cannot read 'simctl list runtimes -j'"
[[ -n $pick ]] || die "no available iOS runtime with an iPhone device type"
RUNTIME=${pick% *}
DEVTYPE=${pick#* }
say "runtime $RUNTIME, device type $DEVTYPE"

# simctl create prints the new UDID; any other output (a warning, say) must not hide it, or the
# device would leak. Exactly one UUID-shaped token is required; it is never a keyword such as
# "all" or "booted", so the teardown cannot act on another device.
create_err="$WORKDIR/simctl-create.err"
created=$(simctl create "$NAME" "$DEVTYPE" "$RUNTIME" 2>"$create_err") ||
    die "simctl create failed: $created $(cat "$create_err" 2>/dev/null)"
uuids=$(grep -Eo '[0-9A-Fa-f]{8}-([0-9A-Fa-f]{4}-){3}[0-9A-Fa-f]{12}' <<<"$created" | sort -u || true)
if [[ $(grep -c . <<<"$uuids") -ne 1 ]]; then
    die "simctl create printed no single UDID on stdout; a device named $NAME may have been left behind (delete it by its UDID): $created $(cat "$create_err" 2>/dev/null)"
fi
UDID=$uuids
[[ $created == "$UDID" ]] || say "simctl create also printed: $created"
[[ ! -s $create_err ]] || say "simctl create wrote to stderr: $(cat "$create_err")"
say "created $NAME as $UDID"

# --- Helpers -----------------------------------------------------------------------------------
dump_log() {
    echo "ios smoke: the last 200 lines of $LOG:" >&2
    tail -n 200 "$LOG" >&2 || true
    echo "ios smoke: the last 200 lines of $STREAM_LOG:" >&2
    tail -n 200 "$STREAM_LOG" >&2 || true
}
launcher_alive() { [[ -n $LAUNCH_PID ]] && kill -0 "$LAUNCH_PID" 2>/dev/null; }
# Both marker sources: the launcher's console and the unified-log stream.
# Only printable ASCII, tabs and newlines survive (every marker is ASCII): a stray NUL or control
# byte in the console pty's output makes macOS grep print "Binary file matches" instead of lines.
markers() { cat "$LOG" "$STREAM_LOG" 2>/dev/null | LC_ALL=C tr -cd '\11\12\40-\176'; }

# wait_for <regex> <seconds>: polls both logs once a second. While REQUIRE_LAUNCHER is 1, fails at
# once if the launcher (and so the app) is gone and the marker is not there. After another app was
# brought to the front, the launcher's console may detach while the app lives on, so only the
# timeout applies (and the stream still sees the app).
REQUIRE_LAUNCHER=1
wait_for() {
    local re=$1 end=$((SECONDS + $2))
    while ((SECONDS < end)); do
        if markers | grep -E -- "$re" >/dev/null; then
            say "saw /$re/: $(markers | grep -E -- "$re" | tail -n 1)"
            return 0
        fi
        if ((REQUIRE_LAUNCHER)) && ! launcher_alive; then
            dump_log
            die "the app exited before /$re/ was seen"
        fi
        sleep 1
    done
    dump_log
    die "timed out after $2 s waiting for /$re/"
}

# launch_app [app args...]: launches the app with its console attached (LAUNCH_PID, output in
# $LOG). simctl launch prints "<bundle-id>: <pid>" once the process exists. On a freshly booted
# hosted runner the first launch sometimes never starts the app: simctl prints nothing and either
# hangs or exits, and the app writes no log line (CI runs 48059333104, 48339368768 and
# 48377848660). So the launch is retried, up to LAUNCH_ATTEMPTS times, when within
# LAUNCH_TIMEOUT s neither the pid line nor a new line from the app's process in the unified log
# appeared. An app that started and then crashed printed its pid and is not retried: the marker
# waits report it.
LAUNCH_ATTEMPTS=3
LAUNCH_TIMEOUT=30
launch_app() {
    local attempt end stream_lines started bundle_re
    bundle_re="$(sed 's/[.]/[.]/g' <<<"$BUNDLE"): [0-9]+"
    for ((attempt = 1; attempt <= LAUNCH_ATTEMPTS; attempt++)); do
        if [[ -n $LAUNCH_PID ]]; then kill "$LAUNCH_PID" 2>/dev/null || true; fi
        stream_lines=$(wc -l <"$STREAM_LOG" | tr -d ' ')
        : >"$LOG"
        env ${launch_env[@]+"${launch_env[@]}"} xcrun simctl launch --console-pty --terminate-running-process "$UDID" "$BUNDLE" ${1+"$@"} >"$LOG" 2>&1 &
        LAUNCH_PID=$!
        started=0
        end=$((SECONDS + LAUNCH_TIMEOUT))
        while ((SECONDS < end)); do
            if LC_ALL=C tr -cd '\11\12\40-\176' <"$LOG" | grep -E -- "$bundle_re" >/dev/null ||
                tail -n "+$((stream_lines + 1))" "$STREAM_LOG" | grep -F -- "$EXE[" >/dev/null; then
                started=1
                break
            fi
            launcher_alive || break
            sleep 1
        done
        if ((started)); then
            ((attempt == 1)) || say "the app started on launch attempt $attempt"
            return 0
        fi
        if launcher_alive; then
            say "launch attempt $attempt: the app did not start within $LAUNCH_TIMEOUT s (no pid line, no log line)"
        else
            say "launch attempt $attempt: simctl launch exited without starting the app"
        fi
        ((attempt == LAUNCH_ATTEMPTS)) || say "retrying the launch"
        kill "$LAUNCH_PID" 2>/dev/null || true
        ((attempt == LAUNCH_ATTEMPTS)) && break
        bounded 30 xcrun simctl terminate "$UDID" "$BUNDLE" >/dev/null 2>&1 || true
        sleep 2
    done
    dump_log
    die "the app did not start after $LAUNCH_ATTEMPTS launch attempts"
}

# --- Boot and install --------------------------------------------------------------------------
start=$SECONDS
simctl boot "$UDID"
# Progress goes to bootstatus.log; errors stay on stderr, and the log is shown on a failure.
if ! bounded "$BOOT_TIMEOUT" xcrun simctl bootstatus "$UDID" -b >"$WORKDIR/bootstatus.log"; then
    tail -n 50 "$WORKDIR/bootstatus.log" >&2 || true
    die "$UDID did not finish booting within $BOOT_TIMEOUT s"
fi
say "booted after $((SECONDS - start)) s"
simctl install "$UDID" "$APP"

# The marker fallback: the app's process in the device's unified log (SDL logs through it too).
EXE=$(plutil -extract CFBundleExecutable raw -o - "$APP/Info.plist") || die "no CFBundleExecutable in $APP/Info.plist"
: >"$STREAM_LOG"
xcrun simctl spawn "$UDID" log stream --level debug --style compact \
    --predicate "process == \"$EXE\"" >"$STREAM_LOG" 2>&1 &
STREAM_PID=$!

# --- Launch ------------------------------------------------------------------------------------
: >"$LOG"
args=()
HEADLESS=${WB_IOS_SMOKE_HEADLESS:-0}
launch_env=()
if [[ $HEADLESS == 1 ]]; then
    say "headless mode (WIDGETBOX_APP_HEADLESS=1): no Metal renderer, window, layout and lifecycle only"
    launch_env=(SIMCTL_CHILD_WIDGETBOX_APP_HEADLESS=1)
else
    say "GPU mode (set WB_IOS_SMOKE_HEADLESS=1 for a simulator without SDL_GPU Metal)"
fi
[[ $MODE == smoke ]] && args+=(--wb-smoke-continuous)
# The game UI's flags (host/main.cpp reads WB_GAME_UI_ARGS on iOS).
# SDL's dummy driver: a headless App on a phone keeps the phone's own, whose window is the simulator's
# portrait screen, where the lobby's Ping column is off screen. With "dummy" it is 1280 x 720.
[[ $MODE == game ]] && launch_env+=("SIMCTL_CHILD_WB_GAME_UI_ARGS=--headless --tour --exit"
    "SIMCTL_CHILD_SDL_VIDEO_DRIVER=dummy")
launch_app ${args[@]+"${args[@]}"}

if [[ $MODE == hello ]]; then
    wait_for 'wb::App: first frame' "$MARKER_TIMEOUT"
    say PASS
    exit 0
fi

# --- game (the marker texts are those of examples/game_ui: host/main.cpp, host/tour.cpp) --------
if [[ $MODE == game ]]; then
    GAME_FAIL='game-ui-check-failed|game-ui-exit code=[1-9]|\.wbtheme(:[0-9]+:[0-9]+)?: (error|warning):'
    # game_wait <regex>: wait_for, but a failure line from the app ends the run at once.
    game_wait() {
        local re=$1 end=$((SECONDS + MARKER_TIMEOUT)) bad
        while ((SECONDS < end)); do
            bad=$(markers | grep -E -- "$GAME_FAIL" | tail -n 1 || true)
            if [[ -n $bad ]]; then
                dump_log
                die "the app reported: $bad"
            fi
            markers | grep -E -- "$re" >/dev/null && break
            launcher_alive || break  # gone without the marker: wait_for reports it
            sleep 1
        done
        wait_for "$re" 1
    }
    for marker in 'game-ui-ready renderer=headless' 'game-tour menu' 'game-tour lobby sorted=ping' \
        'game-tour joined' 'game-tour hud anchors=7 live=[0-9]+' 'game-tour camera yaw=-?[0-9.]+ fov=[0-9.]+' 'game-tour fired hits=[1-9][0-9]*' \
        'game-tour chat sent' 'game-tour pause blur' 'game-tour inventory moved' \
        'game-tour settings preset=phone' \
        'game-tour controls sprint=@LeftShift fire=Mouse Secondary' 'game-tour terminal clicked' 'game-tour quit-to-menu' \
        'game-ui-exit code=0'; do
        game_wait "$marker"
    done
    # In the tour's order, each step once (both logs may hold a line: the console's is used).
    steps=$(tr -d '\r' <"$LOG" | sed -n 's/.*game-tour \([a-z-]*\).*/\1/p' | tr '\n' ' ')
    want='menu lobby joined hud camera fired chat pause inventory settings controls terminal quit-to-menu '
    [[ $steps == "$want" ]] || die "the tour's steps were '$steps' in $LOG, want '$want'"
    say "tour steps in order: $steps"
    say PASS
    exit 0
fi

# --- smoke (the marker texts are those of tests/mobile/smoke_app.cpp) ----------------------------
wait_for 'WB_SMOKE frames=10' "$MARKER_TIMEOUT"
# The system settings the app follows (4c), logged at startup: the new device's defaults, read by
# widgetbox::native (Dynamic Type and reduced motion) and SDL (the appearance).
wait_for 'WB_SMOKE settings text-scale=1\.00 reduced-motion=0 appearance=(unknown|light|dark)[[:space:]]*$' "$MARKER_TIMEOUT"
# The file system's places start with the app's own storage (sdl3::phonePlaces).
wait_for 'WB_SMOKE places=Documents,Cache' "$MARKER_TIMEOUT"
# The platform's gesture defaults (iOS). The long press itself is on the manual checklist: simctl
# has no touch driver.
wait_for 'WB_SMOKE gesture-defaults long-press=0\.50 double-tap=0\.35 slop=10 overscroll=bounce haptics=1$' "$MARKER_TIMEOUT"
# The touch selection's handle look (iOS: lollipop). The hold itself is on the manual checklist.
wait_for 'WB_SMOKE selection-handles=lollipop$' "$MARKER_TIMEOUT"
# The dock space is laid out (simctl has no touch driver: the long-press dock is manual on iOS).
wait_for 'WB_SMOKE dock-ready' "$MARKER_TIMEOUT"
# The read-only TextEdit beside it was laid out and painted.
wait_for 'WB_SMOKE textedit-ready' "$MARKER_TIMEOUT"
# The one-line Lua TextEdit was painted with a keyword span from widgetbox::code's highlighter.
wait_for 'WB_SMOKE code-ready' "$MARKER_TIMEOUT"
# The bundled asset (wb_add_app ASSETS) was read by relative path.
wait_for 'WB_SMOKE asset (ok|missing)' "$MARKER_TIMEOUT"
grep -qE 'WB_SMOKE asset ok bytes=[0-9]+' "$LOG" || die "the bundled asset is missing"

# Another app to the front: the app is backgrounded and suspended. From here on the launcher's
# console is not required to stay attached.
simctl launch "$UDID" com.apple.Preferences >/dev/null
REQUIRE_LAUNCHER=0
wait_for 'WB_SMOKE lifecycle=DidEnterBackground suspended=1' "$MARKER_TIMEOUT"

# The app to the front again: it keeps its process (and its console), and draws a frame.
# (A subshell keeps the variable off the Settings launch above and every other simctl call.)
(
    [[ $HEADLESS != 1 ]] || export SIMCTL_CHILD_WIDGETBOX_APP_HEADLESS=1
    simctl launch "$UDID" "$BUNDLE" >/dev/null
)
wait_for 'WB_SMOKE frame-after-resume' "$MARKER_TIMEOUT"

simctl terminate "$UDID" "$BUNDLE"

# --- Extended steps (WB_SMOKE_EXTENDED=1: run.cmake -DEXTENDED=ON) ------------------------------
if [[ ${WB_SMOKE_EXTENDED:-0} != 1 ]]; then
    say "extended steps skipped (WB_SMOKE_EXTENDED is not 1)"
    say PASS
    exit 0
fi

# Idle: the app again, with --wb-smoke-idle (nothing focused, no endless animation). Once its loop
# blocks for good it logs "idle-rest frames=<n>"; then 5 s with no frame drawn (a frame drawn
# without input logs "idle-frame"). No tap: simctl cannot inject one.
say "extended: idle frame count (no tap: simctl has no touch driver)"
launch_app --wb-smoke-idle
REQUIRE_LAUNCHER=1
wait_for 'WB_SMOKE idle mode' "$MARKER_TIMEOUT"
wait_for 'WB_SMOKE idle-rest frames=[0-9]+' "$MARKER_TIMEOUT"
rest=$(markers | sed -n 's/.*WB_SMOKE idle-rest frames=\([0-9]*\).*/\1/p' | tail -n 1)
say "at rest after $rest frames; idle for 5 s"
sleep 5
if markers | grep -qE 'WB_SMOKE idle-frame frames='; then
    dump_log
    die "the app drew a frame while at rest with no input"
fi
launcher_alive || die "the app exited while idle"
say "idle: rest at $rest frames, no frame in the 5 s after it"
simctl terminate "$UDID" "$BUNDLE"

# System picker: the app again, with --wb-smoke-picker. At frame 10 it presents an Open document
# picker ("picker-presented=1") and 1 s later dismisses it through
# native::detail::cancelDocumentPickerForTesting, the user's Cancel path: "picker-cancelled=1".
# simctl cannot tap a file in the picker: the real pick and write are a manual per-release step.
say "extended: system picker (presented, then cancelled by the app's test hook)"
launch_app --wb-smoke-picker
REQUIRE_LAUNCHER=1
wait_for 'WB_SMOKE picker-presented=1' "$MARKER_TIMEOUT"
wait_for 'WB_SMOKE picker-cancelled=1' "$MARKER_TIMEOUT"
if markers | grep -qE 'WB_SMOKE picker-(fail|unavailable)'; then
    dump_log
    die "the picker reported: $(markers | grep -E 'WB_SMOKE picker-(fail|unavailable)' | tail -n 1)"
fi
simctl terminate "$UDID" "$BUNDLE"

# VoiceOver's elements: the app again, with --wb-smoke-a11y. It forces the screen reader on
# (native::detail::forceScreenReaderForTesting), so the native bridge sets SDL's view's
# accessibilityElements, and reads that array back: at least 3 elements, one labelled "Tap".
# Navigating them with VoiceOver itself is manual (simctl cannot turn VoiceOver on).
say "extended: VoiceOver elements on SDL's view (the reader forced on by the app's test hook)"
launch_app --wb-smoke-a11y
REQUIRE_LAUNCHER=1
wait_for 'WB_SMOKE a11y-(elements=[0-9]+ |unavailable)' "$MARKER_TIMEOUT"
a11y=$(markers | grep -E 'WB_SMOKE a11y-(elements=[0-9]+ |unavailable)' | tail -n 1)
[[ $a11y != *a11y-unavailable* ]] || die "the app has no native Platform to force the reader with: $a11y"
elements=$(sed -n 's/.*WB_SMOKE a11y-elements=\([0-9]*\) .*/\1/p' <<<"$a11y")
[[ -n $elements ]] && ((elements >= 3)) || die "want at least 3 accessibility elements on SDL's view: $a11y"
[[ $a11y =~ tap=1([^0-9]|$) ]] || die "no accessibility element labelled \"Tap\": $a11y"
say "VoiceOver elements: $elements (${a11y#*a11y-elements=})"
simctl terminate "$UDID" "$BUNDLE"
say PASS
exit 0
