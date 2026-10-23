#!/bin/sh
# Development launcher for standalone Forward; no SCADA database is provisioned.
set -eu
# Development launcher only; use packaging/product/deploy.py for new deployments.
powercomm_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
powercomm_build=${POWERCOMM_FORWARD_BUILD_DIR:-"$powercomm_root/.build/linux"}
powercomm_daemon=${POWERCOMM_FORWARD_EXECUTABLE:-"$powercomm_build/server/forward/powercomm-forwarderd"}
if [ ! -x "$powercomm_daemon" ]; then
    printf '%s\n' "Forward executable missing: $powercomm_daemon" >&2
    printf '%s\n' "Build with cmake --preset linux && cmake --build --preset linux" >&2
    exit 2
fi
if [ "$#" -gt 0 ]; then
    exec "$powercomm_daemon" "$@"
fi
exec "$powercomm_daemon" --management-port 8080 \
    --data-dir "$powercomm_root/data/forward" \
    --web-root "$powercomm_root/web/forward/dist/client"
