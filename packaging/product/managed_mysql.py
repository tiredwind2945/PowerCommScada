#!/usr/bin/env python3
"""Prepare an instance-owned local MySQL only after a durable platform choice.

Runs as the instance owner. Never authenticates to, changes, or adopts another
MySQL server. A failed journal is retained for inspection, never erased/replayed.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets
import shutil
import signal
import socket
import sqlite3
import stat
import subprocess
import sys
import time

sys.dont_write_bytecode = True
import prepare_mysql


class ManagedDatabaseError(RuntimeError):
    pass


def private(path, directory=False):
    path=Path(path)
    if not path.is_absolute() or '..' in path.parts or any(p.is_symlink() for p in [path,*path.parents]):
        raise ManagedDatabaseError('unsafe instance path')
    s=path.stat()
    if s.st_uid!=os.geteuid() or stat.S_IMODE(s.st_mode)!=(0o700 if directory else 0o600):
        raise ManagedDatabaseError('private instance ownership required')
    if directory and not stat.S_ISDIR(s.st_mode) or not directory and (not stat.S_ISREG(s.st_mode) or s.st_nlink!=1):
        raise ManagedDatabaseError('invalid private instance file')
    return path


def create(path, value):
    fd=os.open(path,os.O_CREAT|os.O_EXCL|os.O_WRONLY|os.O_NOFOLLOW,0o600)
    with os.fdopen(fd,'w') as f:
        f.write(value);f.flush();os.fsync(f.fileno())


def atomic(path, value):
    original=private(path).stat()
    temporary=path.with_name(path.name+'.managed-'+secrets.token_hex(8))
    create(temporary,json.dumps(value,ensure_ascii=False,indent=2)+'\n')
    current=path.stat()
    if (current.st_ino,current.st_mtime_ns,current.st_size)!=(original.st_ino,original.st_mtime_ns,original.st_size):
        raise ManagedDatabaseError('configuration changed during preparation')
    os.replace(temporary,path)
    fd=os.open(path.parent,os.O_DIRECTORY)
    try:os.fsync(fd)
    finally:os.close(fd)


def selected(directory, instance, version, config, credentials):
    file=private(directory/'instance.sqlite')
    with sqlite3.connect(file.as_uri()+'?mode=ro',uri=True) as db:
        if db.execute('PRAGMA user_version').fetchone()!=(2,):raise ManagedDatabaseError('unsupported instance control schema')
        row=db.execute('SELECT instance_id,business,version,settings FROM instance WHERE id=1').fetchone()
    if not row or row[0]!=instance or row[1] not in ('auxiliary','central') or str(row[2])!=version:
        raise ManagedDatabaseError('no matching selected platform business')
    settings=json.loads(row[3])
    if settings['scadaConfig']!=str(config) or settings['scadaSecrets']!=str(credentials):
        raise ManagedDatabaseError('instance configuration references changed')


def tools():
    found={name:shutil.which(name,path='/usr/sbin:/usr/bin:/sbin:/bin') for name in ('mysqld','mysql')}
    if not all(found.values()):raise ManagedDatabaseError('MYSQL_SERVER_PROGRAM_REQUIRED')
    return found


def server_arguments(directory, port, *, networking=True):
    return ['--no-defaults',f'--datadir={directory}',f'--socket={directory}/mysql.sock',f'--pid-file={directory}/mysql.pid',
        f'--log-error={directory}/mysql.log','--mysqlx=0','--bind-address=127.0.0.1',f'--port={port}',
        '--innodb-buffer-pool-size=67108864','--skip-log-bin','--max-allowed-packet=268435456',
        *([] if networking else ['--skip-networking'])]


def server_environment(directory):
    # A system MySQL server must use its own system libraries, not the Qt
    # package's LD_LIBRARY_PATH (which AppArmor may also refuse to map).
    return {'HOME':str(directory),'PATH':'/usr/sbin:/usr/bin:/sbin:/bin','LC_ALL':'C'}


def mysql(command, directory, statement, defaults=None):
    args=[command, '--defaults-file='+str(defaults) if defaults else '--no-defaults','--protocol=SOCKET',
        '--socket='+str(directory/'mysql.sock'),'--user=root','--batch','--skip-column-names','--skip-reconnect']
    # No inherited MYSQL_* variables or login file from the host account.
    env={'HOME':str(directory),'PATH':'/usr/sbin:/usr/bin:/sbin:/bin','LC_ALL':'C','MYSQL_TEST_LOGIN_FILE':str(directory/'no-login-file')}
    result=subprocess.run(args,input=statement,text=True,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,env=env,timeout=15)
    if result.returncode:raise ManagedDatabaseError('managed MySQL command failed')
    return result.stdout.strip()


def start(command, directory, port, *, defaults=None, networking=True):
    process=subprocess.Popen([command,*server_arguments(directory,port,networking=networking)],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,env=server_environment(directory))
    try:
        for _ in range(200):
            if process.poll() is not None:raise ManagedDatabaseError('managed MySQL startup failed')
            try:
                if mysql_command_ready(directory,command,defaults):return process
            except (ManagedDatabaseError,OSError,subprocess.TimeoutExpired):pass
            time.sleep(.1)
        raise ManagedDatabaseError('managed MySQL startup timeout')
    except BaseException:
        stop(process,command,directory,defaults)
        raise


def mysql_command_ready(directory, server_command, defaults):
    client=shutil.which('mysql',path='/usr/bin:/bin')
    return mysql(client,directory,'SELECT 1;',defaults)=='1'


def stop(process, client, directory, defaults):
    if process and process.poll() is None:
        try:mysql(shutil.which('mysql',path='/usr/bin:/bin'),directory,'SHUTDOWN;',defaults)
        except (ManagedDatabaseError,OSError,subprocess.TimeoutExpired):process.terminate()
        try:process.wait(timeout=15)
        except subprocess.TimeoutExpired:
            process.kill();process.wait(timeout=5)
            raise ManagedDatabaseError('managed MySQL shutdown was forced; inspect original journal')


def ensure(directory, instance, version, config_path, credentials_path, release, *, allow_initialize=True):
    directory=private(directory,True);config_path=private(config_path);credentials_path=private(credentials_path)
    selected(directory,instance,version,config_path,credentials_path)
    config=json.loads(config_path.read_text())
    if config.get('instanceDatabase')!={'mode':'managed-local'}:
        raise ManagedDatabaseError('instance-owned database mode is not enabled')
    data=directory/'mysql';control=directory/'mysql-control';marker=control/'ready.json'
    if marker.exists():
        private(control,True);private(data,True);value=json.loads(private(marker).read_text())
        expected={'host':'127.0.0.1','port':value.get('port'),'databaseName':'powercommscada','username':'powercommscada_app','passwordSecretRef':'env:POWERCOMMSCADA_MYSQL_PASSWORD'}
        if value.get('instanceId')!=instance or config['identity']['mysql']!=expected or value.get('secretsSha256')!=hashlib.sha256(credentials_path.read_bytes()).hexdigest():
            raise ManagedDatabaseError('managed database binding changed')
        # Existing state is never reinitialized, even when its files are missing.
        if not (data/'auto.cnf').is_file() or not (data/'mysql.ibd').is_file():raise ManagedDatabaseError('managed database state missing')
        return value
    if not allow_initialize:
        raise ManagedDatabaseError('managed database is not initialized; rerun the installer')
    executable=tools()
    if data.exists() or control.exists():raise ManagedDatabaseError('managed preparation journal exists; inspect original state')
    if credentials_path.read_text()!=prepare_mysql.TEMPLATE:raise ManagedDatabaseError('existing credentials cannot be replaced')
    control.mkdir(mode=0o700);data.mkdir(mode=0o700)
    journal=control/'bootstrap.jsonl';create(journal,json.dumps({'stage':'selected-platform-verified','instanceId':instance,'version':version})+'\n')
    def record(stage):prepare_mysql._record(journal,stage)
    admin=control/'admin.cnf';admin_password=secrets.token_hex(32)
    create(admin,'[client]\nuser=root\npassword='+admin_password+'\n')
    process=None
    try:
        record('initialize-attempt')
        initialization=control/'initialization.log';create(initialization,'')
        with initialization.open('wb') as log:
            result=subprocess.run([executable['mysqld'],'--no-defaults','--initialize-insecure','--datadir='+str(data)],stdout=log,stderr=log,timeout=120,env=server_environment(data))
        if result.returncode:raise ManagedDatabaseError('managed MySQL initialization failed')
        record('initialize-complete')
        # First boot has no TCP listener. Its socket is inside a private directory.
        process=start(executable['mysqld'],data,0,networking=False)
        mysql(executable['mysql'],data,"ALTER USER 'root'@'localhost' IDENTIFIED BY '"+admin_password+"';")
        stop(process,executable['mysql'],data,admin);process=None;record('private-administrator-created')
        with socket.socket() as probe:probe.bind(('127.0.0.1',0));port=probe.getsockname()[1]
        process=start(executable['mysqld'],data,port,defaults=admin)
        selected(directory,instance,version,config_path,credentials_path)
        result=prepare_mysql.prepare(secrets_file=credentials_path,journal_file=control/'schema.jsonl',release_dir=release,
            mysql_socket=data/'mysql.sock',mysql_port=port,mysql_command=executable['mysql'],defaults_file=admin,
            expected_secrets_uid=os.geteuid(),authorized=True)
        uuid=mysql(executable['mysql'],data,'SELECT @@server_uuid;',admin)
        schema=int(mysql(executable['mysql'],data,'SELECT MAX(logical_version) FROM powercommscada.powercommscada_schema_migrations;',admin))
        selected(directory,instance,version,config_path,credentials_path)
        config['identity']['mysql']={'host':'127.0.0.1','port':port,'databaseName':'powercommscada','username':'powercommscada_app','passwordSecretRef':'env:POWERCOMMSCADA_MYSQL_PASSWORD'}
        atomic(config_path,config)
        stop(process,executable['mysql'],data,admin);process=None
        value={'schemaVersion':1,'instanceId':instance,'serverUuid':uuid,'port':port,'schema':schema,'mysqld':executable['mysqld'],
            'secretsSha256':hashlib.sha256(credentials_path.read_bytes()).hexdigest()}
        create(marker,json.dumps(value,indent=2)+'\n');record('ready')
        return value
    finally:
        if process:stop(process,executable['mysql'],data,admin)


def shutdown(directory, instance):
    directory=private(directory,True);data=private(directory/'mysql',True);control=private(directory/'mysql-control',True)
    marker=json.loads(private(control/'ready.json').read_text());admin=private(control/'admin.cnf')
    if marker.get('instanceId')!=instance:raise ManagedDatabaseError('managed database identity changed')
    client=shutil.which('mysql',path='/usr/bin:/bin')
    if mysql(client,data,'SELECT @@server_uuid;',admin)!=marker.get('serverUuid'):
        raise ManagedDatabaseError('managed database server identity changed')
    mysql(client,data,'SHUTDOWN;',admin)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stop',action='store_true')
    parser.add_argument('--verify-only',action='store_true')
    for name in ('instance-dir','instance-id','version','scada-config','scada-secrets','release-dir'):parser.add_argument('--'+name,required=True)
    args=parser.parse_args()
    signal.signal(signal.SIGTERM,lambda *_: (_ for _ in ()).throw(InterruptedError('preparation stopped')))
    try:
        if args.stop:
            shutdown(Path(args.instance_dir),args.instance_id);return 0
        value=ensure(Path(args.instance_dir),args.instance_id,args.version,Path(args.scada_config),Path(args.scada_secrets),Path(args.release_dir),allow_initialize=not args.verify_only)
        print(json.dumps({'status':'ready','port':value['port'],'schema':value['schema']}))
    except Exception as error:
        # Report only stable categories, never commands, credentials or SQL.
        print('MYSQL_SERVER_PROGRAM_REQUIRED' if str(error)=='MYSQL_SERVER_PROGRAM_REQUIRED' else 'MANAGED_MYSQL_PREPARATION_FAILED',file=sys.stderr)
        return 2
    return 0

if __name__=='__main__':sys.exit(main())
