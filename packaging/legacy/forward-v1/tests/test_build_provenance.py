import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from build_linux_package import (validate_build_origin, assert_unchanged_sources, source_state,
                                 check_product_compatibility, validate_committed_product_sources, release_eligibility,
                                 SCADA_COMPATIBILITY_INPUTS, SCADA_SHARED_WEB_INPUTS)


class BuildProvenanceTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.build = self.root / "build"
        self.build.mkdir()

    def cache(self, home, kind="Release", profile="FORWARD"):
        (self.build / "CMakeCache.txt").write_text(
            f"CMAKE_HOME_DIRECTORY:INTERNAL={home}\nCMAKE_BUILD_TYPE:STRING={kind}\n"
            f"POWERCOMM_PRODUCT_PROFILE:STRING={profile}\n")

    def test_rejects_binary_from_other_checkout(self):
        self.cache(self.root / "other")
        with self.assertRaisesRegex(ValueError, "different PowerCommSCADA"):
            validate_build_origin(self.root, self.build, False)

    def test_release_rejects_debug_build(self):
        self.cache(self.root, "Debug")
        with self.assertRaisesRegex(ValueError, "Release CMake"):
            validate_build_origin(self.root, self.build, True)
        validate_build_origin(self.root, self.build, False)

    def test_accepts_matching_forward_and_complete_scada_release_builds(self):
        for profile in ("FORWARD", "SCADA"):
            with self.subTest(profile=profile):
                self.cache(self.root, profile=profile)
                validate_build_origin(self.root, self.build, True)

    def test_retired_scada_server_profile_is_rejected(self):
        self.cache(self.root, profile="SCADA_SERVER")
        with self.assertRaisesRegex(ValueError, "FORWARD or SCADA"):
            validate_build_origin(self.root, self.build, False)



if __name__ == "__main__":
    unittest.main()
