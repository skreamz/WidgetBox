#!/usr/bin/env bash
# Android smoke run on an isolated emulator.
#
#   tools/mobile/android_smoke.sh <apk> <package> <mode>      mode: hello | smoke
#
# Starts its own headless emulator (AVD widgetbox-test, port 5580), installs <apk>, runs it and
# waits for its log markers, then kills that emulator again. It addresses the device only as
# emulator-5580 (the adbx function) and never lists, queries, installs to or kills any other
# device or emulator. If emulator-5580 is already up, it refuses to start.
#
#   hello   launches the app, waits for "wb::App: first frame" and checks the process is still
#           alive 5 s later. With WB_SMOKE_SCREENSHOT=<path> it saves a screenshot there.
#   smoke   drives widgetbox_mobile_smoke (tests/mobile/smoke_app.cpp) through tap, keyboard,
#           text, HOME and resume, rotation and Back, waiting for its "WB_SMOKE ..." markers.
#
# The system Back (the second Back, which the app does not handle) either finishes the activity
# (the app logs "quit code=0" and its process exits) or moves the task to the background (Android
# 12+ for a root activity); both outcomes pass.
#
# Environment: ANDROID_SDK_ROOT (default $HOME/Android/Sdk), WB_SMOKE_WORKDIR (default: a new
# temporary directory; holds emulator.log), WB_SMOKE_SCREENSHOT (hello mode only).
set -euo pipefail

usage() { echo "usage: $0 <apk> <package> hello|smoke" >&2; exit 2; }
[[ $# -eq 3 ]] || usage
APK=$1
PACKAGE=$2
MODE=$3
[[ $MODE == hello || $MODE == smoke ]] || usage
[[ -f $APK ]] || { echo "android smoke: no such APK: $APK" >&2; exit 2; }

export ANDROID_SDK_ROOT=${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}
ADB=$ANDROID_SDK_ROOT/platform-tools/adb
EMULATOR=$ANDROID_SDK_ROOT/emulator/emulator
AVDMANAGER=$ANDROID_SDK_ROOT/cmdline-tools/latest/bin/avdmanager
for tool in "$ADB" "$EMULATOR" "$AVDMANAGER"; do
    [[ -x $tool ]] || { echo "android smoke: missing tool: $tool" >&2; exit 2; }
done

AVD=widgetbox-test
PORT=5580
SERIAL=emulator-$PORT
SYSTEM_IMAGE="system-images;android-33;google_apis;x86_64"
ACTIVITY=$PACKAGE/org.widgetbox.app.WidgetBoxActivity
MARKER_TIMEOUT=60
WORKDIR=${WB_SMOKE_WORKDIR:-$(mktemp -d "${TMPDIR:-/tmp}/wb-android-smoke.XXXXXX")}
mkdir -p "$WORKDIR"

# The only way this script talks to a device.
adbx() { "$ADB" -s "$SERIAL" "$@"; }
say() { echo "android smoke: $*"; }
die() { echo "android smoke: FAIL: $*" >&2; exit 1; }

# --- Refusal: some other emulator owns the port --------------------------------------------------
# Only "not found" means the port is free: "device" or "offline" (still booting) is someone else's.
if state=$(adbx get-state 2>&1) || [[ $state != *"not found"* ]]; then
    die "$SERIAL is already present ($state), not started by this script; refusing to use it"
fi

# --- AVD: created only when missing, never with --force ------------------------------------------
if [[ ! -f $HOME/.android/avd/$AVD.ini ]]; then
    say "creating AVD $AVD"
    echo no | "$AVDMANAGER" create avd -n "$AVD" -k "$SYSTEM_IMAGE" -d pixel_6
fi

# --- Teardown --------------------------------------------------------------------------------------
EMU_PID=
emulator_gone() {
    local state
    state=$(ps -o stat= -p "$EMU_PID" 2>/dev/null || true)
    [[ -z $state || $state == Z* ]]  # a zombie has exited (it is reaped below)
}
teardown() {
    local status=$? i
    set +e
    if [[ -n $EMU_PID ]]; then
        if [[ $MODE == smoke ]] && ! emulator_gone && [[ $(adbx get-state 2>/dev/null) == device ]]; then
            # The next run starts in portrait.
            adbx shell settings put system user_rotation 0
            adbx shell settings put system accelerometer_rotation 1
        fi
        # Our emulator may have exited already (e.g. the port was taken): never send the kill then,
        # it would reach whichever emulator owns the port.
        emulator_gone || adbx emu kill >/dev/null 2>&1
        for ((i = 0; i < 20; i++)); do emulator_gone && break; sleep 1; done
        if ! emulator_gone; then
            say "emulator PID $EMU_PID still running after 20 s: kill"
            kill "$EMU_PID" 2>/dev/null
            for ((i = 0; i < 5; i++)); do emulator_gone && break; sleep 1; done
            emulator_gone || { say "kill -9 $EMU_PID"; kill -9 "$EMU_PID" 2>/dev/null; }
        fi
        wait "$EMU_PID" 2>/dev/null
        say "emulator PID $EMU_PID stopped"
    fi
    exit "$status"
}
trap teardown EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

# --- Emulator --------------------------------------------------------------------------------------
"$EMULATOR" -avd "$AVD" -no-window -no-audio -no-snapshot-save -no-boot-anim \
    -gpu swiftshader_indirect -port "$PORT" >"$WORKDIR/emulator.log" 2>&1 &
EMU_PID=$!
say "emulator PID $EMU_PID on $SERIAL (log: $WORKDIR/emulator.log)"

# --- Helpers -------------------------------------------------------------------------------------
logs() { adbx logcat -d 2>/dev/null || true; }

# wait_for <regex> <seconds>: polls the log once a second; prints the newest matching line.
wait_for() {
    local re=$1 secs=$2 i out
    for ((i = 0; i < secs; i++)); do
        out=$(logs)
        if grep -E -- "$re" <<<"$out" >/dev/null; then
            say "saw /$re/: $(grep -E -- "$re" <<<"$out" | tail -n 1)"
            return 0
        fi
        sleep 1
    done
    echo "android smoke: timed out after ${secs} s waiting for /$re/; the last 200 log lines:" >&2
    logs | tail -n 200 >&2
    dump_app_log
    die "marker /$re/ not seen"
}

# The app's own lines (SDL logs with tags SDL and SDL/*), and crashes.
dump_app_log() {
    echo "android smoke: the app's log lines (SDL, crashes):" >&2
    logs | grep -E ' (SDL[^ ]*|AndroidRuntime|DEBUG|libc) *:' | tail -n 200 >&2 || true
}

count() { logs | grep -cE -- "$1" || true; }
app_running() { adbx shell pidof "$PACKAGE" >/dev/null 2>&1; }

# The window that has input focus, e.g. "org.example/org.example.Activity".
focus() {
    adbx shell dumpsys window 2>/dev/null | tr -d '\r' |
        sed -n 's/.*mCurrentFocus=Window{[^ ]* [^ ]* \(.*\)}.*/\1/p' | tail -n 1
}
# wait_focus <pattern> <seconds>: waits until the focused window matches the glob pattern.
wait_focus() {
    local pattern=$1 secs=$2 i f
    for ((i = 0; i < secs; i++)); do
        f=$(focus)
        [[ $f == $pattern ]] && return 0
        sleep 1
    done
    say "focus is '$f' after ${secs} s, expected $pattern"
    return 1
}

# --- Boot ------------------------------------------------------------------------------------------
booted=
for ((i = 0; i < 300; i++)); do
    if emulator_gone; then
        tail -n 50 "$WORKDIR/emulator.log" >&2
        die "the emulator exited during boot"
    fi
    if [[ $(adbx shell getprop sys.boot_completed 2>/dev/null | tr -d '\r') == 1 ]]; then
        booted=1
        break
    fi
    sleep 1
done
[[ -n $booted ]] || die "$SERIAL did not finish booting within 300 s"
say "booted after ${i} s"

# A freshly booted image logs a lot: a larger ring buffer keeps the app's markers until they are read.
adbx logcat -G 16M

# Settle. For a while after sys.boot_completed the system is still busy: it applies resource
# overlays (a "Config changes=80000000" assets-path change, which no configChanges entry covers, so
# Android re-creates the activity and the SDL app exits) and System UI can raise a "not responding"
# dialog that sits over the app and takes its taps. Wait until no configuration change has been
# logged for 15 s and the launcher has focus.
quiet=0
changes=-1
for ((i = 0; i < 240; i++)); do
    n=$(count 'ActivityTaskManager: Config changes=')
    if [[ $n == "$changes" && $(focus) == *[Ll]auncher* ]]; then
        quiet=$((quiet + 1))
    else
        quiet=0
    fi
    changes=$n
    ((quiet >= 15)) && break
    sleep 1
done
if ((quiet >= 15)); then
    say "settled after ${i} s"
else
    say "warning: not settled after ${i} s (focus '$(focus)'); continuing"
fi
adbx install -r "$APK"
adbx logcat -c

# --- hello -----------------------------------------------------------------------------------------
if [[ $MODE == hello ]]; then
    adbx shell am start -n "$ACTIVITY"
    wait_for 'wb::App: first frame' "$MARKER_TIMEOUT"
    wait_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not have focus"
    sleep 5
    app_running || die "$PACKAGE is not running 5 s after its first frame"
    say "$PACKAGE still running 5 s after its first frame"
    if [[ -n ${WB_SMOKE_SCREENSHOT:-} ]]; then
        adbx exec-out screencap -p >"$WB_SMOKE_SCREENSHOT"
        say "screenshot saved to $WB_SMOKE_SCREENSHOT"
    fi
    say PASS
    exit 0
fi

# --- smoke -----------------------------------------------------------------------------------------
# The marker texts are those of tests/mobile/smoke_app.cpp.
adbx shell am start -n "$ACTIVITY" --es wb_args "--wb-smoke-continuous"

# 1. Frames.
wait_for 'WB_SMOKE frames=10' "$MARKER_TIMEOUT"
# Taps and keys go to the focused window: make sure that is the app.
wait_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not have focus"

# The display size in pixels (an override, when one is set, comes last).
size=$(adbx shell wm size | tr -d '\r' | sed -n 's/.*size: *\([0-9]*x[0-9]*\).*/\1/p' | tail -n 1)
W=${size%x*}
H=${size#*x}
[[ $W =~ ^[0-9]+$ && $H =~ ^[0-9]+$ ]] || die "cannot parse 'wm size': $size"
say "display ${W}x${H} px"

# 2. Tap the button.
adbx shell input tap $((W / 2)) $((H * 35 / 100))
wait_for 'WB_SMOKE tap$' "$MARKER_TIMEOUT"

# 3. Tap the text probe: the keyboard shows.
adbx shell input tap $((W / 2)) $((H * 80 / 100))
wait_for 'WB_SMOKE keyboard=1' "$MARKER_TIMEOUT"

# 4. Type: the probe logs its whole text, then moves focus to the button, which closes the keyboard.
adbx shell input text hello
wait_for 'WB_SMOKE text=.*hello[[:space:]]*$' "$MARKER_TIMEOUT"
wait_for 'WB_SMOKE keyboard=0' "$MARKER_TIMEOUT"

# 5. HOME: suspended.
adbx shell input keyevent KEYCODE_HOME
wait_for 'WB_SMOKE lifecycle=DidEnterBackground suspended=1' "$MARKER_TIMEOUT"

# 6. Back to the front: a frame is drawn.
adbx shell am start -n "$ACTIVITY"
wait_for 'WB_SMOKE frame-after-resume' "$MARKER_TIMEOUT"

# 7. Rotate to landscape: a size line with w > h.
adbx shell settings put system accelerometer_rotation 0
adbx shell settings put system user_rotation 1
landscape=
for ((i = 0; i < MARKER_TIMEOUT; i++)); do
    landscape=$(logs | sed -n 's/.*WB_SMOKE \(size=\([0-9]*\)x\([0-9]*\) .*\)$/\2 \3 \1/p' |
        awk '$1 > $2 { line = $0 } END { if (line != "") { sub(/^[0-9]+ [0-9]+ /, "", line); print line } }')
    [[ -n $landscape ]] && break
    sleep 1
done
if [[ -z $landscape ]]; then
    logs | tail -n 200 >&2
    dump_app_log
    die "no landscape size line after rotation"
fi
say "saw landscape: WB_SMOKE $landscape"

# 8. Back, handled by the app.
adbx shell input keyevent KEYCODE_BACK
wait_for 'WB_SMOKE back handled' "$MARKER_TIMEOUT"

# 9. Back again, now the system action: the activity finishes (quit code=0, the process exits) or
#    the task moves to the background (the app is suspended and stays alive).
backgrounds=$(count 'WB_SMOKE lifecycle=DidEnterBackground')
adbx shell input keyevent KEYCODE_BACK
outcome=
grace=
for ((i = 0; i < MARKER_TIMEOUT; i++)); do
    if logs | grep -E 'WB_SMOKE quit code=0' >/dev/null; then
        outcome=finished
        break
    fi
    if (($(count 'WB_SMOKE lifecycle=DidEnterBackground') > backgrounds)); then
        # A finishing activity is paused first: give its quit 10 s before calling it backgrounded.
        grace=${grace:-$i}
        if ((i - grace >= 10)); then
            outcome=background
            break
        fi
    fi
    sleep 1
done
case $outcome in
finished)
    say "saw: $(logs | grep -E 'WB_SMOKE quit code=0' | tail -n 1)"
    for ((i = 0; i < 10; i++)); do app_running || break; sleep 1; done
    app_running && die "$PACKAGE still running 10 s after quit code=0"
    say "system Back finished the activity; $PACKAGE exited"
    ;;
background)
    say "saw: $(logs | grep -E 'WB_SMOKE lifecycle=DidEnterBackground' | tail -n 1)"
    app_running || die "$PACKAGE moved to the background but its process is gone without quit code=0"
    say "system Back moved the task to the background; $PACKAGE stays alive"
    ;;
*)
    logs | tail -n 200 >&2
    dump_app_log
    die "the system Back neither finished the activity nor moved it to the background"
    ;;
esac

say PASS
exit 0
