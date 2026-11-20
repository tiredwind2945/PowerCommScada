from pathlib import Path
import os
import subprocess
import sys
import tempfile
import time
import unittest
import hashlib
from unittest.mock import patch
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import runtime
from instance_backup import BackupError, encode
from instance_tasks import atomic, TaskStore
from instance_maintenance import StoppedDeployment, process_lease, read_private_json, resume_original_backup

CHILD = r'''
import json,os,signal,sys,time
from pathlib import Path
sys.path.insert(0,sys.argv[1])
from instance_tasks import atomic, TaskStore
from runtime import process_ticks
path=Path(sys.argv[2]);component=sys.argv[3];mode=sys.argv[4]
cap={'schemaVersion':1,'component':component,'pid':os.getpid(),'startTicks':process_ticks(os.getpid()),'protocol':'drain-v1','startupBinding':'f'*64}
atomic(path/'capability.json',cap)
def stop(_signum,_frame):
 request=json.loads((path/'request.json').read_bytes())
 if mode=='timeout':return
 if mode!='crash':
  receipt={k:request[k] for k in ('schemaVersion','pid','startTicks','nonce')}
  receipt.update(component=component,drained=mode!='failed',completedUtc=int(time.time()))
  if mode=='stale':receipt['nonce']='0'*64
  atomic(path/'receipt.json',receipt)
 sys.exit(0)
signal.signal(signal.SIGUSR1,stop)
while True:time.sleep(.02)
'''
class Maintenance(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)
        binding=patch('runtime.maintenance_startup_binding',return_value='f'*64);binding.start();self.addCleanup(binding.stop)
        (self.root/'.runtime').mkdir(mode=0o700);(self.root/'.maintenance').mkdir(mode=0o700)
        self.record={'mode':'user','packageId':'trial','dataDir':str(self.root),'components':['Scada','Forward']}
        self.children=[];self.addCleanup(self.stop_children)
    def stop_children(self):
        for child in self.children:
            if child.poll() is None:child.terminate()
            child.wait(timeout=5)
    def start(self, modes=None):
        modes=modes or {};state={'schemaVersion':1,'processes':{}}
        for component in self.record['components']:
            path=self.root/'.maintenance'/component;path.mkdir(mode=0o700)
            child=subprocess.Popen([sys.executable,'-c',CHILD,str(Path(runtime.__file__).parent),str(path),component,modes.get(component,'ok')])
            self.children.append(child)
            deadline=time.monotonic()+5
            while not (path/'capability.json').exists():
                self.assertIsNone(child.poll())
                if time.monotonic()>deadline:self.fail('Child capability timeout')
                time.sleep(.01)
            cap=read_private_json(path/'capability.json')
            state['processes'][component]={'pid':cap['pid'],'startTicks':cap['startTicks'],'packageId':'trial','ready':True}
        atomic(self.root/'.runtime/runtime-state.json',state)
    def test_both_receipts_and_exit_required_then_release(self):
        self.start()
        with StoppedDeployment(self.record,'backup1',lambda:True) as stopped:
            self.assertEqual(set(stopped.receipts),{'Scada','Forward'})
            self.assertTrue(stopped.assert_stopped())
            with self.assertRaisesRegex(ValueError,'reconciliation'):runtime.assert_maintenance_released(self.record)
            stopped.release_for_original_restart()
        runtime.assert_maintenance_released(self.record)
        self.assertEqual(read_private_json(self.root/'.maintenance/boundary-backup1.json')['phase'],'snapshot_fixed')
    def test_stale_receipt_does_not_prove_drain(self):
        self.start({'Forward':'stale'})
        with self.assertRaisesRegex(BackupError,'DRAIN_NOT_PROVEN'):
            with StoppedDeployment(self.record,'backup1',lambda:True):pass
        with self.assertRaisesRegex(ValueError,'reconciliation'):runtime.assert_maintenance_released(self.record)
    def test_failed_drain_does_not_prove_consistency(self):
        self.start({'Forward':'failed'})
        with self.assertRaisesRegex(BackupError,'DRAIN_NOT_PROVEN'):
            with StoppedDeployment(self.record,'backup1',lambda:True):pass
        self.assertTrue((self.root/'.maintenance/active.json').exists())
    def test_process_exit_without_receipt_is_fenced(self):
        self.start({'Forward':'crash'})
        with self.assertRaises(BackupError):
            with StoppedDeployment(self.record,'backup1',lambda:True):pass
        self.assertTrue((self.root/'.maintenance/active.json').exists())
    def test_timeout_does_not_kill_or_claim_success(self):
        self.start({'Forward':'timeout'})
        with self.assertRaisesRegex(BackupError,'DRAIN_TIMEOUT'):
            with StoppedDeployment(self.record,'backup1',lambda:True,timeout=.2):pass
        self.assertTrue(all(child.poll() is None for child in self.children))
    def test_unknown_capability_refused_before_stopping_any_process(self):
        self.start();path=self.root/'.maintenance/Scada/capability.json'
        cap=read_private_json(path);cap['startTicks']='0';atomic(path,cap)
        with self.assertRaisesRegex(BackupError,'CAPABILITY_REQUIRED'):
            with StoppedDeployment(self.record,'backup1',lambda:True):pass
        self.assertTrue(all(child.poll() is None for child in self.children))
        self.assertFalse((self.root/'.maintenance/active.json').exists())
    def test_changed_startup_credentials_rejected_before_drain(self):
        self.start()
        with patch('runtime.maintenance_startup_binding',return_value='e'*64):
            with self.assertRaisesRegex(BackupError,'CAPABILITY_REQUIRED'):
                with StoppedDeployment(self.record,'backup1',lambda:True):pass
        self.assertTrue(all(child.poll() is None for child in self.children))
        self.assertFalse((self.root/'.maintenance/active.json').exists())

    def test_target_changed_while_waiting_for_lock_is_not_drained(self):
        self.start()
        with patch('instance_generation.target_binding',return_value='e'*64):
            with self.assertRaisesRegex(BackupError,'TARGET_CHANGED'):
                with StoppedDeployment(self.record,'restore1',lambda:True,expected_target_sha256='f'*64):pass
        self.assertTrue(all(child.poll() is None for child in self.children))
        self.assertFalse((self.root/'.maintenance/active.json').exists())

    def test_interrupted_owner_leaves_fence_and_prevents_repeat(self):
        self.start()
        with StoppedDeployment(self.record,'backup1',lambda:True):pass
        with self.assertRaisesRegex(ValueError,'reconciliation'):
            with StoppedDeployment(self.record,'backup1',lambda:True):pass

    def test_configuration_change_while_stopped_invalidates_snapshot_boundary(self):
        self.start()
        with StoppedDeployment(self.record,'backup1',lambda:True) as stopped:
            with patch('runtime.maintenance_startup_binding',return_value='e'*64):
                with self.assertRaisesRegex(BackupError,'CONFIGURATION_CHANGED'):
                    stopped.assert_stopped()
                with self.assertRaisesRegex(BackupError,'CONFIGURATION_CHANGED'):
                    stopped.release_for_original_restart()
            self.assertTrue((self.root/'.maintenance/active.json').exists())
    def test_new_runtime_generation_invalidates_stopped_proof(self):
        self.start()
        with StoppedDeployment(self.record,'backup1',lambda:True) as stopped:
            atomic(self.root/'.runtime/runtime-state.json',{'schemaVersion':1,'processes':{}})
            with self.assertRaisesRegex(BackupError,'WRITER_RESTARTED'):stopped.assert_stopped()
    def test_explicit_original_resume_is_bound_and_never_repeated(self):
        self.start()
        work=self.root/'work';work.mkdir(mode=0o700)
        store=TaskStore(work);allowed=lambda:True
        task=store.create('backup1','backup',{'deploymentSha256':hashlib.sha256(encode(self.record)).hexdigest()},control=allowed)
        task=store.advance('backup1',task['version'],'freezing',control=allowed)
        with StoppedDeployment(self.record,'backup1',allowed):pass
        task=store.advance('backup1',task['version'],'failed',control=allowed)
        with patch('runtime.start', return_value={'components':{}}) as start:
            with self.assertRaisesRegex(BackupError,'ORIGINAL_TASK_REVIEW'):
                resume_original_backup(self.record,self.root,work,'backup1',task['version']-1,control=allowed)
            first=resume_original_backup(self.record,self.root,work,'backup1',task['version'],control=allowed)
            self.assertEqual(first['status'],'original_restarted')
            self.assertFalse(first['backupSucceeded'])
            self.assertEqual(resume_original_backup(self.record,self.root,work,'backup1',task['version'],control=allowed),first)
            self.assertEqual(start.call_count,1)
        self.assertEqual(store.read('backup1',control=allowed)['phase'],'failed')

    def test_worker_lease_is_exclusive_and_released(self):
        with process_lease(self.root):
            with self.assertRaisesRegex(BackupError,'WORKER_BUSY'):
                with process_lease(self.root):pass
        with process_lease(self.root):pass
    def test_systemd_refused_without_fake_stop_proof(self):
        self.record['mode']='systemd'
        with self.assertRaisesRegex(BackupError,'SYSTEMD_ADAPTER_REQUIRED'):
            with StoppedDeployment(self.record,'backup1',lambda:True):pass

if __name__=='__main__':unittest.main()
