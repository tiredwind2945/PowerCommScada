#!/usr/bin/env bash
set -euo pipefail
if (( $# != 3 )); then
    printf '用法: %s <私有数据目录绝对路径> <HTTPS Origin> <内部端口>\n' "$0" >&2
    exit 2
fi
root_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
data_dir=$1
origin=$2
port=$3
if [[ $data_dir != /* || ! -d $data_dir || -L $data_dir ]]; then
    printf '数据目录必须是已存在的私有绝对路径。\n' >&2
    exit 2
fi
export LD_LIBRARY_PATH="$root_dir/lib"
unset QT_PLUGIN_PATH QT_QPA_PLATFORM_PLUGIN_PATH
"$root_dir/bin/powercommscada-server" --forward-local --data-dir "$data_dir" --origin "$origin" --port "$port" &
platform=$!
"$root_dir/bin/powercomm-forwarderd" --local-runtime-socket "$data_dir/runtime.sock" &
forward=$!
cleanup() {
    kill "$platform" "$forward" 2>/dev/null || true
    wait "$platform" "$forward" 2>/dev/null || true
}
trap cleanup EXIT INT TERM
set +e
wait -n "$platform" "$forward"
result=$?
set -e
exit "$result"
