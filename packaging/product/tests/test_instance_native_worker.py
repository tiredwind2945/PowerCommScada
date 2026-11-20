from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from instance_backup import BackupError, run_native

class NativeWorker(unittest.TestCase):
    def test_captures_bounded_native_result(self):
        result = run_native([sys.executable, '-c', "print('verified')"], timeout=10, control=lambda: True)
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, b'verified\n')
    def test_revocation_terminates_and_reaps_child(self):
        calls = 0
        def authority():
            nonlocal calls
            calls += 1
            return calls < 4
        with self.assertRaisesRegex(BackupError, 'UNAUTHORIZED'):
            run_native([sys.executable, '-c', 'import time; time.sleep(30)'], timeout=10, control=authority)
    def test_deadline_terminates_and_reaps_child(self):
        with self.assertRaisesRegex(BackupError, 'NATIVE_TIMEOUT'):
            run_native([sys.executable, '-c', 'import time; time.sleep(30)'], timeout=.05, control=lambda: True)

if __name__ == '__main__':
    unittest.main()
