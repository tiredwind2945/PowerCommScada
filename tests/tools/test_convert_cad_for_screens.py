import importlib.util
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("cad_converter", Path(__file__).with_name("convert_cad_for_screens.py"))
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class CadConversionTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)
        self.source = self.root / "现场 图纸.dwg"
        self.source.write_bytes(b"AC1027-original")
        self.output = self.root / "out.dxf"

    def tearDown(self):
        self.directory.cleanup()

    def run_converter(self, command, **kwargs):
        self.assertEqual(Path(command[1], "drawing.dwg").read_bytes(), self.source.read_bytes())
        self.assertNotEqual(Path(command[1]), self.source.parent)
        Path(command[2], "drawing.dxf").write_bytes(b"0\nSECTION\n2\nENTITIES\n0\nENDSEC\n0\nEOF\n")
        return subprocess.CompletedProcess(command, 0)

    def test_conversion_only_uses_copy_and_preserves_original(self):
        with patch.object(module.shutil, "which", return_value="/fake/converter"), \
             patch.object(module.subprocess, "run", side_effect=self.run_converter), \
             patch.dict(module.os.environ, {"DISPLAY": ":test"}):
            module.convert(self.source, self.output)
        self.assertEqual(self.source.read_bytes(), b"AC1027-original")
        self.assertIn(b"SECTION", self.output.read_bytes())

    def test_existing_output_is_never_overwritten(self):
        self.output.write_bytes(b"keep")
        with patch.object(module.subprocess, "run") as run:
            with self.assertRaises(ValueError):
                module.convert(self.source, self.output)
            run.assert_not_called()
        self.assertEqual(self.output.read_bytes(), b"keep")

    def test_converter_failure_does_not_leave_output(self):
        with patch.object(module.shutil, "which", return_value="/fake/converter"), \
             patch.object(module.subprocess, "run", return_value=subprocess.CompletedProcess([], 1)), \
             patch.dict(module.os.environ, {"DISPLAY": ":test"}):
            with self.assertRaises(ValueError):
                module.convert(self.source, self.output)
        self.assertFalse(self.output.exists())

    def test_binary_dxf_is_rejected_without_output(self):
        def binary(command, **kwargs):
            Path(command[2], "drawing.dxf").write_bytes(b"AutoCAD Binary DXF\x00SECTION")
            return subprocess.CompletedProcess(command, 0)
        with patch.object(module.shutil, "which", return_value="/fake/converter"), \
             patch.object(module.subprocess, "run", side_effect=binary), \
             patch.dict(module.os.environ, {"DISPLAY": ":test"}):
            with self.assertRaises(ValueError):
                module.convert(self.source, self.output)
        self.assertFalse(self.output.exists())


if __name__ == "__main__":
    unittest.main()
