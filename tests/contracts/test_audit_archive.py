#!/usr/bin/env python3
import copy, hashlib, importlib.util, json, pathlib, tempfile, unittest
source=pathlib.Path(__file__).resolve().parents[2]/'tools'/'ops'/'audit_archive.py'
spec=importlib.util.spec_from_file_location('audit_archive',source);archive=importlib.util.module_from_spec(spec);spec.loader.exec_module(archive)
def row(sequence,legacy=False):
 e={'recordType':'auditEvent','schemaVersion':1,'stableId':'audit-'+str(sequence),'moduleId':'identity','projectId':'project-a','actorId':'user-a','action':'iam.role.update','subjectType':'role','subjectId':'role-a','outcome':'success','occurredAt':'2026-10-13T08:00:00.123Z','context':{'requestId':'request-'+str(sequence),'sessionId':'11111111-1111-4111-8111-111111111111','sourceId':'http.loopback','reasonCode':'ROLE_UPDATED','taskId':'','commandId':'','configRevision':'','authzVersion':'9007199254740993'},'details':{'enabled':False}}
 return {'sequence':str(sequence),'event':e,'payloadSha256':'' if legacy else hashlib.sha256(archive.canonical(e)).hexdigest()}
class ArchiveTests(unittest.TestCase):
 def test_producer_details_contract_roundtrip(self):
  variants=[{'shelvingScope':'rule','shelvingReason':'检修\n核对后恢复'},
   {'scopeMatchPolicy':'descendant_read_v1','previousScopeMatchPolicy':'exact_v1','changedFields':['scopeMatchPolicy']},
   {'poolId':'engineering','inFlight':1,'capacity':1,'requestMethod':'GET','requestRoute':'/api/v1/engineering/setup','rejectionReason':'capacity'},
   {'permissions':archive.AUDIT_SCHEMA['properties']['details']['properties']['permissions']['items']['enum']}]
  with tempfile.TemporaryDirectory() as tmp:
   for index,details in enumerate(variants,1):
    r=row(index);r['event']['details']=details
    for k,v in details.items():
     if isinstance(v,list):details[k]=sorted(v)
    r['payloadSha256']=hashlib.sha256(archive.canonical(r['event'])).hexdigest()
    target=pathlib.Path(tmp)/str(index)
    archive.capture([r],target,index);self.assertEqual(archive.verify(target)['recordCount'],1)
 def test_contract_rejects_unsafe_values_and_uint64_overflow(self):
  for details in ({'shelvingScope':'global'},{'shelvingReason':'   '},{'shelvingReason':'x'*513},
   {'shelvingReason':'x\x00y'},{'shelvingReason':'x\x7fy'},{'currentDisplayName':'x\x85y'},{'capacity':True},{'capacity':-1},
   {'scopeMatchPolicy':'exact_v1\n'},{'permissions':['unknown.permission']},
   {'changedFields':['password']},{'rowVersion':'18446744073709551616'},{'secret':'hidden'}):
   r=row(1);r['event']['details']=details;r['payloadSha256']=hashlib.sha256(archive.canonical(r['event'])).hexdigest()
   with self.subTest(details=details),self.assertRaises(ValueError):archive.record_valid(r)
 def test_contract_catalog_stays_synchronized_with_permissions_and_packages(self):
  import re
  root=source.parents[2]
  permissions=re.findall(r'^    "([a-z][A-Za-z0-9_.]+)"',(root/'server/identity/src/PermissionCatalog.cpp').read_text(),re.M)
  detail=archive.AUDIT_SCHEMA['properties']['details']
  for field in ('permissions','previousPermissions','delegablePermissions','previousDelegablePermissions'):
   self.assertEqual(set(detail['properties'][field]['items']['enum']),set(permissions))
   self.assertGreaterEqual(detail['properties'][field]['maxItems'],len(permissions))
  for version in ('v1','v2'):
   package=json.loads((root/'contracts/package'/version/'identity-administration-audit.schema.json').read_text())
   self.assertEqual(package['properties']['details'],detail)
 def test_capture_roundtrip_continuation_and_legacy_gap(self):
  with tempfile.TemporaryDirectory() as tmp:
   first=pathlib.Path(tmp)/'first';second=pathlib.Path(tmp)/'second'
   pinned=archive.capture([row(n,n==2) for n in range(1,1001)],first,1500,'project-a',after=0,has_more=True)
   a=archive.verify(first,pinned);self.assertEqual(a['nextAfter'],'1000');self.assertEqual(a['legacyUnverifiedCount'],1)
   archive.capture([row(n) for n in range(1001,1501)],second,1500,'project-a',after=1000)
   b=archive.verify(second,previous_archive=first);self.assertEqual(b['recordCount'],500);self.assertEqual(b['capturedThrough'],'1500')
   manifest=json.loads((second/'manifest.json').read_bytes());manifest['afterSequence']='0';(second/'manifest.json').write_bytes(archive.canonical(manifest))
   with self.assertRaises(ValueError):archive.verify(second,previous_archive=first)
 def test_digest_corruption_replacement_and_secret_refusal(self):
  with tempfile.TemporaryDirectory() as tmp:
   directory=pathlib.Path(tmp)/'archive';pin=archive.capture([row(1)],directory,1,'project-a')
   changed=json.loads((directory/'records.ndjson').read_bytes());changed['event']['context']['reasonCode']='TAMPERED';(directory/'records.ndjson').write_bytes(archive.canonical(changed)+b'\n')
   with self.assertRaises(ValueError):archive.verify(directory,pin)
   unsafe=row(2);unsafe['event']['details']['password']='private'
   with self.assertRaises(ValueError):archive.record_valid(unsafe)
   with self.assertRaises(ValueError):archive.verify(directory,'0'*64)
 def test_overlapping_and_outside_snapshot_refused(self):
  with tempfile.TemporaryDirectory() as tmp:
   with self.assertRaises(ValueError):archive.capture([row(2),row(2)],pathlib.Path(tmp)/'bad',3,after=1)
   with self.assertRaises(ValueError):archive.capture([row(4)],pathlib.Path(tmp)/'future',3)
   with self.assertRaises(ValueError):archive.capture([row(1)],pathlib.Path(tmp)/'wrong-project',3,'project-b')
if __name__=='__main__':unittest.main()
