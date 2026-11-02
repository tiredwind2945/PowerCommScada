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
    def test_layout_two_rejects_legacy_web_artifacts(self):
        from test_deployment import manifest
        schema=json.loads((ROOT/'contracts/deployment/v2/manifest.schema.json').read_text())
        value=manifest();value['build']['layoutVersion']=2
        self.assertEqual(list(Draft202012Validator(schema).iter_errors(value)),[])
        value['files']['web/index.html']={'sha256':'a'*64,'size':1,'executable':False,'components':['Forward']}
        self.assertTrue(list(Draft202012Validator(schema).iter_errors(value)))


if __name__ == "__main__":
    unittest.main()
