"""The new product entry has one platform and only managed execution nodes."""
import json
from pathlib import Path
import subprocess
import sys
import unittest
from jsonschema import Draft202012Validator

ROOT=Path(__file__).resolve().parents[2]
class UnifiedEntryDeployment(unittest.TestCase):
    def test_all_businesses_use_same_role_and_entry_contract(self):
        schema=json.loads((ROOT/'contracts/deployment/v2/plan.schema.json').read_text())
        Draft202012Validator.check_schema(schema)
        for scenario in ('forward','auxiliary','central'):
            for role,components in [('combined',['Forward','Scada']),('center',['Scada']),('node',['Forward'])]:
                result=subprocess.run([sys.executable,str(ROOT/'packaging/product/deploy.py'),'plan','--scenario',scenario,'--role',role],capture_output=True,text=True,check=True)
                plan=json.loads(result.stdout)
                self.assertEqual(list(Draft202012Validator(schema).iter_errors(plan)),[])
                self.assertEqual(plan['components'],components)
                self.assertEqual(plan['schemaVersion'],2)
                self.assertNotIn('powercomm-forwarder.service',result.stdout)
        rejected=subprocess.run([sys.executable,str(ROOT/'packaging/product/deploy.py'),'plan','--scenario','forward','--role','standalone'],capture_output=True)
        self.assertNotEqual(rejected.returncode,0)
    def test_unconfigured_plan_is_sqlite_v4_combined_only(self):
        schemas = {v: json.loads((ROOT/f'contracts/deployment/v{v}/plan.schema.json').read_text()) for v in (2, 3, 4)}
        for schema in schemas.values():
            Draft202012Validator.check_schema(schema)
        command = [sys.executable, str(ROOT/'packaging/product/deploy.py'), 'plan', '--scenario', 'unconfigured']
        result = subprocess.run(command, capture_output=True, text=True, check=True)
        plan = json.loads(result.stdout)
        self.assertEqual(plan['schemaVersion'], 4)
        self.assertEqual(plan['role'], 'combined')
        self.assertEqual(list(Draft202012Validator(schemas[4]).iter_errors(plan)), [])
        self.assertNotIn('qmysql-driver',plan['requirements']['Scada'])
        self.assertTrue(list(Draft202012Validator(schemas[2]).iter_errors(plan)))
        disguised = {**plan, 'schemaVersion': 2}
        self.assertTrue(list(Draft202012Validator(schemas[2]).iter_errors(disguised)))
        for role in ('center', 'node'):
            self.assertNotEqual(subprocess.run(command + ['--role', role], capture_output=True).returncode, 0)
        legacy=json.loads(subprocess.run(command+['--mode','systemd'],capture_output=True,text=True,check=True).stdout)
        self.assertEqual(legacy['schemaVersion'],3)
        self.assertEqual(list(Draft202012Validator(schemas[3]).iter_errors(legacy)),[])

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
