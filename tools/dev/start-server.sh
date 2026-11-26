#!/usr/bin/env bash
set -euo pipefail

# Development only. Product deployments use packaging/product/deploy.py.
script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_dir="$(cd -- "$script_dir/../.." && pwd)"
cd -- "$repo_dir"

if [[ ${1:-} == --help || ${1:-} == -h ]]; then
    cat <<'HELP'
Usage: tools/dev/start-server.sh [--initialize-instance | --prepare-local | --version | server arguments]
  --initialize-instance  Retired: use install/bin/install.py to choose and initialize a business.
  --prepare-local  Explicitly prepare the local development database and migrations; do not start.
  --version        Print the server version without preparing configuration or a database.
  (default)        Run the fixed instance selected by POWERCOMMSCADA_DEPLOYMENT.
Use POWERCOMMSCADA_CONFIG for an existing custom configuration and
POWERCOMMSCADA_SERVER_BIN to select a built or installed server executable.
HELP
    exit 0
fi

server_bin="${POWERCOMMSCADA_SERVER_BIN:-$repo_dir/.build/linux/server/app/powercommscada-server}"
if [[ ! -x "$server_bin" ]]; then
    printf '[PowerCommSCADA] Build the server first or set POWERCOMMSCADA_SERVER_BIN.\n' >&2
    exit 1
fi
if [[ ${1:-} == --version || ${1:-} == -v ]]; then
    exec "$server_bin" --version
fi

if [[ -n ${POWERCOMMSCADA_DEPLOYMENT:-} ]]; then
    exec python3 "$repo_dir/packaging/product/runtime.py" run --deployment "$POWERCOMMSCADA_DEPLOYMENT" --component Scada
fi
if [[ -z ${POWERCOMMSCADA_CONFIG:-} && ${1:-} != --prepare-local ]]; then
    printf '[PowerCommSCADA] Run install/bin/install.py first and set POWERCOMMSCADA_DEPLOYMENT. Development SQL preparation remains --prepare-local; custom config requires POWERCOMMSCADA_CONFIG.\n' >&2
    exit 2
fi

# Never silently replace a previous user-owned configuration with the default.
if [[ -z ${POWERCOMMSCADA_CONFIG:-} && -f "$repo_dir/install/server.json" ]]; then
    printf '[PowerCommSCADA] Legacy install/server.json exists. Select it explicitly with POWERCOMMSCADA_CONFIG or move it to config/local/server.identity.json.\n' >&2
    exit 2
fi

if [[ -f "$repo_dir/config/local/server.env" ]]; then
    set -a
    # shellcheck disable=SC1091
    source "$repo_dir/config/local/server.env"
    set +a
fi

if [[ ${1:-} == --prepare-local ]]; then
    if (( $# != 1 )) || [[ -n ${POWERCOMMSCADA_CONFIG:-} ]] \
        || { [[ ! -f "$repo_dir/config/local/.auto-managed" ]] \
             && [[ -f "$repo_dir/config/local/server.identity.json" || -f "$repo_dir/config/local/server.env" \
                   || -n ${POWERCOMMSCADA_MYSQL_PASSWORD:-} || -n ${POWERCOMMSCADA_IDENTITY_PEPPER_V1:-} ]]; }; then
        printf '[PowerCommSCADA] Local preparation requires an empty or previously auto-managed development configuration.\n' >&2
        exit 2
    fi
    exec python3 "$script_dir/start-local.py" "$server_bin" --prepare-only
fi

config_file="${POWERCOMMSCADA_CONFIG:-$repo_dir/config/local/server.identity.json}"
if [[ ! -f "$config_file" ]]; then
    printf '[PowerCommSCADA] Missing configuration. Run tools/dev/start-server.sh --prepare-local for an empty local development target, or set POWERCOMMSCADA_CONFIG.\n' >&2
    exit 2
fi
if [[ -z ${POWERCOMMSCADA_CONFIG:-} && -f "$repo_dir/config/local/.auto-managed" ]]; then
    exec python3 "$script_dir/start-local.py" "$server_bin" "$@"
fi

entry_url="$(python3 - "$config_file" <<'PY'
import json
import os
import sys

try:
    with open(sys.argv[1], encoding="utf-8") as source:
        config = json.load(source)
except (OSError, ValueError) as error:
    print(f"[PowerCommSCADA] Cannot read server configuration: {error}", file=sys.stderr)
    sys.exit(2)

identity = config.get("identity") or {}
if identity.get("enabled", False):
    mysql = identity.get("mysql") or {}
    refs = []
    if not mysql.get("allowEmptyPassword", False):
        refs.append(mysql.get("passwordSecretRef", ""))
    refs.extend((identity.get("passwordPepperSecretRefs") or {}).values())
    missing = sorted({ref[4:] for ref in refs
                      if isinstance(ref, str) and ref.startswith("env:")
                      and not os.environ.get(ref[4:])})
    if missing:
        print("[PowerCommSCADA] Missing secret environment variable(s): "
              + ", ".join(missing), file=sys.stderr)
        print("[PowerCommSCADA] Set them in config/local/server.env or export them "
              "before running this script.", file=sys.stderr)
        sys.exit(2)

http = config.get("http") or {}
address = http.get("listenAddress", "127.0.0.1")
port = http.get("port", 8000)
host = f"[{address}]" if ":" in address else address
if identity.get("enabled", False):
    print(f"Login page: http://{host}:{port}/login")
else:
    print(f"Health check: http://{host}:{port}/api/v1/health")
PY
)"
printf '[PowerCommSCADA] %s\n' "$entry_url"

printf '[PowerCommSCADA] Press Ctrl+C to stop.\n'
exec "$server_bin" -c "$config_file" "$@"
