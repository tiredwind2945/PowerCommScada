"""Control capability v1-v4 and unknown-release HTTP contracts, local references only."""
from copy import deepcopy
import json
from pathlib import Path
from jsonschema import Draft202012Validator, RefResolver

root = Path(__file__).resolve().parents[2] / 'contracts/control/v1'
store = {'https://powercomm.local/contracts/control/v1/' + p.name: json.loads(p.read_text()) for p in root.glob('*.schema.json')}
schema = json.loads((root / 'http-response.schema.json').read_text())
validator = Draft202012Validator(schema, resolver=RefResolver.from_schema(schema, store=store))
base = {'enabled': True, 'targetSet': {'schemaVersion': 1, 'projectId': 'p', 'revisionId': 'r',
    'rowVersion': '1', 'revisionRowVersion': '1', 'targets': []}, 'runtime': []}
for version, simulation, valid in [(1, True, True), (1, False, False), (2, False, True),
                                  (2, True, True), (2, 'false', False), (3, False, True),
                                  (3, True, False), (3, 'false', False), (4, False, False)]:
    body = {**base, 'schemaVersion': version, 'simulationOnly': simulation}
    assert validator.is_valid(body) == valid, (version, simulation)
capabilities = dict(protocolScenes=True, automaticProtocolScenes=False, investigation=True, release=False)
body = {**base, 'schemaVersion': 4, 'simulationOnly': False, 'capabilities': capabilities}
validator.validate(body)
validator.validate({**body, 'simulationOnly': True})
for patch in [{'capabilities': {**capabilities, 'release': 'true'}},
              {'capabilities': {'protocolScenes': True}},
              {'capabilities': {**capabilities, 'approved': True}},
              {'schemaVersion': 3}]:
    assert not validator.is_valid({**body, **patch}), patch

operation = dict(schemaVersion=1, projectId='p', operationId='release', commandId='command',
    rowVersion='9007199254740993', reviewVersion='9007199254740995', status='awaiting_approval',
    requestedBy='operator', approvedBy='', deadline='2026-10-23T10:02:00.000Z',
    verificationMethod='on_site_check', observedState='fan stopped', evidenceReference='inspection:23',
    reason='independent check complete', reasonCode='', availableActions=['control.read', 'control.release.approve'])
validator.validate(dict(schemaVersion=1, operation=operation))
investigation = dict(schemaVersion=1, commandId='command', matched=True, releaseEligible=True,
    reasonCode='MATCHED', evidence={'journalId': 'journal', 'journalVersion': '2', 'held': True},
    availableActions=['control.read', 'control.release'])
validator.validate(investigation)
for patch in [dict(rowVersion=1), dict(reviewVersion='0'), dict(status='success'), dict(approved=True),
              dict(observedState='x'*129), dict(verificationMethod='client_approved')]:
    assert not validator.is_valid(dict(schemaVersion=1, operation={**operation, **patch})), patch

def request_validator(name):
    value=store['https://powercomm.local/contracts/control/v1/'+name+'.schema.json']
    return Draft202012Validator(value, resolver=RefResolver.from_schema(value, store=store))

request = dict(schemaVersion=1, projectId='p', commandId='command', operationId='release',
    expectedCommandRowVersion='9007199254740993', verificationMethod='independent_readback',
    observedState='fan stopped', evidenceReference='inspection:23', reason='independent check complete')
release_validator = request_validator('release-request')
release_validator.validate(request)
for patch in [dict(approved=True), dict(expectedCommandRowVersion=1), dict(evidenceReference=''), dict(reason='x'*513)]:
    assert not release_validator.is_valid({**request, **patch}), patch
approval = dict(schemaVersion=1, projectId='p', operationId='release', expectedRowVersion='2', reviewVersion='1')
request_validator('release-approve').validate(approval)
assert not request_validator('release-approve').is_valid({**approval, 'approved': True})
print('Control capability v1-v4, investigation, two-person release request/response cases passed')
