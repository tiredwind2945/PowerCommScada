"""Control capability envelope v1/v2 compatibility, with local-only references."""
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
                                  (2, True, True), (2, 'false', False), (3, False, False)]:
    body = {**base, 'schemaVersion': version, 'simulationOnly': simulation}
    assert validator.is_valid(body) == valid, (version, simulation)
print('6 capability envelope cases passed')
