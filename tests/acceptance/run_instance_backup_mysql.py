#!/usr/bin/env python3
"""Ordinary ZIP capture against a new disposable MySQL 8, never an existing DB."""
import argparse
import json
import hashlib
import hmac
import os
from pathlib import Path
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT/'packaging/product'))
from instance_backup import (export_database_snapshot, verify_database_snapshot, stage_archive, decode,
    install_database_candidate, read_installation_receipt, BackupError, encode, write_archive, Source)


class OwnedMysqlDirectory:
    def __init__(self):
        self.path = Path(tempfile.mkdtemp(prefix='powercomm-instance-backup-'))
        self.server = None

    def __enter__(self):
        return self

    def __exit__(self, *_):
        if self.server is None or self.server.poll() is not None:
            shutil.rmtree(self.path)
        else:
            print('Isolated MySQL still running; its test directory was retained', file=sys.stderr)


def run(build, points, install=False, negative=False, business_filter=None, maintenance=False, restore=False, restore_failure=False, blank_target=False, partial_revokes=False):
    capture = build/'server/tools/package-capture/powercommscada-package-capture'
    migrate = build/'server/tools/migrate-mysql/powercommscada-migrate-mysql'
    if not capture.is_file() or not migrate.is_file():
        raise RuntimeError('Build native capture and migration tools first')
    if 'Ver 8.' not in subprocess.check_output(['/usr/sbin/mysqld', '--version'], text=True):
        raise RuntimeError('MySQL 8 is required')
    with OwnedMysqlDirectory() as workspace:
        root = workspace.path
        # This shared checkout can be rebuilt by other work. Execute a fixed
        # copy for every stage so one acceptance run cannot mix tool versions.
        fixed_capture = root/'powercommscada-package-capture'
        shutil.copy2(capture, fixed_capture)
        capture = fixed_capture
        fixed_migrate = root/'powercommscada-migrate-mysql'
        shutil.copy2(migrate, fixed_migrate)
        migrate = fixed_migrate
        tool_sha256 = hashlib.sha256(capture.read_bytes()).hexdigest()
        if maintenance:
            shutil.copy2(build/'server/app/powercommscada-server', root/'powercommscada-server')
            shutil.copy2(build/'server/forward/powercomm-forwarderd', root/'powercomm-forwarderd')
        data = root/'mysql'
        data.mkdir(mode=0o700)
        with (root/'initialize.log').open('w') as log:
            subprocess.run(['/usr/sbin/mysqld', '--no-defaults', '--initialize-insecure', f'--datadir={data}'],
                           stdout=log, stderr=subprocess.STDOUT, check=True, timeout=90)
        with socket.socket() as reservation:
            reservation.bind(('127.0.0.1', 0))
            port = reservation.getsockname()[1]
        client = ['/usr/bin/mysql', '--no-defaults', f'--socket={root}/mysql.sock', '-uroot', '--batch', '--skip-column-names']
        server = subprocess.Popen(['/usr/sbin/mysqld', '--no-defaults', f'--datadir={data}', '--bind-address=127.0.0.1',
                                   f'--port={port}', '--mysqlx=0', f'--socket={root}/mysql.sock',
                                   f'--pid-file={root}/mysql.pid', f'--log-error={root}/mysql.log'],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        workspace.server = server
        try:
            deadline = time.monotonic()+40
            while time.monotonic() < deadline:
                if server.poll() is not None:
                    raise RuntimeError('Isolated MySQL startup failed')
                result = subprocess.run(client+['-e', 'SELECT 1'], capture_output=True, timeout=5)
                if not result.returncode:
                    break
                time.sleep(.2)
            else:
                raise RuntimeError('Isolated MySQL startup timed out')
            password = secrets.token_hex(24)
            if partial_revokes:
                subprocess.run(client+['-e','SET GLOBAL partial_revokes=ON'],check=True,capture_output=True,timeout=10)
            setup = ("CREATE DATABASE powercommscada CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs;"
                     "CREATE USER 'powercommscada_app'@'127.0.0.1' IDENTIFIED BY '"+password+"';"
                     "GRANT ALL ON powercommscada.* TO 'powercommscada_app'@'127.0.0.1';")
            subprocess.run(client, input=setup, text=True, check=True, capture_output=True, timeout=15)
            if install or restore:
                # Provisioner is private to this disposable server, never a real deployment.
                subprocess.run(client, input="CREATE USER 'backup_provisioner'@'127.0.0.1' IDENTIFIED BY '"+password+"'; GRANT ALL ON *.* TO 'backup_provisioner'@'127.0.0.1' WITH GRANT OPTION;",
                    text=True, check=True, capture_output=True, timeout=15)
            env = {**os.environ, 'POWERCOMMSCADA_MYSQL_PASSWORD': password,
                   'POWERCOMMSCADA_CAPTURE_DB_PASSWORD': password}
            result = subprocess.run([str(migrate), '--port', str(port), '--backup-confirmed'], env=env,
                                    capture_output=True, text=True, check=True, timeout=120)
            print(result.stdout.strip(), flush=True)
            fixture = ["INSERT INTO projects VALUES ('backup-project','Backup test','pending_activation',NULL,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6));",
                       "INSERT INTO project_revisions (revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES ('backup-revision','backup-project',NULL,1,'draft','Backup fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6));"]
            pepper = secrets.token_hex(32).encode()
            salt = bytes(range(16))
            login_password = 'BackupFixture-2026!'
            key = hashlib.pbkdf2_hmac('sha256', hmac.digest(pepper, login_password.encode(), 'sha256'), salt, 600000)
            fixture += ["INSERT INTO iam_users VALUES ('backup-user','backup-user','backup-user','备份用户',1,0,1,1,'2026-11-19 01:02:03.123456','2026-11-19 01:02:03.123456');",
                "INSERT INTO iam_password_credentials VALUES ('backup-user','pbkdf2-hmac-sha256+pepper-hmac-sha256',1,600000,UNHEX('"+salt.hex()+"'),UNHEX('"+key.hex()+"'),'test-pepper','2026-11-19 01:02:03.123456','2026-11-19 01:02:03.123456');",
                "INSERT INTO iam_sessions VALUES ('source-session','backup-user',UNHEX(REPEAT('ab',32)),1,'2026-11-19 01:02:03','2026-11-19 01:02:03','2026-11-19 02:02:03','2026-11-19 03:02:03',NULL,NULL,1);",
                "ALTER TABLE iam_administration_audit AUTO_INCREMENT=98765;"]
            fixture.append("INSERT INTO history_automatic_cleanup(project_id,revision_id,authorized_by,retention_days,enabled,cursor_point_id,last_batch_id,deleted_rows) "
                           "VALUES('backup-project','backup-revision','backup-user',30,1,'retired-point','backup-last-batch',12);")
            for start in range(0, points, 128):
                values = [f"('backup-revision','p{i:06d}','single_point','Point {i}','',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))" for i in range(start, min(start+128, points))]
                fixture.append('INSERT INTO logical_points (revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at) VALUES '+','.join(values)+';')
            subprocess.run(client+['powercommscada'], input='\n'.join(fixture), text=True, capture_output=True, check=True, timeout=120)
            # Only the newly generated credential enters the child environment.
            old = os.environ.get('POWERCOMMSCADA_CAPTURE_DB_PASSWORD')
            os.environ['POWERCOMMSCADA_CAPTURE_DB_PASSWORD'] = password
            try:
                if maintenance:
                    from instance_maintenance_trial import database_lock_trial, host_trial
                    print(json.dumps({'maintenanceLock': database_lock_trial(capture, root, port, env, client)}), flush=True)
                    for selected in ((business_filter,) if business_filter else ('forward', 'auxiliary', 'central')):
                        print(json.dumps({'maintenanceHost': host_trial(build, capture, root, port, password, pepper, selected, client if restore else None, restore_failure, blank_target)}), flush=True)
                reports = []
                for business in ((business_filter,) if business_filter else ('forward', 'auxiliary', 'central')):
                    output = root/(business+'.zip')
                    start = time.monotonic()
                    manifest = export_database_snapshot(capture, output, business=business, host='127.0.0.1', port=port,
                        database='powercommscada', username='powercommscada_app', password_env='POWERCOMMSCADA_CAPTURE_DB_PASSWORD',
                        instance_id='test-instance', identity_domain='test-domain', producer_version='test-v1', control=lambda: True)
                    verified = verify_database_snapshot(capture, output, root, control=lambda: True)
                    assert manifest == verified
                    candidate = None
                    if install:
                        receipt = install_database_candidate(capture, output, root, host='127.0.0.1', port=port,
                            database='powercommscada', username='backup_provisioner', password_env='POWERCOMMSCADA_CAPTURE_DB_PASSWORD',
                            target_business=business, request_id='install-'+business, control=lambda: True)
                        candidate = receipt['database']
                        def query(sql, target=candidate):
                            return subprocess.check_output(client+[target, '-e', sql], text=True, timeout=30).strip()
                        assert query('SELECT COUNT(*) FROM logical_points') == str(points)
                        assert query('SELECT COUNT(*) FROM iam_sessions') == '0'
                        assert query("SELECT created_at FROM iam_users WHERE user_id='backup-user'") == '2026-11-19 01:02:03.123456'
                        restored = query("SELECT HEX(salt),HEX(derived_key),iterations,pepper_ref FROM iam_password_credentials WHERE user_id='backup-user'").split('\t')
                        assert restored[3] == 'test-pepper'
                        assert hmac.compare_digest(hashlib.pbkdf2_hmac('sha256',hmac.digest(pepper,login_password.encode(),'sha256'),bytes.fromhex(restored[0]),int(restored[2])),bytes.fromhex(restored[1]))
                        assert query("SELECT AUTO_INCREMENT FROM information_schema.TABLES WHERE TABLE_SCHEMA=DATABASE() AND TABLE_NAME='iam_administration_audit'") == '98765'
                        assert query('SELECT COUNT(*) FROM iam_sessions', 'powercommscada') == '1'
                        cleanup_state = "SELECT enabled,retention_days,cursor_point_id,last_batch_id,deleted_rows FROM history_automatic_cleanup"
                        assert query(cleanup_state) == '0\t30\tretired-point\tbackup-last-batch\t12'
                        assert query(cleanup_state, 'powercommscada') == '1\t30\tretired-point\tbackup-last-batch\t12'
                        durable = read_installation_receipt(root, receipt['requestId'], control=lambda: True)
                        assert durable['database'] == candidate and durable['phase'] == 'candidate_verified'
                        try:
                            install_database_candidate(capture, output, root, host='127.0.0.1', port=port,
                                database='powercommscada', username='backup_provisioner', password_env='POWERCOMMSCADA_CAPTURE_DB_PASSWORD',
                                target_business=business, request_id=receipt['requestId'], control=lambda: True)
                        except BackupError as error:
                            assert str(error) == 'RECOVERY_ORIGINAL_INSTALLATION_REQUIRES_QUERY'
                        else:
                            raise AssertionError('Duplicate install was not blocked')
                        if negative and business == 'forward':
                            with stage_archive(output, root, control=lambda: True) as (original, extracted):
                                storage = extracted/'files/mysql-storage'
                                image = decode((storage/'catalog.json').read_bytes())
                                table = next(t for t in image['tables'] if t['name'] == 'logical_points')
                                column = next(i for i,c in enumerate(table['columns']) if c['name'] == 'point_name')
                                segment = storage/table['segments'][0]
                                lines = segment.read_bytes().splitlines(keepends=True)
                                row = decode(lines[-1]); row[column] = 'Tampered but valid name'
                                # QJsonDocument emits compact JSON preserving Unicode.
                                lines[-1] = json.dumps(row, ensure_ascii=False, separators=(',', ':')).encode()+b'\n'
                                segment.write_bytes(b''.join(lines))
                                sha = hashlib.sha256(); size = 0
                                for leaf in table['segments']:
                                    blob = (storage/leaf).read_bytes(); sha.update(blob); size += len(blob)
                                table['sha256'] = sha.hexdigest(); table['bytes'] = str(size)
                                (storage/'catalog.json').write_bytes(encode(image))
                                altered = root/'altered.zip'
                                write_archive(altered, original['metadata'],
                                    [Source(extracted/e['path'], e['path'], e['kind']) for e in original['entries']], control=lambda: True)
                            try:
                                install_database_candidate(capture, altered, root, host='127.0.0.1', port=port,
                                    database='powercommscada', username='backup_provisioner', password_env='POWERCOMMSCADA_CAPTURE_DB_PASSWORD',
                                    target_business=business, request_id='late-readback-failure', control=lambda: True)
                            except BackupError as error:
                                assert str(error) == 'INSTANCE_INSTALL_CODEC_READBACK_MISMATCH', str(error)
                            else:
                                raise AssertionError('Mismatched storage projection was installed')
                            failed = read_installation_receipt(root, 'late-readback-failure', control=lambda: True)
                            assert failed['phase'] == 'failed'
                            assert query('SELECT COUNT(*) FROM logical_points', failed['database']) == '0'
                            assert query('SELECT COUNT(*) FROM logical_points', 'powercommscada') == str(points)
                            assert query('SELECT COUNT(*) FROM logical_points') == str(points)
                    with stage_archive(output, root, control=lambda: True) as (_, directory):
                        catalog = decode((directory/'records/catalog.json').read_bytes())
                        participants = {item['id']: item for item in catalog['participants']}
                        assert int(participants['project.logicalPoints']['recordCount']) == points
                        assert int(participants['project.metadata']['recordCount']) == 1
                        assert not any(item['name'] == 'iam_sessions' and item['payloadIncluded'] for item in catalog['snapshot']['tableCounts'])
                        assert all(not item['name'].startswith('powercommscada_schema_') or not item['payloadIncluded'] for item in catalog['snapshot']['tableCounts'])
                    reports.append({'business': business, 'points': points, 'participants': len(participants),
                                    'archiveBytes': output.stat().st_size, 'seconds': round(time.monotonic()-start, 3),
                                    'independentDatabaseVerified': candidate is not None})
                    print(json.dumps({'stage': 'business_verified', **reports[-1]}), flush=True)
                print(json.dumps({'status': 'passed', 'coverage': 'database_snapshot', 'reports': reports,
                                  'captureToolSha256': tool_sha256, 'lateFailureRollbackTested': negative,
                                  'liveRestoreTested': False, 'hostMaintenanceTested': maintenance}), flush=True)
            finally:
                if old is None:
                    os.environ.pop('POWERCOMMSCADA_CAPTURE_DB_PASSWORD', None)
                else:
                    os.environ['POWERCOMMSCADA_CAPTURE_DB_PASSWORD'] = old
        finally:
            # Use the owned instance's private socket. Some desktop execution
            # environments forbid signals even to a child process.
            subprocess.run(client+['-e', 'SHUTDOWN'], capture_output=True, timeout=15, check=True)
            try:
                server.wait(timeout=30)
            except subprocess.TimeoutExpired:
                raise RuntimeError('Isolated MySQL did not stop; preserve its directory for cleanup')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--build', type=Path, default=ROOT/'.build/linux')
    parser.add_argument('--points', type=int, default=50000)
    parser.add_argument('--install', action='store_true')
    parser.add_argument('--negative', action='store_true')
    parser.add_argument('--maintenance', action='store_true')
    parser.add_argument('--restore-review', action='store_true')
    parser.add_argument('--restore-failure', action='store_true', help='Test failed installation and explicit original restart instead of switching')
    parser.add_argument('--blank-target', action='store_true', help='Restore into a second blank deployment and dedicated schema')
    parser.add_argument('--partial-revokes', action='store_true', help='Test literal database grants on this owned MySQL only')
    parser.add_argument('--business', choices=('forward', 'auxiliary', 'central'))
    args = parser.parse_args()
    if not 1 <= args.points <= 50000:
        parser.error('--points must be 1..50000')
    if args.restore_review and not args.maintenance:
        parser.error('--restore-review requires --maintenance')
    if args.restore_failure and not args.restore_review:parser.error('--restore-failure requires --restore-review')
    if args.blank_target and (not args.restore_review or args.restore_failure):parser.error('--blank-target requires --restore-review without --restore-failure')
    run(args.build.resolve(), args.points, args.install, args.negative, args.business, args.maintenance, args.restore_review, args.restore_failure, args.blank_target, args.partial_revokes)
