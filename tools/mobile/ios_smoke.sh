#!/usr/bin/env bash
# iOS simulator smoke run (macOS with Xcode only).
#
#   tools/mobile/ios_smoke.sh <app> <bundle-id> <mode>      mode: hello | smoke
#
# Creates its own simulator device "widgetbox-test" (newest available iOS runtime, newest iPhone
# device type), boots it, installs <app> (a .app directory built for iphonesimulator), launches it
# with its console attached and waits for its log markers. On exit it shuts down and deletes ONLY
# the device it created, identified by UDID. Other simulators are never listed for action, shut
# down, erased or deleted.
#
#   hello   waits for "wb::App: first frame".
#   smoke   drives widgetbox_mobile_smoke (tests/mobile/smoke_app.cpp): "WB_SMOKE frames=10", then
#           launches Settings (the app is suspended: "lifecycle=DidEnterBackground suspended=1"),
#           then relaunches the app ("frame-after-resume"), then terminates it.
#
# Tap, keyboard, rotation and Back have no simctl driver: they are manual on iOS (see the mobile
# guide). Environment: WB_SMOKE_WORKDIR (default: a new temporary directory; holds app.log).
set -euo pipefail

usage() { echo "usage: $0 <app> <bundle-id> hello|smoke" >&2; exit 2; }
[[ $# -eq 3 ]] || usage
APP=$1
BUNDLE=$2
MODE=$3
[[ $MODE == hello || $MODE == smoke ]] || usage
[[ -d $APP ]] || { echo "ios smoke: no such app bundle: $APP" >&2; exit 2; }

NAME=widgetbox-test
MARKER_TIMEOUT=60
BOOT_TIMEOUT=300
WORKDIR=${WB_SMOKE_WORKDIR:-$(mktemp -d "${TMPDIR:-/tmp}/wb-ios-smoke.XXXXXX")}
mkdir -p "$WORKDIR"
LOG=$WORKDIR/app.log

say() { echo "ios smoke: $*"; }
die() { echo "ios smoke: FAIL: $*" >&2; exit 1; }

# bounded <seconds> <command...>: runs the command, killed by SIGALRM after <seconds> (macOS has
# no timeout(1); perl is part of the system).
bounded() {
    local secs=$1
    shift
    perl -e 'alarm shift; exec @ARGV or exit 127' "$secs" "$@"
}
# simctl <command...>: one bounded xcrun simctl call (120 s).
simctl() { bounded 120 xcrun simctl "$@"; }

command -v xcrun >/dev/null 2>&1 || die "xcrun not found (this script needs macOS with Xcode)"

# --- Teardown: shuts down and deletes only the device this run created -----------------------------
UDID=
LAUNCH_PID=
teardown() {
    local status=$?
    set +e
    if [[ -n $LAUNCH_PID ]]; then kill "$LAUNCH_PID" 2>/dev/null; fi
    if [[ -n $UDID ]]; then
        bounded 60 xcrun simctl shutdown "$UDID" >/dev/null 2>&1
        bounded 60 xcrun simctl delete "$UDID" >/dev/null 2>&1
        say "device $UDID shut down and deleted"
    fi
    exit "$status"
}
trap teardown EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

# --- Runtime and device type -----------------------------------------------------------------------
# The newest available iOS runtime (highest version), and in it the newest iPhone device type
# (simctl lists the supported device types oldest first, so the last iPhone). Prints
# "<runtime identifier> <device type identifier>".
pick=$(simctl list runtimes -j | python3 -I -c '
import json, sys
def key(r):
    return tuple(int(p) if p.isdigit() else 0 for p in str(r.get("version", "0")).split("."))
runtimes = [r for r in json.load(sys.stdin).get("runtimes", [])
            if r.get("isAvailable") and r.get("platform", "iOS") == "iOS"
            and ".iOS-" in r.get("identifier", "")]
for r in sorted(runtimes, key=key, reverse=True):
    phones = [t for t in r.get("supportedDeviceTypes", [])
              if t.get("productFamily") == "iPhone" or "iPhone" in t.get("identifier", "")]
    if phones:
        print(r["identifier"], phones[-1]["identifier"])
        break
') || die "cannot read 'simctl list runtimes -j'"
[[ -n $pick ]] || die "no available iOS runtime with an iPhone device type"
RUNTIME=${pick% *}
DEVTYPE=${pick#* }
say "runtime $RUNTIME, device type $DEVTYPE"

UDID=$(simctl create "$NAME" "$DEVTYPE" "$RUNTIME" | tail -n 1) || die "simctl create failed"
[[ $UDID =~ ^[0-9A-Fa-f-]{36}$ ]] || { UDID=; die "simctl create printed no UDID"; }
say "created $NAME as $UDID"

# --- Helpers -----------------------------------------------------------------------------------
dump_log() {
    echo "ios smoke: the last 200 lines of $LOG:" >&2
    tail -n 200 "$LOG" >&2 || true
}
launcher_alive() { [[ -n $LAUNCH_PID ]] && kill -0 "$LAUNCH_PID" 2>/dev/null; }

# wait_for <regex> <seconds>: polls app.log once a second; fails at once if the launcher (and so
# the app) is gone and the marker is not there.
wait_for() {
    local re=$1 end=$((SECONDS + $2))
    while ((SECONDS < end)); do
        if tr -d '\r' <"$LOG" | grep -E -- "$re" >/dev/null; then
            say "saw /$re/: $(tr -d '\r' <"$LOG" | grep -E -- "$re" | tail -n 1)"
            return 0
        fi
        launcher_alive || { dump_log; die "the app exited before /$re/ was seen"; }
        sleep 1
    done
    dump_log
    die "timed out after $2 s waiting for /$re/"
}

# --- Boot and install --------------------------------------------------------------------------
start=$SECONDS
simctl boot "$UDID"
bounded "$BOOT_TIMEOUT" xcrun simctl bootstatus "$UDID" -b >/dev/null || die "$UDID did not finish booting within $BOOT_TIMEOUT s"
say "booted after $((SECONDS - start)) s"
simctl install "$UDID" "$APP"

# --- Launch ------------------------------------------------------------------------------------
: >"$LOG"
args=()
[[ $MODE == smoke ]] && args+=(--wb-smoke-continuous)
xcrun simctl launch --console-pty --terminate-running-process "$UDID" "$BUNDLE" ${args[@]+"${args[@]}"} >"$LOG" 2>&1 &
LAUNCH_PID=$!

if [[ $MODE == hello ]]; then
    wait_for 'wb::App: first frame' "$MARKER_TIMEOUT"
    say PASS
    exit 0
fi

# --- smoke (the marker texts are those of tests/mobile/smoke_app.cpp) ----------------------------
wait_for 'WB_SMOKE frames=10' "$MARKER_TIMEOUT"

# Another app to the front: the app is backgrounded and suspended.
simctl launch "$UDID" com.apple.Preferences >/dev/null
wait_for 'WB_SMOKE lifecycle=DidEnterBackground suspended=1' "$MARKER_TIMEOUT"

# The app to the front again: it keeps its process (and its console), and draws a frame.
simctl launch "$UDID" "$BUNDLE" >/dev/null
wait_for 'WB_SMOKE frame-after-resume' "$MARKER_TIMEOUT"

simctl terminate "$UDID" "$BUNDLE"
say PASS
exit 0
