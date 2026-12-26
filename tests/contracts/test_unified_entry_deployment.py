"""The new product entry has one platform and only managed execution nodes."""
import json
from pathlib import Path
import subprocess
import sys
import unittest
from jsonschema import Draft202012Validator

ROOT = Path(__file__).resolve().parents[2]
PRODUCT = ROOT / "packaging/product"
sys.path.insert(0, str(PRODUCT))
import deploy


class UnifiedEntryDeployment(unittest.TestCase):
    def test_all_businesses_use_same_role_and_entry_contract(self):
        schema = json.loads((ROOT / 'contracts/deployment/v2/plan.schema.json').read_text())
        Draft202012Validator.check_schema(schema)
        validator = Draft202012Validator(schema)
        roles = {'combined': ['Forward', 'Scada'], 'center': ['Scada'], 'node': ['Forward']}
        for scenario in ('forward', 'auxiliary', 'central'):
            for role, components in roles.items():
                with self.subTest(scenario=scenario, role=role):
                    plan = deploy.scenario_plan(scenario, role)
                    self.assertEqual(list(validator.iter_errors(plan)), [])
                    self.assertEqual(plan['scenario'], scenario)
                    self.assertEqual(plan['role'], role)
                    self.assertEqual(plan['components'], components)
                    self.assertEqual(plan['schemaVersion'], 2)
                    self.assertNotIn('powercomm-forwarder.service', json.dumps(plan))
        with self.assertRaises(ValueError):
            deploy.scenario_plan('forward', 'standalone')

    def test_retired_plan_cli_is_rejected(self):
        result = subprocess.run(
            [sys.executable, str(PRODUCT / 'deploy.py'), 'plan', '--scenario', 'forward', '--role', 'combined'],
            capture_output=True, text=True)
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertIn("'plan'", result.stderr)
        self.assertEqual(result.stdout, '')

    def test_unconfigured_plan_is_sqlite_v4_combined_only(self):
        schemas = {v: json.loads((ROOT/f'contracts/deployment/v{v}/plan.schema.json').read_text()) for v in (2, 3, 4)}
        for schema in schemas.values():
            Draft202012Validator.check_schema(schema)
        plan = deploy.scenario_plan('unconfigured')
        self.assertEqual(plan['schemaVersion'], 4)
        self.assertEqual(plan['role'], 'combined')
        self.assertEqual(list(Draft202012Validator(schemas[4]).iter_errors(plan)), [])
        self.assertIn('sqlite-driver', plan['requirements']['Scada'])
        self.assertNotIn('qmysql-driver', plan['requirements']['Scada'])
        self.assertTrue(list(Draft202012Validator(schemas[2]).iter_errors(plan)))
        disguised = {**plan, 'schemaVersion': 2}
        self.assertTrue(list(Draft202012Validator(schemas[2]).iter_errors(disguised)))
        for role in ('center', 'node'):
            with self.subTest(role=role), self.assertRaises(ValueError):
                deploy.scenario_plan('unconfigured', role)
        legacy = deploy.scenario_plan('unconfigured', mode='systemd')
        self.assertEqual(legacy['schemaVersion'], 3)
        self.assertEqual(list(Draft202012Validator(schemas[3]).iter_errors(legacy)), [])

    def test_unconfigured_deployment_record_rejects_cross_version_and_roles(self):
        from test_deployment import deployment
        schemas = {v: json.loads((ROOT/f'contracts/deployment/v{v}/deployment.schema.json').read_text()) for v in (2, 3)}
        for schema in schemas.values():
            Draft202012Validator.check_schema(schema)
        value = deployment()
        value.update(schemaVersion=3, scenario='unconfigured', role='combined', components=['Forward', 'Scada'],
                     services={'Forward':'powercomm-forwarder-managed.service', 'Scada':'powercomm-scada.service'},
                     configRefs={'forward':'/tmp/powercomm/config/forward/runtime.json',
                                 'scada':'/tmp/powercomm/config/scada/server.json',
                                 'scadaSecrets':'/tmp/powercomm/config/scada/secrets.env'})
        self.assertEqual(list(Draft202012Validator(schemas[3]).iter_errors(value)), [])
        self.assertTrue(list(Draft202012Validator(schemas[2]).iter_errors({**value, 'schemaVersion': 2})))
        self.assertTrue(list(Draft202012Validator(schemas[3]).iter_errors({**value, 'scenario': 'forward'})))
        self.assertTrue(list(Draft202012Validator(schemas[3]).iter_errors({**value, 'role': 'node'})))
        sqlite_schema=json.loads((ROOT/'contracts/deployment/v4/deployment.schema.json').read_text())
        Draft202012Validator.check_schema(sqlite_schema)
        sqlite_value={**value,'schemaVersion':4,'mode':'user'}
        self.assertEqual(list(Draft202012Validator(sqlite_schema).iter_errors(sqlite_value)),[])
        self.assertTrue(list(Draft202012Validator(sqlite_schema).iter_errors({**sqlite_value,'mode':'systemd'})))
        self.assertTrue(list(Draft202012Validator(sqlite_schema).iter_errors({**sqlite_value,'role':'node'})))

    def test_layout_two_rejects_legacy_web_artifacts(self):
        from test_deployment import manifest
        schema=json.loads((ROOT/'contracts/deployment/v2/manifest.schema.json').read_text())
        value=manifest();value['build']['layoutVersion']=2
        self.assertEqual(list(Draft202012Validator(schema).iter_errors(value)),[])
        value['files']['web/index.html']={'sha256':'a'*64,'size':1,'executable':False,'components':['Forward']}
        self.assertTrue(list(Draft202012Validator(schema).iter_errors(value)))


if __name__ == "__main__":
    unittest.main()
