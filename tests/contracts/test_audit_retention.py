#!/usr/bin/env python3
"""Maintenance grants are explicit and remain separate from application grants."""
import json, pathlib, subprocess, sys, unittest
ROOT=pathlib.Path(__file__).resolve().parents[2]
class RetentionContractTests(unittest.TestCase):
    def test_default_grants_never_add_delete(self):
        tool=ROOT/'tools/ops/audit_permissions_mysql.py'
        result=subprocess.check_output([sys.executable,str(tool),'--database','test_db'],text=True)
        self.assertNotIn('GRANT SELECT, INSERT, DELETE',result)
        enabled=subprocess.check_output([sys.executable,str(tool),'--database','test_db','--maintenance-role','maintenance_only'],text=True)
        self.assertIn("GRANT SELECT, INSERT, DELETE ON `test_db`.`iam_administration_audit` TO 'maintenance_only';",enabled)
        refused=subprocess.run([sys.executable,str(tool),'--database','test_db','--maintenance-role','powercomm_audit_writer'],capture_output=True)
        self.assertNotEqual(refused.returncode,0)
        self.assertEqual(refused.stdout,b'')
    def test_safe_example_and_all_package_details(self):
        policy=json.loads((ROOT/'config/audit-retention.example.json').read_text())
        self.assertFalse(policy['cleanupEnabled'])
        self.assertEqual(policy['categoryDays']['operation'],0)
        self.assertEqual(policy['categoryDays']['security'],0)
        audit=json.loads((ROOT/'contracts/audit/v1/audit-event.schema.json').read_text())['properties']['details']
        for version in ('v1','v2'):
            self.assertEqual(json.loads((ROOT/f'contracts/package/{version}/identity-administration-audit.schema.json').read_text())['properties']['details'],audit)
        for field in ('retiredSequence','retiredPayloadSha256','archiveSha256','retentionPolicySha256'):
            self.assertIn(field,audit['properties'])
if __name__=='__main__':unittest.main()
