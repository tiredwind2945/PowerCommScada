"""Interactive loopback-only development trial; press Ctrl+C to stop it."""
import os, json, secrets, socket, subprocess, tempfile, time, urllib.request, sys
from pathlib import Path
root = Path(tempfile.mkdtemp(prefix='powercommscada-user-trial-'))
os.chmod(root, 0o700)
data = root / 'data'
data.mkdir()
with (root/'initialize.log').open('w') as log:
    subprocess.run(['mysqld','--no-defaults','--initialize-insecure',f'--datadir={data}'],stdout=log,stderr=subprocess.STDOUT,check=True,timeout=180)
with socket.socket() as s:
    s.bind(('127.0.0.1',0)); port=s.getsockname()[1]
server=subprocess.Popen(['mysqld','--no-defaults',f'--datadir={data}','--bind-address=127.0.0.1',f'--port={port}','--mysqlx=0',f'--socket={root}/mysql.sock',f'--pid-file={root}/mysql.pid',f'--log-error={root}/mysql.log'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
fixture=None
try:
    client=['mysql','--no-defaults',f'--socket={root}/mysql.sock','-uroot']
    for _ in range(150):
        if server.poll() is not None: raise RuntimeError('MySQL startup failed; see '+str(root/'mysql.log'))
        if subprocess.run(client+['-e','SELECT 1'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL).returncode==0: break
        time.sleep(.2)
    else: raise RuntimeError('MySQL startup timeout')
    dbpass=secrets.token_hex(24); rootpass=secrets.token_hex(24); webpass='admin123'
    sql="CREATE DATABASE powercommscada_loop_browser CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;\nCREATE USER 'trial'@'127.0.0.1' IDENTIFIED BY '"+dbpass+"';\nGRANT ALL ON powercommscada_loop_browser.* TO 'trial'@'127.0.0.1';\nALTER USER 'root'@'localhost' IDENTIFIED BY '"+rootpass+"';\n"
    subprocess.run(client,input=sql,text=True,check=True,stdout=subprocess.DEVNULL,timeout=15)
    authenv=os.environ.copy(); authenv['MYSQL_PWD']=dbpass
    subprocess.run(['mysql','--no-defaults','--protocol=TCP','--host=127.0.0.1',f'--port={port}','--user=trial','--get-server-public-key','-e','SELECT 1'],env=authenv,check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=10)
    env=os.environ.copy()
    env.update(POWERCOMMSCADA_TEST_MYSQL_HOST='127.0.0.1',POWERCOMMSCADA_TEST_MYSQL_PORT=str(port),POWERCOMMSCADA_TEST_MYSQL_USERNAME='trial',POWERCOMMSCADA_TEST_MYSQL_PASSWORD=dbpass,POWERCOMMSCADA_TEST_MYSQL_DATABASE='powercommscada_loop_browser',POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION='1',POWERCOMMSCADA_REQUIRE_QMYSQL='1',POWERCOMMSCADA_REQUIRE_MINIMAL_LOOP='1',POWERCOMMSCADA_LOOP_ORIGIN='http://127.0.0.1:1',POWERCOMMSCADA_LOOP_HTTP_PREVIEW='1',POWERCOMMSCADA_INSECURE_LAN_HTTP='1',POWERCOMMSCADA_LOOP_BOOTSTRAP_PASSWORD=webpass,POWERCOMMSCADA_LOOP_FIXED_ADMIN='1',POWERCOMMSCADA_LOOP_LIFETIME_MS='28800000')
    ferr=(root/'fixture.log').open('w')
    fixture=subprocess.Popen([str(Path(__file__).resolve().parents[2]/'.build/linux/tests/integration/powercommscada_minimal_loop_fixture')],env=env,stdout=subprocess.PIPE,stderr=ferr,text=True)
    line=fixture.stdout.readline()
    if not line: raise RuntimeError('Fixture startup failed; see '+str(root/'fixture.log'))
    info=json.loads(line)
    for _ in range(150):
        try:
            with urllib.request.urlopen('http://127.0.0.1:%s/api/v1/health'%info['httpPort'],timeout=2) as response:
                if response.status == 200: break
        except Exception: time.sleep(.2)
    else: raise RuntimeError('SCADA health timeout')
    req=urllib.request.Request('http://127.0.0.1:%s/control'%info['controlPort'],data=b'{"action":"forward-start"}',headers={'Content-Type':'application/json','X-Test-Token':info['controlToken']},method='POST')
    with urllib.request.urlopen(req,timeout=15) as res: res.read()
    print(json.dumps({'url':'http://127.0.0.1:%s/engineering'%info['httpPort'],'root':str(root),'devicePort':info['devicePort']}),flush=True)
    fixture.wait()
finally:
    if fixture and fixture.poll() is None: fixture.terminate(); fixture.wait(timeout=10)
    if server.poll() is None: server.terminate(); server.wait(timeout=45)
