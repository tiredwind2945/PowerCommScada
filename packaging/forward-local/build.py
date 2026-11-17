#!/usr/bin/env python3
"""Build a Linux local-forward development candidate, without MySQL payloads."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'packaging/common'))
import build_support


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--jobs', type=int, default=2)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    output = args.output.absolute()
    if output.exists() or args.jobs < 1 or args.jobs > 32:
        parser.error('output must not exist and jobs must be between 1 and 32')
    if build_support.cmake_cache(build, 'CMAKE_BUILD_TYPE') != 'Release':
        parser.error('a Release build is required')
    if Path(build_support.cmake_cache(build, 'CMAKE_HOME_DIRECTORY')).resolve() != ROOT:
        parser.error('build directory belongs to a different source tree')
    qt = Path(build_support.cmake_cache(build, 'Qt6_DIR')).parents[2].resolve()
    framework = Path(build_support.cmake_cache(build, 'POWERCOMMFRAMEWORK_SOURCE_DIR')).resolve()
    directories = {'product': ROOT, 'framework': framework}
    sources = {name: build_support.source_state(path) for name, path in directories.items()}
    subprocess.run(['cmake', '--build', str(build), '--target', 'powercommscada-server',
                    'powercommforwarder', '--parallel', str(args.jobs)], check=True)
    build_support.assert_unchanged_sources(directories, sources)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='forward-local-package-') as temporary:
        stage = Path(temporary) / 'forward-local'
        (stage / 'bin').mkdir(parents=True)
        (stage / 'lib').mkdir()
        (stage / 'plugins/sqldrivers').mkdir(parents=True)
        files = [
            (build / 'server/app/powercommscada-server', stage / 'bin/powercommscada-server'),
            (build / 'server/forward/powercomm-forwarderd', stage / 'bin/powercomm-forwarderd'),
            (qt / 'plugins/sqldrivers/libqsqlite.so', stage / 'plugins/sqldrivers/libqsqlite.so'),
            (ROOT / 'packaging/forward-local/run.sh', stage / 'run.sh'),
            (ROOT / 'packaging/forward-local/install.py', stage / 'install.py'),
            (ROOT / 'packaging/forward-local/README.md', stage / 'README.md'),
        ]
        for source, destination in files:
            if not source.is_file():
                raise ValueError(f'missing package input: {source}')
            shutil.copy2(source, destination)
        # Build-tree binaries carry an absolute developer Qt RUNPATH. Remove it
        # so a missing bundled library cannot fall back to that checkout.
        rpath_script = Path(temporary) / 'remove-rpath.cmake'
        rpath_script.write_text('\n'.join(f'file(RPATH_REMOVE FILE [==[{path}]==])'
                                           for path in (files[0][1], files[1][1])) + '\n', encoding='utf-8')
        subprocess.run(['cmake', '-P', str(rpath_script)], check=True)
        (stage / 'bin/qt.conf').write_text('[Paths]\nPlugins = ../plugins\n', encoding='utf-8')
        origins = {}
        for binary in [files[0][1], files[1][1], files[2][1]]:
            for name, source in build_support.dependencies(binary, qt / 'lib').items():
                if 'mysql' in name.lower() or 'mariadb' in name.lower():
                    raise ValueError(f'MySQL dependency is forbidden in local package: {name}')
                if name not in build_support.SYSTEM_LIBRARIES:
                    build_support.copy_library(source, name, stage / 'lib', origins)
        manifest = {'schemaVersion': 1, 'profile': 'forward-local', 'releaseEligible': False,
                    'buildType': 'Release', 'sources': sources,
                    'files': {path.relative_to(stage).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
                              for path in sorted(stage.rglob('*')) if path.is_file()}}
        (stage / 'manifest.json').write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
        build_support.assert_unchanged_sources(directories, sources)
        with open(output, 'xb') as stream:
            try:
                with tarfile.open(fileobj=stream, mode='w:gz') as archive:
                    archive.add(stage, arcname='forward-local', recursive=True)
            except BaseException:
                stream.close()
                output.unlink(missing_ok=True)
                raise
    print(output)


if __name__ == '__main__':
    main()
