#!/usr/bin/env bash
# Android smoke run on an isolated emulator.
#
#   tools/mobile/android_smoke.sh <apk> <package> <mode> [<wb_args>]
#                                                 mode: hello | smoke | vulkan | game
#
# Starts its own headless emulator (AVD widgetbox-test, port 5580), installs <apk>, runs it and
# waits for its log markers, then kills that emulator again. It addresses the device only as
# emulator-5580 (the adbx function) and never lists, queries, installs to or kills any other
# device or emulator. If emulator-5580 is already up, or another run holds the lock
# ($HOME/.android/avd/widgetbox-test.smoke.lock), it refuses to start. Before it changes anything
# on the device, and again before it kills it, it proves that emulator-5580 is the emulator it
# started: AVD widgetbox-test, and a discovery file named after the PID it recorded.
#
#   hello   launches the app, waits for "wb::App: first frame" and checks the process is still
#           alive 5 s later. With WB_SMOKE_SCREENSHOT=<path> it saves a screenshot there.
#   smoke   drives widgetbox_mobile_smoke (tests/mobile/smoke_app.cpp): its glow probe (a pixel
#           read back inside a glowing widget's halo, "effect-glow ok") and its skin probe (the
#           centre of a checkbox's texture("probe/tick") mark, "skin-mark ok"), its game input
#           probes ("input-family=touch", "touch-stick ok", "prompt ok"), its HUD probes (a
#           world anchor placed at the window's centre with a transient live, "hud ok", and the
#           centre pixel of a minimap over a green map read back, "minimap ok"), its accessibility
#           nodes (a uiautomator dump: the "Tap" Button within 2 px of the app's
#           "a11y-button-rect=<l>,<t>,<r>,<b>", a SeekBar and "WidgetBox smoke"), then tap, a swipe over
#           its list, a long-press dock drag of a tab (to the pixel points the app logs), its
#           read-only TextEdit painted ("textedit-ready"), its Lua TextEdit painted with the
#           code module's highlighting ("code-ready"), keyboard, Back to close the keyboard and
#           a tap to bring it back, text, HOME and resume, a low-memory trim ("low-memory freed=<n>",
#           then a frame), rotation and Back, waiting for its
#           "WB_SMOKE ..." markers, among them its APK asset read ("asset ok") and its places
#           ("places=Documents,Cache,..."). With the keyboard
#           up it checks the keyboard rectangle the native module reports ("keyboard-rect=...")
#           and that the probe ends up above it
#           ("probe-above-keyboard=1"). Then it changes the font scale, the animator duration
#           scale and night mode and waits for the app's "settings ..." line to follow each; the
#           EXIT trap puts the three back (font_scale 1.0, animator_duration_scale 1, night no).
#           After the system Back: configuration changes that re-lay out instead of re-creating
#           (the app again: "wm density 320" gives its window the new scale, "dpi=2", with the
#           same pid and no re-creation, and a tap still counts; then "wm density reset"; then a
#           resource overlay enabled and disabled, likewise; the EXIT trap resets the density and
#           disables the overlay), then re-creation through Activity.recreate() (the app with
#           --wb-smoke-recreate=1, =2,0 and =3,150: every re-creation kept, no "host parked:
#           false", a frame after the last, the same pid, one "main-start", a tap that counts;
#           the live activities after a GC in the app: within 90 s at most 2, the current and the
#           first (SDL's main() frame), and no more after 3 re-creations than after 1; else a
#           heap dump with the reference chains and a failure).
#           With WB_SMOKE_EXTENDED=1 (run.cmake -DEXTENDED=ON; CI only on a manual round) the
#           extended steps follow: idle (the app again, with --wb-smoke-idle: its frame count at
#           rest, "idle-rest frames=<n>", 5 s of host time with no frame drawn, then a tap at the
#           centre: "idle-input frames-before=<n>" with the same n, then "idle-redrawn frames=<m>",
#           m > n), then orientation (the app with --wb-smoke-orientation, the device held in
#           portrait: "orientation landscape ok", then "orientation portrait ok"), then activity
#           re-creation with the app in use (the app again, the keyboard up; each re-creation
#           asked with the intent extra wb_recreate=1; after each "wb::App: activity re-created",
#           a frame ("frame-after-resume"), the same pid, one "main-start" and a tap counted on
#           from before ("counter=<n>"); after the first, a held button's haptic and the keyboard
#           shown again; then HOME and back, and a re-creation asked as the app comes back from
#           HOME; then the accessibility nodes again in the re-created activity, and once more
#           after another re-creation), then a second start in a
#           warm process (main returned: that process ends, and a fresh one runs one main),
#           then the system file picker (the app with --wb-smoke-picker: DocumentsUI's SAVE
#           tapped, "picker-saved=1 uri=content://...", the saved file picked in an Open picker,
#           "picker-read=wb-smoke-picker", a third picker cancelled with Back,
#           "picker-cancelled=1"), then the Save picker again with "wm density 320" while
#           DocumentsUI shows (DocumentsUI re-created, the app's activity not; SAVE tapped in the
#           new DocumentsUI: "picker-saved=1", the app at "dpi=2", the same pid, one
#           "main-start"; the density reset). Without it the script says the extended steps were
#           skipped.
#   vulkan  drives widgetbox_vulkan_smoke (tests/mobile/vulkan_smoke_app.cpp): its first frame
#           with a pixel probe, a glow probe (a pixel inside a glowing widget's halo,
#           "effect-glow ok") and a skin probe (the centre of a checkbox's texture("probe/tick")
#           mark, "skin-mark ok"), HOME (the swapchain and the surface go) and resume (a new surface,
#           no texture created again, the probe), an activity re-creation (intent extra
#           wb_recreate: the same pid, "WB_VK activity re-created", then a new surface and
#           swapchain with the probe again; then once more with the host's release held until
#           SDL's resume of the new surface (wb_release_late_ms), which also requires "WB_VK
#           re-creation without lifecycle events"), rotation (a swapchain recreation, then 60
#           frames without another) and Back, waiting for its "WB_VK ..." markers. A line
#           "WB_VK unavailable <reason>" (no Vulkan device on the emulator), "WB_VK probe=fail",
#           "WB_VK effect-glow fail", "WB_VK skin-mark fail", "WB_VK error" or "WB_VK validation"
#           fails the run at once.
#   game    drives widgetbox_game_ui (examples/game_ui) with the intent extra wb_args=<wb_args>
#           (game mode only; default "--tour --exit"; with --vulkan on Vulkan): its tour on wb::App,
#           at half the display's resolution and density, started in landscape ("game-ui-ready
#           renderer=<sdl3|vulkan>"; on Vulkan "game-ui swapchain extent=<w>x<h> transform=<name>"
#           for each new size or turn; the tour holds until its window has kept a landscape size for 30 frames, "game-ui landscape-held", and the script rotates while the newest
#           "game-ui waiting-for-landscape pixels=<w>x<h>" line shows a portrait size; then
#           "game-tour <step>" lines), HOME at the HUD (the tour holds there, right after "game-tour hud", until the
#           app was backgrounded and is back: "game-ui resumed screen=hud", then "game-tour
#           lifecycle ok" and "game-ui frame-after-resume"), an activity re-creation while the tour holds for the rotation (intent
#           extra wb_recreate: the same pid, "wb::App: activity re-created", then
#           "game-ui frame-after-resume"; then once more with the App's release held until SDL's
#           resume of the new surface, which also requires "wb::App: the re-creation's pause was
#           cancelled"), a rotation away from the size it logs
#           ("game-ui waiting-for-rotation pixels=<w>x<h>"; the tour holds again until the window's size changes: "game-tour
#           resized ok"), then the rest of the tour through "game-ui-exit code=0", in the tour's
#           order; then main returns and the activity finishes. "game-ui-check-failed",
#           "game-ui-exit code=<n != 0>", "game-ui no-gpu", "game-ui no-vulkan", "WB_VK
#           unavailable", a validation message ("game-ui validation:") or a .wbtheme diagnostic
#           fails the run at once; so does a step after the rotation that drew under half its
#           frames, or one that on Vulkan made a swapchain just like the one before ("remade=" in the
#           app's "game-ui frames" lines; a late turn of the display makes a different one). Waits are progress-based (GAME_IDLE, GAME_CAP: see the mode). On Vulkan, as in
#           mode vulkan, the script says at the end whether the app ever drew its picture turned
#           for a turned surface; that decides nothing about the run.
#
# The system Back (the second Back in smoke mode, which the app does not handle; the only one in
# vulkan mode) either finishes the activity
# (the app logs "quit code=0" and its process exits) or moves the task to the background (Android
# 12+ for a root activity); both outcomes pass.
#
# Environment: ANDROID_SDK_ROOT (default $HOME/Android/Sdk), WB_SMOKE_WORKDIR (default: a new
# temporary directory; holds emulator.log), WB_SMOKE_SCREENSHOT (hello mode only),
# WB_SMOKE_DUMP_DIR (smoke mode: where a heap dump goes when re-created activities stay alive;
# default the APK's directory). The script
# sets ANDROID_AVD_HOME=$HOME/.android/avd itself, so avdmanager and the emulator use the same
# directory as the lock and the .ini check below, whatever the runner image exports.
set -euo pipefail

usage() { echo "usage: $0 <apk> <package> hello|smoke|vulkan|game [<wb_args> (game only)]" >&2; exit 2; }
[[ $# -eq 3 || ($# -eq 4 && $3 == game) ]] || usage
APK=$1
PACKAGE=$2
MODE=$3
GAME_ARGS=${4:---tour --exit}
[[ $MODE == hello || $MODE == smoke || $MODE == vulkan || $MODE == game ]] || usage
# wb_args crosses the device's shell inside single quotes (see the game mode's am start).
[[ $GAME_ARGS != *"'"* ]] || { echo "android smoke: wb_args must not contain a single quote" >&2; exit 2; }
[[ -f $APK ]] || { echo "android smoke: no such APK: $APK" >&2; exit 2; }

export ANDROID_SDK_ROOT=${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}
export ANDROID_AVD_HOME=$HOME/.android/avd
ADB=$ANDROID_SDK_ROOT/platform-tools/adb
EMULATOR=$ANDROID_SDK_ROOT/emulator/emulator
AVDMANAGER=$ANDROID_SDK_ROOT/cmdline-tools/latest/bin/avdmanager
for tool in "$ADB" "$EMULATOR" "$AVDMANAGER"; do
    [[ -x $tool ]] || { echo "android smoke: missing tool: $tool" >&2; exit 2; }
done
for tool in flock timeout; do
    command -v "$tool" >/dev/null || { echo "android smoke: missing tool: $tool (util-linux, coreutils)" >&2; exit 2; }
done

AVD=widgetbox-test
PORT=5580
SERIAL=emulator-$PORT
SYSTEM_IMAGE="system-images;android-33;google_apis;x86_64"
ACTIVITY=$PACKAGE/org.widgetbox.app.WidgetBoxActivity
MARKER_TIMEOUT=60
WORKDIR=${WB_SMOKE_WORKDIR:-$(mktemp -d "${TMPDIR:-/tmp}/wb-android-smoke.XXXXXX")}
mkdir -p "$WORKDIR"

# The only way this script talks to a device. Each call is bounded, so a hung device cannot hang
# the run. Children never inherit the lock (fd 9): a server that "$ADB" starts outlives the run.
adbx() { timeout 120 "$ADB" -s "$SERIAL" "$@" 9>&-; }
say() { echo "android smoke: $*"; }
die() { echo "android smoke: FAIL: $*" >&2; exit 1; }

# --- Lock: one run at a time -----------------------------------------------------------------------
mkdir -p "$HOME/.android/avd"
exec 9>"$HOME/.android/avd/$AVD.smoke.lock"
flock -n 9 || die "another android_smoke run holds the lock $HOME/.android/avd/$AVD.smoke.lock"

# --- Refusal: some other emulator owns the port --------------------------------------------------
# Free means: "not found", and nothing listens on the console port or the one after it. A listener
# is an emulator that owns the port (booting or not). "offline" with no listener is the entry of an
# emulator that just stopped, which is dropped within seconds: wait for that, up to 30 s.
port_busy() {
    (exec 3<>"/dev/tcp/127.0.0.1/$PORT") 2>/dev/null || (exec 3<>"/dev/tcp/127.0.0.1/$((PORT + 1))") 2>/dev/null
}
end=$((SECONDS + 30))
while :; do
    if state=$(adbx get-state 2>&1); then
        die "$SERIAL is already present ($state), not started by this script; refusing to use it"
    fi
    if port_busy; then
        die "port $PORT or $((PORT + 1)) is in use ($state); refusing to start"
    fi
    [[ $state == *"not found"* ]] && break
    ((SECONDS < end)) || die "$SERIAL is still listed ($state) 30 s after its ports closed"
    sleep 1
done

# --- AVD: created only when missing, never with --force ------------------------------------------
if [[ ! -f $HOME/.android/avd/$AVD.ini ]]; then
    say "creating AVD $AVD"
    echo no | "$AVDMANAGER" create avd -n "$AVD" -k "$SYSTEM_IMAGE" -d pixel_6 9>&-
fi

# --- Identity ----------------------------------------------------------------------------------------
EMU_PID=
GAME_DISPLAY_SET=  # game mode overrode the display's size and density (the teardown resets them)
SETTINGS_SET=      # smoke mode changed the font scale, animator scale or night mode (teardown resets them)
DENSITY_SET=       # a step overrode the display's density (the teardown resets it)
OVERLAY_SET=       # step 9a enabled this resource overlay (the teardown disables it)
SCREEN_SET=        # the screen is kept on (svc power stayon); the teardown puts the values back (below)
# The two screen settings: the teardown writes back each value found at start (logged then), unless
# that value is not the AVD's own: not a number (an unset setting reads "null"), or for
# stay_on_while_plugged_in 7, the script's own `svc power stayon true` left by a run that died
# before its teardown. Such a value is replaced by that setting's default in the emulator image, as
# the first run's log showed them: the goldfish overlay's SettingsProvider values, stay on while
# plugged in (stored as 1) and a screen timeout of Integer.MAX_VALUE.
IMAGE_STAY_ON=1
IMAGE_SCREEN_OFF_TIMEOUT=2147483647
FOUND_STAY_ON=
FOUND_SCREEN_OFF_TIMEOUT=
# screen_restore_values: the two values the teardown writes, "<stay_on> <screen_off_timeout>".
screen_restore_values() {
    local stay=$FOUND_STAY_ON off=$FOUND_SCREEN_OFF_TIMEOUT
    [[ $stay =~ ^[0-9]+$ && $stay != 7 ]] || stay=$IMAGE_STAY_ON
    [[ $off =~ ^[0-9]+$ ]] || off=$IMAGE_SCREEN_OFF_TIMEOUT
    echo "$stay $off"
}
emulator_gone() {
    local state
    state=$(ps -o stat= -p "$EMU_PID" 2>/dev/null || true)
    [[ -z $state || $state == Z* ]]  # a zombie has exited (it is reaped in teardown)
}
# True when emulator-5580 is the emulator this script started: ours is alive, the console names
# our AVD, and its discovery file (.../running/pid_<pid>.ini) carries the PID we recorded.
is_ours() {
    local name path
    emulator_gone && return 1
    name=$(adbx emu avd name 2>/dev/null | tr -d '\r' | head -n 1) || return 1
    [[ $name == "$AVD" ]] || return 1
    path=$(adbx emu avd discoverypath 2>/dev/null | tr -d '\r' | head -n 1) || return 1
    [[ ${path##*/} == "pid_$EMU_PID.ini" ]]
}
require_ours() { is_ours || die "$SERIAL is not the $AVD emulator started by this run (PID $EMU_PID)"; }

# --- Teardown --------------------------------------------------------------------------------------
# wait_gone <seconds>: waits until our emulator process has exited.
wait_gone() {
    local end=$((SECONDS + $1))
    while ((SECONDS < end)); do emulator_gone && return 0; sleep 1; done
    emulator_gone
}
teardown() {
    local status=$?
    set +e
    if [[ -n $EMU_PID ]]; then
        # Only ever touch emulator-5580 when it is provably ours; otherwise kill only our PID.
        if is_ours; then
            if [[ -n $SCREEN_SET && $(adbx get-state 2>/dev/null) == device ]]; then
                # The values found at start, or the image's defaults (see IMAGE_STAY_ON above).
                local restore_stay restore_off
                read -r restore_stay restore_off <<<"$(screen_restore_values)"
                say "screen settings put back: stay_on_while_plugged_in=$restore_stay screen_off_timeout=$restore_off"
                adbx shell settings put global stay_on_while_plugged_in "$restore_stay"
                adbx shell settings put system screen_off_timeout "$restore_off"
                # As below: the settings provider writes its files a moment later.
                sleep 3
                adbx shell sync
            fi
            if [[ $MODE != hello && $(adbx get-state 2>/dev/null) == device ]]; then
                # The next run starts in portrait, at the display's own size.
                adbx shell settings put system user_rotation 0
                adbx shell settings put system accelerometer_rotation 1
                if [[ -n $GAME_DISPLAY_SET ]]; then
                    adbx shell wm size reset
                    adbx shell wm density reset
                fi
                [[ -n $DENSITY_SET ]] && adbx shell wm density reset
                [[ -n $OVERLAY_SET ]] && adbx shell cmd overlay disable "$OVERLAY_SET"
                if [[ -n $SETTINGS_SET ]]; then
                    adbx shell settings put system font_scale 1.0
                    adbx shell settings put global animator_duration_scale 1
                    adbx shell cmd uimode night no
                    # The settings provider writes its files a moment later: without the wait
                    # and the sync, the emu kill below loses the restore and the AVD keeps the
                    # changed values for the next run.
                    sleep 3
                    adbx shell sync
                fi
            fi
            adbx emu kill >/dev/null 2>&1
        elif ! emulator_gone; then
            say "$SERIAL is not provably ours: no emu kill, only PID $EMU_PID is killed"
        fi
        if ! wait_gone 20; then
            say "emulator PID $EMU_PID still running after 20 s: kill"
            kill "$EMU_PID" 2>/dev/null
            if ! wait_gone 5; then
                say "kill -9 $EMU_PID"
                kill -9 "$EMU_PID" 2>/dev/null
                wait_gone 10
            fi
        fi
        if emulator_gone; then
            wait "$EMU_PID" 2>/dev/null  # reaps the zombie at once
            say "emulator PID $EMU_PID stopped"
        else
            say "warning: emulator PID $EMU_PID did not exit"
        fi
    fi
    exit "$status"
}
trap teardown EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

# --- Emulator --------------------------------------------------------------------------------------
# Its own netsimd (Bluetooth and Wi-Fi simulation). The emulator finds netsimd through
# $XDG_RUNTIME_DIR/netsim.ini, which every other emulator on the host shares; a wedged shared netsimd
# hangs the boot ("Unable to connect to packet streamer", then QEMU's hang detector kills it). A
# private runtime directory makes the emulator start a netsimd of its own, which exits when idle.
mkdir -m 700 "$WORKDIR/runtime"
XDG_RUNTIME_DIR="$WORKDIR/runtime" "$EMULATOR" -avd "$AVD" -no-window -no-audio -no-snapshot-save \
    -no-boot-anim -gpu swiftshader_indirect -port "$PORT" >"$WORKDIR/emulator.log" 2>&1 9>&- &
EMU_PID=$!
say "emulator PID $EMU_PID on $SERIAL (log: $WORKDIR/emulator.log)"

# --- Helpers -------------------------------------------------------------------------------------
logs() { adbx logcat -d 2>/dev/null || true; }

# Every wait loop calls this first: if our emulator died mid-run, stop at once, before another
# emulator could take port 5580 and answer as emulator-5580.
require_alive() {
    if emulator_gone; then
        tail -n 50 "$WORKDIR/emulator.log" >&2
        die "the emulator (PID $EMU_PID) exited during the run"
    fi
}

# wait_for <regex> <seconds>: polls the log once a second; prints the newest matching line.
wait_for() {
    local re=$1 end=$((SECONDS + $2)) out
    while ((SECONDS < end)); do
        require_alive
        out=$(logs)
        if grep -E -- "$re" <<<"$out" >/dev/null; then
            say "saw /$re/: $(grep -E -- "$re" <<<"$out" | tail -n 1)"
            return 0
        fi
        sleep 1
    done
    echo "android smoke: timed out after $2 s waiting for /$re/; the last 200 log lines:" >&2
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
# poll_count <regex> <n> <seconds>: true once the log holds n matching lines, false at the timeout.
poll_count() {
    local end=$((SECONDS + $3))
    while ((SECONDS < end)); do
        require_alive
        (($(count "$1") >= $2)) && return 0
        sleep 1
    done
    return 1
}
# home_until <regex> <n>: presses HOME until the log holds n lines matching the regex, up to 3
# times, 20 s apart. A loaded CI emulator can drop the key (once SystemUI was not responding and
# the launcher never came up); a second HOME at the launcher does nothing. The caller's own wait
# follows and fails with its diagnostics.
home_until() {
    local try
    for try in 1 2 3; do
        adbx shell input keyevent KEYCODE_HOME
        poll_count "$1" "$2" 20 && return 0
        ((try < 3)) && say "no /$1/ x$2 20 s after HOME (try $try); pressing it again"
    done
    return 0
}

UI_DUMP=
# ui_dump: the screen's view hierarchy (uiautomator), one <node .../> per line, into UI_DUMP.
ui_dump() {
    UI_DUMP=
    adbx shell uiautomator dump /sdcard/wb_ui.xml >/dev/null 2>&1 || return 1
    UI_DUMP=$(adbx shell cat /sdcard/wb_ui.xml | tr -d '\r' | grep -o '<node [^>]*>')
    [[ -n $UI_DUMP ]]
}
# node_centre <attribute> <ERE> [<line ERE>]: "x y" of the first dumped node whose attribute
# matches the whole ERE, case-insensitively (and whose line matches the optional line ERE); empty
# when none does.
node_centre() {
    local line
    line=$(grep -iE -- " $1=\"($2)\"" <<<"$UI_DUMP" | grep -E -- "${3:-.}" | head -n 1)
    [[ -n $line ]] || return 1
    sed -n 's/.* bounds="\[\([0-9]*\),\([0-9]*\)\]\[\([0-9]*\),\([0-9]*\)\]".*/\1 \2 \3 \4/p' <<<"$line" |
        awk '{ printf "%d %d\n", ($1 + $3) / 2, ($2 + $4) / 2 }'
}
# The dumped nodes' texts and resource ids, for a failure.
dump_summary() {
    grep -oE ' (text|resource-id|content-desc)="[^"]+"' <<<"$UI_DUMP" | tr '\n' ' ' | cut -c1-3000
}

# The accessibility nodes of the smoke app (Layer 4e). a11y_nodes_ok <left> <top> <right> <bottom>:
# UI_DUMP holds an android.widget.Button node "Tap" whose bounds are within 2 px of the given
# rectangle, an android.widget.SeekBar node and a node "WidgetBox smoke"; else it says what is
# missing in A11Y_MISSING and fails.
A11Y_MISSING=
A11Y_BUTTON=
a11y_nodes_ok() {
    local button bounds l t r b
    A11Y_MISSING=
    if (($# != 4)); then
        A11Y_MISSING='no logged button rectangle'
        return 1
    fi
    button=$(grep -E ' text="Tap"' <<<"$UI_DUMP" | grep -E ' class="android\.widget\.Button"' | head -n 1)
    if [[ -z $button ]]; then
        A11Y_MISSING='no android.widget.Button node with text "Tap"'
        return 1
    fi
    bounds=$(sed -n 's/.* bounds="\[\([0-9]*\),\([0-9]*\)\]\[\([0-9]*\),\([0-9]*\)\]".*/\1 \2 \3 \4/p' <<<"$button")
    read -r l t r b <<<"$bounds"
    if [[ -z ${b:-} ]] || (((l - $1) > 2 || ($1 - l) > 2 || (t - $2) > 2 || ($2 - t) > 2 ||
        (r - $3) > 2 || ($3 - r) > 2 || (b - $4) > 2 || ($4 - b) > 2)); then
        A11Y_MISSING="the Tap button's bounds [$l,$t][$r,$b] are not within 2 px of the logged $1,$2,$3,$4"
        return 1
    fi
    if ! grep -qE ' class="android\.widget\.SeekBar"' <<<"$UI_DUMP"; then
        A11Y_MISSING='no android.widget.SeekBar node'
        return 1
    fi
    if ! grep -qE ' text="WidgetBox smoke"' <<<"$UI_DUMP"; then
        A11Y_MISSING='no node with text "WidgetBox smoke"'
        return 1
    fi
    A11Y_BUTTON="[$l,$t][$r,$b]"
}
# The newest "a11y-button-rect=l,t,r,b", as "l t r b".
button_rect() {
    logs | tr -d '\r' | sed -n 's/.*WB_SMOKE a11y-button-rect=\([0-9-]*\),\([0-9-]*\),\([0-9-]*\),\([0-9-]*\)[[:space:]]*$/\1 \2 \3 \4/p' |
        tail -n 1
}
# a11y_check <what>: dumps the screen (uiautomator connects an accessibility client, so the app's
# accessibility state turns on and its bridge builds the tree; the first dump may come before the
# snapshot is published, and the next one sees it) until a11y_nodes_ok holds for the newest logged
# button rectangle, for MARKER_TIMEOUT.
a11y_check() {
    local what=$1 rect= end=$((SECONDS + MARKER_TIMEOUT)) tries=0
    wait_for 'WB_SMOKE a11y-button-rect=' "$MARKER_TIMEOUT"
    A11Y_MISSING='no dump'
    while ((SECONDS < end)); do
        require_alive
        tries=$((tries + 1))
        rect=$(button_rect)
        # shellcheck disable=SC2086
        if ui_dump && a11y_nodes_ok $rect; then
            say "$what: Button \"Tap\" at $A11Y_BUTTON (logged ${rect// /,}), a SeekBar and \"WidgetBox smoke\" (dump $tries)"
            return 0
        fi
        sleep 1
    done
    say "the last dump: $(dump_summary)"
    dump_app_log
    die "$what: $A11Y_MISSING (logged rect ${rect// /,}, $tries dumps)"
}

# wait_count <regex> <n> <seconds>: waits until the log holds at least n matching lines (for a
# marker that an earlier step already logged).
wait_count() {
    local re=$1 n=$2 end=$((SECONDS + $3))
    while ((SECONDS < end)); do
        require_alive
        if (($(count "$re") >= n)); then
            say "saw /$re/ x$n: $(logs | grep -E -- "$re" | tail -n 1)"
            return 0
        fi
        sleep 1
    done
    echo "android smoke: timed out after $3 s waiting for /$re/ x$n; the last 200 log lines:" >&2
    logs | tail -n 200 >&2
    dump_app_log
    die "marker /$re/ not seen $n times"
}

# WidgetBoxActivity kept SDL's thread for a re-created activity.
KEPT='WidgetBoxActivity *: activity re-created; SDL thread kept'
# recreate_embedded <what> <re-attached marker> [<marker>...]: one activity re-creation of the
# running app through WidgetBoxActivity's debug-only intent extra wb_recreate (an embedded host,
# sdl3::NativeLink: game mode, vulkan mode). The activity is kept (KEPT), never "host parked:
# false"; the host logs the re-attached marker; then each further marker once more than before
# (the host drawing again; the Vulkan ones with a new surface and swapchain); the pid stays.
# With RECREATE_LATE=1 (as a prefix to the call) the host's release is held until SDL has sent the
# new surface's resume (wb_release_late_ms, the cap: LATE_RELEASE_CAP_MS): that resume cancels the
# re-creation's pause in SDL's queue, so the host must apply the background and foreground itself
# (lifecycleMissed). WidgetBoxActivity's "test: host released after SDL resumed" is required.
# The cap stays well under the park's limit (AndroidPark::kMax, 10 s from the re-creation's
# request; past it the host runs on unreleased: PARK_TIMEOUT), so a slow resume ends at the cap
# with its own message rather than as a park timeout; the device runs see 10-40 ms.
LATE_RELEASE_CAP_MS=3000
LATE_RELEASED='WidgetBoxActivity *: test: host released after SDL resumed'
LATE_CAPPED='WidgetBoxActivity *: test: host release cap reached'
PARK_TIMEOUT='wb::native: no new activity within'
# wait_late_release <what> <released before> <capped before> <park timeouts before>: the held
# release ended after SDL's resume; a release at the cap (SDL did not resume the new activity in
# time) or a park timeout during the hold fails plainly.
wait_late_release() {
    local end=$((SECONDS + MARKER_TIMEOUT + LATE_RELEASE_CAP_MS / 1000))
    while ((SECONDS < end)); do
        require_alive
        if (($(count "$PARK_TIMEOUT") > $4)); then
            dump_app_log
            die "$1: the park timed out while the release was held (SDL had not resumed the new activity): $(logs | grep -E "$PARK_TIMEOUT" | tail -n 1)"
        fi
        if (($(count "$LATE_CAPPED") > $3)); then
            dump_app_log
            die "$1: the late release did not force the order: SDL had not resumed the new activity after ${LATE_RELEASE_CAP_MS} ms ($(logs | grep -E "$LATE_CAPPED" | tail -n 1))"
        fi
        if (($(count "$LATE_RELEASED") > $2)); then
            say "$1: $(logs | grep -E "$LATE_RELEASED" | tail -n 1 | sed 's/.*WidgetBoxActivity *: //')"
            return 0
        fi
        sleep 1
    done
    dump_app_log
    die "$1: the held release never ended (no \"host released after SDL resumed\" line)"
}
recreate_embedded() {
    local what=$1 attached=$2 before now kept m
    shift 2
    local -a markers=("$@") counts=()
    before=$(adbx shell pidof "$PACKAGE" | tr -d '\r')
    kept=$(count "$KEPT")
    local reattached
    reattached=$(count "$attached")
    for m in "${markers[@]}"; do counts+=("$(count "$m")"); done
    local -a late=()
    local released capped parks
    released=$(count "$LATE_RELEASED")
    capped=$(count "$LATE_CAPPED")
    parks=$(count "$PARK_TIMEOUT")
    if [[ -n ${RECREATE_LATE:-} ]]; then
        late=(--ei wb_release_late_ms "$LATE_RELEASE_CAP_MS")
        say "$what: an activity re-creation (wb_recreate), the host released after SDL's resume"
    else
        say "$what: an activity re-creation (wb_recreate)"
    fi
    adbx shell am start -n "$ACTIVITY" --es wb_recreate 1 "${late[@]}" >/dev/null
    wait_count "$KEPT" $((kept + 1)) "$MARKER_TIMEOUT"
    [[ -z ${RECREATE_LATE:-} ]] || wait_late_release "$what" "$released" "$capped" "$parks"
    wait_count "$attached" $((reattached + 1)) "$MARKER_TIMEOUT"
    local i
    for i in "${!markers[@]}"; do wait_count "${markers[$i]}" $((counts[i] + 1)) "$MARKER_TIMEOUT"; done
    if logs | grep -qE 'host parked: false'; then
        logs | grep -E 'WidgetBoxActivity *:' | tail -n 20 >&2
        dump_app_log
        die "$what: a re-creation found the host unparked"
    fi
    now=$(adbx shell pidof "$PACKAGE" | tr -d '\r')
    [[ $now == "$before" ]] || { dump_app_log; die "$what: the pid changed across the re-creation: $before, then '$now'"; }
    say "$what: re-created, kept in pid $now: $(logs | grep -E 'WidgetBoxActivity *: re-creation starts' | tail -n 1)"
}
app_running() { adbx shell pidof "$PACKAGE" >/dev/null 2>&1; }

# wait_ime_shown <seconds>: waits until the input method service reports its window shown, then
# IME_SETTLE seconds more. The app logs "keyboard=1" when it asks for the keyboard; on a slow
# emulator the IME window appears later, and a Back sent before the IME takes keys goes to the app
# instead of closing the keyboard. mInputShown turns true before that (a CI runner's emulator,
# where closing the keyboard then took 11 s, still passed Back to the app), so the settle covers
# the rest.
IME_SETTLE=${IME_SETTLE:-3}
# The input method's own dump (in dumpsys input_method) says when its window is up: it takes Back
# only once mDecorViewVisible is true (InputMethodService.handleBack), so where the dump has the
# field the wait also needs it (and mWindowVisible), before the settle.
wait_ime_shown() {
    local end=$((SECONDS + $1)) dump
    while ((SECONDS < end)); do
        require_alive
        dump=$(adbx shell dumpsys input_method 2>/dev/null | tr -d '\r')
        if grep -q 'mInputShown=true' <<<"$dump" &&
            { ! grep -q 'mDecorViewVisible=' <<<"$dump" || grep -q 'mDecorViewVisible=true' <<<"$dump"; } &&
            { ! grep -q 'mWindowVisible=' <<<"$dump" || grep -q 'mWindowVisible=true' <<<"$dump"; }; then
            say "keyboard shown: $(grep -oE '(mInputShown|mDecorViewVisible|mWindowVisible)=[a-z]+' <<<"$dump" |
                sort -u | tr '\n' ' ')"
            sleep "$IME_SETTLE"
            return 0
        fi
        sleep 1
    done
    adbx shell dumpsys input_method 2>/dev/null | tr -d '\r' |
        grep -E 'mInputShown|mCurMethodId|mDecorViewVisible|mWindowVisible' >&2 || true
    die "the keyboard was requested but the input method never showed it"
}

# Waits (up to $1 s) until the input method reports its window hidden, then lets it settle, so
# an injected touch is not taken while the keyboard is still closing. Gives up quietly: the
# markers after it say what went wrong.
wait_ime_hidden() {
    local end=$((SECONDS + $1)) dump
    while ((SECONDS < end)); do
        require_alive
        dump=$(adbx shell dumpsys input_method 2>/dev/null | tr -d '\r')
        if ! grep -q 'mInputShown=true' <<<"$dump"; then
            sleep "$IME_SETTLE"
            return 0
        fi
        sleep 1
    done
    say "the keyboard still reports itself shown after $1 s"
}

# The window that has input focus, e.g. "org.example/org.example.Activity".
focus() {
    adbx shell dumpsys window 2>/dev/null | tr -d '\r' |
        sed -n 's/.*mCurrentFocus=Window{[^ ]* [^ ]* \(.*\)}.*/\1/p' | tail -n 1
}
# settle_focus <pattern> <seconds>: waits until the focused window has matched the glob pattern
# for 3 checks in a row, 1 s apart (after a rotation the focus can leave the app for a moment, and
# a key sent then goes to the other window).
settle_focus() {
    local pattern=$1 end=$((SECONDS + $2)) f= held=0
    while ((SECONDS < end)); do
        require_alive
        f=$(focus)
        if [[ $f == $pattern ]]; then
            held=$((held + 1))
            ((held >= 3)) && return 0
        else
            held=0
        fi
        sleep 1
    done
    say "focus is '$f' after $2 s, expected $pattern for 3 s"
    return 1
}
# wait_focus <pattern> <seconds>: waits until the focused window matches the glob pattern.
wait_focus() {
    local pattern=$1 end=$((SECONDS + $2)) f=
    while ((SECONDS < end)); do
        require_alive
        f=$(focus)
        [[ $f == $pattern ]] && return 0
        sleep 1
    done
    say "focus is '$f' after $2 s, expected $pattern"
    return 1
}

# --- Boot ------------------------------------------------------------------------------------------
start=$SECONDS
end=$((SECONDS + 300))
booted=
while ((SECONDS < end)); do
    if emulator_gone; then
        tail -n 50 "$WORKDIR/emulator.log" >&2
        {
            for v in ANDROID_AVD_HOME ANDROID_USER_HOME ANDROID_SDK_HOME ANDROID_PREFS_ROOT XDG_CONFIG_HOME; do
                echo "android smoke: $v=${!v-}"
            done
            echo "android smoke: $AVD.ini files under $HOME:"
            find "$HOME" -maxdepth 5 -name "$AVD.ini" 2>/dev/null || true
        } >&2
        die "the emulator exited during boot"
    fi
    if [[ $(adbx shell getprop sys.boot_completed 2>/dev/null | tr -d '\r') == 1 ]]; then
        booted=1
        break
    fi
    sleep 1
done
[[ -n $booted ]] || die "$SERIAL did not finish booting within 300 s"
say "booted after $((SECONDS - start)) s"

# Nothing on the device is changed before this check.
require_ours
say "$SERIAL is $AVD, PID $EMU_PID"

# A freshly booted image logs a lot: a larger ring buffer keeps the app's markers until they are read.
adbx logcat -G 16M
# Under load System UI can stop responding for minutes, and its "not responding" dialog would sit
# over the app and take its taps. With error dialogs hidden the system restarts a hung System UI
# instead. (A hung app is killed too, which then fails its marker or pidof check.)
adbx shell settings put global hide_error_dialogs 1
# A wb::App lets the display sleep unless it asks to keep it awake (App::setKeepAwake), and the smoke
# apps don't ask: the script keeps the emulator's screen on itself, so a long step without input
# never turns it off (that would pause the activity). The EXIT trap writes the image's defaults
# back. The values found are logged: one that differs from the defaults was left by something else.
FOUND_STAY_ON=$(adbx shell settings get global stay_on_while_plugged_in | tr -d '\r')
FOUND_SCREEN_OFF_TIMEOUT=$(adbx shell settings get system screen_off_timeout | tr -d '\r')
say "screen settings found: stay_on_while_plugged_in=$FOUND_STAY_ON screen_off_timeout=$FOUND_SCREEN_OFF_TIMEOUT (the teardown puts back: $(screen_restore_values))"
SCREEN_SET=1
adbx shell svc power stayon true
# Smoke mode's step 6b changes the font scale, the animator scale and night mode: start from their
# defaults, whatever an earlier run left on the AVD. Before the settle below, so the system has
# applied the configuration change before the app starts (the EXIT trap restores them again).
if [[ $MODE == smoke ]]; then
    SETTINGS_SET=1
    adbx shell settings put system font_scale 1.0
    adbx shell settings put global animator_duration_scale 1
    adbx shell cmd uimode night no
fi

# Settle. For a while after sys.boot_completed the system is still busy: it applies resource
# overlays (a "Config changes=80000000" assets-path change, which configChanges now covers, but an
# app built before it was re-created) and System UI may still be catching up.
# Wait until no new configuration change has been
# logged for 15 s and the launcher has focus. Only a rising count resets the wait, so a log
# rotation (a falling count) cannot.
start=$SECONDS
end=$((SECONDS + 240))
quiet=0
changes=-1
while ((SECONDS < end)); do
    n=$(count 'ActivityTaskManager: Config changes=')
    if ((n > changes)) || [[ $(focus) != *[Ll]auncher* ]]; then
        quiet=0
    else
        quiet=$((quiet + 1))
    fi
    changes=$n
    ((quiet >= 15)) && break
    sleep 1
done
if ((quiet >= 15)); then
    say "settled after $((SECONDS - start)) s"
else
    say "warning: not settled after $((SECONDS - start)) s (focus '$(focus)'); continuing"
fi
adbx install -r "$APK"
adbx logcat -c

# start_app <marker> <am start args...>: starts the activity, then watches its start for up to
# MARKER_TIMEOUT s, until the marker or any app line shows. On a freshly booted emulator the system can recreate
# the activity right after its start, before the app's main() ran (onResume, onTrimMemory, onPause,
# onStop, onDestroy within milliseconds, then a second onCreate that SDL refuses with "activity
# finished", and the process exits). Then it clears the log and starts the app once more, saying
# so. The caller's own wait for the marker reports a timeout.
start_app() {
    local re=$1 end out finished
    shift
    finished=$(count '(SDL|WidgetBoxActivity) *: activity finished')
    adbx shell am start "$@"
    end=$((SECONDS + MARKER_TIMEOUT))
    while ((SECONDS < end)); do
        require_alive
        out=$(logs)
        # The marker, or any line of the app's own (its main ran).
        grep -qE -- "$re|SDL/APP *:" <<<"$out" && return 0
        if (($(grep -cE '(SDL|WidgetBoxActivity) *: activity finished' <<<"$out" || true) > finished)); then
            say "the system recreated the activity at its start and SDL finished it before main ran:"
            grep -E ' (SDL|WidgetBoxActivity) *: (on[A-Z][A-Za-z]*\(\)|activity finished)' <<<"$out" | tail -n 12 |
                sed 's/^/android smoke:   /'
            say "force-stopping $PACKAGE, clearing the log and starting it once more"
            adbx shell am force-stop "$PACKAGE"
            adbx logcat -c
            adbx shell am start "$@"
            return 0
        fi
        sleep 1
    done
}

# --- hello -----------------------------------------------------------------------------------------
if [[ $MODE == hello ]]; then
    start_app 'wb::App: first frame' -n "$ACTIVITY"
    wait_for 'wb::App: first frame' "$MARKER_TIMEOUT"
    wait_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not have focus"
    sleep 5
    app_running || die "$PACKAGE is not running 5 s after its first frame"
    say "$PACKAGE still running 5 s after its first frame"
    # The generated project's launcher icon: the package resolves its launcher activity, and the
    # resolved activity declares a non-zero icon resource (an id, not 0x0).
    say "launcher: $(adbx shell cmd package resolve-activity --brief "$PACKAGE" | tr -d '\r' | tail -n 1)"
    resolved=$(adbx shell cmd package resolve-activity "$PACKAGE" | tr -d '\r')
    icons=$(grep -cE 'icon=0x[0-9a-f]*[1-9a-f]' <<<"$resolved" || true)
    say "$PACKAGE declares $icons icon resource line(s)"
    ((icons > 0)) || { grep -i icon <<<"$resolved" >&2 || true; die "$PACKAGE declares no launcher icon"; }
    if [[ -n ${WB_SMOKE_SCREENSHOT:-} ]]; then
        adbx exec-out screencap -p >"$WB_SMOKE_SCREENSHOT"
        say "screenshot saved to $WB_SMOKE_SCREENSHOT"
    fi
    say PASS
    exit 0
fi

# say_turned <marker>: the app's swapchain lines (each ends in transform=<name>, Presenter::transform():
# how the picture is drawn turned), then plainly whether this run drew any picture turned itself
# (PresenterCreateInfo::preRotate). Without one, only the simulated tests cover that.
say_turned() {
    local lines
    lines=$(logs | tr -d '\r' | grep -E -- "$1" || true)
    if [[ -z $lines ]]; then
        say "no swapchain line in the log, so this run says nothing about pre-rotation"
        return 0
    fi
    sed "s/.*\($1\)/android smoke:   \1/" <<<"$lines"
    if grep -qE ' transform=ROTATE_(90|180|270)[[:space:]]*$' <<<"$lines"; then
        say "the app drew its picture turned for a turned surface (pre-rotation); this script does not check that picture"
    else
        say "no swapchain was drawn turned (no turn reported, or left to the compositor), so this run did NOT test pre-rotation"
    fi
}

# --- vulkan ----------------------------------------------------------------------------------------
if [[ $MODE == vulkan ]]; then
    # The marker texts are those of tests/mobile/vulkan_smoke_app.cpp.
    VK_FAIL='WB_VK (unavailable|probe=fail|effect-glow fail|skin-mark fail|error|validation)'

    # vk_wait <regex> <n> <seconds>: waits until the log holds at least n matching lines; a
    # failure line from the app ends the run at once.
    vk_wait() {
        local re=$1 n=$2 end=$((SECONDS + $3)) out bad
        while ((SECONDS < end)); do
            require_alive
            out=$(logs)
            bad=$(grep -E -- "$VK_FAIL" <<<"$out" | tail -n 1 || true)
            if [[ -n $bad ]]; then
                echo "android smoke: the last 200 log lines:" >&2
                tail -n 200 <<<"$out" >&2
                dump_app_log
                rotation_state
                die "the app reported: $bad"
            fi
            if (($(grep -cE -- "$re" <<<"$out" || true) >= n)); then
                say "saw /$re/ x$n: $(grep -E -- "$re" <<<"$out" | tail -n 1)"
                return 0
            fi
            sleep 1
        done
        echo "android smoke: timed out after $3 s waiting for /$re/ x$n; the last 200 log lines:" >&2
        logs | tail -n 200 >&2
        dump_app_log
        die "marker /$re/ not seen $n times"
    }

    # 1. The first frame, presented and probed.
    start_app 'WB_VK first-frame' -n "$ACTIVITY"
    vk_wait 'WB_VK first-frame probe=ok' 1 "$MARKER_TIMEOUT"
    # The glow widget's halo, read back from the same first frame (3c effects on the device).
    vk_wait 'WB_VK effect-glow ok' 1 "$MARKER_TIMEOUT"
    # The checkbox's tick mark, a theme texture("probe/tick") over a looping 4-frame frames() skin,
    # read back from the same first frame (3d skins on the device).
    vk_wait 'WB_VK skin-mark ok' 1 "$MARKER_TIMEOUT"
    wait_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not have focus"

    # 2. HOME: the swapchain and the surface are gone.
    home_until 'WB_VK lifecycle=background surface-lost' 1
    vk_wait 'WB_VK lifecycle=background surface-lost' 1 "$MARKER_TIMEOUT"

    # 3. Back to the front: a new surface, the textures kept, the probe.
    adbx shell am start -n "$ACTIVITY"
    vk_wait 'WB_VK lifecycle=foreground surface-restored textures-created=0 probe=ok' 1 "$MARKER_TIMEOUT"
    wait_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not have focus"

    # 3a. An activity re-creation (sdl3::NativeLink in an embedded host): the same process, the
    #     host re-attached ("activity re-created"), then SDL's background and foreground around it
    #     give it a new surface and swapchain, with the textures kept and the probe passing.
    recreate_embedded "vulkan" 'WB_VK activity re-created' 'WB_VK lifecycle=background surface-lost' \
        'WB_VK lifecycle=foreground surface-restored textures-created=0 probe=ok'
    vk_wait 'WB_VK lifecycle=foreground surface-restored textures-created=0 probe=ok' 2 "$MARKER_TIMEOUT"
    settle_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not hold the focus after the re-creation"
    # 3b. The same with the host's release held until SDL resumed the new surface: SDL sends no
    #     lifecycle event for it, the app applies the background and foreground itself
    #     ("re-creation without lifecycle events"): again a new surface and swapchain, and the
    #     probe.
    RECREATE_LATE=1 recreate_embedded "vulkan (late release)" 'WB_VK activity re-created' \
        'WB_VK re-creation without lifecycle events' 'WB_VK lifecycle=background surface-lost' \
        'WB_VK lifecycle=foreground surface-restored textures-created=0 probe=ok'
    vk_wait 'WB_VK lifecycle=foreground surface-restored textures-created=0 probe=ok' 3 "$MARKER_TIMEOUT"
    settle_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not hold the focus after the re-creation"

    # 4. Rotate to landscape: a swapchain recreation, then 60 presented frames without another.
    recreated=$(count 'WB_VK swapchain-recreated extent=')
    steady=$(count 'WB_VK steady after-rotation recreations=')
    adbx shell settings put system accelerometer_rotation 0
    adbx shell settings put system user_rotation 1
    vk_wait 'WB_VK swapchain-recreated extent=[0-9]+x[0-9]+' $((recreated + 1)) "$MARKER_TIMEOUT"
    vk_wait 'WB_VK steady after-rotation recreations=[0-9]+' $((steady + 1)) "$MARKER_TIMEOUT"
    line=$(logs | grep -E 'WB_VK steady after-rotation recreations=' | tail -n 1)
    grep -qE 'recreations=0[[:space:]]*$' <<<"$line" || die "the swapchain kept being recreated: $line"
    say_turned 'WB_VK swapchain-recreated extent='

    # 5. Back, the system action: the activity finishes (quit code=0, the process exits) or the
    #    task moves to the background (surface lost, the process stays alive).
    backgrounds=$(count 'WB_VK lifecycle=background')
    adbx shell input keyevent KEYCODE_BACK
    outcome=
    grace=
    end=$((SECONDS + MARKER_TIMEOUT))
    while ((SECONDS < end)); do
        require_alive
        if logs | grep -E 'WB_VK quit code=0' >/dev/null; then
            outcome=finished
            break
        fi
        if (($(count 'WB_VK lifecycle=background') > backgrounds)); then
            # A finishing activity is paused first: give its quit 10 s before calling it backgrounded.
            grace=${grace:-$SECONDS}
            if ((SECONDS - grace >= 10)); then
                outcome=background
                break
            fi
        fi
        sleep 1
    done
    bad=$(logs | grep -E -- "$VK_FAIL|WB_VK quit code=[1-9]" | tail -n 1 || true)
    [[ -z $bad ]] || { dump_app_log; die "the app reported: $bad"; }
    case $outcome in
    finished)
        say "saw: $(logs | grep -E 'WB_VK quit code=0' | tail -n 1)"
        end=$((SECONDS + 10))
        while ((SECONDS < end)) && app_running; do sleep 1; done
        app_running && die "$PACKAGE still running 10 s after quit code=0"
        say "system Back finished the activity; $PACKAGE exited"
        ;;
    background)
        say "saw: $(logs | grep -E 'WB_VK lifecycle=background' | tail -n 1)"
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
fi

# --- game ------------------------------------------------------------------------------------------
if [[ $MODE == game ]]; then
    # The marker texts are those of examples/game_ui (host/run.cpp, host/tour.cpp, host/main.cpp) and
    # of wb::App (src/sdl3/app.cpp).
    GAME_FAIL='game-ui-check-failed|game-ui-exit code=[1-9]|game-ui no-gpu|game-ui no-vulkan|WB_VK unavailable|game-ui validation:|\.wbtheme(:[0-9]+:[0-9]+)?: (error|warning):'
    # Waits are progress-based: the tour runs on the emulator's software GPU, where a screen with a
    # backdrop blur (pause, inventory, settings) draws about one frame a second, so a step can
    # take a minute. A wait fails after GAME_IDLE s without a new line from the app ("game-tour",
    # or "game-ui", which includes the tour's heartbeat every 30 frames and its per-step
    # "step-time" and "frames" lines), or after GAME_CAP s in all.
    GAME_IDLE=${GAME_IDLE:-120}
    GAME_CAP=${GAME_CAP:-900}
    PROGRESS='SDL/APP *: game-(tour|ui)'
    renderer=sdl3
    [[ " $GAME_ARGS " == *" --vulkan "* ]] && renderer=vulkan

    # home_until_stopped: HOME, then waits HOME_WAIT s for a new "onStop()" line from SDLActivity
    # (the activity really in the background); without one it says what has focus and presses
    # HOME again, up to 3 times.
    HOME_WAIT=${HOME_WAIT:-30}
    LIFECYCLE_CAP=${LIFECYCLE_CAP:-180}
    home_until_stopped() {
        local stops try end t0
        stops=$(count ' SDL *: onStop\(\)')
        for try in 1 2 3; do
            say "HOME (try $try; onStop lines so far: $stops)"
            t0=$SECONDS
            adbx shell input keyevent KEYCODE_HOME
            end=$((SECONDS + HOME_WAIT))
            while ((SECONDS < end)); do
                require_alive
                if (($(count ' SDL *: onStop\(\)') > stops)); then
                    say "the activity stopped $((SECONDS - t0)) s after HOME (focus '$(focus)')"
                    return 0
                fi
                sleep 1
            done
            say "no onStop $HOME_WAIT s after HOME (focus '$(focus)'); the app's last lifecycle lines:"
            logs | tr -d '\r' | grep -E ' SDL *: on[A-Z][A-Za-z]*\(' | tail -n 6 | sed 's/^/android smoke:   /'
        done
        die "three HOMEs did not stop $ACTIVITY"
    }
    # rotation_state: the rotation settings and the window manager's rotation state (for a failure).
    rotation_state() {
        echo "android smoke: user_rotation=$(adbx shell settings get system user_rotation | tr -d '\r')" \
            "accelerometer_rotation=$(adbx shell settings get system accelerometer_rotation | tr -d '\r')" >&2
        adbx shell dumpsys window displays 2>/dev/null | tr -d '\r' |
            grep -E 'mRotation=|mUserRotation|mCurrentAppOrientation|mLastOrientation' | sed 's/^ */android smoke:   /' >&2 || true
    }
    # game_wait <regex> [on_poll] [cap]: waits until the log holds a matching line; a failure line
    # from the app ends the run at once. on_poll, when given (or ""), is a function run with each
    # poll's log (before the match test). cap, when given, bounds the wait to that many seconds
    # whatever the progress (for a marker that heartbeats alone must not keep waiting for).
    game_wait() {
        local re=$1 poll=${2:-} cap=$((SECONDS + ${3:-$GAME_CAP})) idle=$((SECONDS + GAME_IDLE)) out bad n seen=-1
        while ((SECONDS < cap && SECONDS < idle)); do
            require_alive
            out=$(logs)
            bad=$(grep -E -- "$GAME_FAIL" <<<"$out" | tail -n 1 || true)
            if [[ -n $bad ]]; then
                echo "android smoke: the last 200 log lines:" >&2
                tail -n 200 <<<"$out" >&2
                dump_app_log
                die "the app reported: $bad"
            fi
            [[ -z $poll ]] || "$poll" "$out"
            if grep -E -- "$re" <<<"$out" >/dev/null; then
                say "saw /$re/: $(grep -E -- "$re" <<<"$out" | tail -n 1)"
                return 0
            fi
            n=$(grep -cE -- "$PROGRESS" <<<"$out" || true)
            ((n > seen)) && idle=$((SECONDS + GAME_IDLE))
            seen=$n
            sleep 1
        done
        echo "android smoke: no /$re/ (idle ${GAME_IDLE} s, cap ${GAME_CAP} s); the last 200 log lines:" >&2
        logs | tail -n 200 >&2
        dump_app_log
        die "marker /$re/ not seen"
    }

    # 1. The game starts in landscape, as a game does (in portrait the lobby's Ping column is
    #    off screen, so its header click would miss). The tour starts and reaches the HUD, where it
    #    holds for the lifecycle step. Single quotes keep wb_args one word through the device's
    #    shell (adb joins its arguments with spaces).
    # Half the display's pixels in each direction at half its density: the same layout in units,
    # a quarter of the pixels. SwiftShader draws a full-screen backdrop blur (pause, inventory,
    # settings) at about one frame a second at the full 2400x1080, so this keeps the run's time
    # within the CI job's budget. The teardown resets both; so does this, first, in case an earlier
    # run's teardown was skipped and left its override on this emulator.
    adbx shell wm size reset
    adbx shell wm density reset
    size=$(adbx shell wm size | tr -d '\r' | sed -n 's/.*Physical size: *\([0-9]*x[0-9]*\).*/\1/p' | tail -n 1)
    density=$(adbx shell wm density | tr -d '\r' | sed -n 's/.*Physical density: *\([0-9]*\).*/\1/p' | tail -n 1)
    [[ $size =~ ^[0-9]+x[0-9]+$ && $density =~ ^[0-9]+$ ]] || die "cannot parse 'wm size' ($size) or 'wm density' ($density)"
    GAME_DISPLAY_SET=1
    adbx shell wm size "$((${size%x*} / 2))x$((${size#*x} / 2))"
    adbx shell wm density "$((density / 2))"
    say "display $size at $density dpi, overridden to $((${size%x*} / 2))x$((${size#*x} / 2)) at $((density / 2)) dpi"
    # Then landscape. With the portrait-only launcher in front the display may stay in portrait:
    # the tour then holds at its start ("game-ui waiting-for-landscape pixels=<w>x<h>") and the
    # script rotates the app itself (rotate_to below).
    adbx shell settings put system accelerometer_rotation 0
    adbx shell settings put system user_rotation 1
    sleep 3
    say "wb_args: $GAME_ARGS (renderer $renderer)"
    start_app "game-ui-ready renderer=$renderer" -n "$ACTIVITY" --es wb_args "'$GAME_ARGS'"
    game_wait "game-ui-ready renderer=$renderer"
    # rotate_to landscape|portrait: sets user_rotation with the app in front; for landscape
    #   through reverse landscape first (3, then 1), so the setting really changes even if it
    #   already said 1, and never through portrait: a rotation the device applies late is then a
    #   landscape too, never one that undoes the landscape the app reached.
    rotate_to() {
        if [[ $1 == portrait ]]; then
            adbx shell settings put system user_rotation 0
        else
            adbx shell settings put system user_rotation 3
            sleep 1
            adbx shell settings put system user_rotation 1
        fi
    }
    # app_pixels <marker>: the "<w> <h>" of the newest "<marker> pixels=<w>x<h>" line.
    app_pixels() {
        logs | tr -d '\r' | sed -n "s/.*$1 pixels=\([0-9]*\)x\([0-9]*\).*/\1 \2/p" | tail -n 1
    }
    # The tour holds until its window has been landscape for 30 frames ("game-ui landscape-held").
    # It logs "waiting-for-landscape pixels=<w>x<h>" at the start and at every size change while it
    # waits, so the newest such line is its size now. landscape_poll rotates only while that shows a
    # portrait size: once per new line, or again after 20 s without one (a rotation the device
    # dropped). A landscape the app already reached is never touched.
    LAND_LINES=0
    LAND_RETRY=0
    landscape_poll() {
        local lines n pw ph
        lines=$(tr -d '\r' <<<"$1" | sed -n 's/.*game-ui waiting-for-landscape pixels=\([0-9]*\)x\([0-9]*\).*/\1 \2/p')
        [[ -n $lines ]] || return 0
        n=$(wc -l <<<"$lines")
        read -r pw ph <<<"$(tail -n 1 <<<"$lines")"
        [[ -n ${ph:-} ]] || return 0
        ((pw <= ph)) || return 0
        ((n > LAND_LINES || SECONDS >= LAND_RETRY)) || return 0
        say "the app is at ${pw}x${ph} px (size line $n): rotating to landscape"
        rotate_to landscape
        LAND_LINES=$n
        LAND_RETRY=$((SECONDS + 20))
    }
    game_wait 'game-ui landscape-held pixels=[0-9]+x[0-9]+' landscape_poll
    # A swapchain of the landscape size, upright or with its sides exchanged for a quarter turn. An
    # earlier portrait line does not match.
    if [[ $renderer == vulkan ]]; then
        held=$(logs | grep -oE 'game-ui landscape-held pixels=[0-9]+x[0-9]+' | tail -n 1)
        held=${held##*=}
        game_wait "game-ui swapchain extent=(${held} transform=(IDENTITY|ROTATE_180)|${held#*x}x${held%x*} transform=ROTATE_(90|270))"
    fi
    game_wait 'game-tour hud anchors=7 live=[0-9]+'
    wait_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not have focus"

    # 2. HOME, 2 s in the background (the App draws no frames there), then back to the front.
    #    SDL blocks the app's event pump while it is paused, so it logs its "suspended" line and
    #    its "resumed" line together, after the return. On Android 7+ SDL pauses the app in
    #    onStop, not onPause (SDLActivity.mHasMultiWindow), and its background and foreground
    #    events come from onStop and onStart: an onPause and onResume alone (the launcher's focus
    #    before its window is up) are no background. So the return waits until the activity is
    #    really stopped (SDLActivity's "onStop()" line), pressing HOME again if it is not
    #    (home_until_stopped), and each wait after it has a cap of its own.
    home_until_stopped
    sleep 2
    starts=$(count ' SDL *: onStart\(\)')
    say "back to the front: am start (onStart lines so far: $starts)"
    adbx shell am start -n "$ACTIVITY"
    wait_count ' SDL *: onStart\(\)' $((starts + 1)) "$MARKER_TIMEOUT"
    game_wait 'game-ui suspended screen=hud' '' "$LIFECYCLE_CAP"
    game_wait 'game-ui resumed screen=hud focus=' '' "$LIFECYCLE_CAP"
    game_wait 'game-tour lifecycle ok' '' "$LIFECYCLE_CAP"
    # Its line must be in the log before 3a counts the lines of its own re-creation.
    game_wait 'game-ui frame-after-resume' '' "$LIFECYCLE_CAP"
    wait_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not have focus after the return"

    # 3. Rotate. The tour's resized step began in the frame that logged "lifecycle ok" and logged
    #    the window's size, so this size change is the one it measures. The return from HOME may
    #    already have turned the app to the launcher's portrait (the emulator's launcher is
    #    portrait-only), whatever user_rotation says: rotate away from the size the app logged,
    #    to portrait from landscape, else to landscape (through reverse landscape, so
    #    user_rotation really changes). The rest of the tour runs in the new orientation.
    game_wait 'game-ui waiting-for-rotation pixels=[0-9]+x[0-9]+'
    # 3a. While the tour waits for the rotation: an activity re-creation. The same process, the App
    #     attached to the new activity ("wb::App: activity re-created"), then a background and a
    #     foreground, and a scene drawn after it on the new surface ("game-ui frame-after-resume").
    #     The tour then goes on and must still finish with 0.
    recreate_embedded "game" 'wb::App: activity re-created' 'game-ui frame-after-resume'
    settle_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not hold the focus after the re-creation"
    # 3b. The same with the App's release held until SDL resumed the new surface: SDL sends no
    #     lifecycle event for it, and the App applies the background and the foreground itself
    #     ("wb::App: the re-creation's pause was cancelled"), then draws again. In both runs (SDL's
    #     renderer and Vulkan): a few seconds each against GAME_CAP's 900.
    RECREATE_LATE=1 recreate_embedded "game (late release)" 'wb::App: activity re-created' \
        "wb::App: the re-creation's pause was cancelled" 'game-ui frame-after-resume'
    settle_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not hold the focus after the re-creation"
    # The tour's resized step ends on any held size change: one the re-creation made (the new
    # window at another size) would end it before the rotation, which would then land in a
    # checked step. Say so plainly instead.
    if (($(count 'game-tour resized ok') > 0)); then
        logs | tr -d '\r' | grep -E 'game-ui (window-size|waiting-for-rotation)' | tail -n 5 >&2 || true
        die "game: the re-creation changed the window's size and ended the tour's rotation wait (game-tour resized ok before the rotation)"
    fi
    read -r PW PH <<<"$(app_pixels game-ui\ waiting-for-rotation)"
    [[ -n ${PH:-} ]] || die "cannot parse the waiting-for-rotation line"
    # Once more just before the rotation: a size change from the re-creation that settled after
    # the check above would end the rotation wait too.
    (($(count 'game-tour resized ok') == 0)) ||
        die "game: the re-creation changed the window's size and ended the tour's rotation wait (game-tour resized ok before the rotation)"
    if ((PW > PH)); then
        say "the app is ${PW}x${PH} px: rotating to portrait"
        rotate_to portrait
    else
        say "the app is ${PW}x${PH} px: rotating to landscape"
        rotate_to landscape
    fi
    game_wait 'game-tour resized ok'

    # 4. The rest of the tour, then the exit.
    for marker in 'game-tour camera yaw=-?[0-9.]+ fov=[0-9.]+' 'game-tour fired hits=[1-9][0-9]*' 'game-tour chat sent' 'game-tour pause blur' \
        'game-tour inventory moved' 'game-tour settings preset=phone' \
        'game-tour controls sprint=@LeftShift fire=Mouse Secondary' 'game-tour terminal clicked' \
        'game-tour quit-to-menu' 'game-ui-exit code=0'; do
        game_wait "$marker"
    done
    # In the tour's order, each step once.
    steps=$(logs | tr -d '\r' | sed -n 's/.*game-tour \([a-z-]*\).*/\1/p' | tr '\n' ' ')
    want='menu lobby joined hud lifecycle resized camera fired chat pause inventory settings controls terminal quit-to-menu '
    [[ $steps == "$want" ]] || die "the tour's steps were '$steps', want '$want'"
    say "tour steps in order: $steps"
    # Where the time went, what reached the window, per step, and every window size.
    logs | tr -d '\r' | grep -E 'game-ui (step-time|frames|window-size) ' | sed 's/.*SDL\/APP *: /android smoke: /' || true
    # main returned: SDL finishes the activity (Android may keep the process cached), so the
    # activity leaves the front.
    game_wait 'SDL *: Finished main function'
    end=$((SECONDS + MARKER_TIMEOUT))
    while ((SECONDS < end)) && [[ $(focus) == "$ACTIVITY" ]]; do require_alive; sleep 1; done
    [[ $(focus) != "$ACTIVITY" ]] || die "$ACTIVITY still has focus $MARKER_TIMEOUT s after main returned"
    say "main returned and the activity finished (focus '$(focus)')"
    [[ $renderer != vulkan ]] || say_turned 'game-ui swapchain extent='
    say PASS
    exit 0
fi

# --- smoke -----------------------------------------------------------------------------------------
# The marker texts are those of tests/mobile/smoke_app.cpp.
start_app 'WB_SMOKE frames=' -n "$ACTIVITY" --es wb_args "--wb-smoke-continuous"

# 1. Frames.
wait_for 'WB_SMOKE frames=10' "$MARKER_TIMEOUT"
# 1-settings. The system settings the app follows, logged at startup ("settings text-scale=<f>
#     reduced-motion=<0|1> appearance=<unknown|light|dark>"): the defaults, so step 6b's waits
#     cannot pass on values an earlier run left behind.
wait_for 'WB_SMOKE settings text-scale=1\.00 reduced-motion=0 appearance=(unknown|light|dark)[[:space:]]*$' "$MARKER_TIMEOUT"
# 1-asset. The APK asset (wb_add_app ASSETS, the Gradle wbApps map) read by relative path.
wait_for 'WB_SMOKE asset (ok|missing)' "$MARKER_TIMEOUT"
logs | grep -qE 'WB_SMOKE asset ok bytes=[0-9]+' || { dump_app_log; die "the APK asset is missing"; }
# 1-places. The file system's places start with the app's own storage (sdl3::phonePlaces).
wait_for 'WB_SMOKE places=Documents,Cache' "$MARKER_TIMEOUT"
# 1a. The glow widget's halo, drawn again offscreen on the app's GPU device and read back (3c
#     effects on the device). A failed probe logs "WB_SMOKE effect-glow fail ...".
wait_for 'WB_SMOKE effect-glow (ok|fail)' "$MARKER_TIMEOUT"
line=$(logs | grep -E 'WB_SMOKE effect-glow (ok|fail)' | tail -n 1)
grep -qE 'WB_SMOKE effect-glow ok' <<<"$line" || { dump_app_log; die "the glow probe failed: $line"; }
# 1b. The checkbox's tick mark (a theme texture("probe/tick") over a looping 4-frame frames()
#     skin), read back in the same offscreen draw (3d skins on the device). A failed probe logs
#     "WB_SMOKE skin-mark fail ...".
wait_for 'WB_SMOKE skin-mark (ok|fail)' "$MARKER_TIMEOUT"
line=$(logs | grep -E 'WB_SMOKE skin-mark (ok|fail)' | tail -n 1)
grep -qE 'WB_SMOKE skin-mark ok' <<<"$line" || { dump_app_log; die "the skin probe failed: $line"; }
# 1c. Game input (3e): wb::App starts a mobile app in the Touch family ("input-family=touch"), an
#     injected touch drag on a VirtualStick gives a value ("touch-stick ok value=<x>,<y>") and a
#     ButtonPrompt's glyph is in the draw data ("prompt ok"). A failed probe logs "... fail ...".
wait_for 'WB_SMOKE input-family=' "$MARKER_TIMEOUT"
logs | grep -qE 'WB_SMOKE input-family=touch' || { dump_app_log; die "the input family is not touch"; }
# 1c'. The platform's gesture defaults (Android: long press 0.40 s, double tap 0.30 s, slop 8,
#      stretch overscroll, haptics on), logged with the family.
wait_for 'WB_SMOKE gesture-defaults long-press=0\.40 double-tap=0\.30 slop=8 overscroll=stretch haptics=1$' "$MARKER_TIMEOUT"
# 1c''. The touch selection's handle look (Android: teardrop), logged with the family.
wait_for 'WB_SMOKE selection-handles=teardrop$' "$MARKER_TIMEOUT"
wait_for 'WB_SMOKE touch-stick (ok|fail)' "$MARKER_TIMEOUT"
line=$(logs | grep -E 'WB_SMOKE touch-stick (ok|fail)' | tail -n 1)
grep -qE 'WB_SMOKE touch-stick ok value=[-0-9.]+,[-0-9.]+' <<<"$line" || { dump_app_log; die "the touch stick probe failed: $line"; }
wait_for 'WB_SMOKE prompt (ok|fail)' "$MARKER_TIMEOUT"
line=$(logs | grep -E 'WB_SMOKE prompt (ok|fail)' | tail -n 1)
grep -qE 'WB_SMOKE prompt ok' <<<"$line" || { dump_app_log; die "the prompt probe failed: $line"; }
# 1d. HUD (3f): a world anchor placed at the window's centre with one transient live
#     ("hud ok anchor=<x>,<y> transients=1"), and the minimap's centre read back in the glow
#     probe's offscreen draw, its map's green within 2 ("minimap ok pixel=..."). A failed probe
#     logs "... fail ...".
wait_for 'WB_SMOKE hud (ok|fail)' "$MARKER_TIMEOUT"
line=$(logs | grep -E 'WB_SMOKE hud (ok|fail)' | tail -n 1)
grep -qE 'WB_SMOKE hud ok anchor=[0-9]+,[0-9]+ transients=1' <<<"$line" || { dump_app_log; die "the HUD probe failed: $line"; }
wait_for 'WB_SMOKE minimap (ok|fail)' "$MARKER_TIMEOUT"
line=$(logs | grep -E 'WB_SMOKE minimap (ok|fail)' | tail -n 1)
grep -qE 'WB_SMOKE minimap ok pixel=' <<<"$line" || { dump_app_log; die "the minimap probe failed: $line"; }
# Taps and keys go to the focused window: make sure that is the app.
wait_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not have focus"
# 1e. Accessibility (Layer 4e): a uiautomator dump of the app holds its widgets as the virtual
#     views of the SDL surface's node provider: the Tap button (android.widget.Button, text "Tap",
#     its bounds within 2 px of the app's "a11y-button-rect=<l>,<t>,<r>,<b>"), the slider
#     (android.widget.SeekBar) and the title ("WidgetBox smoke").
a11y_check "accessibility"

# The display size in pixels (an override, when one is set, comes last).
size=$(adbx shell wm size | tr -d '\r' | sed -n 's/.*size: *\([0-9]*x[0-9]*\).*/\1/p' | tail -n 1)
W=${size%x*}
H=${size#*x}
[[ $W =~ ^[0-9]+$ && $H =~ ^[0-9]+$ ]] || die "cannot parse 'wm size': $size"
say "display ${W}x${H} px"

# 2. Tap the button.
adbx shell input tap $((W / 2)) $((H * 35 / 100))
wait_for 'WB_SMOKE tap$' "$MARKER_TIMEOUT"

# 2'. Hold the button for 2 s (a motionevent DOWN and UP at the tap's point; API 33 has it): the
#     LongPressRecognizer logs "long-press" and its Medium haptic "haptic=medium", which reaches
#     the device through the native module: LONG_PRESS (0) on the SDL view, logged by the debug
#     build's WidgetBoxNative ("haptic 0 -> true": the emulator has a vibrator HAL). The held
#     press is cancelled, so no new "tap" follows (checked after the swipe below). One shell on
#     the device (as the 4a holds): with two, a starved emulator delivered the press and the
#     release in one update, a tap.
taps=$(count 'WB_SMOKE tap$')
adbx shell "input motionevent DOWN $((W / 2)) $((H * 35 / 100)); sleep 2; input motionevent UP $((W / 2)) $((H * 35 / 100))"
wait_for 'WB_SMOKE long-press$' "$MARKER_TIMEOUT"
wait_for 'WB_SMOKE haptic=medium$' "$MARKER_TIMEOUT"
wait_for 'WidgetBoxNative: haptic 0 -> true' "$MARKER_TIMEOUT"

# 2a. Swipe up over the list (between the button and the probe): it scrolls past one row. Where:
#     the app's newest "list-swipe <x> <fromY> <toY>" (physical pixels); fixed screen fractions
#     missed the list on a tall phone and pressed the Tap button instead.
wait_for 'WB_SMOKE list-swipe [0-9]+ [0-9]+ [0-9]+' "$MARKER_TIMEOUT"
read -r SX SY1 SY2 < <(logs | tr -d '\r' | sed -n 's/.*WB_SMOKE list-swipe \([0-9]*\) \([0-9]*\) \([0-9]*\)[[:space:]]*$/\1 \2 \3/p' | tail -n 1)
adbx shell input swipe "$SX" "$SY1" "$SX" "$SY2" 300
wait_for 'WB_SMOKE list-scrolled' "$MARKER_TIMEOUT"
# The long press's UP was handled long before this swipe finished: it made no click.
(($(count 'WB_SMOKE tap$') == taps)) || die "the long press was followed by a tap"

# 2b. Dock: long-press tab B and drag it into the right side zone of its stack, at the physical
#     pixel points the app logs ("dock-ready <tabX> <tabY> <dropX> <dropY>", the newest line); the
#     app logs "dock=split" once B's stack sits right of A's. A touch drag needs a long press
#     (kLongPressSeconds within kLongPressSlop, judged at the first Move past the slop), so a
#     plain "input swipe" (it moves at once) would scroll the tab strip instead. The press, a 1 s
#     hold, the moves and the release are injected with "input motionevent" ("input draganddrop"
#     holds only the system long-press timeout, 400 ms by default, under kLongPressSeconds, so it
#     never docks on the API 33 image).
wait_for 'WB_SMOKE dock-ready [0-9]+ [0-9]+ [0-9]+ [0-9]+' "$MARKER_TIMEOUT"
# The read-only TextEdit beside the dock space was laid out and painted (no input goes to it).
wait_for 'WB_SMOKE textedit-ready' "$MARKER_TIMEOUT"
# The one-line Lua TextEdit was painted with a keyword span from widgetbox::code's highlighter
# (logged at once when the app was built without the module).
wait_for 'WB_SMOKE code-ready' "$MARKER_TIMEOUT"
dock_points() {
    logs | tr -d '\r' | sed -n 's/.*WB_SMOKE dock-ready \([0-9]* [0-9]* [0-9]* [0-9]*\)[[:space:]]*$/\1/p' | tail -n 1
}
read -r TX TY DX DY <<<"$(dock_points)"
[[ -n ${DY:-} ]] || die "cannot parse the dock-ready line"
say "dock drag from $TX,$TY to $DX,$DY px"
moves=
for i in 1 2 3 4 5 6 7 8; do
    moves+="input motionevent MOVE $((TX + (DX - TX) * i / 8)) $((TY + (DY - TY) * i / 8)); "
done
adbx shell "input motionevent DOWN $TX $TY; sleep 1; ${moves}input motionevent UP $DX $DY"
wait_for 'WB_SMOKE dock=split' "$MARKER_TIMEOUT"

# 3. Tap the text probe: the keyboard shows. The native module reports its rectangle in window
#    coordinates ("keyboard-rect=<x>,<y>,<w>,<h>", layout units, a height above 0), and the probe,
#    which the keyboard would cover in the full-size window, ends up above it
#    ("probe-above-keyboard=1"): on this API 33 image (not edge to edge) adjustResize shrinks the
#    window above the keyboard, whose rectangle then starts at the window's bottom edge; an
#    edge-to-edge window keeps its size and keyboard avoidance lifts the probe.
KEYBOARD_RECT='WB_SMOKE keyboard-rect=-?[0-9]+,-?[0-9]+,[0-9]+,[1-9][0-9]*[[:space:]]*$'
size_line() { logs | tr -d '\r' | sed -n 's/.*WB_SMOKE \(size=.*\)$/\1/p' | tail -n 1; }
size_before=$(size_line)
adbx shell input tap $((W / 2)) $((H * 80 / 100))
wait_for 'WB_SMOKE keyboard=1' "$MARKER_TIMEOUT"
wait_ime_shown "$MARKER_TIMEOUT"
wait_count "$KEYBOARD_RECT" 1 "$MARKER_TIMEOUT"
wait_count 'WB_SMOKE probe-above-keyboard=1' 1 "$MARKER_TIMEOUT"
say "window size before the keyboard: $size_before; with it up: $(size_line)"

# 3a. Back with the keyboard up closes only the keyboard: the IME takes the Back, so neither the
#     focused probe (which logs "probe back" for any Back it sees) nor the app's own Back handler
#     (step 8) gets it.
probe_backs=$(count 'WB_SMOKE probe back')
adbx shell input keyevent KEYCODE_BACK
wait_count 'WB_SMOKE keyboard=0' 1 "$MARKER_TIMEOUT"
wait_count 'WB_SMOKE keyboard-rect=none' 1 "$MARKER_TIMEOUT"
sleep 1  # let a Back that leaked past the IME reach the app
(($(count 'WB_SMOKE probe back') == probe_backs)) || die "Back that closed the keyboard reached the probe, so the IME did not take it"
(($(count 'WB_SMOKE back handled') == 0)) || die "Back that closed the keyboard reached the App's Back handler"
app_running || die "$PACKAGE is gone after Back closed the keyboard"

# 3b. A tap on the still-focused probe brings the keyboard back.
adbx shell input tap $((W / 2)) $((H * 80 / 100))
wait_count 'WB_SMOKE keyboard=1' 2 "$MARKER_TIMEOUT"
wait_ime_shown "$MARKER_TIMEOUT"
wait_count "$KEYBOARD_RECT" 2 "$MARKER_TIMEOUT"
wait_count 'WB_SMOKE probe-above-keyboard=1' 2 "$MARKER_TIMEOUT"

# 4. Type: the probe logs its whole text, then moves focus to the button, which closes the keyboard.
adbx shell input text hello
wait_for 'WB_SMOKE text=.*hello[[:space:]]*$' "$MARKER_TIMEOUT"
wait_count 'WB_SMOKE keyboard=0' 2 "$MARKER_TIMEOUT"
wait_count 'WB_SMOKE keyboard-rect=none' 2 "$MARKER_TIMEOUT"

# 4a. Touch selection (4b): a 2 s hold on a word, at the physical pixel points the app logs
#     ("hold-points <probeX> <probeY> <editX> <editY>", the newest line). Held on the read-only
#     TextEdit's first row, the edit bar shows Copy and Select All ("edit-bar items=Copy,Select
#     All"). Held on the probe's "hello", the word is selected with the Medium haptic ("touch-select
#     text=<word>", "haptic=medium"). After each the app focuses the button, so the keyboard closes
#     and the later Back steps see the state they expect. Each hold is one shell on the device
#     (as the dock drag), after the keyboard has finished closing: a starved emulator that stalls
#     the app past the hold would otherwise deliver the press and the release in one update, a
#     tap. The TextEdit logs "edit touch down|up|cancel t=<s>" and "edit touch-held" for a failure.
wait_ime_hidden "$MARKER_TIMEOUT"
hold_points() {
    logs | tr -d '\r' | sed -n 's/.*WB_SMOKE hold-points \([0-9]* [0-9]* [0-9]* [0-9]*\)[[:space:]]*$/\1/p' | tail -n 1
}
read -r PX PY EX EY <<<"$(hold_points)"
[[ -n ${EY:-} ]] || die "cannot parse the hold-points line"
say "hold the TextEdit at $EX,$EY and the probe at $PX,$PY px"
adbx shell "input motionevent DOWN $EX $EY; sleep 2; input motionevent UP $EX $EY"
wait_for 'WB_SMOKE edit-bar items=Copy,Select All(,More)?$' "$MARKER_TIMEOUT"
mediums=$(count 'WB_SMOKE haptic=medium$')
adbx shell "input motionevent DOWN $PX $PY; sleep 2; input motionevent UP $PX $PY"
wait_for 'WB_SMOKE touch-select text=[^[:space:]]+' "$MARKER_TIMEOUT"
wait_count 'WB_SMOKE haptic=medium$' $((mediums + 1)) "$MARKER_TIMEOUT"

# 5. HOME: suspended.
home_until 'WB_SMOKE lifecycle=DidEnterBackground suspended=1' $(($(count 'WB_SMOKE lifecycle=DidEnterBackground suspended=1') + 1))
wait_for 'WB_SMOKE lifecycle=DidEnterBackground suspended=1' "$MARKER_TIMEOUT"

# 6. Back to the front: a frame is drawn.
adbx shell am start -n "$ACTIVITY"
wait_for 'WB_SMOKE frame-after-resume' "$MARKER_TIMEOUT"

# 6a. Low memory: the App trims (text layouts, glyph pages, the renderer's layer textures) before
#     the app's handler, which logs what was freed; then the app still draws (its next frame logs
#     "frame-after-low-memory"). Counted: SDL reports every onTrimMemory as LOW_MEMORY, so the
#     system may already have sent some (HOME in step 5 sends TRIM_MEMORY_UI_HIDDEN).
trims=$(count 'WB_SMOKE low-memory freed=')
drawn=$(count 'WB_SMOKE frame-after-low-memory')
# The system lowers the process's recorded trim level only once it has seen the return to the
# front, which can lag the first frame: until then it refuses a level below the one HOME sent
# ("Unable to set a higher trim level than current level"). Retried for a while; any other
# failure stops the run.
for attempt in $(seq 1 20); do
  out=$(adbx shell am send-trim-memory "$PACKAGE" RUNNING_LOW 2>&1) && ! grep -q Exception <<<"$out" && break
  grep -q 'Unable to set a higher trim level' <<<"$out" || die "send-trim-memory failed: $out"
  ((attempt < 20)) || die "the system still refused RUNNING_LOW after 20 s: $out"
  sleep 1
done
wait_count 'WB_SMOKE low-memory freed=' $((trims + 1)) "$MARKER_TIMEOUT"
line=$(logs | tr -d '\r' | grep -E 'WB_SMOKE low-memory freed=' | tail -n 1)
grep -qE 'WB_SMOKE low-memory freed=[1-9]' <<<"$line" || die "the trim after resume freed nothing: $line"
wait_count 'WB_SMOKE frame-after-low-memory' $((drawn + 1)) "$MARKER_TIMEOUT"

# 6b. System settings, followed live: the font scale (a configuration change the native module
#     reads), the animator duration scale (a content observer; 0 is reduced motion) and night
#     mode (SDL's system theme). Changed only on this emulator, through adbx; the EXIT trap puts
#     them back on every exit.
# The newest settings line (Java reports the device's values just after the startup line, which
# holds the Context's defaults) must still be the defaults, so the waits below see real changes.
line=$(logs | tr -d '\r' | grep -E 'WB_SMOKE settings ' | tail -n 1)
grep -qE 'WB_SMOKE settings text-scale=1\.00 reduced-motion=0 ' <<<"$line" || die "the settings before step 6b are not the defaults: $line"
adbx shell settings put system font_scale 1.3
wait_for 'WB_SMOKE settings text-scale=1\.30 ' "$MARKER_TIMEOUT"
adbx shell settings put global animator_duration_scale 0
wait_for 'WB_SMOKE settings text-scale=1\.30 reduced-motion=1 ' "$MARKER_TIMEOUT"
adbx shell cmd uimode night yes
wait_for 'WB_SMOKE settings text-scale=1\.30 reduced-motion=1 appearance=dark[[:space:]]*$' "$MARKER_TIMEOUT"
# Put the three back now, not only in the EXIT trap, so the rotation and Back steps below run on
# a default emulator (on CI the final Back went unanswered with them still set), and wait until
# the app follows them back.
defaults=$(count 'WB_SMOKE settings text-scale=1\.00 reduced-motion=0 appearance=light[[:space:]]*$')
adbx shell settings put system font_scale 1.0
adbx shell settings put global animator_duration_scale 1
adbx shell cmd uimode night no
wait_count 'WB_SMOKE settings text-scale=1\.00 reduced-motion=0 appearance=light[[:space:]]*$' $((defaults + 1)) "$MARKER_TIMEOUT"

# 7. Rotate to landscape: a size line with w > h. Halfway through the wait without one, the
#    rotation is set again, through 0 so the setting really changes (once on CI the emulator
#    ignored the first change: no configuration change, no surface change).
adbx shell settings put system accelerometer_rotation 0
adbx shell settings put system user_rotation 1
landscape=
resent=
end=$((SECONDS + MARKER_TIMEOUT))
while ((SECONDS < end)); do
    require_alive
    if [[ -z $resent ]] && ((end - SECONDS < MARKER_TIMEOUT / 2)); then
        say "no landscape size line yet; setting the rotation again"
        adbx shell settings put system user_rotation 0
        adbx shell settings put system user_rotation 1
        resent=1
    fi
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

# 8. Back, handled by the app, once the app keeps the focus.
settle_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not keep the focus after the rotation"
adbx shell input keyevent KEYCODE_BACK
wait_for 'WB_SMOKE back handled' "$MARKER_TIMEOUT"

# 9. Back again, now the system action: the activity finishes (quit code=0, the process exits) or
#    the task moves to the background (the app is suspended and stays alive).
backgrounds=$(count 'WB_SMOKE lifecycle=DidEnterBackground')
settle_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not keep the focus before the system Back"
adbx shell input keyevent KEYCODE_BACK
outcome=
grace=
end=$((SECONDS + MARKER_TIMEOUT))
while ((SECONDS < end)); do
    require_alive
    if logs | grep -E 'WB_SMOKE quit code=0' >/dev/null; then
        outcome=finished
        break
    fi
    if (($(count 'WB_SMOKE lifecycle=DidEnterBackground') > backgrounds)); then
        # A finishing activity is paused first: give its quit 10 s before calling it backgrounded.
        grace=${grace:-$SECONDS}
        if ((SECONDS - grace >= 10)); then
            outcome=background
            break
        fi
    fi
    sleep 1
done
case $outcome in
finished)
    say "saw: $(logs | grep -E 'WB_SMOKE quit code=0' | tail -n 1)"
    end=$((SECONDS + 10))
    while ((SECONDS < end)) && app_running; do sleep 1; done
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

# --- Helpers of the configuration-change and re-creation steps (9a, 9b, 11, 14) -------------------
tap_point() { logs | tr -d '\r' | sed -n 's/.*WB_SMOKE tap-point \([0-9]* [0-9]*\)[[:space:]]*$/\1/p' | tail -n 1; }
counter() { logs | tr -d '\r' | sed -n 's/.*WB_SMOKE counter=\([0-9]*\)[[:space:]]*$/\1/p' | tail -n 1; }
size_now() { logs | tr -d '\r' | sed -n 's/.*WB_SMOKE \(size=.*\)$/\1/p' | tail -n 1; }
# The newest tap-point once it held for 2 s (after a re-creation the window resizes a few times as
# the keyboard comes back, and the button moves with it).
stable_tap_point() {
    local a b end=$((SECONDS + MARKER_TIMEOUT))
    b=$(tap_point)
    while ((SECONDS < end)); do
        require_alive
        sleep 2
        a=$b
        b=$(tap_point)
        [[ -n $b && $a == "$b" ]] && { echo "$b"; return 0; }
    done
    echo "$b"
}
tap_button() {
    local tx ty
    read -r tx ty <<<"$(stable_tap_point)"
    [[ -n ${ty:-} ]] || die "cannot parse the tap-point line"
    adbx shell input tap "$tx" "$ty"
}
# ready_after_recreation <what>: input can reach the re-created activity. Signals that are always
# there after a re-creation (the caller has already seen the app's frame-after-resume after it):
# the window manager names the activity focused for 3 checks in a row (settle_focus). SDL's own
# focus line is not one: a same-task re-creation through recreate() reports no focus change
# (seen on the API 33 image), so it is only logged when it shows.
ready_after_recreation() {
    settle_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not hold the focus after $1"
    if (($(logs | grep -nE "$KEPT|SDL *: onWindowFocusChanged\(\): true" | tail -n 1 | grep -c 'onWindowFocusChanged') > 0)); then
        say "$1: SDL reported the focus too"
    fi
}
# tap_counts <counter before> <what>: taps the button until the app logs counter=<before + 1>, at
# most 3 taps, 10 s apart. The window manager can name the new window focused a moment before it
# takes touches; a tap sent then is dropped, and the next one counts. More than one tap counting
# shows as counter=<before + 2>, which fails (after a retry, checked once the earlier tap's 10 s
# have passed, so a late tap is seen too).
tap_counts() {
    local want=$(($1 + 1)) try
    for try in 1 2 3; do
        tap_button
        if poll_count "WB_SMOKE counter=$want\$" 1 10; then
            # After a retry an earlier tap may only have been late, not dropped: give it the full
            # 10 s window before checking that no second tap counted.
            if ((try == 1)); then sleep 1; else say "$2: the tap counted at try $try"; sleep 10; fi
            (($(count "WB_SMOKE counter=$((want + 1))\$") == 0)) || die "$2: more than one tap counted"
            return 0
        fi
    done
    dump_app_log
    die "$2: no tap counted in 3 tries (counter stays at $1)"
}
# same_process <what>: the pid is unchanged and main started once.
same_process() {
    local now
    now=$(adbx shell pidof "$PACKAGE" | tr -d '\r')
    [[ $now == "$pid" ]] || { dump_app_log; die "the pid changed across $1: $pid, then '$now'"; }
    (($(count 'WB_SMOKE main-start') == 1)) || { dump_app_log; die "main started $(count 'WB_SMOKE main-start') times"; }
    # Drawing goes to the live surface: no stream of "BufferQueue has been abandoned" errors. One
    # failed acquire as the surface changes is how SDL learns it is lost (seen once locally, 3 s
    # after the picker re-creation), so the count is taken after 2 s and must then stay put for 2 s.
    local abandoned
    sleep 2
    abandoned=$(count "^.* $pid +[0-9]+ E BufferQueueProducer: .*abandoned")
    sleep 2
    (($(count "^.* $pid +[0-9]+ E BufferQueueProducer: .*abandoned") == abandoned)) ||
        { logs | grep -E 'abandoned|E vulkan' | tail -n 5 >&2; die "the app draws to an abandoned surface after $1"; }
    say "$1: pid $now, main-start x1"
}
# go_home: HOME, and the app's DidEnterBackground.
go_home() {
    local backgrounds
    backgrounds=$(count 'WB_SMOKE lifecycle=DidEnterBackground')
    adbx shell input keyevent KEYCODE_HOME
    wait_count 'WB_SMOKE lifecycle=DidEnterBackground' $((backgrounds + 1)) "$MARKER_TIMEOUT"
}
# fresh_app [<wb_args>] [nofocus]: the app again in a fresh process with a cleared log, past its
# frame 10; then (unless nofocus) focused and taking input. Sets pid.
fresh_app() {
    local args=${1:-}
    adbx shell am force-stop "$PACKAGE"
    adbx logcat -c
    if [[ -n $args ]]; then
        start_app 'WB_SMOKE frames=' -n "$ACTIVITY" --es wb_args "'$args'"  # one device-shell word
    else
        start_app 'WB_SMOKE frames=' -n "$ACTIVITY"
    fi
    wait_for 'WB_SMOKE frames=10' "$MARKER_TIMEOUT"
    pid=$(adbx shell pidof "$PACKAGE" | tr -d '\r')
    [[ $pid =~ ^[0-9]+$ ]] || die "cannot read the pid of $PACKAGE ($pid)"
    [[ ${2:-} == nofocus ]] && return 0
    wait_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not have focus"
    # The window manager names the activity focused before its window takes input: a tap sent
    # then is dropped (seen once, 4 s between the two on a loaded host). SDL's own focus line
    # comes when it does.
    wait_for 'SDL *: onWindowFocusChanged\(\): true' "$MARKER_TIMEOUT"
}
# not_recreated <what>: no activity re-creation since the log was cleared, looked for every
# second for 6 s, then same_process (4 s more), then once again: a re-creation a slow emulator
# dispatches late keeps the same pid, so only these lines show it.
recreated_lines() {
    echo $(($(count 'WidgetBoxActivity *: (activity re-created|re-creation starts)') +
        $(count 'wb::App: activity re-created')))
}
not_recreated() {
    local i
    for i in 1 2 3 4 5 6; do
        sleep 1
        (($(recreated_lines) == 0)) || { dump_app_log; die "$1 re-created the activity"; }
    done
    same_process "$1"
    (($(recreated_lines) == 0)) || { dump_app_log; die "$1 re-created the activity"; }
}
# wait_after <earlier ERE> <later ERE> <seconds>: waits until a line matching <later> follows the
# newest line matching <earlier>.
wait_after() {
    local end=$((SECONDS + $3)) out a b
    while ((SECONDS < end)); do
        require_alive
        out=$(logs)
        a=$(grep -nE -- "$1" <<<"$out" | tail -n 1 | cut -d: -f1)
        b=$(grep -nE -- "$2" <<<"$out" | tail -n 1 | cut -d: -f1)
        if [[ -n $a && -n $b ]] && ((b > a)); then
            say "saw /$2/ after /$1/"
            return 0
        fi
        sleep 1
    done
    logs | tail -n 200 >&2
    dump_app_log
    die "no /$2/ after /$1/ within $3 s"
}

# live_activities: the app collects its garbage (the intent extra wb_gc, WidgetBoxActivity's
# debug-only hook: "test gc done"), then dumpsys meminfo counts the process's live Activity
# instances ("Activities:", Debug.countInstancesOfClass, which collects first and counts only
# reachable ones) into LIVE. 1 is the current activity; each destroyed one still reachable adds 1.
live_activities() {
    local gcs
    gcs=$(count 'WidgetBoxActivity *: test gc done')
    adbx shell am start -n "$ACTIVITY" --ez wb_gc true >/dev/null
    wait_count 'WidgetBoxActivity *: test gc done' $((gcs + 1)) "$MARKER_TIMEOUT" >/dev/null
    LIVE=$(adbx shell dumpsys meminfo "$PACKAGE" | tr -d '\r' | sed -n 's/.*Activities: *\([0-9]*\).*/\1/p' | head -n 1)
    [[ $LIVE =~ ^[0-9]+$ ]] || die "cannot read the Activities count of dumpsys meminfo $PACKAGE"
}
# record_activities <what>: the live count after <what>, for the log (growth per re-creation).
record_activities() {
    sleep 5
    live_activities
    say "live activities $1: $LIVE"
}
# heap_evidence <what>: a heap dump of the app (am dumpheap; the file is complete once its size
# holds for 3 s), pulled into WB_SMOKE_DUMP_DIR (default: the APK's directory, the CI build
# directory), converted with platform-tools' hprof-conv and read by tools/mobile/hprof_paths.py:
# the shortest reference chain from a GC root to each WidgetBoxActivity, with the root's kind.
heap_evidence() {
    local dev=/data/local/tmp/wb-smoke-heap.hprof dir=${WB_SMOKE_DUMP_DIR:-$(dirname "$APK")} size last=-1 same=0 end
    local raw out conv=$ANDROID_SDK_ROOT/platform-tools/hprof-conv
    local analyzer
    analyzer=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/hprof_paths.py
    mkdir -p "$dir"
    raw=$dir/$PACKAGE-heap-android.hprof
    out=$dir/$PACKAGE-heap.hprof
    adbx shell rm -f "$dev"
    say "heap dump of pid $pid ($1) to $dev"
    adbx shell am dumpheap "$pid" "$dev" || { say "am dumpheap failed"; return 0; }
    end=$((SECONDS + 120))
    while ((SECONDS < end)); do
        require_alive
        size=$(adbx shell stat -c %s "$dev" 2>/dev/null | tr -d '\r')
        if [[ $size =~ ^[0-9]+$ ]] && ((size > 0 && size == last)); then
            same=$((same + 1))
            ((same >= 3)) && break
        else
            same=0
        fi
        last=${size:--1}
        sleep 1
    done
    ((same >= 3)) || { say "the heap dump did not complete within 120 s (size ${size:-none})"; return 0; }
    adbx pull "$dev" "$raw" >/dev/null || { say "cannot pull $dev"; return 0; }
    adbx shell rm -f "$dev"
    say "heap dump: $raw ($size bytes)"
    if [[ -x $conv ]] && "$conv" "$raw" "$out"; then
        say "converted: $out"
    else
        say "hprof-conv missing or failed; the analyzer reads the ART dump itself"
        out=$raw
    fi
    if command -v python3 >/dev/null; then
        python3 -I "$analyzer" "$out" --class org.widgetbox.app.WidgetBoxActivity 2>&1 | sed 's/^/android smoke: heap: /' || true
    else
        say "python3 missing: run tools/mobile/hprof_paths.py $out yourself"
    fi
}
# settle_activities <what> <re-creations>: the live count every 10 s, logged each time, until it
# is at most 2 for 3 counts in a row (or 1 once), for up to 90 s; LIVE holds the last count.
#   - 1 is the current activity. 2 is the bound after a kept re-creation: SDL 3.4.22 runs the app
#     inside SDLActivity.main(), an instance method it calls on the first activity on SDLThread
#     (SDLMain.run: SDLActivity.mSingleton.main()), so that frame holds the first activity for
#     the life of the process. A heap dump showed exactly that (round 3: the destroyed activity's
#     only roots are Java frames of SDLThread; the current one is held by a JNI global, the
#     native module's). Later activities are not held.
#   - Above 2 after 90 s: the meminfo objects, a heap dump with the reference chains
#     (heap_evidence), and the run fails.
settle_activities() {
    local end=$((SECONDS + 90)) t0=$SECONDS low=0
    while :; do
        sleep 10
        live_activities
        say "live activities $1 ($2 re-creations), after $((SECONDS - t0)) s: $LIVE"
        ((LIVE == 1)) && return 0
        if ((LIVE <= 2)); then
            low=$((low + 1))
            ((low >= 3)) && { say "$1: 1 destroyed activity stays (the first, held by SDL's main() frame)"; return 0; }
        else
            low=0
        fi
        ((SECONDS < end)) || break
    done
    adbx shell dumpsys meminfo "$PACKAGE" | tr -d '\r' | grep -A6 -E '^ *Objects' >&2 || true
    heap_evidence "$1"
    die "$1: $LIVE live activities 90 s after $2 re-creations, at most 2 expected (the current and the first; see the chains above)"
}

# 9a. Configuration changes that now re-lay out the running activity (configChanges lists
#     density, touchscreen, colorMode and assetsPaths): no re-creation, the same process, one
#     main. The app again, plain, with a tap on the button ("counter=1").
#       - "wm density 320": the app's window takes the new scale (a size line with "dpi=2": the
#         App's override of the density SDL read at startup) and a tap on the button, at the
#         point the app logs at the new scale, counts; "wm density reset": the old dpi again, and
#         a tap.
#       - A resource overlay enabled, then disabled (an assets-path change, as the wallpaper's
#         theme colours apply them): a configuration change logged by the system, no re-creation,
#         and a tap after each. The first disabled overlay of a short list (the EXIT trap disables
#         it again); none found is said, and that part skipped.
say "configuration changes without re-creation"
adbx shell wm density reset
fresh_app
density=$(adbx shell wm density | tr -d '\r' | sed -n 's/.*Physical density: *\([0-9]*\).*/\1/p' | tail -n 1)
[[ $density =~ ^[0-9]+$ ]] || die "cannot parse 'wm density' ($density)"
((density != 320)) || die "the display's density is already 320: the change would change nothing"
dpi_before=$(size_now | sed -n 's/.* dpi=\([0-9.]*\) .*/\1/p')
[[ -n $dpi_before ]] || die "cannot parse the dpi of the size line ($(size_now))"
tap_button
wait_for 'WB_SMOKE counter=1$' "$MARKER_TIMEOUT"
DENSITY_SET=1
adbx shell wm density 320
wait_for 'WB_SMOKE size=[0-9]+x[0-9]+ dpi=2 ' "$MARKER_TIMEOUT"
not_recreated '"wm density 320"'
tap_button
wait_for 'WB_SMOKE counter=2$' "$MARKER_TIMEOUT"
adbx shell wm density reset
# After the dpi=2 line (the startup line has the old dpi too).
wait_after 'WB_SMOKE size=[0-9]+x[0-9]+ dpi=2 ' "WB_SMOKE size=[0-9]+x[0-9]+ dpi=${dpi_before//./\\.} " "$MARKER_TIMEOUT"
DENSITY_SET=
not_recreated '"wm density reset"'
tap_button
wait_for 'WB_SMOKE counter=3$' "$MARKER_TIMEOUT"
overlays=$(adbx shell cmd overlay list 2>/dev/null | tr -d '\r' || true)
overlay=
for o in com.android.theme.font.notoserifsource com.android.theme.icon_pack.circular.android \
    com.android.theme.icon_pack.rounded.android com.android.theme.icon_pack.filled.android; do
    if grep -qE "^[[:space:]]*\[ \][[:space:]]+${o//./\\.}[[:space:]]*$" <<<"$overlays"; then
        overlay=$o
        break
    fi
done
if [[ -n $overlay ]]; then
    for action in enable disable; do
        changes=$(count 'ActivityTaskManager: Config changes=')
        c=$(counter)
        [[ $action == enable ]] && OVERLAY_SET=$overlay
        adbx shell cmd overlay "$action" "$overlay"
        [[ $action == disable ]] && OVERLAY_SET=
        wait_count 'ActivityTaskManager: Config changes=' $((changes + 1)) "$MARKER_TIMEOUT"
        not_recreated "cmd overlay $action $overlay"
        tap_button
        wait_for "WB_SMOKE counter=$((c + 1))\$" "$MARKER_TIMEOUT"
    done
    say "overlay $overlay enabled and disabled: no re-creation, pid $pid"
else
    say "warning: no disabled overlay of the list on this image; the overlay check is skipped"
fi
adbx shell am force-stop "$PACKAGE"

# 9b. Activity re-creation through Activity.recreate(): the app again with
#     --wb-smoke-recreate=<n>[,<gap ms>] (WidgetBoxActivity's debug-only test hook, asked at
#     frame 10). Each run: "recreate-requested", WidgetBoxActivity keeping SDL's thread n times,
#     then "test re-creations done", never "host parked: false", "wb::App: activity re-created",
#     a frame drawn after the last re-creation, the same pid, one "main-start", the clipboard
#     written and read back after the last re-creation (--wb-smoke-clipboard: "clipboard ok", never
#     "clipboard fail"; the system's change notices, "clipboard-update", are counted, not
#     required: Android sends them only to a focused app), and a tap on the button that counts.
#     After each run the app collects its garbage (wb_gc) and dumpsys meminfo
#     counts the live activities; after the first and the last run it must settle at 2 or fewer
#     within 90 s (the current activity and the first, which SDL's main() frame holds), and not
#     grow from the first run to the last, or the script dumps the app's heap, prints the reference
#     chain to each WidgetBoxActivity (tools/mobile/hprof_paths.py) and fails.
#       - 1: one re-creation.
#       - 2,0: two back to back: the second is asked in the new activity's onResume, right after
#         its onCreate released the host. Android's relaunch then waits for the first traversal,
#         so on the device (c2e24ecf) SDL had resumed the new activity already: no "(resumed
#         first)". Each onPause line (SDL's state, "(resumed first)", "re-attach pending") is
#         printed for the record; neither path is required.
#       - 3,150: three, 150 ms apart, as API 37 sends two within 0.1-0.3 s for one change.
recreate_run() {
    local spec=$1 n=${1%%,*} c
    say "re-creation through recreate(): $spec"
    fresh_app "--wb-smoke-recreate=$spec --wb-smoke-clipboard" nofocus
    wait_for "WB_SMOKE recreate-requested n=$n " "$MARKER_TIMEOUT"
    wait_count "$KEPT" "$n" "$MARKER_TIMEOUT"
    wait_for 'WidgetBoxActivity *: test re-creations done' "$MARKER_TIMEOUT"
    wait_for 'wb::App: activity re-created' "$MARKER_TIMEOUT"
    wait_after 'WidgetBoxActivity *: test re-creations done' 'WB_SMOKE frame-after-resume$' "$MARKER_TIMEOUT"
    if logs | grep -qE 'host parked: false'; then
        logs | grep -E 'WidgetBoxActivity *:' | tail -n 20 >&2
        dump_app_log
        die "a re-creation found the host unparked ($spec)"
    fi
    (($(count "$KEPT") == n)) || { dump_app_log; die "$(count "$KEPT") re-creations kept, $n asked ($spec)"; }
    same_process "re-creation $spec"
    ready_after_recreation "re-creation $spec"
    # The clipboard through the last activity's handler (SDL's, on the application's
    # ClipboardManager): written at its frame-after-resume and read back.
    wait_after "$KEPT" 'WB_SMOKE clipboard (ok|fail) n=' "$MARKER_TIMEOUT"
    if logs | grep -qE 'WB_SMOKE clipboard fail'; then
        logs | grep -E 'WB_SMOKE clipboard' >&2
        die "the clipboard failed across re-creation $spec"
    fi
    c=$(counter)
    tap_counts "${c:-0}" "re-creation $spec"
    say "re-creation $spec: kept $n, SDL resumed first in $(count 're-creation starts in onPause; host parked: true \(resumed first\)'), re-attach pending in $(count 're-creation starts in onPause; .*re-attach pending'), wb::App re-bound $(count 'wb::App: activity re-created') times, clipboard ok $(count 'WB_SMOKE clipboard ok') with $(count 'WB_SMOKE clipboard-update') system notice(s), pid $pid"
    logs | grep -E 'WidgetBoxActivity *: re-creation starts' | sed 's/^/android smoke:   /' || true
}
recreate_run 1
settle_activities "after 1 re-creation" 1
live_after_one=$LIVE
recreate_run 2,0
record_activities "after 2 re-creations"
recreate_run 3,150
# After a GC: the current activity and at most the first one (SDL's main() frame); each run is a
# fresh process, and 3 re-creations keep no more than 1 did.
settle_activities "after the re-creations of 3,150" 3
((LIVE <= live_after_one)) || die "live activities grow with re-creations: $live_after_one after 1, $LIVE after 3"
adbx shell am force-stop "$PACKAGE"

# --- Extended steps (WB_SMOKE_EXTENDED=1: run.cmake -DEXTENDED=ON) ------------------------------
if [[ ${WB_SMOKE_EXTENDED:-0} != 1 ]]; then
    say "extended steps skipped (WB_SMOKE_EXTENDED is not 1)"
    say PASS
    exit 0
fi

# 10. Idle: the app again, with --wb-smoke-idle (nothing focused, no endless animation). Once its
#     loop blocks for good it logs its frame count, "idle-rest frames=<n>". The idle period is 5 s
#     of host time, but the bound is the count: the tap's "idle-input frames-before=<n>" must
#     carry the same n (no frame drawn while it rested; a frame drawn without input would also
#     log "idle-frame"), and the frame the tap causes, "idle-redrawn frames=<m>", m > n.
#     In portrait (step 7 left it in landscape): the tap's point is the portrait display's centre.
say "extended: idle frame count"
adbx shell settings put system user_rotation 0
adbx shell am force-stop "$PACKAGE"
adbx logcat -c
start_app 'WB_SMOKE idle mode' -n "$ACTIVITY" --es wb_args "--wb-smoke-idle"
wait_for 'WB_SMOKE idle mode' "$MARKER_TIMEOUT"
wait_for 'WB_SMOKE idle-rest frames=[0-9]+' "$MARKER_TIMEOUT"
wait_focus "$ACTIVITY" "$MARKER_TIMEOUT" || die "$ACTIVITY does not have focus"
idle_value() { logs | tr -d '\r' | sed -n "s/.*WB_SMOKE $1=\([0-9]*\)[[:space:]]*$/\1/p" | tail -n 1; }
rest=$(idle_value 'idle-rest frames')
[[ $rest =~ ^[0-9]+$ ]] || die "cannot parse the idle-rest line"
size=$(logs | tr -d '\r' | sed -n 's/.*WB_SMOKE size=\([0-9]*\)x\([0-9]*\) .*/\1 \2/p' | tail -n 1)
read -r SW SH <<<"$size"
[[ -n ${SH:-} ]] && ((SH > SW)) || die "the idle run is not in portrait (newest size line: '$size')"
say "at rest after $rest frames; idle for 5 s"
sleep 5
if logs | grep -qE 'WB_SMOKE idle-frame frames='; then
    logs | grep -E 'WB_SMOKE idle' >&2
    dump_app_log
    die "the app drew a frame while at rest with no input"
fi
adbx shell input tap $((W / 2)) $((H / 2))
wait_for 'WB_SMOKE idle-input frames-before=[0-9]+' "$MARKER_TIMEOUT"
before=$(idle_value 'idle-input frames-before')
((before == rest)) || die "frames-before=$before after the idle period, but idle-rest frames=$rest"
wait_for 'WB_SMOKE idle-redrawn frames=[0-9]+' "$MARKER_TIMEOUT"
redrawn=$(idle_value 'idle-redrawn frames')
((redrawn > rest)) || die "idle-redrawn frames=$redrawn is not above idle-rest frames=$rest"
say "idle: rest at $rest frames, the same $before before the tap, $redrawn after it"
adbx shell am force-stop "$PACKAGE"

# 10b. App::setOrientation: the app again, with --wb-smoke-orientation. It asks for landscape, then
#      for portrait, and logs each once its window has that shape. The device stays in portrait
#      (user_rotation 0), so only the app's request can turn it.
say "extended: orientation lock"
adbx logcat -c
start_app 'WB_SMOKE frames=' -n "$ACTIVITY" --es wb_args "--wb-smoke-orientation"
wait_for 'WB_SMOKE orientation landscape ok' "$MARKER_TIMEOUT"
wait_for 'WB_SMOKE orientation portrait ok' "$MARKER_TIMEOUT"
adbx shell am force-stop "$PACKAGE"

# 11. Activity re-creation with the app in use. Configuration changes no longer re-create the
#     activity, so each re-creation is asked through the intent extra wb_recreate=1 (am start to
#     the running activity; WidgetBoxActivity's debug-only test hook calls Activity.recreate());
#     the app keeps running in the same process with one main ("main-start" once), and wb::App
#     logs "wb::App: activity re-created" once it re-bound the new activity. The app again, plain,
#     with a tap on the button ("counter=1", at the point it logs, "tap-point <x> <y>") and the
#     probe focused (the keyboard up). Each re-creation is followed by: WidgetBoxActivity keeping
#     SDL's thread, the re-bound line, a frame drawn after it (the re-creation pauses and resumes
#     the app as HOME does: "frame-after-resume"), the same pid, still one "main-start", and a tap
#     giving counter + 1.
#       a. In the foreground, with the keyboard up; then a 2 s hold on the button: its Medium
#          haptic still reaches the device ("haptic 0 -> true"); then a tap on the probe (at the
#          newest "hold-points"): the keyboard shows again ("keyboard=1") and the native module
#          reports its rectangle (a "keyboard-rect" with a height).
#       b. In the foreground.
#       c. HOME and back (no re-creation): a frame after the resume, the same pid.
#       d. HOME, then back with the re-creation asked at once. `am start` resumes the activity
#          before it handles the request, so the park comes in onPause, as in b; the line naming
#          the path is printed. The paused paths cannot be reached through recreate(); the
#          host-side model test (widgetbox_recreation_model) covers them.
#       Every re-creation must log "host parked: true".
#       e. In the foreground.
#       f. (below) accessibility after re-creation.
#       g. In the foreground, with the host's release held until SDL has sent the new surface's
#          resume (the debug-only intent extra wb_release_late_ms, a 3 s cap: reaching it fails
#          the step plainly): that resume comes first and cancels the pause the
#          re-creation queued, so SDL sends no lifecycle event for it; the App must apply the
#          background and foreground itself ("the re-creation's pause was cancelled"), and then
#          draw ("frame-after-resume") and take a tap, as in the other order. Then, after a GC, at
#          most 2 live activities.
say "extended: activity re-creation"
fresh_app
tap_button
wait_for 'WB_SMOKE counter=1$' "$MARKER_TIMEOUT"
keyboards=$(count 'WB_SMOKE keyboard=1')
adbx shell input tap $((W / 2)) $((H * 80 / 100))
wait_count 'WB_SMOKE keyboard=1' $((keyboards + 1)) "$MARKER_TIMEOUT"
wait_ime_shown "$MARKER_TIMEOUT"
say "pid $pid before the re-creation, counter=$(counter)"
# recreate <n> <fg|home>: the n-th re-creation, in the foreground or (home) asked as the app comes
# back from HOME; and its checks.
recreate() {
    local n=$1 where=$2 frames c kept released capped parks cancelled
    frames=$(count 'WB_SMOKE frame-after-resume$')
    kept=$(count "$KEPT")
    released=$(count "$LATE_RELEASED")
    capped=$(count "$LATE_CAPPED")
    parks=$(count "$PARK_TIMEOUT")
    cancelled=$(count "wb::App: the re-creation's pause was cancelled")
    c=$(counter)
    if [[ $where == home ]]; then
        go_home
        sleep 2
    fi
    if [[ $where == late ]]; then
        adbx shell am start -n "$ACTIVITY" --es wb_recreate 1 --ei wb_release_late_ms "$LATE_RELEASE_CAP_MS"
    else
        adbx shell am start -n "$ACTIVITY" --es wb_recreate 1
    fi
    wait_count "$KEPT" $((kept + 1)) "$MARKER_TIMEOUT"
    # The held release first: a cap or a park timeout names itself before the re-attach's wait.
    [[ $where != late ]] || wait_late_release "re-creation $n (late)" "$released" "$capped" "$parks"
    wait_count 'wb::App: activity re-created' "$n" "$MARKER_TIMEOUT"
    if [[ $where == late ]]; then
        # The release came after the new surface's resume, which cancelled the re-creation's pause:
        # the App applies the background and the foreground itself (NativeLink: lifecycleMissed).
        wait_count "wb::App: the re-creation's pause was cancelled" $((cancelled + 1)) "$MARKER_TIMEOUT"
    fi
    wait_count 'WB_SMOKE frame-after-resume$' $((frames + 1)) "$MARKER_TIMEOUT"
    say "a frame after re-creation $n ($where, $(size_now))"
    local starts
    starts=$(logs | grep -E 'WidgetBoxActivity *: re-creation starts' | tail -n 1)
    say "re-creation $n ($where): ${starts#*WidgetBoxActivity}"
    # Every re-creation must park the host. HOME: `am start` brings the activity back to the front
    # (resumed) before it handles wb_recreate, so recreate() runs from a resumed activity and the
    # park comes in onPause as in the foreground. The paused paths ("(resumed first)", the park in
    # onDestroy) cannot be reached through recreate(), which does nothing on a stopped activity;
    # the host-side model test (widgetbox_recreation_model) covers them. The line names the path.
    if ! grep -qE 'host parked: true' <<<"$starts"; then
        dump_app_log
        die "re-creation $n ($where): the host was not parked: $starts"
    fi
    same_process "re-creation $n ($where)"
    ready_after_recreation "re-creation $n ($where)"
    tap_counts "${c:-0}" "re-creation $n ($where)"
}
# a.
recreate 1 fg
haptics=$(count 'WidgetBoxNative: haptic 0 -> true')
read -r TX TY <<<"$(stable_tap_point)"
adbx shell "input motionevent DOWN $TX $TY; sleep 2; input motionevent UP $TX $TY"
wait_count 'WidgetBoxNative: haptic 0 -> true' $((haptics + 1)) "$MARKER_TIMEOUT"
wait_ime_hidden "$MARKER_TIMEOUT"
read -r PX PY _ _ <<<"$(hold_points)"
[[ -n ${PY:-} ]] || die "cannot parse the hold-points line"
keyboards=$(count 'WB_SMOKE keyboard=1')
rects=$(count "$KEYBOARD_RECT")
adbx shell input tap "$PX" "$PY"
wait_count 'WB_SMOKE keyboard=1' $((keyboards + 1)) "$MARKER_TIMEOUT"
wait_ime_shown "$MARKER_TIMEOUT"
wait_count "$KEYBOARD_RECT" $((rects + 1)) "$MARKER_TIMEOUT"
say "the keyboard shows again after re-creation 1"
# b.
recreate 2 fg
# c.
frames=$(count 'WB_SMOKE frame-after-resume$')
go_home
adbx shell am start -n "$ACTIVITY"
wait_count 'WB_SMOKE frame-after-resume$' $((frames + 1)) "$MARKER_TIMEOUT"
same_process "HOME and back after re-creation 2"
# d. and e.
recreate 3 home
recreate 4 fg
# f. Accessibility after re-creation (Layer 4e): the re-created activity's new surface has the
#    node provider at once, the same three nodes as step 1e (the button within 2 px of its newest
#    logged rectangle); then once more after another re-creation.
a11y_check "accessibility after re-creation 4"
recreate 5 fg
a11y_check "accessibility after re-creation 5"
recreate 6 fg
recreate 7 late
settle_activities "after the extended re-creations" 7
say "activity re-creation: pid $pid throughout, main-start x1, counter=$(counter)"

# 12. A second start in a warm process: main returns (--wb-smoke-exit-after=20, "quit code=0"),
#     SDL finishes the activity and the process stays cached; a new start must not run a second
#     main in it. WidgetBoxActivity ends that process ("WidgetBoxActivity: activity finished"),
#     as SDL did before re-creation was allowed, and the next start gets a fresh process with
#     one "main-start".
say "extended: a second start in a warm process"
adbx shell am force-stop "$PACKAGE"
adbx logcat -c
start_app 'WB_SMOKE frames=' -n "$ACTIVITY" --es wb_args "--wb-smoke-exit-after=20"
wait_for 'WB_SMOKE quit code=0' "$MARKER_TIMEOUT"
wait_for 'SDL *: Finished main function' "$MARKER_TIMEOUT"
first=$(logs | grep -E 'WB_SMOKE main-start' | awk '{print $3}' | tail -n 1)
[[ $first =~ ^[0-9]+$ ]] || die "cannot read the first main's pid"
sleep 2
if app_running; then
    adbx shell am start -n "$ACTIVITY"
    wait_for 'WidgetBoxActivity *: activity finished: an SDL main already ran' "$MARKER_TIMEOUT"
fi
end=$((SECONDS + MARKER_TIMEOUT))
while ((SECONDS < end)) && [[ $(adbx shell pidof "$PACKAGE" | tr -d '\r') == "$first" ]]; do require_alive; sleep 1; done
[[ $(adbx shell pidof "$PACKAGE" | tr -d '\r') != "$first" ]] || die "process $first is still running after the second start"
starts() { logs | grep -E 'WB_SMOKE main-start' | awk -v p="$1" '$3 == p' | wc -l; }
fresh=
end=$((SECONDS + MARKER_TIMEOUT))
while ((SECONDS < end)); do
    require_alive
    fresh=$(logs | grep -E 'WB_SMOKE main-start' | awk -v p="$first" '$3 != p {print $3}' | tail -n 1)
    [[ -n $fresh ]] && break
    app_running || adbx shell am start -n "$ACTIVITY"
    sleep 2
done
[[ -n $fresh ]] || { dump_app_log; die "no fresh process started main"; }
(($(starts "$first") == 1)) || { dump_app_log; die "main started $(starts "$first") times in process $first"; }
end=$((SECONDS + MARKER_TIMEOUT))
until logs | grep -E 'WB_SMOKE frames=10' | awk -v p="$fresh" '$3 == p' | grep -q .; do
    require_alive
    ((SECONDS < end)) || { dump_app_log; die "process $fresh drew no 10 frames"; }
    sleep 1
done
(($(starts "$fresh") == 1)) || { dump_app_log; die "main started $(starts "$fresh") times in process $fresh"; }
say "warm start: process $first ran one main and ended; process $fresh runs one main"
adbx shell am force-stop "$PACKAGE"

# 13. The system file picker (SDL's file dialog: the Storage Access Framework, DocumentsUI). The
#     app again, with --wb-smoke-picker: a Save picker named "wb_smoke.txt" ("picker-save-shown");
#     the script taps DocumentsUI's SAVE button (found in a uiautomator dump), the app writes
#     "wb-smoke-picker" to the content:// URI it got ("picker-saved=1 uri=content://..."), opens
#     an Open picker ("picker-open-shown"), the script taps "wb_smoke.txt" in it, the app reads
#     it back ("picker-read=wb-smoke-picker"), opens a third ("picker-cancel-shown") and Back
#     cancels it ("picker-cancelled=1"). A first-run step of DocumentsUI's (see pick_step) is
#     handled from the dump the same way. Earlier runs' files are removed first, and again after.
say "extended: system file picker"
rm_picked() { adbx shell 'rm -f /sdcard/Download/wb_smoke*.txt /sdcard/Documents/wb_smoke*.txt' || true; }
rm_picked
adbx shell am force-stop "$PACKAGE"
adbx logcat -c
# pick_step <what> <attribute> <ERE>: waits (MARKER_TIMEOUT) until DocumentsUI is up and the
# node shows, then taps its centre. The SAVE button on the save screen; a document's title in
# the open screen.
# pick_step <what> <attribute> <ERE> [<line ERE>]: taps the DocumentsUI node node_centre finds.
pick_step() {
    local what=$1 attr=$2 re=$3 extra=${4:-.} at end=$((SECONDS + MARKER_TIMEOUT))
    while ((SECONDS < end)); do
        require_alive
        if ui_dump && grep -q 'package="com[.a-z]*documentsui"' <<<"$UI_DUMP"; then
            at=$(node_centre "$attr" "$re" "$extra" || true)  # errexit: no node yet is a retry
            if [[ -n $at ]]; then
                say "picker: $what at $at, node:$(grep -iE -- " $attr=\"($re)\"" <<<"$UI_DUMP" | grep -E -- "$extra" | head -n 1 |
                    grep -oE ' (text|resource-id|class|package)="[^"]*"' | tr '\n' ' ')"
                adbx shell input tap $at
                return 0
            fi
        fi
        sleep 1
    done
    say "the last dump: $(dump_summary)"
    dump_app_log
    die "picker: no $what node ($attr=/$re/) in DocumentsUI within $MARKER_TIMEOUT s"
}
start_app 'WB_SMOKE frames=' -n "$ACTIVITY" --es wb_args "--wb-smoke-picker"
wait_for 'WB_SMOKE picker-save-shown$' "$MARKER_TIMEOUT"
pick_step 'the SAVE button' text 'save'
wait_for 'WB_SMOKE picker-saved=1 uri=content://' "$MARKER_TIMEOUT"
wait_for 'WB_SMOKE picker-open-shown$' "$MARKER_TIMEOUT"
# The file's entry in the Open list (a TextView), not the Save dialog's name field (an EditText
# with the same text and id) that a dump taken before DocumentsUI switches still shows (seen on CI).
pick_step 'wb_smoke.txt' text 'wb_smoke\.txt' 'class="android\.widget\.TextView"'
wait_for 'WB_SMOKE picker-read=wb-smoke-picker$' "$MARKER_TIMEOUT"
wait_for 'WB_SMOKE picker-cancel-shown$' "$MARKER_TIMEOUT"
# Back only once DocumentsUI has the focus: before that it would go to the app.
settle_focus '*documentsui*' "$MARKER_TIMEOUT" || die "DocumentsUI does not take the focus for the third picker"
adbx shell input keyevent BACK
wait_for 'WB_SMOKE picker-cancelled=1$' "$MARKER_TIMEOUT"
if logs | grep -qE 'WB_SMOKE picker-(fail|unavailable)'; then
    dump_app_log
    die "the picker steps logged a failure"
fi
say "picker: saved, read back and cancelled through DocumentsUI"
adbx shell am force-stop "$PACKAGE"
rm_picked

# 14. A density change while the system picker shows. The app again, with --wb-smoke-picker: once
#     DocumentsUI has the focus over the Save picker, "wm density 320" re-creates DocumentsUI (its
#     own manifest does not list density) but not the app's activity behind it (WidgetBox's does).
#     The script waits for the re-created DocumentsUI to settle and taps SAVE: "picker-saved=1",
#     no re-creation of the app's activity, the same pid, one "main-start", and the app's window
#     at the new scale ("dpi=2" in its size line). The density is reset here (and in the EXIT
#     trap).
say "extended: a density change while the system picker shows"
adbx shell am force-stop "$PACKAGE"
adbx shell wm density reset
adbx logcat -c
start_app 'WB_SMOKE frames=' -n "$ACTIVITY" --es wb_args "--wb-smoke-picker"
wait_for 'WB_SMOKE picker-save-shown$' "$MARKER_TIMEOUT"
settle_focus '*documentsui*' "$MARKER_TIMEOUT" || die "DocumentsUI does not take the focus for the Save picker"
pid=$(adbx shell pidof "$PACKAGE" | tr -d '\r')
[[ $pid =~ ^[0-9]+$ ]] || die "cannot read the pid of $PACKAGE ($pid)"
DENSITY_SET=1
adbx shell wm density 320
# DocumentsUI is re-created at once: let it go and come back before looking for SAVE.
sleep 2
settle_focus '*documentsui*' "$MARKER_TIMEOUT" || die "DocumentsUI does not keep the focus after the density change"
pick_step 'the SAVE button (after the density change)' text 'save'
wait_for 'WB_SMOKE picker-saved=1 uri=content://' "$MARKER_TIMEOUT"
wait_for 'WB_SMOKE size=[0-9]+x[0-9]+ dpi=2 ' "$MARKER_TIMEOUT"
not_recreated "the density change while the picker shows"
if logs | grep -qE 'WB_SMOKE picker-(fail|unavailable)'; then
    dump_app_log
    die "the picker logged a failure across the density change"
fi
adbx shell wm density reset
DENSITY_SET=
say "picker: saved through a re-created DocumentsUI, the app not re-created and at the new scale, pid $pid"
adbx shell am force-stop "$PACKAGE"
rm_picked

say PASS
exit 0
