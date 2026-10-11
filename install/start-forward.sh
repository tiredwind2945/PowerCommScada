#!/bin/sh
# Run the standalone forwarding profile without provisioning a SCADA database.
set -eu
powercomm_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
powercomm_build=${POWERCOMM_FORWARD_BUILD_DIR:-"$powercomm_root/.build/linux-forward"}
powercomm_daemon=${POWERCOMM_FORWARD_EXECUTABLE:-"$powercomm_build/server/forward/powercomm-forwarderd"}
if [ ! -x "$powercomm_daemon" ]; then
    printf '%s\n' "Forward executable missing: $powercomm_daemon" >&2
    printf '%s\n' "Build with cmake --preset linux-forward && cmake --build --preset linux-forward" >&2
    exit 2
fi
if [ "$#" -gt 0 ]; then
    exec "$powercomm_daemon" "$@"
fi
exec "$powercomm_daemon" --management-port 8080 \
    --data-dir "$powercomm_root/data/forward" \
    --web-root "$powercomm_root/web/forward/dist/client"
