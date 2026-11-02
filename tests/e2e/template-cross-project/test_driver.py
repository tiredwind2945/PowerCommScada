import importlib.util
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('template_supplement', HERE / 'run.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class DriverTests(unittest.TestCase):
    def test_formal_cli_matrix_rejects_missing_or_unknown_arguments_without_side_effects(self):
        entries = [HERE / 'run.py', module.ROOT / 'tests/acceptance/run_completed_after_commit_installed.py']
        with tempfile.TemporaryDirectory(prefix='template-cli-matrix-') as temp:
            output = Path(temp) / 'must-not-be-created'
            for entry in entries:
                help_result = subprocess.run(['python3', str(entry), '--help'], capture_output=True, text=True)
                self.assertEqual(help_result.returncode, 0)
                self.assertIn('--output-dir', help_result.stdout)
                for flags in ([], ['--output-dir', str(output)], ['--unknown-option']):
                    rejected = subprocess.run(['python3', str(entry), *flags], capture_output=True, text=True)
                    self.assertEqual(rejected.returncode, 2, rejected.stderr)
                    self.assertFalse(output.exists())
            absent = Path(temp) / 'missing.tar.gz'
            rejected = subprocess.run(['python3', str(entries[0]), '--package', str(absent), '--output-dir', str(output)], capture_output=True, text=True)
            self.assertEqual(rejected.returncode, 2)
            self.assertIn('existing immutable candidate archive', rejected.stderr)
            self.assertFalse(output.exists())
            rejected = subprocess.run(['python3', str(entries[1]), '--baseline', str(absent), '--output-dir', str(output)], capture_output=True, text=True)
            self.assertNotEqual(rejected.returncode, 0)
            self.assertFalse(output.exists())

    def test_exact_original_copy_keeps_existing_source_and_critical_checks(self):
        original = module.ROOT / 'tests/e2e/minimal_loop.cjs'
        before = original.read_bytes()
        with tempfile.TemporaryDirectory(prefix='template-supplement-static-') as temp:
            source, generated, proof = module.generate_harness(Path(temp) / 'harness')
            text = generated.read_text()
            self.assertEqual(proof['exactInsertionPoints'], 4)
            self.assertEqual(source, original)
            self.assertEqual(original.read_bytes(), before)
            self.assertLess(text.index('seed.cjs'), text.index('await page.locator("#password").fill(loginPassword)'))
            self.assertLess(text.index('await projectTemplates.createDraft'), text.index('.exportSource('))
            self.assertLess(text.index('await projectTemplates.verifyPublished'), text.index('.supplement('))
            self.assertIn('assert.deepEqual(pageErrors,[]);\n      return;', text)
            subprocess.run(['node', '--check', str(generated)], check=True, capture_output=True)

    def test_wrapper_rejects_an_unrelated_node_entry_before_any_exec(self):
        env = {**os.environ, 'POWERCOMM_TEMPLATE_CROSS_ORIGINAL': str(module.ROOT / 'tests/e2e/minimal_loop.cjs')}
        result = subprocess.run(['python3', str(HERE / 'node-wrapper.py'), '/tmp/unrelated-script.cjs', '/tmp/fixture'], env=env, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('accepts only the exact', result.stderr)

    def test_installed_product_hashes_preserve_fixture_as_a_distinct_input(self):
        report = {'cases': {'template-lifecycle': {'programs': {
            'scada': {'path': '/package/bin/launcher', 'sha256': 'a' * 64, 'role': 'installed-product'},
            'fixture': {'path': '/build/tests/fixture', 'sha256': 'b' * 64, 'role': 'test-fixture-only'}}}}}
        self.assertEqual(module.installed_program_hashes(report), {'/package/bin/launcher': 'a' * 64})


if __name__ == '__main__':
    unittest.main()
