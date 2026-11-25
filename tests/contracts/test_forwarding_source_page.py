import json,unittest
from pathlib import Path
from jsonschema import Draft202012Validator
ROOT=Path(__file__).resolve().parents[2]/'contracts/http/v1'
def validator(name):
 schema=json.loads((ROOT/f'{name}.schema.json').read_text());Draft202012Validator.check_schema(schema);return Draft202012Validator(schema)
class ForwardingSourcePageTest(unittest.TestCase):
 def test_bounded_read_only_query_and_selected_snapshot(self):
  v=validator('forwarding-source-page');body=dict(schemaVersion=1,projectId='p',revisionId='r',expectedRevisionRowVersion='2',pageNumber=1,pageSize=50,nodeId='n',channelId='',pointType='',q='',acquiredOnly=True);v.validate(body)
  v.validate({**body,'pageNumber':'last','selectedPointIds':['point-1'],'searchSelectionIndexes':[0],'q':'IOA 100'})
  v.validate({**body,'selectedPointIds':['p','p']})
  for patch in [dict(pageNumber=0),dict(pageSize=128),dict(q='\0'),dict(selectedPointIds=['p'],searchSelectionIndexes=[0,0]),dict(searchSelectionIndexes=[]),dict(operationId='save'),dict(expectedRevisionRowVersion='0')]:self.assertFalse(v.is_valid({**body,**patch}))
 def test_original_order_requires_one_complete_channel_at_the_first_page(self):
  v=validator('forwarding-source-page');body=dict(schemaVersion=1,projectId='p',revisionId='r',expectedRevisionRowVersion='2',pageNumber=1,pageSize=100,nodeId='n',channelId='c',pointType='',q='',acquiredOnly=True,includeOriginalOrder=True);v.validate(body)
  for patch in [dict(pageNumber='last'),dict(pageNumber=2),dict(nodeId=''),dict(channelId=''),dict(pointType='analog'),dict(q='name'),dict(acquiredOnly=False),dict(selectedPointIds=[]),dict(includeOriginalOrder=False)]:self.assertFalse(v.is_valid({**body,**patch}))
 def test_response_is_bounded_and_does_not_expose_connections_or_runtime_claims(self):
  v=validator('forwarding-source-page-response');body=dict(schemaVersion=1,projectId='p',revisionId='r',revisionRowVersion='2',nodes=[dict(nodeId='n')],channels=[dict(channelId='c',nodeId='n',name='东站')],points=[],nextAfterPointId='',totalCount=0,pageNumber=1,pageSize=50,totalPages=1);v.validate(body)
  for patch in [dict(totalCount=200001),dict(nextAfterPointId='cursor'),dict(remoteAddress='127.0.0.1'),dict(pageSize=0)]:self.assertFalse(v.is_valid({**body,**patch}))
if __name__=='__main__':unittest.main()
