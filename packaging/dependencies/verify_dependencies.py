#!/usr/bin/env python3
"""Verify the exact Framework release lock and the committed single-product inputs."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "common"))
from build_support import (source_state, check_product_compatibility,
                                validate_committed_product_sources, release_eligibility)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--framework-dir", type=Path, required=True)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    lock = json.loads((root / "packaging/dependencies/dependencies.lock.json").read_text())
    framework = args.framework_dir.resolve()
    validate_committed_product_sources(root)
    sources = {"product": source_state(root), "framework": source_state(framework)}
    if not release_eligibility(lock, sources):
        raise ValueError("Release verification requires a reviewed releaseBaseline, clean product/Framework sources and the exact Framework lock")
    print(json.dumps({"sources": sources, "compatibility": check_product_compatibility(root, framework)}, sort_keys=True))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"Dependency verification failed: {error}", file=sys.stderr)
        sys.exit(1)
