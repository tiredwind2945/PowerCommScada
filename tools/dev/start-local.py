#!/usr/bin/env python3
"""Explicitly prepare OR start the local SCADA MySQL development slice.

Invoked only by start-server.sh when no user-owned startup configuration is selected.
The system MySQL instance stays running; this script creates only its own database
and account. Credentials and local configuration are never committed.
"""

import ipaddress
import json
import os
import re
import signal
import time
import urllib.request
from pathlib import Path
import secrets
import shlex
import subprocess
import sys
import tempfile
from datetime import datetime, timezone

ROOT = Path(__file__).resolve().parents[2]
LOCAL = ROOT / "config" / "local"
STATE = ROOT / "data" / "local-mysql"
ENV_FILE = LOCAL / "server.env"
CONFIG_FILE = LOCAL / "server.identity.json"
MARKER = LOCAL / ".auto-managed"
PROVISIONED = LOCAL / ".auto-provisioned"
DB_NAME = "powercommscada"
DB_USER = "powercommscada_app"
DB_HOST = "127.0.0.1"
DB_PORT = 3306


def atomic_private_write(path: Path, content: str) -> None:
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    fd, temporary = tempfile.mkstemp(prefix=f".{path.name}.", dir=path.parent)
    try:
        os.fchmod(fd, 0o600)
        with os.fdopen(fd, "w", encoding="utf-8") as output:
            output.write(content)
            output.flush()
            os.fsync(output.fileno())
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


def root_mysql(statement: str) -> str:
    result = subprocess.run(
        ["sudo", "-n", "mysql", "--no-defaults", "--batch", "--skip-column-names"],
        input=statement, text=True, capture_output=True, check=False, timeout=15,
    )
    if result.returncode:
        raise RuntimeError("Cannot administer local MySQL with sudo -n mysql: "
                           + result.stderr.strip())
    return result.stdout.strip()


def check_empty_target() -> None:
    result = root_mysql(
        "SELECT COUNT(*) FROM information_schema.schemata "
        f"WHERE schema_name='{DB_NAME}';\n"
        "SELECT COUNT(*) FROM mysql.user "
        f"WHERE user='{DB_USER}';\n"
    ).splitlines()
    if len(result) != 2 or any(value != "0" for value in result):
        raise RuntimeError(
            "The project database or application account already exists. "
            "Refusing to replace its credentials; use config/local/server.identity.json "
            "and config/local/server.env for that existing database."
        )


def ensure_local_configuration() -> tuple[str, str]:
    first_setup = not MARKER.exists()
    if first_setup:
        check_empty_target()
        LOCAL.mkdir(mode=0o700, parents=True, exist_ok=True)
        password = secrets.token_urlsafe(32)
        pepper = secrets.token_hex(32)
        atomic_private_write(
            ENV_FILE,
            "POWERCOMMSCADA_MYSQL_PASSWORD=" + shlex.quote(password) + "\n"
            "POWERCOMMSCADA_IDENTITY_PEPPER_V1=" + shlex.quote(pepper) + "\n",
        )
        atomic_private_write(MARKER, "local-development-v1\n")
    else:
        if not ENV_FILE.is_file():
            raise RuntimeError("Managed MySQL secrets are missing; refusing to change "
                               "credentials for an existing database.")
        password = os.environ.get("POWERCOMMSCADA_MYSQL_PASSWORD", "")
        pepper = os.environ.get("POWERCOMMSCADA_IDENTITY_PEPPER_V1", "")
        if not password or not pepper:
            raise RuntimeError("Managed MySQL secrets could not be loaded from "
                               "config/local/server.env")

    if not CONFIG_FILE.is_file():
        template = json.loads(
            (ROOT / "config" / "server.identity.example.json").read_text(encoding="utf-8")
        )
        atomic_private_write(CONFIG_FILE,
                             json.dumps(template, ensure_ascii=False, indent=2) + "\n")
    return password, pepper


def ensure_database_account(password: str) -> None:
    if PROVISIONED.is_file():
        return
    # The generated token uses only URL-safe characters, so it cannot terminate
    # the SQL string literal. SQL here provisions the installation, not business data.
    root_mysql(
        f"CREATE DATABASE IF NOT EXISTS {DB_NAME} "
        "CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;\n"
        f"CREATE USER IF NOT EXISTS '{DB_USER}'@'{DB_HOST}' "
        f"IDENTIFIED BY '{password}';\n"
        f"ALTER USER '{DB_USER}'@'{DB_HOST}' IDENTIFIED BY '{password}';\n"
        f"GRANT ALL PRIVILEGES ON {DB_NAME}.* TO '{DB_USER}'@'{DB_HOST}';\n"
    )
    atomic_private_write(PROVISIONED, "local-development-v1\n")


def migration_binary(server_binary: Path) -> Path:
    if server_binary.parent.name == "bin":
        binary = server_binary.parent / "powercommscada-migrate-mysql"
    else:
        build = server_binary.parents[2]
        subprocess.run(
            ["cmake", "--build", str(build), "--target",
             "powercommscada-migrate-mysql", "powercommscada-server", "-j2"],
            cwd=ROOT, check=True,
        )
        binary = build / "server" / "tools" / "migrate-mysql" / "powercommscada-migrate-mysql"
    if not binary.is_file():
        raise RuntimeError(f"MySQL migration executable is missing: {binary}")
    return binary


def backup_database(environment: dict[str, str]) -> Path:
    backup_dir = STATE / "backups"
    backup_dir.mkdir(mode=0o700, parents=True, exist_ok=True)
    name = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
    destination = backup_dir / f"before-migration-{name}.sql"
    fd, temporary = tempfile.mkstemp(prefix=".dump-", dir=backup_dir)
    try:
        os.fchmod(fd, 0o600)
        client_environment = environment.copy()
        client_environment["MYSQL_PWD"] = environment["POWERCOMMSCADA_MYSQL_PASSWORD"]
        with os.fdopen(fd, "wb") as output:
            subprocess.run(
                ["mysqldump", "--no-defaults", "--single-transaction",
                 "--no-tablespaces", "--skip-lock-tables", "--host", DB_HOST,
                 "--port", str(DB_PORT), "--user", DB_USER,
                 "--databases", DB_NAME],
                env=client_environment, stdout=output, check=True, timeout=120,
            )
            output.flush()
            os.fsync(output.fileno())
        if os.path.getsize(temporary) == 0:
            raise RuntimeError("MySQL pre-migration backup is empty")
        os.replace(temporary, destination)
        return destination
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


def apply_migrations(binary: Path, environment: dict[str, str]) -> None:
    command = [str(binary), "--port", str(DB_PORT)]
    first = subprocess.run(command, env=environment, cwd=ROOT, check=False)
    if first.returncode == 0:
        return
    if first.returncode != 20:
        raise RuntimeError("MySQL migration failed before the server could start")
    backup = backup_database(environment)
    print(f"[PowerCommSCADA] MySQL pre-migration backup: {backup}", flush=True)
    subprocess.run(command + ["--backup-confirmed"],
                   env=environment, cwd=ROOT, check=True)


def lan_address() -> str:
    explicit = os.environ.get("POWERCOMMSCADA_LAN_IP", "").strip()
    if explicit:
        address = explicit
    else:
        route = subprocess.check_output(
            ["ip", "-4", "route", "get", "1.1.1.1"], text=True, timeout=5)
        match = re.search(r"\bsrc (\d+\.\d+\.\d+\.\d+)\b", route)
        if not match:
            raise RuntimeError("Cannot identify the LAN IP; set POWERCOMMSCADA_LAN_IP")
        address = match.group(1)
    ip = ipaddress.IPv4Address(address)
    if not ip.is_private or ip.is_loopback:
        raise RuntimeError("LAN IP must be a non-loopback private IPv4 address")
    return address


def lan_port(default: int) -> int:
    port = int(os.environ.get("POWERCOMMSCADA_LAN_PORT", str(default)))
    if port < 1024 or port > 65535:
        raise RuntimeError("LAN HTTP port must be between 1024 and 65535")
    return port


def add_lan_origin(address: str, port: int) -> None:
    config = json.loads(CONFIG_FILE.read_text(encoding="utf-8"))
    identity = config["identity"]
    origins = identity.get("allowedOrigins", [])
    marker = LOCAL / "lan-origin"
    previous = marker.read_text().strip() if marker.exists() else ""
    if previous:
        origins = [origin for origin in origins if origin != previous]
    current = f"http://{address}:{port}"
    if current not in origins:
        origins.append(current)
    identity["allowedOrigins"] = origins
    atomic_private_write(CONFIG_FILE,
                         json.dumps(config, ensure_ascii=False, indent=2) + "\n")
    atomic_private_write(marker, current + "\n")


def wait_until_ready(url: str, processes: list[subprocess.Popen]) -> None:
    for _ in range(100):
        for process in processes:
            if process.poll() is not None:
                raise RuntimeError(f"Startup process exited with code {process.returncode}")
        try:
            with urllib.request.urlopen(url, timeout=0.5) as response:
                if response.status == 200:
                    response.read()
                    return
        except OSError:
            time.sleep(0.1)
    raise RuntimeError(f"Startup timed out waiting for {url}")


def stop_process(process: subprocess.Popen | None) -> None:
    if process is None or process.poll() is not None:
        return
    process.terminate()
    try:
        process.wait(timeout=15)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait(timeout=5)


def supervise(server_binary: Path, environment: dict[str, str],
              address: str, port: int,
              backend_address: str, backend_port: int) -> int:
    server = None
    proxy = None
    try:
        server = subprocess.Popen(
            [str(server_binary), "-c", str(CONFIG_FILE), *sys.argv[2:]],
            cwd=ROOT, env=environment)
        local_url = f"http://{backend_address}:{backend_port}"
        wait_until_ready(local_url + "/api/v1/health", [server])
        proxy = subprocess.Popen([
            "socat",
            f"TCP-LISTEN:{port},bind={address},reuseaddr,fork",
            f"TCP:{backend_address}:{backend_port}",
        ], cwd=ROOT, env=environment)
        wait_until_ready(f"http://{address}:{port}/login", [server, proxy])
        print(f"[PowerCommSCADA] Local: {local_url}/login", flush=True)
        print(f"[PowerCommSCADA] LAN: http://{address}:{port}/login", flush=True)
        print("[PowerCommSCADA] Press Ctrl+C to stop both listeners.", flush=True)
        while True:
            if server.poll() is not None:
                return server.returncode or 1
            if proxy.poll() is not None:
                raise RuntimeError(f"LAN HTTP forwarder exited with code {proxy.returncode}")
            time.sleep(0.25)
    except KeyboardInterrupt:
        return 0
    finally:
        stop_process(proxy)
        stop_process(server)


def main() -> int:
    if len(sys.argv) == 2 and sys.argv[1] in ("-h", "--help"):
        print("Usage: start-local.py SERVER [--prepare-only | --version | server arguments]")
        return 0
    if len(sys.argv) < 2:
        raise RuntimeError("Server executable path is required")
    server_binary = Path(sys.argv[1]).resolve()
    arguments = sys.argv[2:]
    if any(argument in ("-h", "--help", "-v", "--version") for argument in arguments):
        os.execve(server_binary, [str(server_binary), *arguments], os.environ.copy())
    prepare_only = arguments == ["--prepare-only"]
    if "--prepare-only" in arguments and not prepare_only:
        raise RuntimeError("--prepare-only cannot be combined with server arguments")
    if not prepare_only and not all(path.is_file() for path in (MARKER, PROVISIONED, CONFIG_FILE, ENV_FILE)):
        raise RuntimeError("Local database is not prepared; run tools/dev/start-server.sh --prepare-local")
    # Direct invocation must not take over a user-owned configuration either.
    if prepare_only and not MARKER.exists() and any(path.exists() for path in (CONFIG_FILE, ENV_FILE)):
        raise RuntimeError("Refusing to prepare a user-owned local configuration")
    if prepare_only:
        password, pepper = ensure_local_configuration()
        ensure_database_account(password)
    else:
        password = os.environ.get("POWERCOMMSCADA_MYSQL_PASSWORD", "")
        pepper = os.environ.get("POWERCOMMSCADA_IDENTITY_PEPPER_V1", "")
        if not password or not pepper:
            raise RuntimeError("Load config/local/server.env before starting the managed development instance")
    environment = os.environ.copy()
    environment["POWERCOMMSCADA_MYSQL_PASSWORD"] = password
    environment["POWERCOMMSCADA_IDENTITY_PEPPER_V1"] = pepper
    if prepare_only:
        migrate = migration_binary(server_binary)
        apply_migrations(migrate, environment)
        print("[PowerCommSCADA] Local database prepared; service has not been started.")
        return 0
    environment["POWERCOMMSCADA_INSECURE_LAN_HTTP"] = "1"
    config = json.loads(CONFIG_FILE.read_text(encoding="utf-8"))
    backend_address = config.get("http", {}).get("listenAddress", "127.0.0.1")
    backend_port = config.get("http", {}).get("port", 8000)
    address = lan_address()
    port = lan_port(backend_port)
    add_lan_origin(address, port)
    return supervise(server_binary, environment, address, port,
                     backend_address, backend_port)


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, lambda *_: signal.raise_signal(signal.SIGINT))
    try:
        sys.exit(main())
    except (OSError, RuntimeError, subprocess.SubprocessError, ValueError) as error:
        print(f"[PowerCommSCADA] Startup failed: {error}", file=sys.stderr)
        sys.exit(1)
