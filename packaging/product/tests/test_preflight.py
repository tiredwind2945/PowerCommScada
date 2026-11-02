import json
from pathlib import Path
import io
import tempfile
import unittest
from unittest.mock import patch, Mock

from fixtures import deploy
import preflight


class PreflightTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.plan = deploy.scenario_plan('forward', 'combined', prefix=self.root / 'p',
                                         config_dir=self.root / 'c', data_dir=self.root / 'd')

    def test_report_does_not_create_or_adopt_destinations(self):
        report = preflight.collect_preflight(self.plan, required_commands=())
        self.assertTrue(report['readOnly'])
        self.assertEqual(list(self.root.iterdir()), [])
        self.assertEqual(next(c for c in report['checks'] if c['name'] == 'database')['status'], 'warning')
        (self.root / 'c').mkdir()
        sentinel = self.root / 'c' / 'sentinel'
        sentinel.write_text('existing')
        report = preflight.collect_preflight(self.plan, required_commands=())
        self.assertFalse(report['ready'])
        self.assertEqual(sentinel.read_text(), 'existing')
        self.assertFalse((self.root / 'p').exists())
        self.assertFalse((self.root / 'd').exists())

    def test_listener_collision_and_unknown_table(self):
        rows = ("sl local_address rem_address st\n"
                "0: 0100007F:3039 00000000:0000 0A\n")
        with patch('builtins.open', side_effect=lambda *args, **kwargs: io.StringIO(rows)):
            report = preflight.collect_preflight(self.plan, ports={'https': 12345}, required_commands=())
        item = next(c for c in report['checks'] if c['name'] == 'port:https')
        self.assertEqual(item['status'], 'error')
        self.assertFalse(report['ready'])
        port = 12345
        with patch.object(preflight, '_listening_ports', side_effect=PermissionError()):
            report = preflight.collect_preflight(self.plan, ports={'https': port}, required_commands=())
            self.assertEqual(next(c for c in report['checks'] if c['name'] == 'port:https')['status'], 'warning')

    def test_platform_mismatch_and_missing_dependency_are_errors(self):
        report = preflight.collect_preflight(self.plan, required_commands=('missing-for-test',),
                    package_platform={'system': 'Linux', 'machine': 'no-such-architecture'})
        checks = {item['name']: item['status'] for item in report['checks']}
        self.assertEqual(checks['package-platform'], 'error')
        self.assertEqual(checks['command:missing-for-test'], 'error')
        self.assertFalse(report['ready'])

    def test_symlink_and_duplicate_ports_are_errors(self):
        (self.root / 'link').symlink_to(self.root, target_is_directory=True)
        self.plan['directories']['prefix'] = str(self.root / 'link' / 'p')
        report = preflight.collect_preflight(self.plan, ports={'one': 12345, 'two': 12345}, required_commands=())
        checks = {item['name']: item['status'] for item in report['checks']}
        self.assertEqual(checks['directory:prefix'], 'error')
        self.assertEqual(checks['ports'], 'error')
        self.assertFalse((self.root / 'p').exists())

    def test_report_is_json_and_does_not_read_secret_environment(self):
        with patch.dict('os.environ', {'POWERCOMMSCADA_MYSQL_PASSWORD': 'private-value'}):
            report = preflight.collect_preflight(self.plan, required_commands=())
        self.assertNotIn('private-value', json.dumps(report))


    def test_access_ip_is_checked_against_enabled_local_interface_without_bind(self):
        inventory = [{'flags': ['UP', 'LOWER_UP'], 'addr_info': [{'local': '192.0.2.10'}, {'local': '2001:db8::1'}]},
                     {'flags': [], 'addr_info': [{'local': '192.0.2.20'}]}]
        with patch.object(preflight.shutil, 'which', return_value='/usr/sbin/ip'), \
                patch.object(preflight.subprocess, 'run', return_value=Mock(stdout=json.dumps(inventory).encode())) as run:
            self.assertEqual(preflight.check_access_host('192.0.2.10')['status'], 'ok')
            self.assertEqual(preflight.check_access_host('2001:0db8::1')['status'], 'ok')
            self.assertEqual(preflight.check_access_host('192.0.2.20')['status'], 'error')
            self.assertEqual(preflight.check_access_host('192.0.2.30')['status'], 'error')
            self.assertEqual(run.call_args.args[0], ['/usr/sbin/ip', '-j', 'address', 'show'])

    def test_access_host_dns_and_unknown_ip_inventory_are_explicit(self):
        with patch.object(preflight.subprocess, 'run') as run:
            self.assertEqual(preflight.check_access_host('scada.example')['status'], 'warning')
            run.assert_not_called()
        with patch.object(preflight.shutil, 'which', return_value=None):
            self.assertEqual(preflight.check_access_host('192.0.2.10')['status'], 'error')
        with patch.object(preflight.shutil, 'which', return_value='/usr/sbin/ip'), \
                patch.object(preflight.subprocess, 'run', return_value=Mock(stdout=b'invalid')):
            self.assertEqual(preflight.check_access_host('192.0.2.10')['status'], 'error')


if __name__ == '__main__':
    unittest.main()
