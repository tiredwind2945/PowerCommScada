#!/usr/bin/env python3
"""New Linux combined installation with first-login business selection.

This is a first-install operation, not an upgrade or recovery tool. The caller
must provide a trusted archive and a pre-existing local MySQL server and nginx.
No operating-system packages, firewall rules or certificate trust are changed.
"""
from __future__ import annotations

import argparse
from http.cookies import SimpleCookie
import json
import os
from pathlib import Path
import pwd
import secrets
import shutil
import stat
import subprocess
import sys
import tempfile
from urllib.error import HTTPError, URLError
from urllib.request import ProxyHandler, Request, build_opener

sys.dont_write_bytecode = True
import business_init
import deploy
import https_proxy
import https_verify
import package
import preflight
import prepare_mysql
import runtime


class InstallationError(RuntimeError):
    pass


def _event(path: Path, stage: str) -> None:
    # First created exclusively, then appended under the root-owned install tree.
    flags = os.O_WRONLY | os.O_APPEND | os.O_NOFOLLOW | os.O_CLOEXEC
    flags |= os.O_CREAT | os.O_EXCL if not path.exists() else 0
    fd = os.open(path, flags, 0o600)
    with os.fdopen(fd, 'w', encoding='utf-8') as stream:
        stream.write(json.dumps({'stage': stage}, ensure_ascii=True) + '\n')
        stream.flush()
        os.fsync(stream.fileno())
    directory = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(directory)
    finally:
        os.close(directory)


def _systemctl(*args: str) -> None:
    subprocess.run(['systemctl', *args], check=True, timeout=90,
                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)


def _provision_audit_directory(path: Path, uid: int, gid: int) -> None:
    path.mkdir(mode=0o700, exist_ok=False)
    os.chown(path, uid, gid)
    os.chmod(path, 0o700)
    directory = os.open(path, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        os.fsync(directory)
    finally:
        os.close(directory)
    parent = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        os.fsync(parent)
    finally:
        os.close(parent)


def _admin_session() -> tuple[str, str]:
    """Verify review identity and close the temporary loopback session."""
    origin = 'http://127.0.0.1:8000'
    opener = build_opener(ProxyHandler({}))
    data = json.dumps({'schemaVersion': '1', 'username': 'admin', 'password': 'admin123'}).encode()
    req = Request(origin + '/api/v1/auth/login', data=data, method='POST',
                  headers={'Origin': origin, 'Content-Type': 'application/json'})
    session = None
    csrf = None
    attempted = False
    try:
        attempted = True
        with opener.open(req, timeout=15) as response:
            if response.status != 200:
                raise InstallationError('管理员登录未通过')
            cookie_headers = response.headers.get_all('Set-Cookie', [])
            login_data = response.read(256 * 1024)
        sessions = []
        for header in cookie_headers:
            parsed = SimpleCookie()
            parsed.load(header)
            candidate = parsed.get('__Secure-PowerCommSCADA-Session')
            if candidate and candidate.value and candidate['path'] == '/api':
                sessions.append(candidate)
        if len(sessions) != 1 or not sessions[0]['secure'] or not sessions[0]['httponly']:
            raise InstallationError('管理员会话 Cookie 未通过安全检查')
        session = sessions[0]
        login = json.loads(login_data)
        csrf = login.get('csrfToken')
        if not isinstance(csrf, str) or not csrf:
            csrf = None
            raise InstallationError('管理员会话缺少安全令牌')
        req = Request(origin + '/api/v1/auth/me', headers={'Cookie': session.key + '=' + session.value})
        with opener.open(req, timeout=15) as response:
            if response.status != 200:
                raise InstallationError('管理员会话复核失败')
            verified = json.loads(response.read(256 * 1024))
        user = verified.get('user', {})
        if (user.get('username') != 'admin' or user.get('passwordChangeRequired') is not False
                or not user.get('userId') or user.get('userId') != login.get('user', {}).get('userId')
                or not verified.get('authzVersion') or verified.get('authzVersion') != login.get('authzVersion')):
            raise InstallationError('管理员身份或授权版本不一致')
        return user['userId'], verified['authzVersion']
    except (HTTPError, URLError, TimeoutError, OSError, ValueError, KeyError, TypeError, AttributeError) as exc:
        raise InstallationError('无法核验新安装的管理员会话') from exc
    finally:
        if attempted:
            if session is None or csrf is None:
                raise InstallationError('临时安装会话无法确认退出；会话状态未知')
            try:
                cookie = session.key + '=' + session.value
                logout = Request(origin + '/api/v1/auth/logout', data=b'', method='POST',
                                 headers={'Origin': origin, 'Cookie': cookie, 'X-CSRF-Token': csrf})
                with opener.open(logout, timeout=15) as response:
                    result = json.loads(response.read(256 * 1024))
                    if response.status != 200 or result.get('schemaVersion') != '1' or result.get('loggedOut') is not True:
                        raise InstallationError('无法核验安装会话退出响应')
                check = Request(origin + '/api/v1/auth/me', headers={'Cookie': cookie})
                try:
                    with opener.open(check, timeout=15):
                        raise InstallationError('安装会话退出后仍然有效')
                except HTTPError as error:
                    if error.code != 401:
                        raise
            except (HTTPError, URLError, TimeoutError, OSError, ValueError, TypeError, AttributeError, InstallationError) as exc:
                raise InstallationError('临时安装会话退出失败或结果未知') from exc


def _replace_new_config(path: Path, value: dict, uid: int, gid: int) -> None:
    """Update only our newly installed, still-stopped service configuration."""
    original = path.lstat()
    if path.is_symlink() or original.st_uid != uid or original.st_mode & 0o077:
        raise InstallationError('新配置文件的属主或权限异常')
    runtime.atomic_json(path, value)
    os.chown(path, uid, gid, follow_symlinks=False)


def _give_proxy_to_service(directory: Path, uid: int, gid: int) -> None:
    # Open each component without following symlinks, and transfer the parent
    # directory last. Until then the service account cannot replace children.
    flags = os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC
    def transfer(fd: int) -> None:
        info = os.fstat(fd)
        if info.st_uid != 0:
            raise InstallationError('代理文件不是由本次安装创建的 root 所有文件')
        if stat.S_ISDIR(info.st_mode):
            for name in os.listdir(fd):
                child = os.open(name, flags | os.O_NONBLOCK, dir_fd=fd)
                try:
                    transfer(child)
                finally:
                    os.close(child)
        elif not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
            raise InstallationError('代理目录包含非法文件')
        os.fchown(fd, uid, gid)
    fd = os.open(directory, flags | os.O_DIRECTORY)
    try:
        transfer(fd)
    finally:
        os.close(fd)


def _read_manifest(archive: Path) -> dict:
    with tempfile.TemporaryDirectory(prefix='powercomm-one-click-verify-') as temporary:
        root = Path(temporary)
        package.extract_package(archive, root)
        return package.verify_package(root, check_runtime=True, components=['Forward', 'Scada'])


def install(args) -> dict:
    if os.geteuid() != 0:
        raise InstallationError('一键安装需要 root 权限；不会自动提权')
    if not args.review_account:
        raise InstallationError('新建评审实例需显式指定 --review-account')
    if args.https_port < 1024 or args.https_port > 65535:
        raise InstallationError('HTTPS 端口必须在 1024 至 65535 之间')
    if bool(args.certificate) != bool(args.private_key):
        raise InstallationError('证书和私钥必须同时提供')
    if not args.certificate and not args.self_signed_review:
        raise InstallationError('请提供证书和私钥，或明确选择 --self-signed-review')
    if args.certificate and args.self_signed_review:
        raise InstallationError('自签评审证书和现有证书不能同时选择')
    # Check input syntax before any mutation. No DNS or network policy is inferred.
    https_proxy._host(args.access_host)
    plan = deploy.scenario_plan('unconfigured', 'combined', mode='systemd',
                                prefix=args.prefix, config_dir=args.config_dir, data_dir=args.data_dir)
    manifest = _read_manifest(args.package)
    if not manifest.get('releaseEligible', False) and not args.allow_development_package:
        raise InstallationError('开发包需显式指定 --allow-development-package')
    required = ['business_init.py', 'https_proxy.py', 'https_verify.py', 'one_click.py', 'preflight.py', 'prepare_mysql.py']
    if any('share/powercomm/product/' + item not in manifest.get('files', {}) for item in required):
        raise InstallationError('软件包不包含本版一键安装组件')
    report = preflight.collect_preflight(plan, ports={'http': 8000, 'ingress': 9443, 'https': args.https_port},
                required_commands=('openssl', 'mysql', 'nginx', 'systemctl'), package_platform=manifest.get('platform'))
    host_check = preflight.check_access_host(args.access_host)
    report['checks'].append(host_check)
    if host_check['status'] == 'error':
        report['ready'] = False
    if not report['ready']:
        raise InstallationError('预检未通过：' + '; '.join(item['name'] + ' ' + item['detail']
                                for item in report['checks'] if item['status'] == 'error'))
    nginx = shutil.which('nginx')
    if not nginx or not Path(nginx).is_absolute():
        raise InstallationError('未找到 nginx')
    # Read-only MySQL probe, then the mutating module repeats the check.
    database_check = prepare_mysql.inspect_mysql(mysql_socket=args.mysql_socket, mysql_port=args.mysql_port,
                                                  defaults_file=args.mysql_defaults)
    proxy_unit = Path('/etc/systemd/system') / 'powercomm-scada-https.service'
    if proxy_unit.exists() or proxy_unit.is_symlink():
        raise InstallationError('HTTPS 服务单元已存在，拒绝覆盖')
    if getattr(args, 'check', False):
        return {'installed': False, 'preflightOnly': True, 'packageId': manifest['packageId'],
                'preflight': report, 'database': database_check,
                'limitations': ['检查没有预留端口或目录；安装时会重新检查。',
                                '尚未验证真实浏览器、WebSocket 或采集转发链路。']}

    record = deploy.install_package(args.package, plan, provision_system_services=True, allow_unconfigured=True)
    journal = args.prefix / 'one-click-journal.jsonl'
    _event(journal, 'installed')
    account = pwd.getpwnam('powercomm-scada')
    scada_data = args.data_dir / 'scada'
    selection = scada_data / 'business-selection'
    instance = 'instance-' + secrets.token_hex(16)
    _event(journal, 'business-store-attempt')
    business_init.provision_empty(selection, instance, uid=account.pw_uid, gid=account.pw_gid)
    audit_directory = scada_data / 'audit-journal'
    _event(journal, 'audit-directory-attempt')
    _provision_audit_directory(audit_directory, account.pw_uid, account.pw_gid)
    proxy_dir = scada_data / 'https-proxy'
    _event(journal, 'https-prepare-attempt')
    info = https_proxy.prepare_https(proxy_dir, args.access_host, args.https_port,
                                    certificate=args.certificate, private_key=args.private_key)
    _give_proxy_to_service(proxy_dir, account.pw_uid, account.pw_gid)
    _event(journal, 'configuration-attempt')
    config_file = Path(record['configRefs']['scada'])
    config = runtime.load_json_object(config_file)
    if any(config.get(key) is not None for key in ('businessPresentation', 'businessSelection', 'auditJournal')):
        raise InstallationError('新实例业务配置不为空，停止安装')
    if config.get('http', {}).get('listenAddress') != '127.0.0.1':
        raise InstallationError('平台服务不在回环监听，停止安装')
    config['businessSelection'] = {'directory': str(selection), 'instanceId': instance}
    config['auditJournal'] = {'directory': str(audit_directory), 'instanceId': instance, 'maximumBytes': 64 * 1024 * 1024}
    config['identity']['allowedOrigins'].append(info['origin'])
    config['identity']['mysql']['port'] = args.mysql_port
    _replace_new_config(config_file, config, account.pw_uid, account.pw_gid)
    _event(journal, 'https-service-install-attempt')
    https_proxy.install_systemd_service(info, nginx_path=nginx, service_user='powercomm-scada',
                                        unit_dir=Path('/etc/systemd/system'))
    _systemctl('daemon-reload')
    _event(journal, 'mysql-prepare-attempt')
    prepare_mysql.prepare(secrets_file=Path(record['configRefs']['scadaSecrets']),
                          journal_file=args.prefix / 'mysql-preparation.jsonl',
                          release_dir=(args.prefix / 'current').resolve(), mysql_socket=args.mysql_socket,
                          mysql_port=args.mysql_port, defaults_file=args.mysql_defaults,
                          expected_secrets_uid=account.pw_uid, authorized=True)
    _event(journal, 'services-start-attempt')
    runtime.start(record, (args.prefix / 'current').resolve())
    subject, version = _admin_session()
    _event(journal, 'business-grant-attempt')
    grant = business_init.grant_first_admin(selection, instance, subject, version,
                                            uid=account.pw_uid, gid=account.pw_gid)
    _event(journal, 'https-start-attempt')
    _systemctl('start', 'powercomm-scada-https.service')
    _event(journal, 'https-verify-attempt')
    _systemctl('is-active', '--quiet', 'powercomm-scada-https.service')
    https_verify.verify_https(info['host'], info['listenPort'], info['sha256'],
                              expected_subject=subject, expected_authz_version=version)
    _event(journal, 'services-enable-attempt')
    _systemctl('enable', record['services']['Scada'], record['services']['Forward'],
               'powercomm-scada-https.service')
    status = runtime.status(record)
    if any(not state['processReady'] for state in status['components'].values()):
        raise InstallationError('服务未全部就绪；请检查已保留的安装记录')
    _event(journal, 'complete')
    return {'installed': True, 'url': info['origin'] + '/login', 'certificate': info['certificate'],
            'certificateType': info['certificateType'], 'certificateSha256': info['sha256'],
            'certificateNotAfter': info['notAfter'], 'grantValidUntil': grant['validUntil'],
            'status': status, 'httpsLoginVerified': True, 'browserLoginVerified': False,
            'businessChainVerified': False,
            'preflightWarnings': [item for item in report['checks'] if item['status'] == 'warning'],
            'journal': str(journal)}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, epilog='单文件交付可用 --guide 查看完整部署说明。')
    parser.add_argument('--package', type=Path, required=True, help=argparse.SUPPRESS)
    parser.add_argument('--access-host', required=True, help='HTTPS 入口的 IP 地址或 DNS 名称')
    parser.add_argument('--https-port', type=int, default=8443)
    parser.add_argument('--mysql-socket', type=Path)
    parser.add_argument('--legacy-platform-initialize', action='store_true',
                        help='显式使用旧 systemd 平台预初始化流程；首次 SQLite 选择请使用 deploy.py 的 unconfigured/user')
    parser.add_argument('--mysql-port', type=int, default=3306)
    parser.add_argument('--mysql-defaults', type=Path)
    parser.add_argument('--certificate', type=Path)
    parser.add_argument('--private-key', type=Path)
    parser.add_argument('--self-signed-review', action='store_true')
    parser.add_argument('--review-account', action='store_true', help='新库使用 admin/admin123 评审账号')
    parser.add_argument('--allow-development-package', action='store_true')
    parser.add_argument('--check', action='store_true', help='仅检查，不创建数据库、安装目录或服务')
    parser.add_argument('--prefix', type=Path, default=Path('/opt/powercomm'))
    parser.add_argument('--config-dir', type=Path, default=Path('/etc/powercomm'))
    parser.add_argument('--data-dir', type=Path, default=Path('/var/lib/powercomm'))
    args = parser.parse_args()
    if not args.legacy_platform_initialize or not args.mysql_socket:
        parser.error('首次业务选择请使用 deploy.py install --scenario unconfigured --mode user；旧 systemd 流程须显式传入 --legacy-platform-initialize 和 --mysql-socket')
    try:
        print(json.dumps(install(args), ensure_ascii=False, indent=2))
        return 0
    except (InstallationError, ValueError, OSError, KeyError, RuntimeError, subprocess.SubprocessError) as exc:
        print('安装未完成：' + str(exc) + '。保留现有数据和阶段记录；请先检查，不要自动重试。', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
