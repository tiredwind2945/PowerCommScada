from pathlib import Path
import subprocess,shutil,re,json,hashlib
src=Path('/home/epacs/Code/powercommscada'); dst=Path('/tmp/powercomm-business-reselect-source')
assert (dst/'.git').exists()
# This directory was created exclusively for this update; reconstruct from the installed commit.
for p in dst.iterdir():
 if p.name=='.git':continue
 if p.is_dir() and not p.is_symlink():shutil.rmtree(p)
 else:p.unlink()
subprocess.run(['git','-C',str(dst),'restore','--source=HEAD','--worktree','.'],check=True)
files='''contracts/forward/v1/capability-negotiation.md
contracts/report/v1/README.md
contracts/web-host/v1/business-runtime.md
contracts/web-host/v1/business-selection.md
contracts/equipment/v1/realtime-group-summary.md
contracts/forward/v1/point-display-subset.md
server/app/include/powercommscada/app/BusinessSelectionHttpApi.h
server/app/include/powercommscada/app/ForwardIngress.h
server/app/include/powercommscada/app/RealtimePointSetHttpApi.h
server/app/src/composition/Application.cpp
server/app/src/http/BusinessSelectionHttpApi.cpp
server/app/src/http/RealtimePointSetHttpApi.cpp
server/app/src/http/RealtimePointSetWebSocketApi.cpp
server/app/src/runtime/ForwardIngress.cpp
server/forward/app/main.cpp
server/forward/integration/scada/managedscadatlsclient.cpp
server/integration/forward/include/powercommscada/integration/forward/ForwardTlsSession.h
server/integration/forward/include/powercommscada/integration/forward/PointStreamReceiver.h
server/integration/forward/src/ForwardSessionGuard.cpp
server/integration/forward/src/ForwardTlsSession.cpp
server/integration/forward/src/PointSnapshotInstaller.cpp
server/integration/forward/src/PointSnapshotTransfer.cpp
server/integration/forward/src/PointStreamReceiver.cpp
server/persistence/adapters/mysql/include/powercommscada/persistence/mysql/MySqlProjectRepository.h
server/persistence/adapters/mysql/src/repositories/MySqlProjectRepository.cpp
server/project/src/engineering/EngineeringPlanner.cpp
tests/acceptance/run_business_runtime.py
tests/forward/runtime_tests.cpp
tests/integration/test_mysql_reports.cpp
tests/integration/test_mysql_runtime_catalog.cpp
tests/unit/test_authentication_http_api.cpp
tests/unit/test_engineering_setup.cpp
tests/unit/test_forward_tls_session.cpp
tests/unit/test_realtime_point_set_api.cpp
tests/e2e/run_auxiliary_bridges_browser.cjs
tests/e2e/run_business_reselection_browser.cjs
web/app/AppShell.jsx
web/app/app-shell.css
web/app/host-client.mjs
web/features/points/HistorySelectionPage.jsx
web/features/points/ScadaPoints.jsx
web/hosts/scada/controller.js
web/tests/app-host-client.test.mjs
web/tests/app-shell-render.test.mjs
web/tests/setup-business-render.test.mjs
web/tests/auxiliary-summary-client.test.mjs
web/workspaces/engineering/ProjectSetup.jsx
web/workspaces/engineering/ScadaAcquisition.jsx'''.splitlines()
files += [str(p.relative_to(src)) for p in (src/'web/features/auxiliary').rglob('*') if p.is_file()]
files += ['docs/interfaces/登录页业务重新选择.md','docs/interfaces/辅控共用采集衔接.md']
for f in files:
 (dst/f).parent.mkdir(parents=True,exist_ok=True);shutil.copy2(src/f,dst/f)
# Mixed files: keep only deployed auxiliary changes; leave capacity work in the main workspace.
mixed={
 'server/persistence/adapters/mysql/src/repositories/MySqlLogicalPointRepository.cpp':lambda h:'MaximumConfiguredAlarmRules' not in h,
 'server/persistence/adapters/mysql/src/repositories/MySqlProjectRevisionRepository.cpp':lambda h:'MaximumConfiguredAlarmRules' not in h,
 'server/persistence/adapters/mysql/src/repositories/MySqlRuntimeCatalogRepository.cpp':lambda h:'Calculations::prepare' not in h,
 'tests/CMakeLists.txt':lambda h:'web_rule_capacity' not in h,
}
for f,keep in mixed.items():
 diff=subprocess.check_output(['git','-C',str(src),'diff','--',f],text=True);parts=re.split(r'(?=^@@ )',diff,flags=re.M)
 patch=parts[0]+''.join(h for h in parts[1:] if keep(h))
 subprocess.run(['git','-C',str(dst),'apply','--recount','-'],input=patch,text=True,check=True)
f='server/persistence/adapters/mysql/src/repositories/MySqlReportRepository.cpp';p=dst/f;s=p.read_text();old='const auto sql=scheme=="central"?';assert old in s;p.write_text(s.replace(old,'const auto sql=(scheme=="central"||scheme=="auxiliary")?'))
p=dst/'tests/acceptance/run_business_runtime.py';p.write_text(p.read_text().replace("schema=='63'","schema=='62'"))
assert '0063' not in (dst/'server/persistence/adapters/mysql/src/infrastructure/MySqlMigrations.cpp').read_text()
manifest={str(p.relative_to(dst)):hashlib.sha256(p.read_bytes()).hexdigest() for top in ['server','web','contracts','tests'] for p in (dst/top).rglob('*') if p.is_file()}
Path('/tmp/business-update-candidate-files.json').write_text(json.dumps(manifest,indent=2))
print('Frozen:',len(files),'copied inputs plus',len(mixed)+1,'filtered files;',len(manifest),'source hashes')
