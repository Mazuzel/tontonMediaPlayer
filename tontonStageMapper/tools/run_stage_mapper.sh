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

# Keep the audio cores free: by default the app runs on the first half of the physical cores, with
# all their hyperthreads (the other half is left to the audio of tontonLiveMachine, see its
# tools/audio-prio.sh). Two threads of one core share it: giving the app a thread of an audio core
# would not free that core. 4 cores / 8 threads (Asus): 0,1,4,5; 2 cores / 4 threads: 0,2; a single
# core: all. STAGE_MAPPER_CPUS=all to disable, or another list for taskset.
video_cpus() {
    # lscpu -p: "cpu,core,socket" per online cpu. Cores in order of first appearance; the app takes
    # floor(n/2) of them, so that with an odd count the audio gets the extra one.
    lscpu -p=CPU,CORE,SOCKET --online 2>/dev/null | awk -F, '
        /^#/ { next }
        { key = $3 "-" $2; if (!(key in rank)) { rank[key] = n++ } cpu[$1] = rank[key] }
        END {
            if (n < 2) { print "all"; exit }
            list = ""
            for (c in cpu) if (cpu[c] < int(n / 2)) list = list (list == "" ? "" : ",") c
            print list
        }' | tr , '\n' | sort -n | paste -sd, -
}
CPUS="${STAGE_MAPPER_CPUS:-$(video_cpus)}"
[ -n "$CPUS" ] || CPUS=all
pin() {
    if [ "$CPUS" = all ]; then exec "$@"; fi
    echo "running on cpus $CPUS (STAGE_MAPPER_CPUS to change)" >&2
    exec taskset -c "$CPUS" "$@"
}

BIN="$(cd "$(dirname "$(readlink -f "$0")")/../bin" && pwd)"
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
