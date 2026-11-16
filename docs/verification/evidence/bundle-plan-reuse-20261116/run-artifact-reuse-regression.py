#!/usr/bin/env python3
"""Disposable MySQL/TLS/Forward 200k test with a whole-host memory guard."""
import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import tempfile
import time

os.environ.pop('MYSQL_PWD', None)
root = Path(__file__).resolve().parents[4]
log_path = Path(__file__).with_name('artifact-reuse-regression.log')
min_start_kib = 6 * 1024 * 1024
stop_kib = 2 * 1024 * 1024

def available():
    for line in Path('/proc/meminfo').read_text().splitlines():
        if line.startswith('MemAvailable:'):
            return int(line.split()[1])
    raise RuntimeError('Missing MemAvailable')

initial = available()
if initial < min_start_kib:
    raise SystemExit(f'Not started: available {initial} KiB below {min_start_kib} KiB')
tmp = Path(tempfile.mkdtemp(prefix='powercommscada-200k-formal-'))
server = None
test = None
client = None
minimum = initial
start = time.monotonic()
reason = ''
status = 1
with log_path.open('w') as out:
    print(f'initial_available_kib={initial} stop_below_kib={stop_kib} allocator=jemalloc',file=out,flush=True)
    try:
        data = tmp / 'data'; data.mkdir()
        subprocess.run(['/usr/sbin/mysqld','--no-defaults','--initialize-insecure',f'--datadir={data}'],
                       stdout=out,stderr=subprocess.STDOUT,timeout=180,check=True)
        with socket.socket() as sock:
            sock.bind(('127.0.0.1',0)); port=sock.getsockname()[1]
        socket_path=tmp/'mysql.sock'
        client=['/usr/bin/mysql','--no-defaults',f'--socket={socket_path}','-uroot']
        server=subprocess.Popen(['/usr/sbin/mysqld','--no-defaults',f'--datadir={data}',
            '--bind-address=127.0.0.1',f'--port={port}','--mysqlx=0',f'--socket={socket_path}',
            f'--pid-file={tmp}/mysql.pid',f'--log-error={tmp}/mysql.log',
            '--innodb-buffer-pool-size=128M','--max-allowed-packet=256M'],
            stdout=out,stderr=subprocess.STDOUT)
        deadline=time.monotonic()+45
        while time.monotonic()<deadline:
            if available()<stop_kib: raise RuntimeError('memory guard during MySQL start')
            if server.poll() is not None: raise RuntimeError('MySQL exited during start')
            if subprocess.run(client+['-e','SELECT 1'],stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL,timeout=5).returncode==0: break
            time.sleep(0.2)
        else: raise RuntimeError('MySQL startup timeout')
        database='powercommscada_runtime_bundle_formal_disposable'
        subprocess.run(client+['-e',f'CREATE DATABASE {database} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs'],
                       check=True,timeout=10,stdout=out,stderr=subprocess.STDOUT)
        env={k:v for k,v in os.environ.items() if not k.startswith('POWERCOMMSCADA_') and k!='MYSQL_PWD'}
        env.update(POWERCOMMSCADA_TEST_MYSQL_DATABASE=database,POWERCOMMSCADA_TEST_MYSQL_PORT=str(port),
            POWERCOMMSCADA_TEST_MYSQL_HOST='127.0.0.1',POWERCOMMSCADA_TEST_MYSQL_USERNAME='root',
            POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION='1',POWERCOMMSCADA_REQUIRE_QMYSQL='1',
            POWERCOMMSCADA_TEST_TRACE_ACTIVATION_STOP='1',QTEST_FUNCTION_TIMEOUT='1800000',
            LD_PRELOAD='/lib/x86_64-linux-gnu/libjemalloc.so.2',
            MALLOC_CONF='background_thread:true,dirty_decay_ms:5000,muzzy_decay_ms:5000',
            QT_LOGGING_RULES='powercomm.comm.packet.*=false')
        command=[str(root/'.build/linux/tests/integration/powercommscada_integration_mysql_runtime_bundle'),
                 'publicationBundleBindingAndStaleSource', 'browserBundlePreparation']
        test=subprocess.Popen(command,cwd=root,env=env,stdout=out,stderr=subprocess.STDOUT,start_new_session=True)
        while test.poll() is None:
            current=available();minimum=min(minimum,current)
            if current<stop_kib or time.monotonic()-start>1800:
                reason='memory_guard' if current<stop_kib else 'time_guard'
                os.killpg(test.pid,signal.SIGTERM)
                try:test.wait(timeout=10)
                except subprocess.TimeoutExpired:os.killpg(test.pid,signal.SIGKILL)
                break
            time.sleep(0.5)
        status=test.wait()
        try:os.killpg(test.pid,signal.SIGTERM)
        except ProcessLookupError:pass
    except Exception as error:
        reason=f'runner_error: {error}'
    finally:
        if test is not None and test.poll() is None:
            try:os.killpg(test.pid,signal.SIGKILL)
            except ProcessLookupError:pass
            test.wait()
        if server is not None and server.poll() is None:
            try:subprocess.run(client+['-e','SHUTDOWN'],timeout=15,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            except (OSError,subprocess.SubprocessError):pass
            try:server.wait(timeout=30)
            except subprocess.TimeoutExpired:server.kill();server.wait(timeout=10)
        if server is None or server.poll() is not None:
            shutil.rmtree(tmp)
            cleanup='removed'
        else:cleanup=f'preserved:{tmp}'
        print(f'exit_code={status} guard={reason or "none"} minimum_available_kib={minimum} elapsed_s={time.monotonic()-start:.1f} cleanup={cleanup}',file=out,flush=True)
raise SystemExit(0 if status==0 and not reason else 1)
