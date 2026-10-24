import copy
import hashlib
import json
from pathlib import Path
import unittest
from jsonschema import Draft202012Validator

ROOT = Path(__file__).resolve().parents[2]

class CardTemplateContracts(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.schema = json.loads((ROOT / 'contracts/equipment/v1/equipment-directory.schema.json').read_text())
        cls.validator = Draft202012Validator(cls.schema)
        cls.fixture = json.loads((ROOT / 'tests/fixtures/equipment-card-template.json').read_text())
        cls.catalog = json.loads((ROOT / 'contracts/equipment/v1/card-template-catalog.json').read_text())

    def test_directory_and_legacy_shapes(self):
        self.validator.validate(self.fixture)
        old = copy.deepcopy(self.fixture)
        old['equipment'][0].pop('cardTemplate')
        old['equipment'][0]['category'] = 'aux.water.v1'
        self.validator.validate(old)
        self.assertEqual(self.fixture['equipment'][0]['attributeValues'][0]['value'], '9007199254740993')

    def test_unknown_versions_fields_and_coerced_polarity_are_rejected(self):
        for field, value in [('version', 3), ('version', '2'), ('schemaVersion', 2), ('templateId', 'external'), ('approved', True), ('roles', {})]:
            invalid = copy.deepcopy(self.fixture)
            invalid['equipment'][0]['cardTemplate'][field] = value
            self.assertTrue(list(self.validator.iter_errors(invalid)), field)
        for field, value in [('activeValue', 0), ('activeValue', 'false'), ('roleId', '../path'), ('extra', True)]:
            invalid = copy.deepcopy(self.fixture)
            invalid['equipment'][0]['cardTemplate']['roles'][0][field] = value
            self.assertTrue(list(self.validator.iter_errors(invalid)), field)

    def test_legacy_catalog_is_frozen_and_versions_preserve_existing_roles(self):
        self.assertEqual(self.catalog['schemaVersion'], 1)
        values = self.catalog['templates']
        self.assertEqual(len(values), 30)
        old = [t for t in values if t['version'] == 1]
        digest = hashlib.sha256(json.dumps(old, ensure_ascii=False, sort_keys=True, separators=(',', ':')).encode()).hexdigest()
        self.assertEqual(digest, 'e263a03b15969cc9ed3148f95f892397ebb0b8e6fc82eceda88f9f63c901c505')
        for template in old:
            new = next(t for t in values if t['id'] == template['id'] and t['version'] == 2)
            self.assertEqual(new['category'], f"aux.{template['id']}.v2")
            self.assertEqual(len(set(r['id'] for r in new['roles'])), len(new['roles']))
            self.assertEqual(new['roles'][:len(template['roles'])], template['roles'])
            added = new['roles'][len(template['roles']):]
            self.assertEqual([r['id'] for r in added], ['remote', 'maintenance'] if template['id'] in ['air', 'fan', 'pump', 'light'] else [])
            self.assertTrue(all(not r['required'] for r in added))

if __name__ == '__main__':
    unittest.main()
