#!/usr/bin/env python3
"""Verify product archives and maintain existing deployments."""
from __future__ import annotations

import argparse
from contextlib import nullcontext
from datetime import datetime, timezone
import fcntl
import grp
import hashlib
import json
import os
from pathlib import Path
import pwd
import secrets
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from package import extract_package, verify_package
import runtime


def checked_directory(path: Path) -> Path:
    path = Path(path)
    if (not path.is_absolute() or len(path.parts) < 3 or ".." in path.parts
            or any(ord(char) < 32 for char in str(path))
            or any(parent.is_symlink() for parent in [path, *path.parents])):
        raise ValueError("Unsafe deployment directory")
    return path


def systemd_directories(paths) -> None:
    hidden = ("/home", "/root", "/tmp", "/var/tmp", "/run/user")
    for path in paths:
        if (any(path == Path(base) or path.is_relative_to(base) for base in hidden)
                or any(char.isspace() or char in '%"\\' for char in str(path))):
            raise ValueError("Systemd paths must remain visible under ProtectHome and PrivateTmp")


def scenario_plan(scenario: str, role: str | None = None, *, mode: str = "user",
                  prefix: Path = Path("/opt/powercomm"),
                  config_dir: Path = Path("/etc/powercomm"),
                  data_dir: Path = Path("/var/lib/powercomm")) -> dict:
    role = role or "combined"
    if (scenario not in {"forward", "auxiliary", "central", "unconfigured"}
            or role not in {"combined", "center", "node"}
            or (scenario == "unconfigured" and role != "combined")):
        raise ValueError("Use combined, center or node with the unified management entry; standalone is retired")
    components = {"combined": ["Forward", "Scada"], "center": ["Scada"], "node": ["Forward"]}[role]
    if mode not in {"user", "systemd"}:
        raise ValueError("Invalid service control mode")
    if mode == "systemd":
        # Reject hidden locations without inspecting inaccessible home directories.
        systemd_directories(map(Path, (prefix, config_dir, data_dir)))
    prefix, config_dir, data_dir = map(checked_directory, (prefix, config_dir, data_dir))
    paths = [prefix, config_dir, data_dir]
    if any(first == second or first.is_relative_to(second) or second.is_relative_to(first)
           for index, first in enumerate(paths) for second in paths[index + 1:]):
        raise ValueError("Installation, configuration and data directories must be separate")
    if mode == "systemd":
        systemd_directories(paths)
    operations = ["verify-package", "install-selected-components", "create-private-configuration",
                  "create-private-state-directories"]
    if mode == "systemd":
        operations += ["provision-service-accounts", "install-systemd-units"]
    requirements = {}
    if "Forward" in components:
        requirements["Forward"] = ["qt-tls-openssl3", "sqlite-driver", "private-state-directory"]
        requirements["Forward"] += [
            "managed-tls-credentials", "scada-node-registration", "explicit-first-activation-or-applied-snapshot"]
        if role == "combined":
            operations.append("provision-local-node-trust-and-registration")
    if "Scada" in components:
        requirements["Scada"] = (["qt-tls-openssl3", "sqlite-driver", "private-state-directory"] if scenario == "unconfigured" and mode == 'user'
                                 else ["qt-tls-openssl3", "qmysql-driver", "prepared-mysql-schema", "private-secret-references"])
    services = runtime.services_for(components, scenario)
    actions = [{"component": component, "service": services[component],
                "action": "register-unit" if mode == "systemd" else "install-reference",
                "startsService": False} for component in components]
    return {"schemaVersion": (4 if mode == 'user' else 3) if scenario == "unconfigured" else 2, "scenario": scenario, "role": role, "components": components,
            "mode": mode, "directories": {"prefix": str(prefix), "config": str(config_dir), "data": str(data_dir)},
            "requirements": requirements, "serviceActions": actions,
            "operations": operations, "startsServices": False, "modifiesDatabase": False,
            "upgradeSupported": False}


def plan_package(plan: dict, package: Path) -> dict:
    """Read-only archive evidence; deliberately never execute packaged binaries."""
    with tempfile.TemporaryDirectory(prefix="powercomm-plan-") as temporary:
        source = Path(temporary)
        extract_package(package, source)
        manifest = verify_package(source, check_runtime=False, components=plan["components"])
        selected = {name: item for name, item in manifest["files"].items()
                    if set(plan["components"]).intersection(item["components"])}
        summary = {"packageId": manifest["packageId"],
                   "sourceManifestSha256": hashlib.sha256((source / "manifest.json").read_bytes()).hexdigest(),
                   "selectedFileCount": len(selected), "selectedBytes": sum(item["size"] for item in selected.values()),
                   "bundledLibraries": sorted(Path(name).name for name in selected if name.startswith("lib/"))}
    return {**plan, "package": summary}


def instance_plan(business: str, root: Path, port: int = 18080) -> dict:
    """Fresh, fixed-business instance. No previous installation is an input."""
    if business not in {"forward", "auxiliary", "central"} or type(port) is not int or not 1 <= port <= 65535:
        raise ValueError("Choose a business and a valid HTTP port before installation")
    root = checked_directory(root)
    plan = scenario_plan("unconfigured", prefix=root / "install", config_dir=root / "config", data_dir=root / "data")
    plan.update(schemaVersion=5, scenario=business, entryPort=port)
    plan["requirements"]["Scada"] = ["qt-tls-openssl3", "sqlite-driver", "private-state-directory"]
    if business != "forward":
        plan["requirements"]["Scada"] += ["local-mysql-server", "qmysql-driver", "instance-owned-mysql"]
    if business == 'auxiliary':
        plan['requirements']['Scada'] += ['matching-python3-venv', 'bubblewrap-user-namespaces', 'offline-pdf-runtime']
        plan['operations'].append('prepare-and-enable-pdf-import')
    plan["operations"] += ["initialize-fixed-business", "prepare-business-storage", "verify-runtime-ready"]
    plan["modifiesDatabase"] = True
    return plan


def write_private(path: Path, content: str) -> None:
    descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
    with os.fdopen(descriptor, "w", encoding="utf-8") as stream:
        stream.write(content)
        stream.flush()
        os.fsync(stream.fileno())


def empty_destination(path: Path) -> None:
    if path.exists() or path.is_symlink():
        raise ValueError("First install refuses existing installation, configuration or data")


def claim_directory(path: Path, mode: int) -> None:
    """Exclusively create a fresh leaf, never following any parent symlink."""
    descriptor = os.open("/", os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        for name in path.parts[1:-1]:
            try:
                following = os.open(name, os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=descriptor)
            except FileNotFoundError:
                os.mkdir(name, mode=0o755, dir_fd=descriptor)
                following = os.open(name, os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=descriptor)
            os.close(descriptor)
            descriptor = following
        os.mkdir(path.name, mode=mode, dir_fd=descriptor)
    finally:
        os.close(descriptor)


def select_release(source: Path, destination: Path, manifest: dict, components: list[str]) -> dict:
    selected = set(components)
    destination.mkdir(mode=0o755)
    inventory = {}
    for name, metadata in manifest["files"].items():
        owners = selected.intersection(metadata["components"])
        if not owners:
            continue
        target = destination / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source / name, target)
        inventory[name] = {**metadata, "components": sorted(owners)}
    for directory in destination.rglob("*"):
        if directory.is_dir():
            directory.chmod(0o755)
    installed = {**manifest, "components": components,
                 "requiredFiles": {name: manifest["requiredFiles"][name] for name in components},
                 "files": inventory,
                 "sourceManifestSha256": hashlib.sha256((source / "manifest.json").read_bytes()).hexdigest()}
    if "bundledLibraries" in installed:
        installed["bundledLibraries"] = sorted(Path(name).name for name in inventory if name.startswith("lib/"))
    if isinstance(installed.get("runtimeProbe"), dict):
        installed["runtimeProbe"] = {name: manifest["runtimeProbe"][name] for name in components
                                     if name in manifest["runtimeProbe"]}
    (destination / "manifest.json").write_text(json.dumps(installed, ensure_ascii=False, indent=2) + "\n")
    (destination / "manifest.json").chmod(0o644)
    return installed


def create_configuration(plan: dict) -> tuple[dict, dict]:
    config, data = Path(plan["directories"]["config"]), Path(plan["directories"]["data"])
    refs, services = {}, {}
    for component in plan["components"]:
        name = component.lower()
        (config / name).mkdir(mode=0o700)
        (data / name).mkdir(mode=0o700)
        if component == "Scada":
            refs["scada"] = str(config / name / "server.json")
            refs["scadaSecrets"] = str(config / name / "secrets.env")
            settings = {
                "schemaVersion": 1, "http": {"listenAddress": "127.0.0.1", "port": 8000},
                "identity": {"enabled": True, "bootstrapDefaultAdministrator": True,
                             "allowedOrigins": ["http://127.0.0.1:8000"],
                             "mysql": {"host": "127.0.0.1", "port": 3306, "databaseName": "powercommscada",
                                       "username": "powercommscada_app", "passwordSecretRef": "env:POWERCOMMSCADA_MYSQL_PASSWORD"},
                             "passwordPepperSecretRefs": {"identity.password.pepper.v1": "env:POWERCOMMSCADA_IDENTITY_PEPPER_V1"}},
                "forwardIngress": {"enabled": False}, "control": {"enabled": False, "protocolEnabled": False,
                                                                           "automaticProtocolEnabled": False,
                                                                           "protocolReleaseEnabled": False}}
            if plan["scenario"] != "unconfigured":
                settings["businessPresentation"] = plan["scenario"]
            if plan["schemaVersion"] in {4, 5} and plan["scenario"] != "forward":
                # This is only a deferred policy. No MySQL program, state,
                # credential or connection is touched before a platform choice.
                settings["instanceDatabase"] = {"mode": "managed-local"}
            if plan["schemaVersion"] == 5 and plan["scenario"] == "forward":
                settings = {"schemaVersion": 1, "businessPresentation": "forward"}
            write_private(Path(refs["scada"]), json.dumps(settings, ensure_ascii=False, indent=2) + "\n")
            write_private(Path(refs["scadaSecrets"]), "" if plan["schemaVersion"] == 5 and plan["scenario"] == "forward" else
                          "# Provision the database/schema and administrator explicitly before startup.\n"
                          "# POWERCOMMSCADA_MYSQL_PASSWORD='...'\n"
                          "# POWERCOMMSCADA_IDENTITY_PEPPER_V1='...'\n"
                          "# Optional: configure a custom administrator bootstrap password via SecretRef.\n")
            services[component] = "powercomm-scada.service"
        else:
            refs["forward"] = str(config / name / "runtime.json")
            settings = {"schemaVersion": 1, "mode": "managed", "nodeId": "node-1",
                        "authorityId": "scada-main", "machineId": "machine-1", "allowFirstActivation": False,
                        "scada": {"host": "127.0.0.1", "port": 9443, "peerName": "scada.example.internal",
                                  "caFile": str(config / name / "scada-ca.crt"),
                                  "certificateFile": str(config / name / "scada-client.crt"),
                                  "privateKeyFile": str(config / name / "scada-client.key")}}
            write_private(Path(refs["forward"]), json.dumps(settings, ensure_ascii=False, indent=2) + "\n")
    if plan["role"] == "combined" and not (plan["schemaVersion"] == 5 and plan["scenario"] == "forward"):
        provision_local_node(refs)
    return refs, runtime.services_for(plan["components"], plan["scenario"])


def issue_local_certificate(key: Path, cert: Path, *, server: bool, generate_key: bool) -> None:
    # Some hosts enable v3_ca in openssl.cnf. Appending a second, conflicting
    # basicConstraints with -addext produces a certificate peers cannot use.
    subject = "scada.example.internal" if server else "machine-1"
    usage = "serverAuth" if server else "clientAuth"
    with tempfile.NamedTemporaryFile(mode="w", encoding="ascii") as config:
        config.write("[req]\ndistinguished_name=dn\nx509_extensions=leaf\n[dn]\n"
                     "[leaf]\nbasicConstraints=critical,CA:FALSE\n"
                     f"extendedKeyUsage={usage}\nsubjectKeyIdentifier=hash\n")
        if server:
            config.write("subjectAltName=DNS:scada.example.internal,IP:127.0.0.1\n")
        config.flush()
        key_args = (["-newkey", "rsa:3072", "-nodes", "-keyout", str(key)]
                    if generate_key else ["-key", str(key)])
        subprocess.run(["openssl", "req", "-config", config.name, "-x509", "-new", *key_args,
                        "-sha256", "-days", "365", "-subj", "/CN=" + subject, "-out", str(cert)],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=30)
    if generate_key:
        key.chmod(0o600)
    cert.chmod(0o600)


def provision_local_node(refs: dict) -> None:
    """Fresh combined installations own a loopback node bound to default-project.

    No running service or database is changed. A failed installation keeps its
    pending journal and is not silently retried. Remote nodes use explicit trust.
    """
    scada_path, forward_path = Path(refs["scada"]), Path(refs["forward"])
    scada, forward = runtime.load_json_object(scada_path), runtime.load_json_object(forward_path)
    for directory, name in ((scada_path.parent, "scada"), (forward_path.parent, "node")):
        key, cert = directory / (name + ".key"), directory / (name + ".crt")
        issue_local_certificate(key, cert, server=name == "scada", generate_key=True)
    node_cert = forward_path.parent / "node.crt"
    server_cert = scada_path.parent / "scada.crt"
    # Each component can read its own trust file under separate system accounts.
    write_private(scada_path.parent / "node-trust.crt", node_cert.read_text())
    write_private(forward_path.parent / "scada-ca.crt", server_cert.read_text())
    der = subprocess.run(["openssl", "x509", "-in", str(node_cert), "-outform", "DER"],
                         check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10).stdout
    scada["forwardIngress"] = {"enabled": True, "listenAddress": "127.0.0.1", "port": 9443,
        "serverCertificatePath": str(server_cert), "serverPrivateKeyPath": str(scada_path.parent / "scada.key"),
        "caCertificatePath": str(scada_path.parent / "node-trust.crt"),
        "registrations": [{"nodeId": "node-1", "machineIdentityId": "machine-1",
                           "certificateSha256": hashlib.sha256(der).hexdigest(), "projectIds": ["default-project"]}]}
    forward["allowFirstActivation"] = True
    forward["scada"].update(certificateFile=str(node_cert), privateKeyFile=str(forward_path.parent / "node.key"))
    runtime.atomic_json(scada_path, scada)
    runtime.atomic_json(forward_path, forward)


def service_unit(record: dict, component: str) -> str:
    prefix = Path(record["prefix"])
    # Systemd specifiers and whitespace in executable paths require separate escaping rules.
    paths = [str(prefix), record["dataDir"], record["configDir"]]
    if record.get("mode") == "systemd":
        systemd_directories(map(Path, paths))
    if any(any(char.isspace() or char in '%"\\' for char in path) for path in paths):
        raise ValueError("Systemd deployment paths must not contain whitespace or specifiers")
    template = "powercomm-forwarder.service.in" if component == "Forward" else "powercomm-scada.service.in"
    text = (Path(__file__).parent / "templates" / template).read_text(encoding="utf-8")
    other = "powercomm-forwarder.service"
    return (text.replace("@PREFIX@", str(prefix)).replace("@DATA_DIR@", record["dataDir"])
            .replace("@CONFLICTING_FORWARD_SERVICE@", other))



def provision_system(record: dict, unit_dir: Path) -> None:
    accounts = {}
    for component in record["components"]:
        name = "powercomm-" + component.lower()
        try:
            account = pwd.getpwnam(name)
        except KeyError:
            subprocess.run(["useradd", "--system", "--user-group", "--home-dir",
                            str(Path(record["dataDir"]) / component.lower()), "--shell", "/usr/sbin/nologin", name],
                           check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=15)
            account = pwd.getpwnam(name)
        if account.pw_uid == 0 or account.pw_shell not in {"/usr/sbin/nologin", "/sbin/nologin", "/bin/false"}:
            raise ValueError("Refusing an unsuitable existing service account")
        try:
            group = grp.getgrnam(name)
        except KeyError as error:
            raise ValueError("Service account requires its matching dedicated group") from error
        if group.gr_gid == 0 or group.gr_gid != account.pw_gid:
            raise ValueError("Service account and dedicated group GID differ")
        accounts[component] = account
    for component, account in accounts.items():
        for base in (record["configDir"], record["dataDir"]):
            directory = Path(base) / component.lower()
            for path in [directory, *directory.rglob("*")]:
                os.chown(path, account.pw_uid, account.pw_gid)
        unit = unit_dir / record["services"][component]
        descriptor = os.open(unit, os.O_CREAT | os.O_EXCL | os.O_WRONLY | os.O_NOFOLLOW, 0o644)
        with os.fdopen(descriptor, "w") as stream:
            stream.write(service_unit(record, component))
    subprocess.run(["systemctl", "daemon-reload"], check=True, stdout=subprocess.DEVNULL,
                   stderr=subprocess.PIPE, timeout=15)


def install_package(package: Path, plan: dict, *, check_runtime: bool = True,
                    prepared_pdf: Path | None = None) -> dict:
    if plan.get("schemaVersion") != 5:
        raise ValueError("New installations require install/bin/install.py and an installation-time business")
    return _stage_installation(package, plan, check_runtime=check_runtime, prepared_pdf=prepared_pdf)


def _stage_installation(package: Path, plan: dict, *, check_runtime: bool = True,
                    provision_system_services: bool = False,
                    allow_unconfigured: bool = False,
                    prepared_pdf: Path | None = None,
                    unit_dir: Path = Path("/etc/systemd/system")) -> dict:
    prefix, config_dir, data_dir = [Path(plan["directories"][key]) for key in ("prefix", "config", "data")]
    expected = (instance_plan(plan["scenario"], prefix.parent, plan["entryPort"]) if plan["schemaVersion"] == 5 else
                scenario_plan(plan["scenario"], plan["role"], mode=plan["mode"], prefix=prefix,
                              config_dir=config_dir, data_dir=data_dir))
    if plan != expected:
        raise ValueError("Deployment plan was modified")
    if plan['schemaVersion'] == 3 and allow_unconfigured is not True:
        raise ValueError('Legacy systemd unconfigured installation requires the explicit legacy one-click workflow')
    if plan["schemaVersion"] in {4, 5}:
        # Runtime probes for the full SCADA component load QMYSQL. The instance
        # entry validates SQLite itself; MySQL is checked only after selection.
        check_runtime = False
    if plan["mode"] == "systemd":
        if not provision_system_services or os.geteuid() != 0:
            raise ValueError("Systemd installation requires root and explicit --provision-system")
        checked_directory(unit_dir)
        for name in ("powercomm-scada.service", "powercomm-forwarder.service", "powercomm-forwarder-managed.service"):
            if (unit_dir / name).exists() or (unit_dir / name).is_symlink():
                raise ValueError("Refusing to overwrite an existing service unit")
    for path in (prefix, config_dir, data_dir):
        empty_destination(path)
    with tempfile.TemporaryDirectory(prefix="powercomm-verify-") as temporary:
        source = Path(temporary)
        extract_package(Path(package), source)
        manifest = verify_package(source, check_runtime=check_runtime, components=plan["components"])
        if manifest["build"]["layoutVersion"] != 2:
            raise ValueError("Unified entry installation requires layoutVersion 2; legacy packages are verify-only")
        if set(manifest["components"]) != {"Forward", "Scada"} or "sourceManifestSha256" in manifest:
            raise ValueError("First install requires a complete product source archive")
        auxiliary_pdf = plan['schemaVersion'] == 5 and plan['scenario'] == 'auxiliary'
        if auxiliary_pdf and prepared_pdf is None:
            import pdf_runtime
            import pdf_permissions
            pdf_permissions.prepare(source / 'share/powercomm/product/pdf_permissions.py')
            prepared_pdf = pdf_runtime.prepare(source, Path(temporary) / 'pdf-environment')
        # Heavy verification happens before the exclusive installation boundary.
        # Re-claim every destination; an existing empty directory is not ours to chmod.
        claim_directory(prefix, 0o755)
        lock_path = prefix / ".install.lock"
        descriptor = os.open(lock_path, os.O_CREAT | os.O_EXCL | os.O_WRONLY | os.O_NOFOLLOW, 0o600)
        with os.fdopen(descriptor, "w") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            # The journal deliberately survives interruption; no implicit retry overwrites data.
            runtime.atomic_json(prefix / "pending-install.json", plan)
            for path in (config_dir, data_dir):
                claim_directory(path, 0o755 if plan["mode"] == "systemd" else 0o700)
            releases = prefix / "releases"
            releases.mkdir(mode=0o755)
            release = releases / manifest["packageId"]
            installed = select_release(source, release, manifest, plan["components"])
            verify_package(release, check_runtime=check_runtime)
            refs, services = create_configuration(plan)
            record = {"schemaVersion": plan["schemaVersion"], "scenario": plan["scenario"], "role": plan["role"],
                      "components": plan["components"], "packageId": manifest["packageId"],
                      "productVersion": manifest["productVersion"], "mode": plan["mode"],
                      "prefix": str(prefix), "configDir": str(config_dir), "dataDir": str(data_dir),
                      "configRefs": refs, "services": services,
                      "sourceManifestSha256": installed["sourceManifestSha256"],
                      "installedAt": datetime.now(timezone.utc).isoformat()}
            if record['schemaVersion'] == 5:
                record['entryPort'] = plan['entryPort']
            if auxiliary_pdf:
                import pdf_runtime
                pdf_runtime.configure(record, release, prepared=prepared_pdf)
            if record['schemaVersion'] in {4, 5}:
                arguments = runtime.instance_arguments(record, initializing=True)
                subprocess.run([str(release/'bin/powercommscada-server'), *arguments,
                                '--initialize-instance', '--initialize-only'],
                               env=runtime.runtime_environment(release), check=True, timeout=15,
                               stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
            # Render before any privileged account operation to reject unsafe systemd paths early.
            if plan["mode"] == "systemd":
                for component in record["components"]:
                    service_unit(record, component)
            (prefix / "current").symlink_to(Path("releases") / release.name)
            runtime.atomic_json(prefix / "deployment.json", record)
            if plan["mode"] == "systemd":
                (prefix / "deployment.json").chmod(0o644)
                provision_system(record, unit_dir)
            (prefix / "pending-install.json").unlink()
            return record


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, epilog="New installations use install/bin/install.py --business.")
    parser.add_argument("action", choices=["verify", "start", "stop", "status", "update"])
    parser.add_argument("--package", type=Path)
    parser.add_argument("--scenario", choices=["forward", "auxiliary", "central", "unconfigured"])
    parser.add_argument("--role", choices=["combined", "center", "node"])
    parser.add_argument("--mode", choices=["user", "systemd"])
    parser.add_argument("--expected-package-id", help="Require this installed package before updating")
    parser.add_argument("--prefix", type=Path, default=Path("/opt/powercomm"))
    args = parser.parse_args()
    if args.expected_package_id is not None and args.action != "update":
        parser.error("--expected-package-id applies only to update")
    if args.action == "verify":
        if args.package is None:
            parser.error("verify requires --package")
        with tempfile.TemporaryDirectory(prefix="powercomm-verify-") as temporary:
            extract_package(args.package, Path(temporary))
            manifest = verify_package(Path(temporary))
        result = {"verified": manifest["packageId"], "components": manifest["components"],
                  "releaseEligible": manifest.get("releaseEligible", False)}
    else:
        expected = {"scenario": args.scenario, "role": args.role, "mode": args.mode}
        if args.action == "update":
            from release_update import UpdateError, update
            try:
                result = update(args.prefix, args.package, expected | {"packageId": args.expected_package_id})
            except UpdateError as error:
                print(str(error), file=sys.stderr)
                return 1
        else:
            lock = runtime.deployment_lock(args.prefix) if args.action in {"start", "stop"} else nullcontext()
            with lock:
                record, release, _ = runtime.load_deployment(args.prefix / "deployment.json")
                if any(record[key] != value for key, value in expected.items() if value is not None):
                    raise ValueError("Installed scenario, role and service-control mode cannot be changed")
                result = {"start": lambda: runtime.start(record, release), "stop": lambda: runtime.stop(record),
                          "status": lambda: runtime.status(record)}[args.action]()
    print(json.dumps(result, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, TypeError, AttributeError, RuntimeError, subprocess.SubprocessError):
        print("Deployment operation failed; inspect the package, installation record or protected service logs", file=sys.stderr)
        sys.exit(1)
