"""Validate an actual HTTP adapter response against the closed original schema."""
import argparse
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from test_alarm_inhibition import validator
parser=argparse.ArgumentParser(add_help=False)
parser.add_argument('--binary',required=True)
args,rest=parser.parse_known_args();sys.argv=[sys.argv[0]]+rest
class ArchivedReceiptContract(unittest.TestCase):
    def test_optional_iam_capability_is_typed(self):
        check=validator('http/v1/iam-administration-response.schema.json')
        body={'schemaVersion':1,'projectId':'p','users':[],'roles':[],'bindings':[],'systems':[],'audit':[],'permissions':[],'nextAfter':'','throughAuditId':'0'}
        check.validate(body)
        for flag in (True,False):check.validate({**body,'auditArchiveReadEnabled':flag})
        self.assertFalse(check.is_valid({**body,'auditArchiveReadEnabled':'true'}))
    def test_actual_adapter_original_is_safe_lossless_and_closed(self):
        with tempfile.TemporaryDirectory(prefix='archive-response-contract-') as temporary:
            path=Path(temporary)/'response.json';environment=os.environ.copy();environment['POWERCOMM_TEST_ARCHIVE_RESPONSE']=str(path)
            subprocess.run([args.binary,'typedBoundaryAndClosedOutput'],env=environment,stdout=subprocess.PIPE,stderr=subprocess.PIPE,check=True,timeout=20)
            value=json.loads(path.read_bytes());check=validator('audit/v1/archived-receipt-read-response.schema.json');check.validate(value)
            event=value['original']['event'];payload=json.dumps(event,ensure_ascii=False,sort_keys=True,separators=(',',':')).encode()
            self.assertEqual(hashlib.sha256(payload).hexdigest(),value['original']['payloadSha256'])
            self.assertEqual(value['original']['sequence'],'9007199254740993');self.assertEqual(event['details']['sampledNanos'],999999999)
            self.assertEqual(event['details']['currentDisplayName'],'通道采样核查')
            for corrupt in (lambda o:o.update(manifestFile='/private/file'),lambda o:o['original']['event'].update(password='secret'),lambda o:o['original'].update(payloadSha256='')):
                other=deepcopy(value);corrupt(other);self.assertFalse(check.is_valid(other))
if __name__=='__main__':unittest.main()
