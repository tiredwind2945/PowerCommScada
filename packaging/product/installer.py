#!/usr/bin/env python3
"""Install one fixed-business Linux instance, deleting all prior instance data."""
from __future__ import annotations

import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import shutil
import signal
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
import deploy
import database_permissions
import managed_mysql
import pdf_runtime
import pdf_permissions
import runtime
from package import extract_package, verify_package

BUSINESSES = {"forward": "采集转发", "auxiliary": "辅控系统", "central": "集控系统"}


def installation_root(path: Path, package: Path) -> Path:
    root = deploy.checked_directory(path)
    protected = [Path.home(), Path(__file__).resolve().parents[2], package.resolve(), Path.cwd().resolve()]
    if (len(root.parts) < 3 or root in {Path('/usr/local'), Path('/var/lib')}
            or any(item == root or item.is_relative_to(root) for item in protected)):
        raise ValueError("安装目录必须是独立的实例目录，不能包含用户主目录、源码、安装器或交付包")
    if root.exists() and (not root.is_dir() or root.stat().st_uid != os.geteuid()):
        raise ValueError("安装目录必须属于当前用户")
    return root


def owned_processes(root: Path) -> dict[int, tuple[int, str]]:
    """Match actual executable/argument paths; never use a process-name kill."""
    result = {}
    for entry in Path('/proc').iterdir():
        if not entry.name.isdigit() or int(entry.name) == os.getpid():
            continue
        try:
            if entry.stat().st_uid != os.geteuid():
                continue
            command = (entry / 'cmdline').read_bytes().split(b'\0')
            paths = []
            for raw in command:
                argument = os.fsdecode(raw)
                paths.append(argument.split('=', 1)[-1] if argument.startswith('--') else argument)
            paths.append(os.readlink(entry / 'exe').removesuffix(' (deleted)'))
            if not any(value.startswith(str(root) + '/') for value in paths):
                continue
            stat = (entry / 'stat').read_text().rsplit(')', 1)[1].split()
            if stat[0] != 'Z':
                result[int(entry.name)] = (int(stat[1]), stat[19])
        except (OSError, ValueError, IndexError):
            continue
    return result


def user_systemctl(*arguments: str, check=True) -> subprocess.CompletedProcess:
    return subprocess.run(['systemctl', '--user', *arguments], check=check,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=90)


def service_name(root: Path) -> str:
    return 'powercommscada-' + hashlib.sha256(str(root).encode()).hexdigest()[:16] + '.service'


def stop_instance(root: Path) -> None:
    """Stop only services/processes referring to this root; read no old business data."""
    unit_dir = Path.home() / '.config/systemd/user'
    if unit_dir.is_dir():
        for unit in unit_dir.glob('*.service'):
            if unit.is_symlink() or not unit.is_file():
                continue
            text = unit.read_text()
            if not any(line.startswith('ExecStart=') and str(root) + '/' in line for line in text.splitlines()):
                continue
            user_systemctl('disable', '--now', unit.name)
            unit.unlink()
            user_systemctl('daemon-reload')
    processes = owned_processes(root)
    for pid, (parent, ticks) in processes.items():
        if parent not in processes:
            # Compare start time again before signalling, guarding against PID reuse.
            if owned_processes(root).get(pid) == (parent, ticks):
                os.kill(pid, signal.SIGTERM)
    deadline = time.monotonic() + 75
    while owned_processes(root) and time.monotonic() < deadline:
        time.sleep(.1)
    if owned_processes(root):
        # A stopped supervisor may have left its own MySQL alive. Its private
        # socket and bound UUID permit a graceful shutdown without touching shared servers.
        for marker in root.glob('data/scada/mysql-control/ready.json'):
            value = json.loads(managed_mysql.private(marker).read_text())
            managed_mysql.shutdown(marker.parent.parent, value['instanceId'])
        deadline = time.monotonic() + 15
        while owned_processes(root) and time.monotonic() < deadline:
            time.sleep(.1)
    if owned_processes(root):
        raise RuntimeError("旧实例未正常停止，尚未删除文件；请检查该实例的运行日志")


def assert_no_mounts(root: Path, mountinfo: str | None = None) -> None:
    # st_dev cannot identify bind mounts on the same filesystem.
    content = Path('/proc/self/mountinfo').read_text() if mountinfo is None else mountinfo
    for line in content.splitlines():
        fields = line.split()
        if len(fields) < 6:
            raise ValueError('无法核验实例目录的挂载范围')
        value = fields[4]
        for escaped, literal in ((r'\040',' '),(r'\011','\t'),(r'\012','\n'),(r'\134','\\')):
            value = value.replace(escaped,literal)
        point = Path(value)
        if point == root or point.is_relative_to(root):
            raise ValueError('实例目录内存在挂载点，无法确定清理范围')


def erase_instance(root: Path, *, port: int | None = None) -> None:
    deploy.checked_directory(root)
    if root.exists():
        assert_no_mounts(root)
        stop_instance(root)
    if port is not None:
        with socket.socket() as probe:
            # Match the HTTP listener: stopped connections may remain in
            # TIME_WAIT, which does not mean another server owns the port.
            probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            try:
                probe.bind(('127.0.0.1', port))
            except OSError:
                raise ValueError('入口端口仍被其他进程占用，尚未删除实例目录，请选择可用端口') from None
    if root.exists():
        # rmtree does not follow descendant symlinks. Reject mount boundaries;
        # other filesystems are not part of this instance's deletion scope.
        device = root.stat().st_dev
        for directory, names, _ in os.walk(root, followlinks=False):
            for name in names:
                item = Path(directory) / name
                if not item.is_symlink() and item.stat().st_dev != device:
                    raise ValueError("实例目录内存在挂载点，无法确定清理范围")
        shutil.rmtree(root)


def read_identity(record: dict) -> tuple[str, str]:
    file = Path(record['dataDir']) / 'scada/instance.sqlite'
    with sqlite3.connect(file.as_uri() + '?mode=ro', uri=True) as database:
        row = database.execute('SELECT instance_id,business,version FROM instance WHERE id=1').fetchone()
    if not row or row[1:] != (record['scenario'], 1):
        raise ValueError("安装业务与新实例不一致")
    return row[0], str(row[2])


def prepare_storage(record: dict, release: Path) -> None:
    identity, version = read_identity(record)
    if record['scenario'] == 'forward':
        return
    managed_mysql.ensure(Path(record['dataDir']) / 'scada', identity, version,
                         Path(record['configRefs']['scada']), Path(record['configRefs']['scadaSecrets']), release)
    # Each instance's local collection node needs its own ingress port too.
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        ingress_port = probe.getsockname()[1]
    server_path, node_path = (Path(record['configRefs'][name]) for name in ('scada', 'forward'))
    server, node = runtime.load_json_object(server_path), runtime.load_json_object(node_path)
    server['forwardIngress']['port'] = ingress_port
    node['scada']['port'] = ingress_port
    runtime.atomic_json(server_path, server)
    runtime.atomic_json(node_path, node)


def install_user_service(root: Path, record: dict) -> None:
    directory = Path.home() / '.config/systemd/user'
    directory.mkdir(parents=True, exist_ok=True)
    unit = directory / service_name(root)
    script = Path(record['prefix']) / 'current/share/powercomm/product/runtime.py'
    # systemd expands % specifiers even inside quoted arguments.
    def quote(value):
        return '"' + str(value).replace('\\', '\\\\').replace('"', '\\"').replace('%', '%%') + '"'
    command = ' '.join(quote(item) for item in ('/usr/bin/python3', script, 'run', '--deployment',
                                               Path(record['prefix']) / 'deployment.json', '--component', 'Scada'))
    content = ('[Unit]\nDescription=PowerCommSCADA ' + BUSINESSES[record['scenario']] + '\n'
               '[Service]\nType=simple\nExecStart=' + command + '\n'
               'Restart=on-failure\nRestartSec=3\nKillMode=mixed\nTimeoutStopSec=180\nUMask=0077\n'
               '[Install]\nWantedBy=default.target\n')
    deploy.write_private(unit, content)
    user_systemctl('daemon-reload')
    user_systemctl('enable', '--now', unit.name)
    deadline = time.monotonic() + 60
    while time.monotonic() < deadline:
        if runtime.probe_http(record, 'Scada'):
            return
        time.sleep(.2)
    user_systemctl('stop', unit.name)
    raise RuntimeError("新实例未就绪，请检查该实例的服务日志")


def install(package: Path, root: Path, business: str, port: int, service: str = 'user') -> dict:
    root = installation_root(root, package)
    plan = deploy.instance_plan(business, root, port)
    # Verify the complete input before destroying the previous instance. Copy it
    # outside the target so source files cannot disappear during replacement.
    with tempfile.TemporaryDirectory(prefix='powercomm-install-') as temporary:
        source = Path(temporary) / 'package'
        source.mkdir(mode=0o755)
        extract_package(package, source)
        manifest = verify_package(source, check_runtime=False)
        if set(manifest['components']) != {'Forward', 'Scada'} or 'sourceManifestSha256' in manifest:
            raise ValueError("安装需要完整交付包")
        required = ['install/bin/install.py', 'share/powercomm/product/installer.py',
                    'share/powercomm/product/managed_mysql.py', 'share/powercomm/product/database_permissions.py']
        if any(name not in manifest['files'] for name in required):
            raise ValueError("交付包不支持安装时固定业务，请使用新版完整交付包")
        if business != 'forward':
            managed_mysql.tools()
            database_permissions.prepare(root, source/'share/powercomm/product/database_permissions.py')
        prepared_pdf = None
        if business == 'auxiliary':
            print('正在预检辅控 PDF 离线解析环境…', flush=True)
            pdf_permissions.prepare(source / 'share/powercomm/product/pdf_permissions.py')
            prepared_pdf = pdf_runtime.prepare(source, Path(temporary) / 'pdf-environment')
        if service == 'user':
            user_systemctl('show-environment')
            if prepared_pdf is not None:
                pdf_runtime.check_user_service_environment(source, prepared_pdf)
        lock_path = Path(tempfile.gettempdir()) / ('powercomm-install-' + str(os.geteuid()) + '-'
                    + hashlib.sha256(str(root).encode()).hexdigest() + '.lock')
        descriptor = os.open(lock_path, os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
        with os.fdopen(descriptor, 'w') as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            print(f'即将全新安装{BUSINESSES[business]}：{root}\n该目录内原程序、工程、数据库、账号和凭据将全部删除，不备份、不迁移。', flush=True)
            erase_instance(root, port=port)
            root.mkdir(mode=0o700, parents=True)
            journal = root / 'installation.json'
            runtime.atomic_json(journal, {'schemaVersion':1, 'business':business, 'phase':'installing'})
            try:
                record = deploy.install_package(source, plan, check_runtime=False, prepared_pdf=prepared_pdf)
                release = (Path(record['prefix']) / 'current').resolve()
                print('正在初始化业务存储…', flush=True)
                prepare_storage(record, release)
                runtime.atomic_json(journal, {'schemaVersion':1, 'business':business, 'phase':'starting'})
                if service == 'user':
                    print('正在注册并启动用户服务…', flush=True)
                    install_user_service(root, record)
                else:
                    print('正在启动并核验业务服务…', flush=True)
                    runtime.start(record, release, timeout=60)
                if not runtime.probe_http(record, 'Scada'):
                    raise RuntimeError('新实例业务未就绪')
                identity, _ = read_identity(record)
                result = {'schemaVersion':1, 'business':business, 'phase':'ready', 'instanceId':identity,
                          'url':f'http://127.0.0.1:{port}/login', 'root':str(root), 'service':service,
                          'packageId':record['packageId']}
                runtime.atomic_json(journal, result)
                return result
            except BaseException:
                runtime.atomic_json(journal, {'schemaVersion':1, 'business':business, 'phase':'failed'})
                raise


def main(argv=None, *, embedded_package: Path | None = None) -> int:
    parser = argparse.ArgumentParser(description='全新安装；重新执行会删除指定实例目录的全部旧数据，不备份或迁移。')
    if embedded_package is None:
        parser.add_argument('--package', type=Path, required=True, help='新版完整交付包（归档或已解包目录）')
    else:
        parser.set_defaults(package=embedded_package)
    parser.add_argument('--directory', type=Path, default=Path.home() / 'powercommscada-instance', help='将被整体清空的实例目录')
    parser.add_argument('--business', choices=tuple(BUSINESSES), help='安装业务；未指定时在终端选择')
    parser.add_argument('--port', type=int, default=18080)
    parser.add_argument('--service', choices=('user', 'process'), default='user', help='默认注册用户服务并自动启动；process 用于临时运行')
    args = parser.parse_args(argv)
    business = args.business
    if business is None:
        if not sys.stdin.isatty():
            parser.error('非交互安装必须通过 --business 明确指定业务')
        print('选择安装业务：\n1. 采集转发（SQLite）\n2. 辅控系统（MySQL）\n3. 集控系统（MySQL）')
        business = {'1':'forward', '2':'auxiliary', '3':'central'}.get(input('请输入 1、2 或 3：').strip())
        if business is None:
            parser.error('未选择有效业务')
    try:
        result = install(args.package, args.directory, business, args.port, args.service)
        print(json.dumps(result, ensure_ascii=False, indent=2))
        return 0
    except ValueError as error:
        print(str(error), file=sys.stderr)
        return 1
    except (OSError, RuntimeError, subprocess.SubprocessError, sqlite3.Error):
        print('安装未完成，请检查指定实例目录的安装状态及受保护日志；再次执行安装器将全新重建。', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
