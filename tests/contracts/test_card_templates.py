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
        self.assertEqual(len(values), 36)
        old = [t for t in values if t['version'] == 1 and t['id'] not in ['gasDensity', 'levelMm', 'gasP20']]
        self.assertEqual(len(old), 15)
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

    def test_density_template_schema_and_unit_boundaries(self):
        entries = [t for t in self.catalog['templates'] if t['id'] == 'gasDensity']
        self.assertEqual([t['version'] for t in entries], [1, 2])
        self.assertEqual(entries[0]['roles'], entries[1]['roles'])
        self.assertEqual([r['id'] for r in entries[0]['roles'] if r['required']], ['density'])
        self.assertNotIn('ppm', entries[0]['roles'][0]['units'])
        value = copy.deepcopy(self.fixture)
        device = value['equipment'][0]
        device['category'] = 'aux.gasDensity.v2'
        device['slots'][0].update(name='密度', allowedPointTypes=['analog'], unit='单位：g/l')
        device['cardTemplate'].update(templateId='gasDensity', version=2, roles=[{'roleId':'density', 'slotId':device['slots'][0]['slotId']}])
        self.validator.validate(value)

    def test_millimetre_level_preserves_existing_metre_templates(self):
        for version in [1, 2]:
            mm = next(t for t in self.catalog['templates'] if t['id'] == 'levelMm' and t['version'] == version)
            metre = next(t for t in self.catalog['templates'] if t['id'] == 'level' and t['version'] == version)
            self.assertEqual(mm['roles'][0]['units'], ['mm'])
            self.assertEqual(metre['roles'][0]['units'], ['m'])
            value = copy.deepcopy(self.fixture)
            device = value['equipment'][0]
            device['category'] = mm['category']
            device['slots'][0].update(name='液位', allowedPointTypes=['analog'], unit='mm')
            device['cardTemplate'].update(templateId='levelMm', version=version, roles=[{'roleId':'level', 'slotId':device['slots'][0]['slotId']}])
            self.validator.validate(value)

    def test_p20_pressure_is_separate_from_density(self):
        for version in [1, 2]:
            t = next(t for t in self.catalog['templates'] if t['id'] == 'gasP20' and t['version'] == version)
            self.assertEqual([r['id'] for r in t['roles'] if r['required']], ['p20'])
            self.assertEqual(t['roles'][0]['units'], ['MPa', 'Mpa'])
            self.assertNotIn('g/L', t['roles'][0]['units'])
            value = copy.deepcopy(self.fixture)
            device = value['equipment'][0]
            device['category'] = t['category']
            device['slots'][0].update(name='P20', allowedPointTypes=['analog'], unit='MPa')
            device['cardTemplate'].update(templateId='gasP20', version=version, roles=[{'roleId':'p20','slotId':device['slots'][0]['slotId']}])
            self.validator.validate(value)

if __name__ == '__main__':
    unittest.main()
