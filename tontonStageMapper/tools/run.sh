#!/bin/bash
# Launches the app from bin/, working around a known system breakage if it is there.
#
#   tools/run.sh
#
# FreeImage (used by openFrameworks to load images) needs libjxrglue.so.0, from jxrlib. Since jxrlib
# 1.4.4 (Arch/CachyOS, 2026-10) the package ships libjxrglue.so and libjpegxr.so without their
# versioned names, and libjxrglue.so no longer declares that it needs libjpegxr.so: the app then
# refuses to start ("libjxrglue.so.0: cannot open shared object file").
# When that is the case, this script provides the missing name through a link in a private folder
# (LD_LIBRARY_PATH) and loads libjpegxr.so first (LD_PRELOAD), for this launch only. On a healthy
# system it simply starts the app. Any other missing library stops it with the list.

set -euo pipefail

# Keep the audio cores free: by default the app runs on cores 0, 1, 4 and 5 (the audio of
# tontonLiveMachine gets 2, 3, 6 and 7, see its tools/audio-prio.sh). STAGE_MAPPER_CPUS=all to
# disable, or another list for taskset.
CPUS="${STAGE_MAPPER_CPUS:-0,1,4,5}"
pin() { if [ "$CPUS" = all ]; then exec "$@"; else exec taskset -c "$CPUS" "$@"; fi; }

BIN="$(cd "$(dirname "$0")/../bin" && pwd)"
APP="$BIN/tontonStageMapper"
SYSLIB=/usr/lib

cd "$BIN"
if [ ! -x "$APP" ]; then echo "no app at $APP: build it first (make)" >&2; exit 1; fi

missing() { ldd "$APP" | awk '/not found/ {print $1}'; }

gone=$(missing)
if [ -z "$gone" ]; then pin "$APP" "$@"; fi

if [ "$gone" != "libjxrglue.so.0" ] || [ ! -e "$SYSLIB/libjxrglue.so" ] || [ ! -e "$SYSLIB/libjpegxr.so" ]; then
    echo "missing libraries, no known workaround:" >&2
    echo "$gone" >&2
    exit 1
fi

COMPAT="${XDG_CACHE_HOME:-$HOME/.cache}/tontonStageMapper/lib"
mkdir -p "$COMPAT"
ln -sfn "$SYSLIB/libjxrglue.so" "$COMPAT/libjxrglue.so.0"   # recreated at each launch
export LD_LIBRARY_PATH="$COMPAT${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export LD_PRELOAD="$SYSLIB/libjpegxr.so${LD_PRELOAD:+ $LD_PRELOAD}"

gone=$(missing)
if [ -n "$gone" ]; then echo "workaround failed, still missing: $gone" >&2; exit 1; fi
echo "jxrlib workaround active (libjxrglue.so.0 -> $SYSLIB/libjxrglue.so), see README: Troubleshooting" >&2
pin "$APP" "$@"
