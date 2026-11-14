import json,unittest
from pathlib import Path
from copy import deepcopy
from jsonschema import Draft202012Validator,RefResolver
ROOT=Path(__file__).resolve().parents[2]/'contracts'
STORE={d['$id']:d for p in ROOT.rglob('*.schema.json') if '$id' in (d:=json.loads(p.read_text()))}
def validator(name):
 s=json.loads((ROOT/'http/v1'/f'{name}.schema.json').read_text());Draft202012Validator.check_schema(s)
 return Draft202012Validator(s,resolver=RefResolver.from_schema(s,store=STORE))
class StateDefaultsPageTest(unittest.TestCase):
 def test_read_only_request_is_bounded_scoped_versioned_and_digest_bound(self):
  v=validator('engineering-state-defaults-page');body=dict(schemaVersion='1',projectId='p',revisionId='r',expectedRevisionRowVersion='1',expectedSetupRowVersion='1',page=1,limit=50,channelId='',category='',text='',expectedPreviewSha256='');v.validate(body)
  for page in [2,'last']:v.validate({**body,'page':page,'expectedPreviewSha256':'a'*64});self.assertFalse(v.is_valid({**body,'page':page}))
  for patch in [dict(limit=101),dict(page=0),dict(operationId='write'),dict(category='unknown'),dict(text='\0'),dict(expectedRevisionRowVersion='0')]:self.assertFalse(v.is_valid({**body,**patch}))
 def test_response_contains_only_a_bounded_candidate_page(self):
  v=validator('engineering-state-defaults-page-response');identity=dict(schemaVersion='1',projectId='p',revisionId='r')
  bindings=[dict(bindingId='b',channelId='c',ioa=1,typeId=1,enabled=True)]
  row=dict(point={**identity,'pointId':'pt','type':'single_point','name':'故障','unit':'','rowVersion':'1','historyPolicy':None,'stateSemantics':None,'iec104Inputs':bindings},candidate=dict(pointId='pt',plannedPoint=dict(name='故障',type='single_point',iec104Inputs=bindings),stateDefaultCandidate=dict(origin='default',category='fault',ruleVersion='rule-1',falseText='正常',trueText='故障',evidence=['故障'])))
  body={**identity,'revisionRowVersion':'1','setupRowVersion':'1','previewSha256':'a'*64,'pageNumber':1,'pageSize':100,'totalCount':10000,'totalPages':100,'filter':dict(channelId='',category='',text=''),'rows':[row]*100};v.validate(body)
  for patch in [dict(rows=[row]*101),dict(planToken='b'*64),dict(contentBase64='QUJD'),dict(totalCount=100001)]:self.assertFalse(v.is_valid({**body,**patch}))
  bad=deepcopy(row);bad['candidate']['stateDefaultCandidate']['origin']='manual';self.assertFalse(v.is_valid({**body,'rows':[bad]}))
if __name__=='__main__':unittest.main()
