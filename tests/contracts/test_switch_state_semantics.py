#!/usr/bin/env python3
import json
from pathlib import Path
import unittest
from jsonschema import Draft202012Validator, RefResolver

ROOT=Path(__file__).resolve().parents[2]
SEMANTICS=ROOT/'contracts/project/v1/single-point-state-semantics.schema.json'
PACKAGE=ROOT/'contracts/package/v4/logical-point.schema.json'
class SwitchStateContracts(unittest.TestCase):
    def test_central_mapping_and_package_type_boundaries(self):
        semantics=json.loads(SEMANTICS.read_text());v=Draft202012Validator(semantics)
        mapping={'schemaVersion':2,'openValue':'on','closedValue':'off','origin':'manual'}
        v.validate(mapping)
        self.assertFalse(v.is_valid({**mapping,'origin':'default'}))
        self.assertFalse(v.is_valid({**mapping,'openValue':''}))
        package=json.loads(PACKAGE.read_text());store={}
        for path in (ROOT/'contracts').rglob('*.schema.json'):
            schema=json.loads(path.read_text());store[path.as_uri()]=schema;store['https://powercomm.local/'+str(path.relative_to(ROOT))]=schema
            if '$id' in schema:store[schema['$id']]=schema
        resolver=RefResolver.from_schema(package,store=store)
        pv=Draft202012Validator(package,resolver=resolver)
        record={'recordType':'logicalPoint','schemaVersion':4,'projectId':'p','revisionId':'r','pointId':'x','type':'double_point','name':'开关','unit':'','iec104Inputs':[],'historyPolicy':None,'stateSemantics':mapping,'rowVersion':'1','createdAt':'2026-11-12T00:00:00Z','updatedAt':'2026-11-12T00:00:00Z'}
        pv.validate(record);pv.validate({**record,'type':'enumeration'})
        self.assertFalse(pv.is_valid({**record,'type':'analog'}))
        self.assertFalse(pv.is_valid({**record,'type':'single_point'}))

if __name__=='__main__':unittest.main()
