import copy
import json
import pathlib
import unittest
import jsonschema

ROOT = pathlib.Path(__file__).resolve().parents[2]

class CadSceneContract(unittest.TestCase):
    def setUp(self):
        self.scene = json.loads((ROOT / 'contracts/screens/v1/examples/cad-floor.scene.json').read_text())
        self.validator = jsonschema.Draft202012Validator(json.loads((ROOT / 'contracts/screens/v1/scene.schema.json').read_text()))

    def test_formal_scene_preserves_embedded_background_and_equipment(self):
        self.validator.validate(self.scene)
        self.assertEqual(self.scene['elements'][0]['equipmentId'], 'device-1')

    def test_unconfirmed_and_executable_backgrounds_are_rejected(self):
        for field, value in [('unitsConfirmed', False), ('url', 'https://untrusted'), ('script', 'arbitrary')]:
            invalid = copy.deepcopy(self.scene)
            invalid['cadBackground'][field] = value
            self.assertTrue(list(self.validator.iter_errors(invalid)))

    def test_provisional_and_manual_positions_require_actual_equipment(self):
        for status in ['provisional','manual']:
            value=copy.deepcopy(self.scene);value['elements'][0]['placementStatus']=status
            self.validator.validate(value)
            del value['elements'][0]['equipmentId']
            self.assertFalse(self.validator.is_valid(value))
        value=copy.deepcopy(self.scene);value['elements'][0]['placementStatus']='surveyed'
        self.assertFalse(self.validator.is_valid(value))

if __name__ == '__main__':
    unittest.main()
