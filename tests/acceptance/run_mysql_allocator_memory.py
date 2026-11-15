#!/usr/bin/env python3
"""Compare glibc heap retention using synthetic JSON in a disposable MySQL 8."""
import argparse
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time

TUNABLES = 'glibc.malloc.arena_max=4:glibc.malloc.mmap_threshold=262144:glibc.malloc.trim_threshold=262144'


def rss_mib(pid):
    for line in Path(f'/proc/{pid}/status').read_text().splitlines():
        if line.startswith('VmRSS:'):
            return int(line.split()[1]) / 1024
    raise RuntimeError('MySQL process memory unavailable')


def run(args):
    version = subprocess.check_output([args.mysqld, '--version'], text=True).strip()
    if 'Ver 8.' not in version or 'MariaDB' in version:
        raise RuntimeError('Requires real MySQL 8')
    output = Path(args.output).resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    evidence = {'mysqlVersion': version, 'syntheticPoints': 10000, 'workers': 4,
                'rounds': 6, 'queriesPerConnection': 4, 'runs': []}
    root = Path(tempfile.mkdtemp(prefix='powercomm-allocator-memory-'))
    data = root / 'data'
    data.mkdir()
    server = None
    client = None
    processes = []
    try:
        with (root / 'initialize.log').open('w') as log:
            subprocess.run([args.mysqld, '--no-defaults', '--initialize-insecure', f'--datadir={data}'],
                           check=True, stdout=log, stderr=subprocess.STDOUT, timeout=180)
        policies=[('default',''),('bounded',TUNABLES)]
        if args.jemalloc:
            if not args.jemalloc.is_absolute() or not args.jemalloc.is_file():
                raise RuntimeError('An installed absolute jemalloc library is required')
            policies.append(('jemalloc',''))
        for label, tunables in policies:
            with socket.socket() as reservation:
                reservation.bind(('127.0.0.1', 0))
                port = reservation.getsockname()[1]
            env = os.environ.copy()
            for key in ['GLIBC_TUNABLES', 'MALLOC_ARENA_MAX', 'MALLOC_MMAP_THRESHOLD_', 'MALLOC_TRIM_THRESHOLD_', 'LD_PRELOAD', 'MALLOC_CONF']:
                env.pop(key, None)
            if tunables:
                env['GLIBC_TUNABLES'] = tunables
            if label=='jemalloc':
                env['LD_PRELOAD']=str(args.jemalloc)
                env['MALLOC_CONF']='background_thread:true,dirty_decay_ms:1000,muzzy_decay_ms:1000,narenas:8'
            server = subprocess.Popen([args.mysqld, '--no-defaults', f'--datadir={data}',
                '--bind-address=127.0.0.1', f'--port={port}', '--mysqlx=0',
                f'--socket={root}/mysql.sock', f'--pid-file={root}/mysql.pid',
                f'--log-error={root}/mysql.log', '--max-allowed-packet=64M'],
                env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            client = [args.mysql, '--no-defaults', f'--socket={root}/mysql.sock', '-uroot', '--batch', '--skip-column-names']
            deadline = time.monotonic() + 40
            while time.monotonic() < deadline:
                if server.poll() is not None:
                    raise RuntimeError('Disposable MySQL failed to start')
                if subprocess.run(client + ['-e', 'SELECT 1'], capture_output=True, timeout=3).returncode == 0:
                    break
                time.sleep(0.2)
            else:
                raise RuntimeError('Disposable MySQL startup timed out')
            if label == 'default':
                seed = """CREATE DATABASE allocator_fixture;
CREATE TABLE allocator_fixture.documents(payload LONGTEXT CHARACTER SET utf8mb4 NOT NULL,CHECK(JSON_VALID(payload)));
SET SESSION cte_max_recursion_depth=12000;
INSERT INTO allocator_fixture.documents
WITH RECURSIVE ids(n) AS (SELECT 1 UNION ALL SELECT n+1 FROM ids WHERE n<10000)
SELECT CAST(JSON_OBJECT('points',JSON_ARRAYAGG(JSON_OBJECT('pointId',CONCAT('point-',n),'name',CONCAT('Point ',n),'padding',REPEAT('x',768)))) AS CHAR CHARACTER SET utf8mb4) FROM ids;"""
                seeded=subprocess.run(client, input=seed, text=True, capture_output=True, timeout=60)
                if seeded.returncode:
                    raise RuntimeError('Synthetic fixture failed: '+seeded.stderr[:1000])
            before = rss_mib(server.pid)
            peak = before
            began = time.monotonic()
            tls_client = [args.mysql, '--no-defaults', '--protocol=TCP', '--host=127.0.0.1',
                          f'--port={port}', '--user=root', '--ssl-mode=REQUIRED', '--batch', '--skip-column-names']
            statement = "SELECT OCTET_LENGTH(CAST(JSON_EXTRACT(CAST(payload AS JSON),'$.points') AS CHAR)) FROM allocator_fixture.documents;"
            for _ in range(6):
                processes = [subprocess.Popen(tls_client + ['-e', statement * 4], stdout=subprocess.DEVNULL,
                                               stderr=subprocess.PIPE) for _ in range(4)]
                while any(p.poll() is None for p in processes):
                    peak = max(peak, rss_mib(server.pid))
                    if time.monotonic() - began > 120:
                        raise RuntimeError('Synthetic workload timed out')
                    time.sleep(0.05)
                for process in processes:
                    if process.returncode:
                        raise RuntimeError('Synthetic SQL failed: ' + process.stderr.read().decode()[:300])
                    process.stderr.close()
                processes = []
            time.sleep(3)
            after = rss_mib(server.pid)
            tracked = subprocess.check_output(client + ['-e', "SELECT ROUND(SUM(CURRENT_NUMBER_OF_BYTES_USED)/1048576,3) FROM performance_schema.memory_summary_global_by_event_name"], text=True)
            result = dict(policy=label, tunables=tunables, beforeMib=round(before, 3), peakMib=round(peak, 3),
                          afterMib=round(after, 3), trackedMib=float(tracked.strip()), seconds=round(time.monotonic()-began, 3))
            if label=='jemalloc':result.update(library=str(args.jemalloc),mallocConf=env['MALLOC_CONF'])
            evidence['runs'].append(result)
            print(json.dumps(result), flush=True)
            subprocess.run(client + ['-e', 'SHUTDOWN'], check=True, capture_output=True, timeout=10)
            server.wait(timeout=90)
            server = None
        default, bounded = evidence['runs'][:2]
        evidence['retainedReductionMib'] = round(default['afterMib'] - bounded['afterMib'], 3)
        output.write_text(json.dumps(evidence, ensure_ascii=False, indent=2) + '\n')
        if bounded['afterMib'] >= default['afterMib'] * 0.8:
            raise RuntimeError('Bounded allocation did not reduce retained RSS by at least 20%')
        if args.jemalloc and evidence['runs'][-1]['afterMib']>=default['afterMib']*.8:
            raise RuntimeError('jemalloc did not reduce retained RSS by at least 20%')
    finally:
        for process in processes:
            if process.poll() is None:
                process.kill()
            process.wait(timeout=10)
        if server is not None and server.poll() is None:
            if client:
                subprocess.run(client + ['-e', 'SHUTDOWN'], capture_output=True, timeout=10)
            try:
                server.wait(timeout=90)
            except subprocess.TimeoutExpired:
                server.terminate()
                server.wait(timeout=15)
        if server is None or server.poll() is not None:
            shutil.rmtree(root)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mysqld', default='mysqld')
    parser.add_argument('--mysql', default='mysql')
    parser.add_argument('--output', required=True)
    parser.add_argument('--jemalloc',type=Path)
    run(parser.parse_args())
