"""Prepare a new, isolated nginx HTTPS endpoint for a local SCADA listener.

This module does not start nginx, change firewall rules, modify server.json, or
install certificate trust.  The caller must add the returned exact origin to
identity.allowedOrigins and must keep the backend bound to loopback.
"""
from __future__ import annotations

import hashlib
import ipaddress
import os
import pwd
from pathlib import Path
import re
import stat
import subprocess


class HttpsConfigurationError(ValueError):
    pass


def _run(*args: str, data: bytes | None = None) -> bytes:
    try:
        result = subprocess.run(args, input=data, stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, check=False, timeout=30)
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise HttpsConfigurationError(f"无法执行 {args[0]} 或执行超时") from exc
    if result.returncode:
        # OpenSSL diagnostics can contain paths and data; avoid disclosing secrets.
        raise HttpsConfigurationError(f"{args[0]} 校验或生成证书失败")
    return result.stdout


def _host(value: str) -> tuple[str, str, str]:
    if not isinstance(value, str) or not value or value != value.strip():
        raise HttpsConfigurationError("访问地址无效")
    try:
        ip = ipaddress.ip_address(value)
        if ip.is_unspecified or ip.is_multicast:
            raise HttpsConfigurationError("访问地址不能是通配或组播地址")
        host = str(ip)
        return host, f"[{host}]" if ip.version == 6 else host, "IP"
    except ValueError as exc:
        if isinstance(exc, HttpsConfigurationError):
            raise
    # Restrict nginx and certificate inputs to a canonical DNS name. No wildcard,
    # trailing dot, scheme, port, IDN, underscore or nginx metacharacters.
    host = value.lower()
    if len(host) > 253 or not re.fullmatch(
        r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?(?:\.[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?)*", host
    ):
        raise HttpsConfigurationError("访问地址必须是 IP 或规范 DNS 名称")
    return host, host, "DNS"


def _port(value: int) -> int:
    if isinstance(value, bool) or not isinstance(value, int) or not 1 <= value <= 65535:
        raise HttpsConfigurationError("端口必须在 1 至 65535 之间")
    return value


def _nginx_string(value: str) -> str:
    if any(c in value for c in "\n\r\x00"):
        raise HttpsConfigurationError("路径包含无效字符")
    return '"' + value.replace('\\', '\\\\').replace('"', '\\"').replace('$', '\\$') + '"'


def _checked_path(path: str | Path, *, allow_missing_leaf: bool = False) -> Path:
    """Reject symlinks in every existing component without resolving aliases."""
    path = Path(path)
    if not path.is_absolute() or any(part == ".." for part in path.parts) or any(c in str(path) for c in "\n\r\x00"):
        raise HttpsConfigurationError("路径必须为不含 .. 的安全绝对路径")
    current = Path("/")
    for index, part in enumerate(path.parts[1:]):
        current = current / part
        try:
            info = current.lstat()
        except FileNotFoundError:
            if allow_missing_leaf and index == len(path.parts) - 2:
                return path
            raise HttpsConfigurationError("路径不存在")
        except OSError as exc:
            raise HttpsConfigurationError("无法检查路径") from exc
        if stat.S_ISLNK(info.st_mode):
            raise HttpsConfigurationError("路径不能包含符号链接")
        if index < len(path.parts) - 2 and not stat.S_ISDIR(info.st_mode):
            raise HttpsConfigurationError("路径的中间组件必须是目录")
    return path


def _read_regular(path: str | Path, *, private: bool = False) -> bytes:
    path = _checked_path(path)
    try:
        fd = os.open(path, os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0))
        with os.fdopen(fd, "rb") as source:
            info = os.fstat(source.fileno())
            if not stat.S_ISREG(info.st_mode) or info.st_size > 1024 * 1024:
                raise HttpsConfigurationError("证书或私钥不是有效的普通文件")
            if private and (info.st_uid not in (0, os.geteuid()) or info.st_mode & 0o077):
                raise HttpsConfigurationError("来源私钥必须由当前用户或 root 所有且仅所有者可访问")
            contents = source.read(1024 * 1024 + 1)
            if len(contents) > 1024 * 1024:
                raise HttpsConfigurationError("证书或私钥文件过大")
            return contents
    except OSError as exc:
        raise HttpsConfigurationError("无法读取证书或私钥") from exc


def _verify_certificate(cert: Path, key: Path, host: str, kind: str) -> dict[str, str]:
    _run("openssl", "x509", "-in", str(cert), "-noout", "-checkend", "604800")
    san = _run("openssl", "x509", "-in", str(cert), "-noout", "-ext", "subjectAltName")
    if (b"IP Address:" if kind == "IP" else b"DNS:") not in san:
        raise HttpsConfigurationError("证书缺少与访问地址类型对应的 SAN")
    # -checkhost / -checkip print mismatch but some OpenSSL versions return 0.
    matched = _run("openssl", "x509", "-in", str(cert), "-noout",
                   "-checkip" if kind == "IP" else "-checkhost", host).lower()
    if b"does not match" in matched or b"does not match certificate" in matched:
        raise HttpsConfigurationError("证书不匹配访问地址")
    public_pem = _run("openssl", "x509", "-in", str(cert), "-pubkey", "-noout")
    cert_public = _run("openssl", "pkey", "-pubin", "-outform", "DER", data=public_pem)
    key_public = _run("openssl", "pkey", "-in", str(key), "-pubout", "-outform", "DER")
    if cert_public != key_public:
        raise HttpsConfigurationError("证书与私钥不匹配")
    fingerprint = hashlib.sha256(_run("openssl", "x509", "-in", str(cert), "-outform", "DER")).hexdigest().upper()
    expiry = _run("openssl", "x509", "-in", str(cert), "-noout", "-enddate").decode("ascii").strip().partition("=")[2]
    return {"sha256": ":".join(fingerprint[i:i+2] for i in range(0, len(fingerprint), 2)),
            "notAfter": expiry}


def prepare_https(directory: str | Path, host: str, port: int = 8443,
                  upstream_port: int = 8000, *, certificate: str | Path | None = None,
                  private_key: str | Path | None = None) -> dict[str, object]:
    """Create a private new directory with nginx.conf, cert.pem and key.pem.

    Both certificate and private_key must be provided together, or neither to
    generate a self-signed evaluation certificate. Returns public metadata.
    Existing paths are never adopted, replaced or removed.
    """
    host, authority_host, kind = _host(host)
    port, upstream_port = _port(port), _port(upstream_port)
    if (certificate is None) != (private_key is None):
        raise HttpsConfigurationError("必须同时提供证书和私钥")
    if port == upstream_port:
        raise HttpsConfigurationError("HTTPS 与后端端口不能相同")
    directory = _checked_path(directory, allow_missing_leaf=True)
    authority = f"{authority_host}:{port}" if port != 443 else authority_host
    origin = f"https://{authority}"
    cert_bytes = _read_regular(certificate) if certificate is not None else None
    key_bytes = _read_regular(private_key, private=True) if private_key is not None else None
    try:
        directory.mkdir(mode=0o700)
    except OSError as exc:
        raise HttpsConfigurationError("代理目录必须是不存在的新目录，且其父目录必须存在") from exc
    try:
        cert = directory / "cert.pem"
        key = directory / "key.pem"
        if cert_bytes is None:
            _run("openssl", "req", "-x509", "-newkey", "rsa:3072", "-nodes", "-sha256",
                 "-days", "365", "-subj", "/CN=PowerCommSCADA evaluation",
                 "-addext", f"subjectAltName={kind}:{host}",
                 "-addext", "extendedKeyUsage=serverAuth", "-keyout", str(key), "-out", str(cert))
            os.chmod(key, 0o600)
            os.chmod(cert, 0o644)
        else:
            for path, content, mode in ((cert, cert_bytes, 0o644), (key, key_bytes, 0o600)):
                fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, mode)
                with os.fdopen(fd, "wb") as output:
                    output.write(content)
        meta = _verify_certificate(cert, key, host, kind)
        # A self-contained config, so no machine-wide nginx config is changed.
        # The host check prevents accidental use of unconfigured aliases.
        listen = f"{authority_host}:{port}" if kind == "IP" else str(port)
        for name in ("client_temp", "proxy_temp", "fastcgi_temp", "uwsgi_temp", "scgi_temp"):
            (directory / name).mkdir(mode=0o700)
        config = f'''worker_processes 1;
pid {_nginx_string(str(directory / 'nginx.pid'))};
error_log stderr warn;
events {{ worker_connections 1024; }}
http {{
    access_log off;
    client_body_temp_path {_nginx_string(str(directory / 'client_temp'))};
    proxy_temp_path {_nginx_string(str(directory / 'proxy_temp'))};
    fastcgi_temp_path {_nginx_string(str(directory / 'fastcgi_temp'))};
    uwsgi_temp_path {_nginx_string(str(directory / 'uwsgi_temp'))};
    scgi_temp_path {_nginx_string(str(directory / 'scgi_temp'))};
    map $http_upgrade $connection_upgrade {{ default upgrade; "" close; }}
    server {{
        listen {listen} ssl;
        server_name {_nginx_string(host)};
        ssl_certificate {_nginx_string(str(cert))};
        ssl_certificate_key {_nginx_string(str(key))};
        ssl_protocols TLSv1.2 TLSv1.3;
        if ($http_host != {_nginx_string(authority)}) {{ return 421; }}
        location / {{
            proxy_pass http://127.0.0.1:{upstream_port};
            proxy_http_version 1.1;
            proxy_set_header Host $http_host;
            proxy_set_header X-Forwarded-Proto https;
            proxy_set_header X-Real-IP $remote_addr;
            proxy_set_header X-Forwarded-For $remote_addr;
            proxy_set_header Upgrade $http_upgrade;
            proxy_set_header Connection $connection_upgrade;
            proxy_read_timeout 3600s;
        }}
    }}
}}
'''
        fd = os.open(directory / "nginx.conf", os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "w", encoding="utf-8") as output:
            output.write(config)
        return {"origin": origin, "config": str(directory / "nginx.conf"),
                "certificate": str(cert), "privateKey": str(key),
                "certificateType": "provided" if cert_bytes is not None else "self-signed-evaluation",
                "host": host, "listenPort": port, "configSha256": hashlib.sha256(config.encode("utf-8")).hexdigest(),
                **meta}
    except Exception as exc:
        # Preserve partial output: a concurrent actor may have added or replaced it.
        raise HttpsConfigurationError(f"代理生成失败；已保留目录供检查：{directory}") from exc


def _unit_string(value: str) -> str:
    if any(c in value for c in "\n\r\x00"):
        raise HttpsConfigurationError("systemd 路径包含无效字符")
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"').replace("%", "%%").replace("$", "$$") + '"'


def install_systemd_service(info: dict[str, object], *, nginx_path: str | Path,
                            service_user: str, unit_dir: str | Path,
                            service_name: str = "powercomm-scada-https.service") -> Path:
    """Validate as the service account, then exclusively create one unit file.

    This neither enables nor starts the unit, and does not touch any existing
    nginx installation. The service user must already have access to the proxy
    directory and the selected port must be unprivileged.
    """
    port = _port(info.get("listenPort"))
    if port < 1024:
        raise HttpsConfigurationError("systemd 代理必须使用 1024 以上端口")
    if not isinstance(service_user, str) or not re.fullmatch(r"[a-z_][a-z0-9_-]{0,30}", service_user):
        raise HttpsConfigurationError("服务用户无效")
    try:
        account = pwd.getpwnam(service_user)
    except KeyError as exc:
        raise HttpsConfigurationError("服务用户不存在") from exc
    if account.pw_uid == 0:
        raise HttpsConfigurationError("代理不能以 root 运行")
    nginx = Path(nginx_path)
    unit_dir = Path(unit_dir)
    config = Path(str(info.get("config", "")))
    if not nginx.is_absolute() or not unit_dir.is_absolute() or not config.is_absolute():
        raise HttpsConfigurationError("nginx、单元目录和配置均须为绝对路径")
    if not re.fullmatch(r"powercomm-[a-z0-9][a-z0-9-]*\.service", service_name):
        raise HttpsConfigurationError("服务名称无效")
    try:
        nginx = _checked_path(nginx)
        config = _checked_path(config)
        unit_dir = _checked_path(unit_dir)
        if not nginx.is_file() or not os.access(nginx, os.X_OK) or not unit_dir.is_dir():
            raise HttpsConfigurationError("nginx 不可执行或单元目录无效")
        proxy_dir = config.parent
        for item, mode_mask in ((proxy_dir, 0o077), (config, 0o022),
                                (proxy_dir / "cert.pem", 0o022), (proxy_dir / "key.pem", 0o077),
                                *((proxy_dir / name, 0o077) for name in
                                  ("client_temp", "proxy_temp", "fastcgi_temp", "uwsgi_temp", "scgi_temp"))):
            item = _checked_path(item)
            state = item.stat()
            needs_dir = item == proxy_dir or item.name.endswith("_temp")
            if (state.st_uid != account.pw_uid or state.st_mode & mode_mask or
                    (needs_dir and not stat.S_ISDIR(state.st_mode)) or
                    (not needs_dir and not stat.S_ISREG(state.st_mode))):
                raise HttpsConfigurationError("代理目录、证书、配置和私钥的属主或权限不适合服务账号")
        cert_host, _, cert_kind = _host(info.get("host"))
        current_certificate = _verify_certificate(proxy_dir / "cert.pem", proxy_dir / "key.pem", cert_host, cert_kind)
        if current_certificate["sha256"] != info.get("sha256"):
            raise HttpsConfigurationError("代理证书与生成时不一致，拒绝安装")
        if hashlib.sha256(config.read_bytes()).hexdigest() != info.get("configSha256"):
            raise HttpsConfigurationError("代理配置与生成时不一致，拒绝安装")
    except OSError as exc:
        raise HttpsConfigurationError("无法读取 nginx 或代理配置") from exc
    if os.geteuid() not in (0, account.pw_uid):
        raise HttpsConfigurationError("必须以服务用户或 root 执行代理验证")
    run_options = {}
    if os.geteuid() == 0:
        try:
            run_options = {"user": account.pw_uid, "group": account.pw_gid,
                           "extra_groups": os.getgrouplist(account.pw_name, account.pw_gid)}
        except OSError as exc:
            raise HttpsConfigurationError("无法确定服务用户的组") from exc
    try:
        check = subprocess.run([str(nginx), "-t", "-c", str(config)],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                               check=False, timeout=30, **run_options)
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise HttpsConfigurationError("无法以服务用户运行 nginx 配置检查") from exc
    if check.returncode:
        raise HttpsConfigurationError("nginx 配置检查失败；请检查服务用户访问权限及 nginx TLS 支持")
    unit = f'''[Unit]
Description=PowerCommSCADA HTTPS gateway
After=network.target

[Service]
Type=simple
User={service_user}
WorkingDirectory={_unit_string(str(config.parent))}
ExecStartPre={_unit_string(str(nginx))} -t -c {_unit_string(str(config))}
ExecStart={_unit_string(str(nginx))} -c {_unit_string(str(config))} -g "daemon off;"
Restart=on-failure
RestartSec=3
NoNewPrivileges=true
PrivateTmp=true
ProtectSystem=strict
ReadWritePaths={_unit_string(str(config.parent))}
CapabilityBoundingSet=
RestrictAddressFamilies=AF_UNIX AF_INET AF_INET6
UMask=0077

[Install]
WantedBy=multi-user.target
'''
    unit_path = unit_dir / service_name
    try:
        fd = os.open(unit_path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_NOFOLLOW", 0), 0o644)
        with os.fdopen(fd, "w", encoding="utf-8") as output:
            output.write(unit)
    except OSError as exc:
        raise HttpsConfigurationError("服务单元已存在或无法创建；不会覆盖") from exc
    return unit_path
