import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from fixtures import PRODUCT
import sys
sys.path.insert(0, str(PRODUCT))
import pdf_permissions


class PdfPermissionsTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='pc-pdf-policy-test-')
        self.addCleanup(temporary.cleanup)
        self.base = Path(temporary.name)
        self.profile = self.base / 'powercomm-pdf-bwrap'
        self.enabled = self.base / 'enabled'; self.enabled.write_text('Y\n')
        self.restricted = self.base / 'restricted'; self.restricted.write_text('1\n')

    def required(self):
        return pdf_permissions.required(profile=self.profile, enabled=self.enabled, restricted=self.restricted)

    def test_only_restricted_apparmor_hosts_require_preparation(self):
        self.assertTrue(self.required())
        self.restricted.write_text('0\n'); self.assertFalse(self.required())
        self.restricted.unlink(); self.assertFalse(self.required())

    def test_grant_creates_only_the_sandbox_profile_and_keeps_host_policy(self):
        foreign = self.base / 'other-application'; foreign.write_text('keep')
        with patch.object(pdf_permissions.os, 'geteuid', return_value=0), \
             patch.object(pdf_permissions.subprocess, 'run') as run:
            pdf_permissions.grant(profile=self.profile)
        self.assertEqual(self.profile.read_bytes(), pdf_permissions.RULES)
        self.assertEqual(self.profile.stat().st_mode & 0o777, 0o644)
        self.assertEqual(foreign.read_text(), 'keep')
        self.assertEqual(self.restricted.read_text(), '1\n')
        self.assertEqual(run.call_args.args[0], ['/usr/sbin/apparmor_parser', '-r', '-T', str(self.profile)])

    def test_failed_policy_load_removes_only_new_profile(self):
        with patch.object(pdf_permissions.os, 'geteuid', return_value=0), \
             patch.object(pdf_permissions.subprocess, 'run', side_effect=subprocess.CalledProcessError(1, 'parser')):
            with self.assertRaises(subprocess.CalledProcessError):
                pdf_permissions.grant(profile=self.profile)
        self.assertFalse(self.profile.exists())
        self.assertEqual(self.restricted.read_text(), '1\n')

    def test_existing_custom_policy_is_preserved(self):
        self.profile.write_text('custom administrator policy')
        with self.assertRaises(ValueError): self.required()
        with patch.object(pdf_permissions.os, 'geteuid', return_value=0), \
             patch.object(pdf_permissions.subprocess, 'run') as run:
            with self.assertRaises(ValueError): pdf_permissions.grant(profile=self.profile)
        run.assert_not_called()
        self.assertEqual(self.profile.read_text(), 'custom administrator policy')

    def test_symlink_cannot_redirect_profile_installation(self):
        foreign = self.base / 'other-application'; foreign.write_text('keep')
        self.profile.symlink_to(foreign)
        with self.assertRaises(ValueError): self.required()
        with patch.object(pdf_permissions.os, 'geteuid', return_value=0):
            with self.assertRaises(ValueError): pdf_permissions.grant(profile=self.profile)
        self.assertEqual(foreign.read_text(), 'keep')


if __name__ == '__main__': unittest.main()
