import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import freeze_release_candidate as freezer
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "common"))
from build_support import SCADA_COMPATIBILITY_INPUTS, SCADA_SHARED_WEB_INPUTS, validate_committed_product_sources

# A self-contained checker exercises invocation and lock/digest rejection. Full
# protocol/version validation belongs to SCADA's real compatibility checker.
CHECKER = '''import argparse, hashlib, json, pathlib, sys
p=argparse.ArgumentParser(); p.add_argument('--scada-dir'); p.add_argument('--framework-dir'); p.add_argument('--print-digests',action='store_true'); a=p.parse_args()
s=pathlib.Path(a.scada_dir)
files={
 'forwardContractSha256': ['contracts/forward/v1/prepare-config.schema.json'],
 'sharedWebSha256': ['web/shared/communication-inputs/'+x for x in ('package.json','browser.js','index.mjs','fields.schema.json')],
 **{ 'shared'+kind+'UiSha256': ['web/shared/'+kind.lower()+'-ui/'+x for x in ('package.json','index.jsx','model.mjs','style.css')] for kind in ('Channel','Point','Binding')}
}
d={key:hashlib.sha256(b''.join(name.encode()+b'\\0'+(s/name).read_bytes()+b'\\0' for name in sorted(names))).hexdigest() for key,names in files.items()}
if not a.print_digests:
 if (s/'reject-compatibility').exists(): sys.exit('fixture compatibility rejected')
 lock=json.loads((s/'packaging/dependencies/dependencies.lock.json').read_text())
 assert lock['compatibility']['matrixId']=='fixture-model6'
 assert all(lock['compatibility'][key]==value for key,value in d.items())
 assert (pathlib.Path(a.framework_dir)/'app/model.hpp').is_file()
print(json.dumps(d if a.print_digests else {'matrixId':'fixture-model6','upgradePolicy':'matched-release',**d}))
'''


class FreezeReleaseCandidateTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.sources = {name: self.root / folder for name, folder in freezer.NAMES.items()}
        for repo in self.sources.values():
            repo.mkdir()
            self.git(repo, 'init', '-q')
            (repo / '.gitignore').write_text('ignored/\n.build/\n__pycache__/\n')
            (repo / 'README.md').write_text('original HEAD\n')
            (repo / 'deleted.txt').write_text('tracked deletion\n')
            self.initial_commit(repo)
        forwarder = self.sources['product']
        self.write(forwarder / 'packaging/dependencies/dependencies.lock.json', json.dumps({
            'schemaVersion': 1, 'apiVersion': 'v1', 'qtSeries': '6.10',
            'frameworkRevision': self.git(self.sources['framework'], 'rev-parse', 'HEAD').strip(),
            'releaseBaseline': 'development-migration',
            'compatibility': {'matrixId': 'fixture-model6', **{name: '0' * 64 for name in freezer.DIGESTS}},
        }))
        self.write(forwarder / 'web/package.json', json.dumps({'dependencies': {
            package: 'file:shared/' + package.split('/')[-1]
            for package in SCADA_SHARED_WEB_INPUTS}}))
        self.write(self.sources['framework'] / 'app/model.hpp', 'new uncommitted public model\n')
        scada = self.sources['product']
        for name in SCADA_COMPATIBILITY_INPUTS:
            self.write(scada / name, CHECKER if name.endswith('.py') else '{"schemaVersion":1}\n')
        self.write(scada / 'contracts/forward/v1/prepare-config.schema.json', '{}\n')
        for package, files in SCADA_SHARED_WEB_INPUTS.items():
            for name in files:
                self.write(scada / 'web/shared' / package.split('/')[-1] / name,
                           '{}\n' if name.endswith('.json') else '// actual fixture source\n')
        for name in ('server/forward/CMakeLists.txt', 'web/package-lock.json',
                     'contracts/forward/management/v1/openapi.json',
                     'contracts/forward/management/v1/events.schema.json'):
            self.write(scada / name, '{}\n')
        self.output = self.root / 'frozen'

    def write(self, path, data):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(data)

    def git(self, repo, *args):
        return subprocess.check_output(['git', '-C', str(repo), *args], text=True, stderr=subprocess.PIPE,
                                       env=freezer.environment())

    def initial_commit(self, repo):
        self.git(repo, 'add', '.')
        self.git(repo, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid',
                 '-c', 'commit.gpgsign=false', 'commit', '-qm', 'original fixture HEAD')

    def freeze(self, **kwargs):
        return freezer.freeze(self.sources, self.output, branch='codex/fixture-candidate', **kwargs)

    def test_complete_dirty_two_tree_freeze_updates_only_candidate_lock_and_preserves_originals(self):
        for repo in self.sources.values():
            (repo / 'README.md').write_text('current worktree\n')
            (repo / 'deleted.txt').unlink()
            self.write(repo / 'new executable.sh', '#!/bin/sh\nexit 0\n')
            (repo / 'new executable.sh').chmod(0o755)
            self.write(repo / 'ignored/token', 'excluded ignored fixture\n')
            self.write(repo / 'stage.txt', 'staged intermediate\n')
            self.git(repo, 'add', 'stage.txt')
            (repo / 'stage.txt').write_text('current unstaged text wins\n')
            (repo / 'binary\nwith\ttab.bin').write_bytes(b'\x00\xff\r\n\t')
        old_lock = (self.sources['product'] / 'packaging/dependencies/dependencies.lock.json').read_bytes()
        original = {name: freezer.capture(path) for name, path in self.sources.items()}
        indexes = {name: hashlib.sha256((path / '.git/index').read_bytes()).hexdigest() for name, path in self.sources.items()}
        refs = {name: self.git(path, 'show-ref') for name, path in self.sources.items()}
        configs = {name: (path / '.git/config').read_bytes() for name, path in self.sources.items()}
        result = self.freeze()
        self.assertTrue(result['candidateOnly']); self.assertFalse(result['releaseApproved'])
        manifest_bytes = (self.output / 'release-candidate.json').read_bytes()
        manifest = json.loads(manifest_bytes)
        self.assertEqual(hashlib.sha256(manifest_bytes).hexdigest(), result['manifestSha256'])
        self.assertEqual(old_lock, (self.sources['product'] / 'packaging/dependencies/dependencies.lock.json').read_bytes())
        lock = json.loads((self.output / 'powercommscada/packaging/dependencies/dependencies.lock.json').read_text())
        for name, source in self.sources.items():
            self.assertEqual(freezer.capture(source), original[name])
            self.assertEqual(hashlib.sha256((source / '.git/index').read_bytes()).hexdigest(), indexes[name])
            self.assertEqual(self.git(source, 'show-ref'), refs[name])
            self.assertEqual((source / '.git/config').read_bytes(), configs[name])
            candidate = self.output / freezer.NAMES[name]
            self.assertEqual(self.git(candidate, 'status', '--porcelain'), '')
            self.assertEqual(self.git(candidate, 'remote'), '')
            self.assertEqual(self.git(candidate, 'branch', '--show-current').strip(), 'codex/fixture-candidate')
            self.assertEqual(self.git(candidate, 'rev-parse', 'HEAD^').strip(), original[name].head)
            self.assertEqual((candidate / 'stage.txt').read_text(), 'current unstaged text wins\n')
            self.assertFalse((candidate / 'deleted.txt').exists()); self.assertFalse((candidate / 'ignored').exists())
            self.assertTrue((candidate / 'new executable.sh').stat().st_mode & 0o111)
            self.assertEqual((candidate / 'binary\nwith\ttab.bin').read_bytes(), b'\x00\xff\r\n\t')
            bundle = self.output / manifest['sources'][name]['bundle']
            self.assertEqual(hashlib.sha256(bundle.read_bytes()).hexdigest(), manifest['sources'][name]['bundleSha256'])
            self.assertEqual(manifest['sources'][name]['original'], original[name].evidence())
            restored = self.root / ('restored-' + name); restored.mkdir()
            self.git(restored, 'init', '-q'); self.git(restored, 'fetch', '-q', str(bundle), 'HEAD')
            self.git(restored, 'checkout', '-qb', 'codex/restored', 'FETCH_HEAD')
            self.assertEqual(self.git(restored, 'rev-parse', 'HEAD').strip(), result['commits'][name])
            self.assertEqual(self.git(restored, 'status', '--porcelain'), '')
        self.assertEqual(lock['frameworkRevision'], result['commits']['framework'])
        self.assertNotIn('scadaRevision', lock)
        self.assertEqual(lock['releaseBaseline'], 'development-candidate')
        self.assertNotEqual(lock['compatibility']['sharedChannelUiSha256'], '0' * 64)
        validate_committed_product_sources(self.output / 'powercommscada')
        self.assertEqual(manifest['dependencyLock']['originalSha256'], hashlib.sha256(old_lock).hexdigest())

    def test_existing_nonempty_output_and_symlink_are_never_overwritten(self):
        self.output.mkdir(); (self.output / 'keep').write_text('untouched')
        with self.assertRaisesRegex(ValueError, 'new or an empty'):
            self.freeze()
        self.assertEqual((self.output / 'keep').read_text(), 'untouched')
        shutil.rmtree(self.output)
        elsewhere = self.root / 'elsewhere'; elsewhere.mkdir()
        self.output.symlink_to(elsewhere, target_is_directory=True)
        with self.assertRaisesRegex(ValueError, 'new or an empty'):
            self.freeze()
        self.assertEqual(list(elsewhere.iterdir()), [])

    def test_empty_output_directory_and_git_ignored_build_output_are_supported(self):
        self.output = self.sources['product'] / '.build/candidate'
        self.output.mkdir(parents=True)
        self.freeze()
        self.assertTrue((self.output / 'release-candidate.json').is_file())

    def test_output_in_unignored_source_directory_is_rejected(self):
        self.output = self.sources['product'] / 'candidate'
        with self.assertRaisesRegex(ValueError, 'Git-ignored'):
            self.freeze()
        self.assertFalse(self.output.exists())

    def test_concurrent_output_occupation_is_preserved_without_partial_publication(self):
        real_capture = freezer.capture
        calls = 0
        def occupy_after_copy(path):
            nonlocal calls
            captured = real_capture(path); calls += 1
            if calls == 3:
                self.output.mkdir(); (self.output / 'other-owner').write_text('preserve concurrent owner\n')
            return captured
        with patch.object(freezer, 'capture', side_effect=occupy_after_copy):
            with self.assertRaises(OSError):
                self.freeze()
        self.assertEqual((self.output / 'other-owner').read_text(), 'preserve concurrent owner\n')
        self.assertEqual(list(self.output.iterdir()), [self.output / 'other-owner'])
        self.assertEqual(list(self.root.glob('.freeze-*')), [])

    def test_untracked_symlink_and_symlink_parent_of_tracked_file_are_rejected(self):
        repo = self.sources['framework']
        (repo / 'link').symlink_to(self.root / 'outside')
        with self.assertRaisesRegex(ValueError, 'symlink|regular'):
            self.freeze()
        (repo / 'link').unlink()
        self.write(repo / 'tracked/file.hpp', 'tracked\n'); self.git(repo, 'add', 'tracked/file.hpp')
        shutil.rmtree(repo / 'tracked'); outside = self.root / 'outside'; outside.mkdir()
        self.write(outside / 'file.hpp', 'outside must never be copied\n')
        (repo / 'tracked').symlink_to(outside, target_is_directory=True)
        with self.assertRaisesRegex(ValueError, 'symlink|regular'):
            self.freeze()
        self.assertFalse(self.output.exists())

    def test_source_change_after_copy_aborts_without_published_candidate_or_original_commit(self):
        original_heads = {name: self.git(path, 'rev-parse', 'HEAD') for name, path in self.sources.items()}
        real_copy = freezer.copy_tree
        def changing_copy(source, target, snapshot):
            real_copy(source, target, snapshot)
            if source == self.sources['framework']:
                (source / 'README.md').write_text('concurrent source edit\n')
        with patch.object(freezer, 'copy_tree', side_effect=changing_copy):
            with self.assertRaisesRegex(ValueError, 'Source changed'):
                self.freeze()
        self.assertFalse(self.output.exists())
        for name, source in self.sources.items():
            self.assertEqual(self.git(source, 'rev-parse', 'HEAD'), original_heads[name])
        self.assertEqual(list(self.root.glob('.freeze-*')), [])

    def test_missing_exact_scada_package_source_and_compatibility_rejection_abort(self):
        missing = self.sources['product'] / 'web/shared/channel-ui/model.mjs'
        missing.unlink()
        with self.assertRaises(subprocess.CalledProcessError):
            self.freeze()
        self.assertFalse(self.output.exists())
        missing.write_text('// restored fixture source\n')
        self.write(self.sources['product'] / 'reject-compatibility', 'reject\n')
        with self.assertRaises(subprocess.CalledProcessError) as caught:
            self.freeze()
        self.assertIn('fixture compatibility rejected', caught.exception.output)
        self.assertFalse(self.output.exists())

    def test_non_codex_branch_and_unmerged_or_submodule_index_are_rejected(self):
        with self.assertRaisesRegex(ValueError, 'codex/'):
            freezer.freeze(self.sources, self.output, branch='main')
        repo = self.sources['framework']; head = self.git(repo, 'rev-parse', 'HEAD').strip()
        self.git(repo, 'update-index', '--add', '--cacheinfo', '160000,' + head + ',nested')
        with self.assertRaisesRegex(ValueError, 'submodules'):
            self.freeze()
        self.git(repo, 'update-index', '--force-remove', 'nested')
        blob = self.git(repo, 'hash-object', 'README.md').strip()
        subprocess.run(['git', '-C', str(repo), 'update-index', '--index-info'], check=True,
                       input=f'100644 {blob} 1\tconflicted.txt\n'.encode(), env=freezer.environment())
        with self.assertRaisesRegex(ValueError, 'Unmerged'):
            self.freeze()
        self.assertFalse(self.output.exists())


if __name__ == '__main__':
    unittest.main()
