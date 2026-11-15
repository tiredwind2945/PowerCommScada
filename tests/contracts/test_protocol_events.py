#!/usr/bin/env python3
import copy,json,os,pathlib,subprocess,sys,tempfile,unittest
import jsonschema
ROOT=pathlib.Path(__file__).resolve().parents[2]
class ProtocolEvents(unittest.TestCase):
 def test_real_producer_contract_and_archive_metadata(self):
  schema=json.loads((ROOT/'contracts/forward/v1/protocol-event.schema.json').read_text())
  with tempfile.TemporaryDirectory() as d:
   path=pathlib.Path(d)/'event.json';env=os.environ.copy();env['POWERCOMM_TEST_PROTOCOL_EVENT']=str(path)
   subprocess.run([sys.argv[1],'closedWireAndCanonicalEvidence'],env=env,check=True,stdout=subprocess.PIPE,timeout=15)
   value=json.loads(path.read_bytes());jsonschema.validate(value['source'],schema)
   audit=json.loads((ROOT/'contracts/audit/v1/audit-event.schema.json').read_text());jsonschema.validate(value['audit'],audit)
   self.assertEqual(value['source']['eventId'],value['audit']['stableId']);self.assertEqual(value['audit']['details']['sampledNanos'],999999999)
   bad=copy.deepcopy(value['source']);bad['endpoint']='secret';self.assertFalse(jsonschema.Draft202012Validator(schema).is_valid(bad))
   for version in ('v1','v2'):
    package=json.loads((ROOT/f'contracts/package/{version}/identity-administration-audit.schema.json').read_text());self.assertEqual(package['properties']['details'],audit['properties']['details'])
if __name__=='__main__':unittest.main(argv=[sys.argv[0]])
