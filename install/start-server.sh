#!/usr/bin/env bash
set -euo pipefail

install_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_dir="$(cd -- "$install_dir/.." && pwd)"
cd -- "$repo_dir"

# Local secrets stay outside Git. The file is optional when variables are already exported.
if [[ -f "$repo_dir/config/local/server.env" ]]; then
    set -a
    # shellcheck disable=SC1091
    source "$repo_dir/config/local/server.env"
    set +a
fi

config_file="${POWERCOMMSCADA_CONFIG:-}"
if [[ -z "$config_file" ]]; then
    for candidate in \
        "$install_dir/server.json" \
        "$repo_dir/config/local/server.identity.json" \
        "$repo_dir/config/server.identity.example.json"; do
        if [[ -f "$candidate" ]]; then
            config_file="$candidate"
            break
        fi
    done
fi

if [[ ! -f "$config_file" ]]; then
    printf '[PowerCommSCADA] Missing server configuration: %s\n' "$config_file" >&2
    exit 1
fi

server_bin="${POWERCOMMSCADA_SERVER_BIN:-}"
if [[ -z "$server_bin" ]]; then
    for candidate in \
        "$install_dir/powercommscada-server" \
        "$repo_dir/.build/linux-scada/server/app/powercommscada-server" \
        "$repo_dir/.build/linux-framework-validation/server/app/powercommscada-server" \
        "$repo_dir/.build/linux-local/server/app/powercommscada-server" \
        "$repo_dir/.build/linux-qt6/server/app/powercommscada-server"; do
        if [[ -x "$candidate" ]]; then
            server_bin="$candidate"
            break
        fi
    done
fi

if [[ ! -x "$server_bin" ]]; then
    printf '[PowerCommSCADA] Server executable is missing. Build it first or set POWERCOMMSCADA_SERVER_BIN.\n' >&2
    exit 1
fi

if ! command -v python3 >/dev/null 2>&1; then
    printf '[PowerCommSCADA] python3 is required to validate startup configuration.\n' >&2
    exit 1
fi

# Fresh local runs use a private project database inside the existing MySQL
# server. Explicit configurations continue through the normal launch path.
if [[ -z "${POWERCOMMSCADA_CONFIG:-}" && ! -f "$install_dir/server.json" ]]; then
    if [[ -f "$repo_dir/config/local/.auto-managed" ]] \
        || { [[ ! -f "$repo_dir/config/local/server.identity.json" \
                && ! -f "$repo_dir/config/local/server.env" \
                && -z "${POWERCOMMSCADA_MYSQL_PASSWORD:-}" \
                && -z "${POWERCOMMSCADA_IDENTITY_PEPPER_V1:-}" ]]; }; then
        exec python3 "$install_dir/start-local.py" "$server_bin" "$@"
    fi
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
