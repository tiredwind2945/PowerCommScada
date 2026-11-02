import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from export_source_candidate import export
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "common"))
from build_support import source_state


class SourceCandidateTests(unittest.TestCase):
    def test_snapshot_reconstructs_dirty_source_without_ignored_or_deleted_files(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary); repo = root / "source"; repo.mkdir()
            def git(*args):
                return subprocess.check_output(["git", "-C", str(repo), *args], stderr=subprocess.DEVNULL)
            git("init", "-q")
            (repo / ".gitignore").write_text("ignored/\n")
            (repo / "deleted.cpp").write_text("old")
            (repo / "source.cpp").write_text("original")
            git("add", ".")
            git("-c", "user.name=Test", "-c", "user.email=test@example.invalid", "commit", "-qm", "fixture")
            (repo / "source.cpp").write_text("modified")
            (repo / "deleted.cpp").unlink()
            (repo / "new.hpp").write_text("new")
            (repo / "ignored").mkdir(); (repo / "ignored/token").write_text("excluded fixture")
            expected = source_state(repo)
            destination = root / "candidate.tar.gz"
            result = export({"forwarder": repo}, destination)
            self.assertFalse(result["releaseEligible"])
            self.assertEqual(source_state(repo), expected)
            restored = root / "restored"; restored.mkdir()
            with tarfile.open(destination) as archive:
                archive.extractall(restored, filter="data")
            manifest = json.loads((restored / "source-candidate.json").read_text())
            self.assertNotIn("source/deleted.cpp", manifest["files"])
            self.assertFalse(any("ignored" in name for name in manifest["files"]))
            for name, evidence in manifest["files"].items():
                self.assertEqual(hashlib.sha256((restored / name).read_bytes()).hexdigest(), evidence["sha256"])
            checkout = restored / "source"
            subprocess.run(["git", "init", "-q", str(checkout)], check=True)
            for args in (("fetch", "-q", str(restored / ".source/forwarder.bundle"), "HEAD"),
                         ("update-ref", "HEAD", expected["revision"]), ("reset", "--mixed", "-q", "HEAD")):
                subprocess.run(["git", "-C", str(checkout), *args], check=True)
            self.assertEqual(source_state(checkout), expected)
            with self.assertRaisesRegex(ValueError, "already exists"):
                export({"forwarder": repo}, destination)

    def test_candidate_rejects_source_symlink(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary); repo = root / "source"; repo.mkdir()
            subprocess.run(["git", "init", "-q", str(repo)], check=True)
            (repo / "source.cpp").write_text("source")
            subprocess.run(["git", "-C", str(repo), "add", "."], check=True)
            subprocess.run(["git", "-C", str(repo), "-c", "user.name=Test", "-c", "user.email=test@example.invalid", "commit", "-qm", "fixture"], check=True)
            (repo / "outside").symlink_to(root / "unrelated")
            with self.assertRaisesRegex(ValueError, "regular files"):
                export({"forwarder": repo}, root / "candidate.tar.gz")
            self.assertFalse((root / "candidate.tar.gz").exists())

    def test_publish_never_overwrites_target_created_during_export(self):
        for checksum_collision in (False, True):
            with self.subTest(checksum=checksum_collision), tempfile.TemporaryDirectory() as temporary:
                root = Path(temporary); repo = root / "source"; repo.mkdir()
                subprocess.run(["git", "init", "-q", str(repo)], check=True)
                (repo / "source.cpp").write_text("source")
                subprocess.run(["git", "-C", str(repo), "add", "."], check=True)
                subprocess.run(["git", "-C", str(repo), "-c", "user.name=Test", "-c", "user.email=test@example.invalid", "commit", "-qm", "fixture"], check=True)
                destination = root / "candidate.tar.gz"
                collided = destination.with_suffix(".gz.sha256") if checksum_collision else destination
                def concurrent_creation(*_):
                    collided.write_bytes(b"existing artifact must survive")
                with patch("export_source_candidate.assert_unchanged_sources", side_effect=concurrent_creation):
                    with self.assertRaisesRegex(ValueError, "already exists"):
                        export({"forwarder": repo}, destination)
                self.assertEqual(collided.read_bytes(), b"existing artifact must survive")
                if checksum_collision:
                    self.assertFalse(destination.exists())
