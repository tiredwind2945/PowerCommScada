#!/usr/bin/env python3
"""Run the development package in private namespaces with MySQL and host Qt hidden."""
import hashlib
import json
import os
import re
from pathlib import Path
import signal
import shutil
import socket
import subprocess
import sys
import tarfile
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
QT = Path('/home/epacs/Qt/6.10.0/gcc_64')


def inside(package):
    subprocess.run(['ip', 'link', 'set', 'lo', 'up'], check=True)
    subprocess.run(['mount', '-t', 'tmpfs', '-o', 'size=1m', 'tmpfs', str(QT)], check=True)
    hidden=[]
    for directory in (Path('/usr/bin'),Path('/usr/sbin')):
        for pattern in ('mysql*','mysqld*','mariadb*'):
            for path in directory.glob(pattern):
                if path.is_file() and str(path) not in hidden:
                    subprocess.run(['mount', '--bind', '/dev/null', str(path)], check=True)
                    hidden.append(str(path))
    assert not shutil.which('mysql') and not shutil.which('mysqld') and not shutil.which('mysqldump')
    assert not (QT / 'plugins/sqldrivers/libqsqlmysql.so').exists()
    installed=package.parent/'installed'; data=package.parent/'data'
    probe=socket.socket();probe.bind(('127.0.0.1',0));port=probe.getsockname()[1];probe.close()
    origin='http://127.0.0.1:'+str(port)
    install_args=['--origin',origin,'--port',str(port)]
    subprocess.run([sys.executable,str(package/'install.py'),'--prefix',str(installed),'--data-dir',str(data),*install_args],check=True)
    rejected=package.parent/'must-not-create'; rejected_data=package.parent/'must-not-create-data'
    repeated=subprocess.run([sys.executable,str(package/'install.py'),'--prefix',str(rejected),'--data-dir',str(data),*install_args],
                            stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    assert repeated.returncode!=0 and not rejected.exists()
    readme=package/'README.md'; original=readme.read_bytes()
    try:
        readme.write_bytes(original+b'\ncorrupted\n')
        damaged=subprocess.run([sys.executable,str(package/'install.py'),'--prefix',str(rejected),'--data-dir',str(rejected_data),*install_args],
                               stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        assert damaged.returncode!=0 and not rejected.exists() and not rejected_data.exists()
    finally:
        readme.write_bytes(original)
    env = os.environ.copy()
    env.update(FORWARD_LOCAL_PLATFORM=str(installed / 'bin/powercommscada-server'),
               FORWARD_LOCAL_FORWARD=str(installed / 'bin/powercomm-forwarderd'),
               FORWARD_LOCAL_DEVICE=os.environ.get('FORWARD_LOCAL_DEVICE',str(ROOT / '.build/linux/tests/forward/powercommforwarder_local_iec104_fixture')),
               LD_LIBRARY_PATH=str(installed / 'lib'))
    env.pop('QT_PLUGIN_PATH', None)
    env.pop('QT_QPA_PLATFORM_PLUGIN_PATH', None)
    if os.environ.get('FORWARD_LOCAL_INSTANCE_ENTRY')=='1':
        subprocess.run([sys.executable,str(ROOT/'tests/acceptance/test_instance_entry.py'),
                        '--binary',str(installed/'bin/powercommscada-server'),'-v'],env=env,check=True)
    if os.environ.get('FORWARD_LOCAL_ONLY_PERF')!='1':
        subprocess.run([sys.executable, str(ROOT / 'tests/forward/local_forward_http_integration.py')], env=env, check=True)
        subprocess.run([sys.executable, str(ROOT / 'tests/forward/local_reconnect_interval_integration.py')], env=env, check=True)
        subprocess.run([sys.executable, str(ROOT / 'tests/forward/local_gi_isolation_integration.py')], env=env, check=True)
        env['NODE_PATH']='/home/epacs/.cache/codex-runtimes/codex-primary-runtime/dependencies/node/node_modules'
        subprocess.run(['node',str(ROOT/'tests/forward/local_original_web_browser.cjs')],env=env,check=True)
    if os.environ.get('FORWARD_LOCAL_PERF')=='1':
        subprocess.run([sys.executable,str(ROOT/'tests/forward/local_forward_performance.py')],env=env,check=True)
    sys.path.insert(0,str(ROOT/'tests/forward'))
    import local_forward_http_integration as integration
    running=subprocess.Popen([str(installed/'run.sh'),str(data),origin,str(port)],env=env,
                             stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    def platform_owns_port():
        try:
            children=Path(f'/proc/{running.pid}/task/{running.pid}/children').read_text().split()
            return integration.owns_listener(running.pid,port) or any(integration.owns_listener(int(pid),port) for pid in children)
        except OSError:
            return False
    try:
        integration.wait_for(lambda: platform_owns_port() or running.poll() is not None)
        assert running.poll() is None and platform_owns_port()
        status,_,body=integration.request(port,'GET','/api/v1/instance')
        assert status==200 and json.loads(body)['business'] is None
        status,_,body=integration.request(port,'GET','/')
        token=re.search(rb'name="powercomm-instance-token" content="([0-9a-f]+)"',body).group(1).decode()
        status,_,body=integration.request(port,'POST','/api/v1/instance/business',
            json.dumps({'schemaVersion':'1','business':'forward','expectedVersion':'0','operationId':'package-first-selection'}).encode(),
            {'Content-Type':'application/json','Origin':origin,'X-Instance-Token':token})
        assert status==200,(status,body)
        def local_started():
            try:return integration.request(port,'GET','/api/v1/web/business')[0]==200
            except OSError:return False
        integration.wait_for(local_started)
        status,_,_=integration.request(port,'GET','/api/forward-local/v1/configuration')
        assert status==401
    finally:
        if running.poll() is None:
            running.send_signal(signal.SIGTERM)
            try: running.wait(timeout=10)
            except subprocess.TimeoutExpired: running.kill(); running.wait(timeout=5)
    assert sorted(p.name for p in data.iterdir())==['forward-config.sqlite','instance.sqlite']
    print('isolated package run passed: no network outside loopback, no mysql executables, no host Qt plugins')


def main():
    if len(sys.argv)==3 and sys.argv[1]=='--inside':
        inside(Path(sys.argv[2])); return
    if len(sys.argv)!=2:
        raise SystemExit('usage: run_local_forward_package_isolated.py <archive>')
    with tempfile.TemporaryDirectory(prefix='forward-local-package-check-') as temp:
        with tarfile.open(sys.argv[1], 'r:gz') as archive:
            for member in archive.getmembers():
                path=Path(member.name)
                if path.is_absolute() or '..' in path.parts or member.issym() or member.islnk() or not (member.isdir() or member.isfile()):
                    raise ValueError('unsafe archive entry')
            archive.extractall(temp, filter='data')
        package=Path(temp)/'forward-local'
        manifest=json.loads((package/'manifest.json').read_text())
        actual={p.relative_to(package).as_posix() for p in package.rglob('*') if p.is_file() and p.name!='manifest.json'}
        assert actual==set(manifest['files'])
        for name, expected in manifest['files'].items():
            assert hashlib.sha256((package/name).read_bytes()).hexdigest()==expected
            assert all(part not in name.lower() for part in ('mysql','mariadb','migrate'))
        assert (package/'plugins/sqldrivers/libqsqlite.so').is_file()
        subprocess.run(['unshare','--user','--map-root-user','--mount','--net',sys.executable,
                        str(Path(__file__).resolve()),'--inside',str(package)], check=True)


if __name__=='__main__':
    main()
