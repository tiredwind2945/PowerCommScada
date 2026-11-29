#!/usr/bin/env python3
"""Export the verified program payload of an existing release as a v2 update package."""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

from package import verify_package, write_package_archive


def archive_release(release: Path, output: Path) -> dict:
    # Resolve the release once so a later change to the 'current' symlink cannot
    # change the archived payload.
    release = release.resolve(strict=True)
    manifest = verify_package(release, check_runtime=False)
    write_package_archive(release, output, manifest, epoch=0)
    return manifest


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--release-dir", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        manifest = archive_release(args.release_dir, args.output)
    except (OSError, ValueError) as error:
        parser.exit(1, f"Installed release archive failed: {error}\n")
    print(f"{manifest['packageId']}  {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
