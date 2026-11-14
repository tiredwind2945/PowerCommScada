#!/usr/bin/env python3
"""Pinned multi-archive query through the real native executable."""
import argparse
import base64
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import uuid
from test_alarm_inhibition import validator

ROOT=Path(__file__).resolve().parents[2]
parser=argparse.ArgumentParser(add_help=False)
parser.add_argument('--binary',default=str(ROOT/'.build/linux/server/tools/audit-retention/powercommscada-audit-retention'))
parser.add_argument('--fixture-binary',default=str(ROOT/'.build/linux/tests/unit/powercommscada_audit_archive_query_fixture'))
ARGS,rest=parser.parse_known_args();sys.argv=[sys.argv[0]]+rest


def canonical(value):
    return json.dumps(value,ensure_ascii=False,sort_keys=True,separators=(',', ':')).encode()


def sha(value):
    return hashlib.sha256(value).hexdigest()


class ArchiveSetQueryContracts(unittest.TestCase):
    def setUp(self):
        temporary=tempfile.TemporaryDirectory(prefix='audit-archive-set-');self.addCleanup(temporary.cleanup)
        self.root=Path(temporary.name)
        self.original=json.loads(subprocess.check_output([ARGS.fixture_binary],timeout=10))['archive']
        self.manifest={'schemaVersion':1,'recordType':'auditRetentionSet','targetSha256':self.original['targetSha256'],'archives':[]}
        for name,start,end in [('a.json',0,4),('b.json',2,6),('c.json',5,7)]:
            archive=deepcopy(self.original);archive['archiveId']=str(uuid.uuid4());archive['records']=archive['records'][start:end]
            self.write_archive(name,archive)
        self.input=self.root/'set.json';self.write_manifest()
        self.check=validator('audit/v1/archive-set-query-response.schema.json')
        validator('audit/v1/archive-set.schema.json').validate(self.manifest)
        self.env=os.environ.copy();self.env.pop('POWERCOMMSCADA_AUDIT_MAINTENANCE_PASSWORD',None)

    def write_archive(self,name,archive):
        raw=canonical(archive);path=self.root/name;path.write_bytes(raw);path.chmod(0o600)
        self.manifest['archives']=[e for e in self.manifest['archives'] if e['archiveFile']!=name]+[{'archiveFile':name,'archiveSha256':sha(raw)}]
        self.manifest['archives'].sort(key=lambda e:e['archiveFile'])

    def write_manifest(self):
        self.raw=canonical(self.manifest);self.pin=sha(self.raw);self.input.write_bytes(self.raw);self.input.chmod(0o600)

    def call(self,extra=(),ok=True,operation='query-set',path=None,pin=None):
        result=subprocess.run([ARGS.binary,operation,'--input',str(path or self.input),'--expected-sha256',pin or self.pin,*extra],
            capture_output=True,timeout=15,env=self.env)
        if not ok:
            self.assertNotEqual(result.returncode,0);self.assertEqual(result.stdout,b'');return result.stderr
        self.assertEqual(result.returncode,0,result.stderr.decode());value=json.loads(result.stdout);self.check.validate(value)
        self.assertEqual(value['archiveSetSha256'],self.pin);self.assertEqual(value['coverage'],'listedArchivesOnly')
        self.assertEqual(value['returnedCount'],len(value['records']));self.assertLessEqual(len(result.stdout),2*1024*1024+1)
        return value

    def test_both_orders_merge_deduplicate_and_preserve_originals(self):
        original={r['sequence']:r for r in self.original['records']}
        before={p.name:p.read_bytes() for p in self.root.iterdir()}
        for order in ('asc','desc'):
            rows=[];cursor=''
            while True:
                page=self.call(['--scope','all','--limit','2','--order',order]+(['--cursor',cursor] if cursor else []))
                self.assertEqual(len(page['archives']),3);rows.extend(page['records']);cursor=page['nextCursor']
                if not cursor:break
            self.assertEqual([r['sequence'] for r in rows],sorted(original,key=int,reverse=order=='desc'))
            for r in rows:
                self.assertEqual({k:r[k] for k in ('sequence','event','payloadSha256')},original[r['sequence']])
                self.assertEqual(sha(canonical(r['event'])),r['payloadSha256'])
                self.assertEqual(r['event']['details']['currentDisplayName'],'通道采样核查')
                self.assertEqual(r['event']['details']['sampledNanos'],999999999)
                self.assertEqual(r['event']['details']['receivedBytes'],'18446744073709551615')
                sources=sorted(e['archiveSha256'] for e in self.manifest['archives']
                    if any(v['sequence']==r['sequence'] for v in json.loads((self.root/e['archiveFile']).read_bytes())['records']))
                self.assertEqual(r['archiveSha256s'],sources)
        self.assertEqual({p.name:p.read_bytes() for p in self.root.iterdir()},before)

    def test_scope_and_all_combined_filters_apply_before_limit(self):
        self.assertEqual(self.call(['--scope','instance'])['returnedCount'],2)
        args=['--scope','project','--project-id','project-a','--limit','1','--category','performance','--level','warning',
            '--action','network.channel.window.warning','--module-id','integration.forward.network','--actor-id','system',
            '--subject-id','channel-a','--stable-id','archive-row-3','--outcome','success','--request-id','request-shared',
            '--task-id','task-a','--command-id','command-a','--reason-code','sample_window','--source-id','source-a',
            '--config-revision','revision-a','--from-utc','2025-01-01T00:00:01.000Z','--until-utc','2025-01-01T00:00:02.000Z']
        page=self.call(args);self.assertEqual(page['returnedCount'],1);self.assertFalse(page['hasMore'])
        self.assertEqual(page['records'][0]['sequence'],'9007199254740996')
        self.assertEqual(self.call(['--scope','all','--stable-id','not-present'])['returnedCount'],0)

    def test_whole_set_validated_even_when_corrupt_file_is_outside_filter(self):
        path=self.root/'c.json';bad=json.loads(path.read_bytes());bad['records'][-1]['event']['actorId']='tampered'
        self.write_archive('c.json',bad);self.write_manifest()
        self.call(['--scope','project','--project-id','project-b','--limit','1'],False)
        path.unlink();self.call(['--scope','project','--project-id','project-b','--limit','1'],False)

    def test_conflicts_fail_instead_of_hiding_records_outside_scope(self):
        path=self.root/'b.json';source=json.loads(path.read_bytes())
        bad=deepcopy(source);bad['records'][0]['event']['actorId']='changed'
        bad['records'][0]['payloadSha256']=sha(canonical(bad['records'][0]['event']))
        self.write_archive('b.json',bad);self.write_manifest()
        self.assertIn(b'SET_RECORD_CONFLICT',self.call(['--scope','instance'],False))
        bad=deepcopy(source);bad['records']=bad['records'][2:3]
        bad['records'][0]['event']['stableId']='archive-row-0';bad['records'][0]['payloadSha256']=sha(canonical(bad['records'][0]['event']))
        self.write_archive('b.json',bad);self.write_manifest()
        self.assertIn(b'SET_RECORD_CONFLICT',self.call(['--scope','instance'],False))
        bad=deepcopy(source);bad['targetSha256']='b'*64
        self.write_archive('b.json',bad);self.write_manifest()
        self.assertIn(b'SET_ARCHIVE_IDENTITY_MISMATCH',self.call(['--scope','all'],False))

    def test_pagination_context_including_set_membership_and_single_cursors(self):
        first=self.call(['--scope','all','--limit','1']);cursor=first['nextCursor']
        for changed in (['--limit','2'],['--order','desc'],['--category','network']):
            self.call(['--scope','all','--limit','1','--cursor',cursor,*changed],False)
        single=subprocess.check_output([ARGS.binary,'query','--input',str(self.root/'a.json'),
            '--expected-sha256',self.manifest['archives'][0]['archiveSha256'],'--scope','all','--limit','1'],timeout=15,env=self.env)
        self.call(['--scope','all','--limit','1','--cursor',json.loads(single)['nextCursor']],False)
        self.call(['--scope','all','--limit','1','--cursor',cursor+'='],False)
        raw=json.loads(base64.urlsafe_b64decode(cursor+'='*((-len(cursor))%4)))
        raw['filterSha256']='0'*64;changed=base64.urlsafe_b64encode(canonical(raw)).decode().rstrip('=')
        self.call(['--scope','all','--limit','1','--cursor',changed],False)
        self.manifest['archives'].pop();self.write_manifest()
        self.call(['--scope','all','--limit','1','--cursor',cursor],False)

    def test_manifest_bounds_names_order_pins_and_noncanonical_rejected(self):
        original=deepcopy(self.manifest)
        for name in ('../a.json','/a.json','a/b.json','a\\b.json','汉字.json','a'*129+'.json'):
            self.manifest=deepcopy(original);self.manifest['archives'][0]['archiveFile']=name;self.write_manifest()
            self.call(['--scope','all'],False)
        for entries in ([],original['archives'][::-1],[original['archives'][0]]*2,original['archives']*11):
            self.manifest=deepcopy(original);self.manifest['archives']=entries;self.write_manifest();self.call(['--scope','all'],False)
        self.manifest=deepcopy(original);self.write_manifest();self.call(['--scope','all'],False,pin='0'*64)
        self.input.write_bytes(self.raw+b'\n');self.call(['--scope','all'],False,pin=sha(self.raw+b'\n'))
        self.input.write_bytes(b'x'*16385);self.call(['--scope','all'],False,pin=sha(self.input.read_bytes()))

    def test_private_manifest_and_children_links_fifo_and_parameter_guards(self):
        self.input.chmod(0o644);self.call(['--scope','all'],False);self.input.chmod(0o600)
        child=self.root/'c.json';raw=child.read_bytes();child.chmod(0o644);self.call(['--scope','all'],False)
        child.unlink();child.symlink_to(self.root/'b.json');self.call(['--scope','all'],False);child.unlink()
        os.link(self.root/'b.json',child);self.call(['--scope','all'],False);child.unlink()
        os.mkfifo(child,0o600);self.call(['--scope','all'],False);child.unlink();child.write_bytes(raw);child.chmod(0o600)
        self.call(['--scope','all'])
        before={p.name:p.read_bytes() for p in self.root.iterdir()}
        for option in ('--host','--port','--database','--username','--password-env','--policy','--output','--after-sequence','--actor'):
            self.call(['--scope','all',option,'unused'],False)
        for args in ([],['--scope','project'],['--scope','instance','--project-id','project-a'],['--scope','all','--limit','101']):
            self.call(args,False)
        for operation in ('archive','verify','prune','cycle'):
            self.call(['--scope','all'],False,operation=operation)
        self.assertEqual({p.name:p.read_bytes() for p in self.root.iterdir()},before)


if __name__=='__main__':
    unittest.main()
