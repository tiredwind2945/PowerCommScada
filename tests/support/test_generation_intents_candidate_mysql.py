#!/usr/bin/env python3
"""Exercise the unregistered candidate DDL on a disposable local MySQL.

This intentionally does not run product migrations or touch a configured DB.
It does not prove snapshot coverage, restoration, or compatibility with other DBs.
"""
import pathlib
import subprocess
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
DDL = ROOT / 'docs/patches/generation-intents-candidate-20261116/mysql.sql'


def main():
    with tempfile.TemporaryDirectory(prefix='generation-ddl-') as temp:
        base = pathlib.Path(temp)
        data, socket = base / 'data', base / 'mysql.sock'
        data.mkdir()
        with (base / 'mysql.log').open('wb') as log:
            subprocess.run(['mysqld', '--no-defaults', '--initialize-insecure', f'--datadir={data}'],
                           stdout=log, stderr=subprocess.STDOUT, check=True, timeout=120)
            server = subprocess.Popen(['mysqld', '--no-defaults', f'--datadir={data}',
                                       f'--socket={socket}', f'--pid-file={base / "mysql.pid"}',
                                       '--skip-networking', '--bind-address=127.0.0.1'],
                                      stdout=log, stderr=subprocess.STDOUT)
            try:
                def sql(statement):
                    return subprocess.run(['mysql', '--no-defaults', '-uroot', '--protocol=SOCKET',
                                           f'--socket={socket}', '--batch', '--skip-column-names'],
                                          input=statement, text=True, capture_output=True, timeout=30)
                for _ in range(120):
                    if server.poll() is not None:
                        raise RuntimeError('temporary MySQL exited before readiness: '
                                           + (base / 'mysql.log').read_text(errors='replace')[-4000:])
                    if sql('SELECT 1').returncode == 0:
                        break
                    time.sleep(.25)
                else:
                    raise RuntimeError('temporary MySQL readiness timeout')
                setup = '''CREATE DATABASE candidate; USE candidate;
CREATE TABLE projects(project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin PRIMARY KEY) ENGINE=InnoDB;
CREATE TABLE project_revisions(revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin PRIMARY KEY, project_id VARCHAR(64) NOT NULL) ENGINE=InnoDB;
INSERT INTO projects VALUES ('p'); INSERT INTO project_revisions VALUES ('r','p');
'''
                result = sql(setup + DDL.read_text())
                assert result.returncode == 0, result.stderr
                values = "'p','r','op','actor','session',REPEAT('a',64),REPEAT('e',32),1,2,"
                def mutate(expression, accepted):
                    result = sql('USE candidate; ' + expression)
                    assert (result.returncode == 0) == accepted, result.stderr
                mutate('INSERT INTO project_engineering_generation_intents VALUES (' + values + "'registered',0,0,'')", True)
                mutate("UPDATE project_engineering_generation_intents SET state='committed',setup_version=2,revision_version=3", True)
                mutate("UPDATE project_engineering_generation_intents SET revision_version=4", False)
                mutate("UPDATE project_engineering_generation_intents SET state='rejected',setup_version=0,revision_version=0,rejection_code=''", False)
                mutate("UPDATE project_engineering_generation_intents SET state='rejected',setup_version=0,revision_version=0,rejection_code='SOURCE_CHANGED'", True)
                mutate("UPDATE project_engineering_generation_intents SET state='invalidated',rejection_code=''", True)
                mutate("UPDATE project_engineering_generation_intents SET state='unknown'", False)
                mutate('INSERT INTO project_engineering_generation_intents VALUES (' + values + "'sealed',0,0,'')", False)
                mutate("INSERT INTO project_engineering_generation_intents VALUES ('p','r','sealed-op','actor','session',REPEAT('a',64),REPEAT('e',32),1,2,'sealed',0,0,'')", True)
                mutate("INSERT INTO project_engineering_generation_intents VALUES ('missing','r','op2','actor','session',REPEAT('a',64),REPEAT('e',32),1,2,'sealed',0,0,'')", False)
                mutate("INSERT INTO project_engineering_generation_intents VALUES ('p','missing','op2','actor','session',REPEAT('a',64),REPEAT('e',32),1,2,'sealed',0,0,'')", False)
                mutate("INSERT INTO project_engineering_generation_intents VALUES ('p','r','op2','actor','session',REPEAT('a',64),REPEAT('e',32),18446744073709551615,2,'sealed',0,0,'')", False)
            finally:
                shutdown = subprocess.run(['mysqladmin', '--no-defaults', '-uroot', '--protocol=SOCKET',
                                           f'--socket={socket}', 'shutdown'], stdout=subprocess.DEVNULL,
                                          stderr=subprocess.DEVNULL, timeout=20, check=False)
                try:
                    server.wait(timeout=30)
                except subprocess.TimeoutExpired:
                    raise RuntimeError('temporary MySQL did not shut down')
                if shutdown.returncode != 0 or server.returncode != 0:
                    raise RuntimeError('temporary MySQL shutdown failed')
            print('candidate MySQL DDL: create, valid states, invalid states/versions, unique key and foreign keys passed; clean shutdown')


if __name__ == '__main__':
    main()
