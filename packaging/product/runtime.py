#!/usr/bin/env python3
"""Bounded process supervision for an explicitly installed product deployment."""
from __future__ import annotations

import argparse
import contextlib
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import signal
import socket
import sqlite3
import stat
import subprocess
import sys
import tempfile
import time
from urllib.parse import urlsplit
from urllib.request import HTTPRedirectHandler, ProxyHandler, build_opener
import uuid

sys.dont_write_bytecode = True
from package import load_json_object, runtime_environment, verify_package

_children: dict[int, subprocess.Popen] = {}


def atomic_json(path: Path, value: dict, *, mode: int = 0o600) -> None:
    temporary = path.with_name("." + path.name + "." + uuid.uuid4().hex)
    try:
        descriptor = os.open(temporary, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
        with os.fdopen(descriptor, "w", encoding="utf-8") as stream:
            os.fchmod(stream.fileno(), mode)
            json.dump(value, stream, ensure_ascii=False, indent=2)
            stream.write("\n")
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
        descriptor = os.open(path.parent, os.O_DIRECTORY)
        try:
            os.fsync(descriptor)
        finally:
            os.close(descriptor)
    finally:
        temporary.unlink(missing_ok=True)


def user_service_name(root: Path) -> str:
    return 'powercommscada-' + hashlib.sha256(os.fsencode(root)).hexdigest()[:16] + '.service'


@contextlib.contextmanager
def instance_install_lock(root: Path):
    name = f'powercomm-install-{os.geteuid()}-{hashlib.sha256(os.fsencode(root)).hexdigest()}.lock'
    path = Path(tempfile.gettempdir()) / name
    descriptor = os.open(path, os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW | os.O_NONBLOCK, 0o600)
    with os.fdopen(descriptor, 'r+') as lock:
        info = os.fstat(lock.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_uid != os.geteuid() or info.st_mode & 0o077:
            raise ValueError("Invalid instance installation lock")
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        yield


@contextlib.contextmanager
def deployment_lock(prefix: Path, *, updating: bool = False):
    record = load_json_object(private_file(prefix / 'deployment.json'))
    with contextlib.ExitStack() as locks:
        if record.get('schemaVersion') == 5:
            locks.enter_context(instance_install_lock(prefix.parent))
        descriptor = os.open(prefix / '.install.lock', os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
        with os.fdopen(descriptor, 'r') as lock:
            if not stat.S_ISREG(os.fstat(lock.fileno()).st_mode):
                raise ValueError("Invalid deployment lock")
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            pending = prefix / 'pending-update.json'
            if not updating and (pending.exists() or pending.is_symlink()):
                raise ValueError("Interrupted program update requires reconciliation")
            yield


def private_file(path: Path, *, secret: bool = False) -> Path:
    path = Path(path)
    if not path.is_absolute() or ".." in path.parts or any(ord(char) < 32 for char in str(path)):
        raise ValueError("Configuration and credential paths must be absolute")
    if any(part.is_symlink() for part in [path, *path.parents]):
        raise ValueError("Configuration and credential paths must not be symlinks")
    info = path.stat()
    if (not stat.S_ISREG(info.st_mode)
            or (os.geteuid() != 0 and info.st_uid not in {0, os.geteuid()})):
        raise ValueError("Configuration file has an invalid owner or type")
    forbidden = 0o7077 if secret else 0o7022
    if info.st_mode & forbidden:
        raise ValueError("Configuration or credential file permissions are too broad")
    if info.st_size > 2 * 1024 * 1024:
        raise ValueError("Configuration or credential file exceeds its limit")
    return path


def secrets_environment(path: Path) -> dict[str, str]:
    result = {}
    for line in private_file(path, secret=True).read_text(encoding="utf-8").splitlines():
        words = shlex.split(line, comments=True, posix=True)
        if not words:
            continue
        if len(words) != 1 or "=" not in words[0]:
            raise ValueError("Secret file requires one NAME=value assignment per line")
        name, value = words[0].split("=", 1)
        if not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]{0,127}", name) or name in result:
            raise ValueError("Secret file contains an invalid or duplicate name")
        if not name.startswith("POWERCOMM"):
            raise ValueError("Secret file may only define POWERCOMM variables")
        result[name] = value
    return result


def services_for(components, scenario: str) -> dict[str, str]:
    return {component: ("powercomm-scada.service" if component == "Scada" else (
        "powercomm-forwarder-managed.service"))
            for component in components}


def instance_settings(record: dict) -> dict:
    """Read local entry settings without touching platform config or secrets."""
    if record.get('schemaVersion') not in {4, 5} or record.get('mode') != 'user':
        raise ValueError('Unsupported SQLite instance deployment')
    file = private_file(Path(record['dataDir'])/'scada/instance.sqlite', secret=True)
    with sqlite3.connect(file.as_uri()+'?mode=ro', uri=True) as database:
        if database.execute('PRAGMA user_version').fetchone() not in ((1,), (2,)):
            raise ValueError('Unsupported SQLite instance version')
        row = database.execute('SELECT settings FROM instance WHERE id=1').fetchone()
        if record['schemaVersion'] == 5:
            identity = database.execute('SELECT business,version FROM instance WHERE id=1').fetchone()
            if identity != (record['scenario'], 1):
                raise ValueError('Instance business differs from its installation; reinstall explicitly')
    settings = json.loads(row[0]) if row else None
    if record['schemaVersion'] == 5 and (not isinstance(settings, dict) or settings.get('port') != record['entryPort']):
        raise ValueError('Instance entry port differs from its installation')
    if (not isinstance(settings, dict) or set(settings) != {'listen','port','origin','scadaConfig','scadaSecrets','managedForwardConfig'}
            or settings['listen'] != '127.0.0.1' or type(settings['port']) is not int or not 1 <= settings['port'] <= 65535
            or settings['origin'] != 'http://127.0.0.1:'+str(settings['port'])
            or settings['scadaConfig'] != record['configRefs']['scada']
            or settings['scadaSecrets'] != record['configRefs']['scadaSecrets']
            or settings['managedForwardConfig'] != record['configRefs']['forward']):
        raise ValueError('SQLite entry settings do not match this installation')
    return settings


def instance_arguments(record: dict, *, initializing=False) -> list[str]:
    port = record.get('entryPort', 8000)
    settings = ({'origin':'http://127.0.0.1:'+str(port),'port':port} if initializing else instance_settings(record))
    arguments = ['--instance','--data-dir',str(Path(record['dataDir'])/'scada'),
            '--origin',settings['origin'],'--port',str(settings['port']),
            '--scada-config',record['configRefs']['scada'],'--scada-secrets',record['configRefs']['scadaSecrets'],
            '--managed-forward-config',record['configRefs']['forward'],
            '--managed-mysql-helper',str(Path(record['prefix'])/'current/share/powercomm/product/managed_mysql.py')]
    if record.get('schemaVersion') == 5:
        arguments += ['--business', record['scenario']]
    return arguments


def load_deployment(path: Path) -> tuple[dict, Path, dict]:
    path = private_file(path)
    record = load_json_object(path)
    required = {"schemaVersion", "scenario", "role", "components", "packageId", "productVersion", "mode",
                "prefix", "configDir", "dataDir", "configRefs", "services", "sourceManifestSha256", "installedAt"}
    if record.get('schemaVersion') == 5:
        required.add('entryPort')
    if set(record) != required:
        raise ValueError("Invalid deployment record fields")
    if (type(record.get("schemaVersion")) is not int or record["schemaVersion"] not in {2, 3, 4, 5}
            or record.get("mode") not in {"user", "systemd"}):
        raise ValueError("Unsupported deployment record")
    for key in ("scenario", "role", "packageId", "productVersion", "prefix", "configDir", "dataDir", "installedAt"):
        require_text(record.get(key), "deployment field")
    if (not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,127}", record["packageId"])
            or not isinstance(record["sourceManifestSha256"], str)
            or not re.fullmatch(r"[0-9a-f]{64}", record["sourceManifestSha256"])):
        raise ValueError("Invalid deployment package identity")
    from deploy import scenario_plan, instance_plan
    # Historical v3 installations are read through their existing path; they
    # are never reclassified as a fresh SQLite instance.
    expected = instance_plan(record['scenario'], Path(record['prefix']).parent, record['entryPort']) if record['schemaVersion'] == 5 else scenario_plan(record["scenario"] if record['schemaVersion'] != 3 else 'auxiliary', record["role"], mode=record["mode"],
                             prefix=Path(record["prefix"]), config_dir=Path(record["configDir"]),
                             data_dir=Path(record["dataDir"]))
    if record["schemaVersion"] != expected["schemaVersion"] and not (record['schemaVersion'] == 3 and record['scenario'] == 'unconfigured'):
        raise ValueError("Deployment record version does not match its initial scenario")
    if record["components"] != expected["components"]:
        raise ValueError("Deployment components do not match its scenario")
    if record['schemaVersion'] == 5 and (record['mode'] != 'user' or record['role'] != 'combined'
            or any(record[key] != expected['directories'][name] for key, name in
                   (('prefix','prefix'), ('configDir','config'), ('dataDir','data')))):
        raise ValueError('Fixed instance directories and role must match the installation')
    if record["services"] != services_for(record["components"], record["scenario"]):
        raise ValueError("Invalid installed service inventory")
    refs = {}
    config_dir = Path(record["configDir"])
    if "Forward" in record["components"]:
        refs["forward"] = str(config_dir / "forward/runtime.json")
    if "Scada" in record["components"]:
        refs.update(scada=str(config_dir / "scada/server.json"),
                    scadaSecrets=str(config_dir / "scada/secrets.env"))
    if record["configRefs"] != refs:
        raise ValueError("Deployment configuration references do not match installed directories")
    prefix = Path(record["prefix"]).absolute()
    if path != prefix / "deployment.json" or (prefix / "pending-install.json").exists():
        raise ValueError("Installation is incomplete or deployment record was relocated")
    release = (prefix / "current").resolve(strict=True)
    if release.parent != (prefix / "releases").resolve() or release.name != record["packageId"]:
        raise ValueError("Deployment release pointer does not match installation")
    manifest = verify_package(release, check_runtime=False)
    if (set(record["components"]) != set(manifest["components"])
            or record["packageId"] != manifest["packageId"]
            or record["productVersion"] != manifest["productVersion"]
            or record.get("sourceManifestSha256") != manifest.get("sourceManifestSha256")):
        raise ValueError("Deployment identity does not match installed package")
    return record, release, manifest


@contextlib.contextmanager
def runtime_lock(record: dict):
    directory = Path(record["dataDir"]) / ".runtime"
    directory.mkdir(mode=0o700, exist_ok=True)
    if directory.is_symlink() or directory.stat().st_mode & 0o077:
        raise ValueError("Unsafe runtime state directory")
    descriptor = os.open(directory / ".lock", os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
    with os.fdopen(descriptor, "w") as stream:
        fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
        yield directory


def load_state(directory: Path) -> dict:
    path = directory / "runtime-state.json"
    if not path.exists():
        return {"schemaVersion": 1, "processes": {}}
    state = load_json_object(private_file(path, secret=True))
    if (set(state) != {"schemaVersion", "processes"} or type(state.get("schemaVersion")) is not int
            or state["schemaVersion"] != 1 or not isinstance(state.get("processes"), dict)
            or not set(state["processes"]).issubset({"Forward", "Scada"})):
        raise ValueError("Invalid process state")
    for item in state["processes"].values():
        if (not isinstance(item, dict) or set(item) != {"pid", "startTicks", "packageId", "ready"}
                or type(item["pid"]) is not int or item["pid"] <= 1
                or type(item["ready"]) is not bool
                or not isinstance(item["startTicks"], str)
                or not re.fullmatch(r"(?:[0-9]+|exited)", item["startTicks"])
                or not isinstance(item["packageId"], str)
                or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,127}", item["packageId"])):
            raise ValueError("Invalid component process state")
    return state


def process_ticks(pid: int) -> str | None:
    try:
        text = Path(f"/proc/{pid}/stat").read_text()
        fields = text[text.rfind(")") + 2:].split()
        if fields[0] == "Z":
            return None
        return fields[19]
    except (OSError, IndexError):
        return None


def process_running(item: dict, package_id: str) -> bool:
    pid = item.get("pid")
    return (type(pid) is int and pid > 1 and item.get("packageId") == package_id
            and process_ticks(pid) == item.get("startTicks"))


def configuration(record: dict, component: str) -> dict:
    name = "scada" if component == "Scada" else "forward"
    path = private_file(Path(record["configRefs"][name]), secret=True)
    config = load_json_object(path)
    if type(config.get("schemaVersion")) is not int or config["schemaVersion"] != 1:
        raise ValueError("Unsupported component configuration version")
    if component == "Scada":
        for key in ("identity", "forwardIngress", "http", "control"):
            if key in config and not isinstance(config[key], dict):
                raise ValueError("Invalid SCADA configuration section")
        identity = config.get("identity", {})
        for key in ("mysql", "passwordPepperSecretRefs"):
            if key in identity and not isinstance(identity[key], dict):
                raise ValueError("Invalid SCADA identity configuration")
        sections = [(identity, ("enabled", "bootstrapDefaultAdministrator")),
                    (identity.get("mysql", {}), ("allowEmptyPassword",)),
                    (config.get("forwardIngress", {}), ("enabled",))]
        for section, names in sections:
            if any(key in section and type(section[key]) is not bool for key in names):
                raise ValueError("Configuration switches must be booleans")
    else:
        if config.get("mode") == "managed":
            fields = {"schemaVersion", "mode", "nodeId", "authorityId", "machineId", "allowFirstActivation", "scada"}
            if (not isinstance(config.get("scada"), dict)
                    or set(config["scada"]) != {"host", "port", "peerName", "caFile", "certificateFile", "privateKeyFile"}
                    or type(config.get("allowFirstActivation")) is not bool):
                raise ValueError("Invalid managed Forward configuration")
        else:
            raise ValueError("Invalid Forward configuration mode")
        if set(config) != fields:
            raise ValueError("Invalid Forward configuration fields")
    return config


def require_text(value, name: str) -> str:
    if not isinstance(value, str) or not value or any(ord(char) < 32 for char in value):
        raise ValueError("Missing or invalid " + name)
    return value


def iec104_batch_environment(values=None) -> dict[str, str]:
    values = os.environ if values is None else values
    result = {}
    for name in ("POWERCOMM_IEC104_BATCH_INPUT", "POWERCOMM_IEC104_BATCH_OUTPUT"):
        value = values.get(name)
        if value is not None:
            if value not in {"0", "1"}:
                raise ValueError("IEC104 batch flag must be 0 or 1: " + name)
            result[name] = value
    return result


def command_environment(record: dict, release: Path, component: str) -> tuple[list[str], dict]:
    if record.get('schemaVersion') in {4, 5}:
        if component != 'Scada':
            raise ValueError('The SQLite instance supervises its selected execution component')
        return [str(release/'bin/powercommscada-server'), *instance_arguments(record)], runtime_environment(release)
    config = configuration(record, component)
    env = runtime_environment(release)
    env.update(iec104_batch_environment())
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    if component == "Scada":
        env.update(secrets_environment(Path(record["configRefs"]["scadaSecrets"])))
        env.update(iec104_batch_environment(env))
        env.update(iec104_batch_environment())
        identity = config.get("identity", {})
        if identity.get("enabled"):
            refs = list(identity.get("passwordPepperSecretRefs", {}).values())
            mysql = identity.get("mysql", {})
            if not mysql.get("allowEmptyPassword", False):
                refs.append(mysql.get("passwordSecretRef"))
            if identity.get("bootstrapDefaultAdministrator", False) and identity.get("bootstrapInitialPasswordSecretRef"):
                refs.append(identity["bootstrapInitialPasswordSecretRef"])
            if not refs or any(not isinstance(ref, str) or not re.fullmatch(
                    r"env:[A-Za-z_][A-Za-z0-9_]{0,127}", ref) or not env.get(ref[4:]) for ref in refs):
                raise ValueError("SCADA secret references are missing or unresolved")
        ingress = config.get("forwardIngress", {})
        if ingress.get("enabled"):
            for key in ("caCertificatePath", "serverCertificatePath", "serverPrivateKeyPath"):
                private_file(Path(require_text(ingress.get(key), "SCADA TLS credential path")),
                             secret=key == "serverPrivateKeyPath")
        return [str(release / "bin/powercomm-scada-launch"), "-c", record["configRefs"]["scada"]], env
    expected = "managed"
    if config.get("schemaVersion") != 1 or config.get("mode") != expected:
        raise ValueError("Forward configuration mode differs from the installed scenario")
    data = Path(record["dataDir"]) / "forward"
    command = [str(release / "bin/powercomm-launch"), "--data-dir", str(data)]
    scada = config.get("scada", {})
    for key in ("caFile", "certificateFile", "privateKeyFile"):
        private_file(Path(require_text(scada.get(key), "Forward TLS credential path")),
                     secret=key == "privateKeyFile")
    port = scada.get("port")
    if type(port) is not int or not 1 <= port <= 65535:
        raise ValueError("Invalid SCADA port")
    command += ["--managed-snapshot", str(data / "applied.json"),
                "--managed-node-id", require_text(config.get("nodeId"), "node ID"),
                "--managed-authority-id", require_text(config.get("authorityId"), "authority ID"),
                "--managed-machine-id", require_text(config.get("machineId"), "machine ID"),
                "--scada-host", require_text(scada.get("host"), "SCADA host"),
                "--scada-port", str(port), "--scada-peer-name", require_text(scada.get("peerName"), "SCADA peer name"),
                "--scada-ca", scada["caFile"], "--scada-client-cert", scada["certificateFile"],
                "--scada-client-key", scada["privateKeyFile"]]
    if config.get("allowFirstActivation") is True:
        command.append("--allow-first-activation")
    elif not (data / "applied.json").is_file():
        raise ValueError("First managed activation requires explicit allowFirstActivation")
    return command, env


def maintenance_startup_binding(record: dict, component: str) -> str:
    """Pin deployment config/credentials loaded for this process incarnation."""
    if record.get('schemaVersion') in {4, 5}:
        return hashlib.sha256(json.dumps(instance_settings(record),sort_keys=True).encode()).hexdigest()
    config = configuration(record, component)
    paths = [Path(record['configRefs']['scada' if component == 'Scada' else 'forward'])]
    if component == 'Scada':
        paths.append(Path(record['configRefs']['scadaSecrets']))
        ingress = config.get('forwardIngress', {})
        paths.extend(Path(ingress[key]) for key in ('serverCertificatePath', 'serverPrivateKeyPath', 'caCertificatePath') if ingress.get(key))
    else:
        paths.extend(Path(config['scada'][key]) for key in ('caFile', 'certificateFile', 'privateKeyFile'))
    digest = hashlib.sha256()
    for path in paths:
        data = private_file(path).read_bytes()
        digest.update(len(data).to_bytes(8, 'big'))
        digest.update(data)
    return digest.hexdigest()


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):
        return None


def http_json(url: str) -> dict:
    parsed = urlsplit(url)
    if (parsed.scheme != "http" or parsed.hostname not in {"127.0.0.1", "::1"}
            or parsed.username or parsed.password):
        raise ValueError("Readiness requires loopback HTTP without credentials")
    opener = build_opener(ProxyHandler({}), NoRedirect())
    with opener.open(url, timeout=1) as response:
        if response.status != 200 or int(response.headers.get("Content-Length", "0")) > 1024 * 1024:
            raise ValueError("Invalid readiness response")
        content = response.read(1024 * 1024 + 1)
        if len(content) > 1024 * 1024:
            raise ValueError("Readiness response exceeds limit")
        return json.loads(content)


def health_url(config: dict, component: str) -> str:
    address = config.get("http", {}).get("listenAddress", "127.0.0.1") if component == "Scada" else config.get("managementAddress", "127.0.0.1")
    if address not in {"127.0.0.1", "::1"}:
        raise ValueError("Readiness requires an explicitly configured loopback listener")
    port = config.get("http", {}).get("port", 8000) if component == "Scada" else config.get("managementPort", 8080)
    host = "[::1]" if address == "::1" else address
    path = "/api/v1/health" if component == "Scada" else "/api/v1/health/ready"
    return f"http://{host}:{port}{path}"


def validate_scada_health(report: dict, version: str, ingress_enabled: bool,
                          expected_business: str | None = None) -> bool:
    """Process readiness; business degradation stays in the public health report.

    A retained incident must not prevent starting the managed Forward peer or
    the diagnostic UI. Required lifecycle/listener checks still fail closed.
    """
    if (not isinstance(report, dict) or report.get("service") != "powercommscada-server"
            or report.get("version") != version or report.get("status") not in {"ok", "degraded"}):
        return False
    checks = report.get("checks")
    if not isinstance(checks, list) or any(not isinstance(item, dict) for item in checks):
        return False
    names = [item.get("name") for item in checks]
    if len(names) != len(set(names)):
        return False
    indexed = {item.get("name"): item.get("status") for item in checks}
    business = report.get("business")
    if (business is not None and (not isinstance(business, str) or business not in {"unconfigured", "forward", "auxiliary", "central"})
            or expected_business and business is not None and business != expected_business):
        return False
    required = {"module-lifecycle", "transport"}
    if ingress_enabled and not (business == "unconfigured" and not expected_business):
        required.add("forward-ingress")
    return all(indexed.get(name) == "ok" for name in required)


def probe_http(record: dict, component: str) -> bool:
    if record.get('schemaVersion') in {4, 5}:
        settings = instance_settings(record)
        base = 'http://'+settings['listen']+':'+str(settings['port'])
        if record['schemaVersion'] == 5:
            try:
                business = http_json(base+'/api/v1/web/business')
                with sqlite3.connect((Path(record['dataDir'])/'scada/instance.sqlite').as_uri()+'?mode=ro', uri=True) as database:
                    state = database.execute('SELECT business,version,phase FROM instance WHERE id=1').fetchone()
                return (business.get('state') == 'fixed' and business.get('business') == record['scenario']
                        and business.get('runtimeReady') is not False
                        and business.get('writable') is False and business.get('reselectable') is not True
                        and state == (record['scenario'], 1, 'running'))
            except (OSError, ValueError, TypeError, AttributeError, sqlite3.Error):
                return False
        try:
            state = http_json(base+'/api/v1/instance')
            return state.get('schemaVersion') == '1' and state.get('phase') in {'unconfigured','selected','starting','failed'}
        except (OSError, ValueError, TypeError, AttributeError):
            try:
                business = http_json(base+'/api/v1/web/business')
                return business.get('state') == 'fixed' and business.get('runtimeReady') is not False
            except (OSError, ValueError, TypeError, AttributeError):
                return False
    config = configuration(record, component)
    try:
        report = http_json(health_url(config, component))
        if component == "Scada":
            if config.get('recoveryReview'):
                return (report.get('service') == 'powercommscada-server'
                        and report.get('version') == record['productVersion']
                        and report.get('status') == 'ok'
                        and report.get('runtimeMode') == 'recovery_review'
                        and report.get('businessState') == 'pending_activation'
                        and report.get('generationId') == config['recoveryReview']['generationId']
                        and report.get('activationEligible') is False
                        and {item.get('name'): item.get('status') for item in report.get('checks', [])}
                            == {'recovery-identity': 'ok', 'transport': 'ok'})
            return validate_scada_health(report, record["productVersion"],
                                         config.get("forwardIngress", {}).get("enabled", False),
                                         config.get("businessPresentation"))
        return isinstance(report, dict) and report.get("data", report).get("status") == "ready"
    except (OSError, ValueError, TypeError, AttributeError):
        return False


def wait_ready(record: dict, component: str, process: subprocess.Popen,
               notify: socket.socket | None, timeout: float) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError("Component exited before readiness: " + component)
        if notify is not None:
            try:
                data, ancillary, _, _ = notify.recvmsg(8192, socket.CMSG_SPACE(12))
                sender = next((int.from_bytes(value[:4], sys.byteorder, signed=True)
                               for level, kind, value in ancillary
                               if level == socket.SOL_SOCKET and kind == socket.SCM_CREDENTIALS), None)
                if sender == process.pid and b"READY=1" in data.splitlines():
                    return
            except BlockingIOError:
                pass
        elif probe_http(record, component):
            return
        time.sleep(0.1)
    raise RuntimeError("Component readiness timed out: " + component)


def stop_process(item: dict, package_id: str, timeout: float = 15) -> None:
    if not process_running(item, package_id):
        child = _children.pop(item.get("pid"), None)
        if child is not None and child.poll() is not None:
            child.wait(timeout=2)
        return
    pid = item["pid"]
    os.kill(pid, signal.SIGTERM)
    deadline = time.monotonic() + timeout
    while process_running(item, package_id) and time.monotonic() < deadline:
        time.sleep(0.1)
    if process_running(item, package_id):
        os.kill(pid, signal.SIGKILL)
        raise RuntimeError("Graceful component stop exceeded its deadline")
    child = _children.pop(pid, None)
    if child is not None:
        child.wait(timeout=2)


def start_user(record: dict, release: Path, timeout: float = 25, *, locked_directory=None) -> dict:
    with (runtime_lock(record) if locked_directory is None else contextlib.nullcontext(locked_directory)) as directory:
        assert_maintenance_released(record)
        from instance_generation import resolve
        selected = record if record.get('schemaVersion') in {4, 5} else resolve(record)
        pending = directory / "pending-start.json"
        if pending.exists():
            raise ValueError("Interrupted start requires stop before another start")
        state = load_state(directory)
        if any(process_running(item, record["packageId"]) for item in state["processes"].values()):
            raise ValueError("Deployment is already running; stop before starting again")
        state = {'schemaVersion': 1, 'processes': {}}
        order = ['Scada'] if record.get('schemaVersion') in {4, 5} else [name for name in ("Scada", "Forward") if name in selected["components"]]
        startup_bindings = {name: maintenance_startup_binding(selected, name) for name in order}
        commands = {name: command_environment(selected, release, name) for name in order}
        atomic_json(pending, {"schemaVersion": 1, "packageId": record["packageId"]})
        started = []
        try:
            for component in order:
                if maintenance_startup_binding(selected, component) != startup_bindings[component]:
                    raise ValueError("Configuration changed while preparing component startup")
                command, env = commands[component]
                maintenance = Path(record["dataDir"]) / ".maintenance"
                maintenance.mkdir(mode=0o700, exist_ok=True)
                component_maintenance = maintenance / component
                component_maintenance.mkdir(mode=0o700, exist_ok=True)
                from instance_backup import private_directory
                private_directory(maintenance)
                private_directory(component_maintenance)
                env["POWERCOMM_MAINTENANCE_DIRECTORY"] = str(component_maintenance)
                env["POWERCOMM_MAINTENANCE_BINDING"] = startup_bindings[component]
                config = {} if record.get('schemaVersion') in {4, 5} else configuration(selected, component)
                managed = component == "Forward" and config["mode"] == "managed"
                notify = None
                notify_path = directory / "notify-forward.sock"
                if managed:
                    notify_path.unlink(missing_ok=True)
                    notify = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
                    try:
                        notify.setsockopt(socket.SOL_SOCKET, socket.SO_PASSCRED, 1)
                        notify.bind(str(notify_path))
                        notify.setblocking(False)
                    except BaseException:
                        notify.close()
                        raise
                    env["NOTIFY_SOCKET"] = str(notify_path)
                log = directory / (component.lower() + ".log")
                descriptor = os.open(log, os.O_CREAT | os.O_APPEND | os.O_WRONLY | os.O_NOFOLLOW, 0o600)
                try:
                    with os.fdopen(descriptor, "ab", buffering=0) as output:
                        process = subprocess.Popen(command, env=env, stdin=subprocess.DEVNULL,
                                                   stdout=output, stderr=output,
                                                   cwd=Path(selected["dataDir"]) / component.lower(),
                                                   start_new_session=True)
                    _children[process.pid] = process
                    item = {"pid": process.pid, "startTicks": process_ticks(process.pid) or "exited",
                            "packageId": record["packageId"], "ready": False}
                    state["processes"][component] = item
                    started.append(item)
                    atomic_json(directory / "runtime-state.json", state)
                    wait_ready(selected, component, process, notify, timeout)
                    item["ready"] = True
                    atomic_json(directory / "runtime-state.json", state)
                finally:
                    if notify:
                        notify.close()
                        notify_path.unlink(missing_ok=True)
            pending.unlink()
        except BaseException:
            for item in reversed(started):
                try:
                    stop_process(item, record["packageId"], timeout=75 if record.get("schemaVersion") == 5 else 5)
                except (OSError, RuntimeError):
                    pass
            # Preserve the journal and state for an explicit, repeatable stop.
            raise
    return status(record)


def systemd_action(record: dict, action: str) -> None:
    names = [record["services"][component] for component in ("Scada", "Forward")
             if component in record["components"]]
    if action == "stop":
        names.reverse()
    for name in names:
        subprocess.run(["systemctl", action, name], check=True, timeout=40,
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)


def start(record: dict, release: Path, timeout: float = 25, *, locked_directory=None) -> dict:
    if record["mode"] == "user":
        return start_user(record, release, timeout, locked_directory=locked_directory)
    assert_maintenance_released(record)
    from instance_generation import resolve
    resolve(record)  # systemd generation selection is deliberately unsupported.
    # Validate every configuration before starting either service.
    for component in record["components"]:
        command_environment(record, release, component)
    systemd_action(record, "start")
    return status(record)


def assert_maintenance_released(record: dict) -> None:
    """A crashed maintenance owner must not be bypassed by an ordinary start."""
    fence = Path(record["dataDir"]) / ".maintenance" / "active.json"
    if fence.exists() or fence.is_symlink():
        raise ValueError("Maintenance requires reconciliation before startup")


def stop(record: dict, *, locked_directory=None) -> dict:
    if record["mode"] == "systemd":
        systemd_action(record, "stop")
        return status(record)
    with (runtime_lock(record) if locked_directory is None else contextlib.nullcontext(locked_directory)) as directory:
        state = load_state(directory)
        failures = []
        for component in ("Forward", "Scada"):
            if component not in state["processes"]:
                continue
            try:
                stop_process(state["processes"][component], record["packageId"], timeout=75 if record.get("schemaVersion") == 5 else 15)
            except (OSError, RuntimeError):
                failures.append(component)
        if failures:
            raise RuntimeError("Component stop failed: " + ", ".join(failures))
        atomic_json(directory / "runtime-state.json", {"schemaVersion": 1, "processes": {}})
        (directory / "pending-start.json").unlink(missing_ok=True)
    return status(record)


def status(record: dict) -> dict:
    from instance_generation import resolve
    selected = record if record.get('schemaVersion') in {4, 5} else resolve(record)
    review = selected != record
    state = {"processes": {}}
    if record["mode"] == "user":
        directory = Path(record["dataDir"]) / ".runtime"
        if directory.exists():
            state = load_state(directory)
    result = {"schemaVersion": 1, "scenario": record["scenario"], "role": record["role"],
              "mode": record["mode"], "packageId": record["packageId"], "components": {}}
    for component in (['Scada'] if record.get('schemaVersion') in {4, 5} else record["components"]):
        if record["mode"] == "user":
            item = state["processes"].get(component, {})
            running = process_running(item, record["packageId"])
            ready = running and item.get("ready", False)
        else:
            output = subprocess.check_output(["systemctl", "show", record["services"][component],
                                              "--property=ActiveState,SubState,MainPID,Result"],
                                             text=True, timeout=5)
            values = dict(line.split("=", 1) for line in output.splitlines() if "=" in line)
            running = values.get("ActiveState") == "active" and values.get("SubState") == "running"
            ready = running and values.get("Result") == "success"
        pending = (component == "Forward"
                   and not (Path(selected["dataDir"]) / "forward/applied.json").is_file())
        if ready and component == "Scada":
            ready = probe_http(selected, component)
        result["components"][component] = {
            "processRunning": bool(running), "processReady": bool(ready),
            "businessState": "pending_activation" if review else "stopped" if not running else (
                "pending-first-activation" if pending else "not-assessed")}
    if review:
        result.update(runtimeMode='recovery_review', activationEligible=False, localBusinessReady=False)
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["start", "stop", "status", "run", "ready"])
    parser.add_argument("--deployment", type=Path, required=True)
    parser.add_argument("--component", choices=["Forward", "Scada"])
    args = parser.parse_args()
    if args.action in {"start", "stop"}:
        with deployment_lock(args.deployment.parent):
            record, release, _ = load_deployment(args.deployment)
            result = start(record, release) if args.action == "start" else stop(record)
        print(json.dumps(result, ensure_ascii=False, indent=2))
        return 0
    record, release, _ = load_deployment(args.deployment)
    if args.action == "ready":
        if args.component != "Scada" or "Scada" not in record["components"]:
            raise ValueError("HTTP readiness requires installed Scada")
        from instance_generation import resolve
        selected = record if record.get('schemaVersion') in {4, 5} else resolve(record)
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            if probe_http(selected, "Scada"):
                return 0
            time.sleep(0.2)
        raise RuntimeError("SCADA did not become ready")
    if args.action == "run":
        assert_maintenance_released(record)
        from instance_generation import resolve
        if record.get("schemaVersion") not in {4, 5}:
            resolve(record)
        if args.component not in record["components"] or (record["mode"] != "systemd" and record.get("schemaVersion") != 5):
            raise ValueError("Component is not installed for systemd")
        command, env = command_environment(record, release, args.component)
        for name in ("NOTIFY_SOCKET", "WATCHDOG_USEC", "WATCHDOG_PID"):
            if name in os.environ:
                env[name] = os.environ[name]
        os.execve(command[0], command, env)
    print(json.dumps(status(record), ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, TypeError, AttributeError, RuntimeError, subprocess.SubprocessError):
        # Configuration, SQL client and child outputs can contain secrets.
        print("Runtime operation failed; inspect protected component logs/configuration", file=sys.stderr)
        sys.exit(1)
