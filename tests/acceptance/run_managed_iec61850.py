#!/usr/bin/env python3
"""Disposable real MySQL 8 + production SCADA/Forward + MMS process acceptance."""
import argparse,os,shutil,socket,subprocess,tempfile,time
from pathlib import Path

def main(args):
    build=Path(args.scada_build_dir).resolve();forward=Path(args.forwarder_build_dir or args.scada_build_dir).resolve()
    fixture=build/'tests/integration/powercommscada_minimal_loop_fixture'
    source=forward/'tests/forward/powercommforwarder_iec61850_fixture'
    scd=Path(__file__).resolve().parents[2]/'tests/forward/data/iec61850_minimal.scd'
    for path in (fixture,source,scd):
        if not path.is_file():raise RuntimeError(f'Missing acceptance artifact: {path}')
    version=subprocess.check_output([args.mysqld,'--version'],text=True)
    if 'Ver 8.' not in version or 'MariaDB' in version:raise RuntimeError('Real MySQL8 required')
    print(version.strip(),flush=True)
    directory=Path(tempfile.mkdtemp(prefix='powercommscada-mms-'));server=None;client=None
    try:
        if os.environ.get('POWERCOMMSCADA_MMS_INTEGER') == '1':
            integer_scd=directory/'iec61850_integer.scd'
            integer_scd.write_text(scd.read_text().replace('cdc="SPS"','cdc="INS"').replace('bType="BOOLEAN"','bType="INT64"'))
            scd=integer_scd
        data=directory/'data';data.mkdir()
        with (directory/'initialize.log').open('w') as log:
            subprocess.run([args.mysqld,'--no-defaults','--initialize-insecure',f'--datadir={data}'],stdout=log,stderr=subprocess.STDOUT,check=True,timeout=60)
        with socket.socket() as reservation:reservation.bind(('127.0.0.1',0));port=reservation.getsockname()[1]
        server=subprocess.Popen([args.mysqld,'--no-defaults',f'--datadir={data}','--bind-address=127.0.0.1',f'--port={port}','--mysqlx=0',f'--socket={directory}/mysql.sock',f'--pid-file={directory}/mysql.pid',f'--log-error={directory}/mysql.log'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        client=[args.mysql,'--no-defaults',f'--socket={directory}/mysql.sock','-uroot']
        for _ in range(150):
            if server.poll() is not None:raise RuntimeError('MySQL startup exited')
            if subprocess.run(client+['-e','SELECT 1'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=5).returncode==0:break
            time.sleep(.2)
        else:raise RuntimeError('MySQL startup timeout')
        subprocess.run(client+['-e','CREATE DATABASE powercommscada_loop_mms CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci'],check=True,timeout=10)
        env=os.environ.copy();env.pop('POWERCOMMSCADA_TEST_MYSQL_PASSWORD',None)
        env.update(POWERCOMMSCADA_TEST_MYSQL_HOST='127.0.0.1',POWERCOMMSCADA_TEST_MYSQL_PORT=str(port),POWERCOMMSCADA_TEST_MYSQL_USERNAME='root',POWERCOMMSCADA_TEST_MYSQL_DATABASE='powercommscada_loop_mms',POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION='1',POWERCOMMSCADA_REQUIRE_QMYSQL='1')
        if args.responses:env['POWERCOMMSCADA_MMS_RESPONSES']=str(Path(args.responses).resolve())
        script=Path(__file__).resolve().parents[1]/'e2e/managed_iec61850.cjs'
        subprocess.run([args.node,str(script),str(fixture),str(source),str(scd)],env=env,check=True,timeout=900 if env.get("POWERCOMMSCADA_MMS_PREVIEW_SECONDS") else 180)
    finally:
        if server and server.poll() is None:
            if client:subprocess.run(client+['-e','SHUTDOWN'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=10)
            try:server.wait(timeout=20)
            except subprocess.TimeoutExpired:server.kill();server.wait(timeout=10)
        if not server or server.poll() is not None:shutil.rmtree(directory)
        else:print(f'Preserved live MySQL datadir {directory}',flush=True)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--scada-build-dir',required=True);p.add_argument('--forwarder-build-dir',help='Optional separate unified Forward build; defaults to --scada-build-dir');p.add_argument('--responses');p.add_argument('--mysqld',default='mysqld');p.add_argument('--mysql',default='mysql');p.add_argument('--node',default='node')
    main(p.parse_args())
