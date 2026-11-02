#!/usr/bin/env python3
"""Export exact reviewed-build inputs without committing or modifying the source repos.

This preserves dirty source as a review candidate, not an approved release.
Ignored build products, runtime data and node_modules are excluded by Git.
"""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "common"))
from build_support import assert_unchanged_sources, source_state


def files(directory: Path):
    raw = subprocess.check_output(["git", "-C", str(directory), "ls-files", "--cached",
                                   "--others", "--exclude-standard", "-z"])
    for name in sorted(set(item for item in raw.split(b"\0") if item)):
        relative = Path(os.fsdecode(name))
        if relative.is_absolute() or ".." in relative.parts:
            raise ValueError("Unsafe Git source path")
        path = directory / relative
        if path.is_symlink():
            raise ValueError(f"Source candidate requires regular files: {relative}")
        if path.is_file():
            yield relative, path


def export(directories: dict[str, Path], destination: Path):
    states = {name: source_state(path) for name, path in directories.items()}
    manifest = {"schemaVersion": 1, "releaseEligible": False, "sources": states, "files": {}}
    destination.parent.mkdir(parents=True, exist_ok=True)
    checksum_path = destination.with_suffix(destination.suffix + ".sha256")
    if os.path.lexists(destination) or os.path.lexists(checksum_path):
        raise ValueError("Candidate destination already exists")
    with tempfile.TemporaryDirectory(prefix="source-candidate-", dir=destination.parent) as temporary:
        temporary = Path(temporary)
        archive_path = temporary / "candidate.tar.gz"
        with tarfile.open(archive_path, "w:gz") as archive:
            for name, directory in directories.items():
                bundle = temporary / f"{name}.bundle"
                subprocess.run(["git", "-C", str(directory), "bundle", "create", str(bundle), "HEAD"],
                               check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
                archive.add(bundle, arcname=f".source/{name}.bundle")
                for relative, path in files(directory):
                    archive_name = f"{directory.name}/{relative.as_posix()}"
                    data = path.read_bytes()
                    manifest["files"][archive_name] = {
                        "sha256": hashlib.sha256(data).hexdigest(), "bytes": len(data),
                        "executable": bool(path.stat().st_mode & 0o111),
                    }
                    info = tarfile.TarInfo(archive_name)
                    info.size = len(data); info.mode = 0o755 if manifest["files"][archive_name]["executable"] else 0o644
                    archive.addfile(info, io.BytesIO(data))
            data = (json.dumps(manifest, ensure_ascii=False, indent=2) + "\n").encode()
            info = tarfile.TarInfo("source-candidate.json"); info.size = len(data)
            archive.addfile(info, io.BytesIO(data))
        assert_unchanged_sources(directories, states)
        digest_hash = hashlib.sha256()
        with archive_path.open("rb") as archive_bytes:
            for chunk in iter(lambda: archive_bytes.read(1024 * 1024), b""):
                digest_hash.update(chunk)
        digest = digest_hash.hexdigest()
        checksum = temporary / "checksum"
        checksum.write_text(f"{digest}  {destination.name}\n")
        # Both links publish complete files exclusively, including during concurrent exports.
        try:
            os.link(archive_path, destination)
        except FileExistsError as error:
            raise ValueError("Candidate destination already exists") from error
        try:
            os.link(checksum, checksum_path)
        except BaseException as error:
            if destination.stat().st_ino == archive_path.stat().st_ino:
                destination.unlink()
            if isinstance(error, FileExistsError):
                raise ValueError("Candidate checksum destination already exists") from error
            raise
    return {"archive": str(destination), "sha256": digest, "releaseEligible": False,
            "sourceFiles": len(manifest["files"]), "sources": states}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    root = Path(__file__).resolve().parents[2]
    parser.add_argument("--framework-dir", type=Path, default=root.parent / "powercommframework")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    print(json.dumps(export({"product": root, "framework": args.framework_dir.resolve()}, args.output.resolve()), ensure_ascii=False))


if __name__ == "__main__":
    main()
