"""Validate host pairing and workspace contract independently of either service."""
import copy
import json
from pathlib import Path
import unittest
from jsonschema import Draft202012Validator
ROOT = Path(__file__).resolve().parents[2] / 'contracts/web-host/v1'

class WebHostContractTests(unittest.TestCase):
    def validator(self, name):
        schema = json.loads((ROOT / (name + '.schema.json')).read_text())
        Draft202012Validator.check_schema(schema)
        return Draft202012Validator(schema)

    def test_host_identity_pairs_and_major_version_are_exact(self):
        validator = self.validator('host')
        payload = dict(schemaVersion='1', webContractVersion='1', hostKind='forwardLocal', authKind='bearerToken', serviceVersion='0.1.0')
        validator.validate(payload)
        for field, value in [('hostKind','browser-selected'),('authKind','sessionCookie'),('schemaVersion',1),('webContractVersion','2')]:
            changed = {**payload, field:value}
            with self.subTest(field=field): self.assertTrue(list(validator.iter_errors(changed)))
        validator.validate({**payload,'hostKind':'scada','authKind':'sessionCookie'})

    def test_forward_one_workspace_does_not_fabricate_user_authority(self):
        validator = self.validator('context')
        payload = dict(schemaVersion='1',hostKind='forwardLocal',configAuthority='localForward',workspaces=[dict(id='forward',name='采集转发',entryPath='/')],modules=['acquisition'])
        validator.validate(payload)
        for changed in [{**payload,'authzVersion':'1'}, {**payload,'workspaces':[]}, {**payload,'configAuthority':'scadaProject'}]:
            self.assertTrue(list(validator.iter_errors(changed)))

    def test_scada_zero_one_and_multiple_workspaces_keep_authorization_version(self):
        validator = self.validator('context')
        payload = dict(schemaVersion='1',hostKind='scada',configAuthority='scadaProject',authzVersion='9007199254740993',modules=['monitoring'],workspaces=[])
        for count in range(3):
            changed = copy.deepcopy(payload)
            changed['workspaces'] = [dict(id=name,name=name,entryPath='/'+name) for name in ['ops','engineering'][:count]]
            validator.validate(changed)
        del payload['authzVersion']
        self.assertTrue(list(validator.iter_errors(payload)))

if __name__ == '__main__': unittest.main()
