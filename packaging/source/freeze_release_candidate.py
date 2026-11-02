#!/usr/bin/env python3
"""Freeze the product and Framework source trees into private, isolated Git release candidates.

This never commits to the source repositories, changes their locks, or pushes.
A clean candidate and compatibility check are build inputs, not release approval.
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import tempfile
import uuid

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "common"))
from build_support import (check_product_compatibility,
                                 validate_committed_product_sources)

NAMES = {'product': 'powercommscada', 'framework': 'powercommframework'}
DIGESTS = {'forwardContractSha256', 'sharedWebSha256', 'sharedChannelUiSha256',
           'sharedPointUiSha256', 'sharedBindingUiSha256'}


def environment():
    env = {key: value for key, value in os.environ.items()
           if not key.startswith('GIT_')}
    env.update(GIT_OPTIONAL_LOCKS='0', GIT_TERMINAL_PROMPT='0', PYTHONDONTWRITEBYTECODE='1')
    return env


def git(directory: Path | None, *args, data=None, env=None):
    command = ['git', '-c', 'core.hooksPath=/dev/null', '-c', 'core.fsmonitor=false',
               '-c', 'core.autocrlf=false', '-c', 'core.filemode=true']
    if directory is not None:
        command.extend(['-C', str(directory)])
    return subprocess.check_output([*command, *args], input=data, env=env or environment(), stderr=subprocess.PIPE)


def digest(data: bytes):
    return hashlib.sha256(data).hexdigest()


def json_bytes(value):
    return (json.dumps(value, ensure_ascii=True, sort_keys=True, indent=2) + '\n').encode()


def safe_relative(raw: bytes):
    path = Path(os.fsdecode(raw))
    if path.is_absolute() or not path.parts or any(part in ('.', '..', '.git') for part in path.parts):
        raise ValueError('Unsafe Git source path')
    return path


def read_regular(root: Path, relative: Path):
    """Do not follow links in a file or any of its directory components."""
    parent = os.open(root, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        for part in relative.parts[:-1]:
            child = os.open(part, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=parent)
            os.close(parent); parent = child
        fd = os.open(relative.name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=parent)
        try:
            before = os.fstat(fd)
            if not stat.S_ISREG(before.st_mode):
                raise ValueError(f'Source requires regular files: {relative}')
            chunks = []
            while True:
                chunk = os.read(fd, 1024 * 1024)
                if not chunk:
                    break
                chunks.append(chunk)
            after = os.fstat(fd)
            identity = lambda info: (info.st_dev, info.st_ino, info.st_mode, info.st_size,
                                     info.st_mtime_ns, info.st_ctime_ns)
            if identity(before) != identity(after):
                raise ValueError(f'Source changed while reading: {relative}')
            return b''.join(chunks), identity(after)
        finally:
            os.close(fd)
    except OSError as error:
        if isinstance(error, FileNotFoundError):
            raise
        raise ValueError(f'Source requires regular files without symlinks: {relative}') from error
    finally:
        os.close(parent)


@dataclass
class Snapshot:
    head: str
    index_sha256: str
    status: bytes
    files: dict
    identities: dict
    deleted: list

    def evidence(self):
        content = {'revision': self.head, 'indexSha256': self.index_sha256,
                   'statusSha256': digest(self.status), 'files': self.files, 'deleted': self.deleted}
        return {**content, 'dirty': bool(self.status), 'fingerprintSha256': digest(json_bytes(content))}


def capture(directory: Path):
    head = git(directory, 'rev-parse', '--verify', 'HEAD^{commit}').decode().strip()
    index = git(directory, 'ls-files', '--stage', '-z')
    tracked = set()
    for item in index.split(b'\0'):
        if not item:
            continue
        metadata, name = item.split(b'\t', 1)
        mode, _, stage = metadata.split()
        safe_relative(name)
        if stage != b'0':
            raise ValueError('Unmerged Git index cannot be frozen')
        if mode not in (b'100644', b'100755'):
            raise ValueError('Source symlinks and submodules cannot be frozen')
        tracked.add(name)
    others = set(filter(None, git(directory, 'ls-files', '--others', '--exclude-standard', '-z').split(b'\0')))
    files, identities = {}, {}
    for name in sorted(tracked | others):
        relative = safe_relative(name)
        try:
            data, identity = read_regular(directory, relative)
        except FileNotFoundError:
            if name in tracked:
                continue
            raise ValueError(f'Source changed during enumeration: {relative}') from None
        files[relative.as_posix()] = {'sha256': digest(data), 'bytes': len(data),
                                     'executable': bool(identity[2] & 0o111)}
        identities[relative.as_posix()] = identity
    original = git(directory, 'ls-tree', '-r', '--name-only', '-z', head).split(b'\0')
    deleted = sorted(os.fsdecode(name) for name in original if name and os.fsdecode(name) not in files)
    status = git(directory, 'status', '--porcelain=v1', '--untracked-files=all', '-z')
    return Snapshot(head, digest(index), status, files, identities, deleted)


def copy_tree(source: Path, checkout: Path, snapshot: Snapshot):
    for name, expected in snapshot.files.items():
        data, identity = read_regular(source, Path(name))
        if identity != snapshot.identities[name] or digest(data) != expected['sha256']:
            raise ValueError(f'Source changed during freeze: {name}')
        target = checkout / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        target.chmod(0o755 if expected['executable'] else 0o644)


def commit(checkout: Path, message: str, at: str):
    git(checkout, 'read-tree', '--empty')
    entries = bytearray()
    for name in sorted(checkout.rglob('*')):
        relative = name.relative_to(checkout)
        if '.git' in relative.parts:
            continue
        if name.is_symlink():
            raise ValueError('Candidate contains a symlink')
        if not name.is_file():
            continue
        raw, identity = read_regular(checkout, relative)
        blob = git(checkout, 'hash-object', '-w', '--no-filters', '--stdin', data=raw).strip()
        mode = b'100755' if identity[2] & 0o111 else b'100644'
        entries.extend(mode + b' ' + blob + b'\t' + os.fsencode(relative) + b'\0')
    git(checkout, 'update-index', '-z', '--index-info', data=bytes(entries))
    env = environment()
    env.update(GIT_AUTHOR_DATE=at, GIT_COMMITTER_DATE=at)
    git(checkout, '-c', 'user.name=PowerComm Candidate Freezer',
        '-c', 'user.email=candidate@powercomm.invalid', '-c', 'commit.gpgsign=false',
        'commit', '--allow-empty', '-qm', message, env=env)
    if git(checkout, 'status', '--porcelain=v1', '--untracked-files=all', '-z'):
        raise ValueError('Candidate is dirty after commit; Git filters or attributes may transform source bytes')
    return git(checkout, 'rev-parse', 'HEAD').decode().strip()


def clone(source: Path, target: Path, snapshot: Snapshot, branch: str):
    git(None, '-c', 'protocol.allow=never', '-c', 'protocol.file.allow=always',
        'clone', '--no-hardlinks', '--dissociate', '--no-checkout', '--no-tags', '--', str(source), str(target))
    git(target, 'remote', 'remove', 'origin')
    git(target, 'branch', branch, snapshot.head)
    git(target, 'symbolic-ref', 'HEAD', 'refs/heads/' + branch)
    copy_tree(source, target, snapshot)


def freeze(directories: dict[str, Path], destination: Path, branch: str | None = None):
    if set(directories) != set(NAMES):
        raise ValueError('Exactly product and framework sources are required')
    sources = {name: Path(os.path.abspath(path)) for name, path in directories.items()}
    if len(set(sources.values())) != 2 or any(path.is_symlink() for path in sources.values()):
        raise ValueError('Sources must be two distinct regular Git worktrees without symlinks')
    for path in sources.values():
        if Path(git(path, 'rev-parse', '--show-toplevel').decode().strip()).resolve() != path.resolve():
            raise ValueError('Source must be a Git worktree root')
    destination = Path(os.path.abspath(destination))
    if os.path.lexists(destination) and (destination.is_symlink() or not destination.is_dir() or any(destination.iterdir())):
        raise ValueError('Candidate output must be new or an empty directory')
    for source in sources.values():
        if destination == source:
            raise ValueError('Candidate cannot replace a source worktree')
        if destination.is_relative_to(source):
            ignored = subprocess.run(['git', '-C', str(source), 'check-ignore', '-q', '--', str(destination)], env=environment())
            if ignored.returncode != 0:
                raise ValueError('An output within source must be in a Git-ignored build directory')
    branch = branch or 'codex/release-candidate-' + uuid.uuid4().hex[:12]
    if not branch.startswith('codex/'):
        raise ValueError('Candidate branch must start with codex/')
    git(None, 'check-ref-format', '--branch', branch)
    snapshots = {name: capture(path) for name, path in sources.items()}
    destination.parent.mkdir(parents=True, exist_ok=True)
    at = datetime.now(timezone.utc).isoformat(timespec='seconds')
    with tempfile.TemporaryDirectory(prefix='.freeze-', dir=destination.parent) as temporary:
        staging = Path(temporary)
        candidates = {name: staging / folder for name, folder in NAMES.items()}
        commits = {}
        for name in ('framework', 'product'):
            clone(sources[name], candidates[name], snapshots[name], branch)
            if name == 'framework':
                commits[name] = commit(candidates[name], 'Freeze private review candidate from current source', at)
        product, framework = candidates['product'], candidates['framework']
        lock_path = product / 'packaging/dependencies/dependencies.lock.json'
        original_lock = lock_path.read_bytes()
        lock = json.loads(original_lock)
        selection = lock.get('compatibility')
        if not isinstance(selection, dict):
            raise ValueError('Dependency lock has no compatibility selection')
        lock.update(frameworkRevision=commits['framework'])
        lock.pop('scadaRevision', None)
        # A private freeze never elevates a development snapshot to release approval.
        lock['releaseBaseline'] = 'development-candidate'
        checker = product / 'contracts/compatibility/verify_compatibility.py'
        digests = json.loads(subprocess.check_output([sys.executable, str(checker), '--scada-dir', str(product), '--print-digests'],
                                                    env=environment(), stderr=subprocess.PIPE))
        if set(digests) != DIGESTS or any(not isinstance(value, str) or not re.fullmatch('[a-f0-9]{64}', value) for value in digests.values()):
            raise ValueError('Compatibility checker returned incomplete or invalid digests')
        selection.update(digests)
        lock_path.write_bytes(json_bytes(lock))
        compatibility = check_product_compatibility(product, framework)
        commits['product'] = commit(product, 'Freeze private review candidate and exact Framework lock', at)
        validate_committed_product_sources(product)
        # Hash raw committed blobs too: a clean status alone may hide Git conversions.
        for name, checkout in candidates.items():
            expected = dict(snapshots[name].files)
            if name == 'product':
                data = lock_path.read_bytes()
                expected['packaging/dependencies/dependencies.lock.json'] = {**expected['packaging/dependencies/dependencies.lock.json'], 'sha256': digest(data), 'bytes': len(data)}
            actual = capture(checkout)
            if actual.files != expected or actual.status:
                raise ValueError(f'Candidate source bytes differ from frozen input: {name}')
            for path, evidence in actual.files.items():
                raw = git(checkout, 'show', 'HEAD:' + path)
                if digest(raw) != evidence['sha256']:
                    raise ValueError(f'Committed candidate bytes differ: {name}/{path}')
        manifest = {'schemaVersion': 1, 'candidateOnly': True, 'releaseApproved': False,
                    'createdAt': at, 'branch': branch, 'sources': {},
                    'dependencyLock': {'originalSha256': digest(original_lock), 'sha256': digest(lock_path.read_bytes()),
                                       'frameworkRevision': commits['framework'], 'releaseBaseline': lock['releaseBaseline'], 'digests': digests},
                    'validation': {'cleanGit': True, 'committedProductSources': True, 'compatibility': compatibility}}
        bundles = staging / '.source'; bundles.mkdir()
        for name, checkout in candidates.items():
            bundle = bundles / (name + '.bundle')
            git(checkout, 'bundle', 'create', str(bundle), 'HEAD')
            git(checkout, 'bundle', 'verify', str(bundle))
            listed = git(None, 'bundle', 'list-heads', str(bundle)).decode().split()
            if listed != [commits[name], 'HEAD']:
                raise ValueError('Candidate bundle HEAD does not match frozen commit')
            bundle.chmod(0o600)
            manifest['sources'][name] = {'originalPath': str(sources[name]), 'original': snapshots[name].evidence(),
                                         'candidateCommit': commits[name], 'checkout': NAMES[name],
                                         'bundle': '.source/' + bundle.name, 'bundleSha256': digest(bundle.read_bytes())}
        if any(capture(sources[name]) != snapshots[name] for name in sources):
            raise ValueError('Source changed during freeze; no candidate published')
        manifest_bytes = json_bytes(manifest)
        (staging / 'release-candidate.json').write_bytes(manifest_bytes)
        (staging / 'release-candidate.json.sha256').write_text(digest(manifest_bytes) + '  release-candidate.json\n')
        os.rename(staging, destination)
    return {'output': str(destination), 'candidateOnly': True, 'releaseApproved': False,
            'manifestSha256': digest(manifest_bytes), 'commits': commits, 'branch': branch}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    root = Path(__file__).resolve().parents[2]
    parser.add_argument('--product-dir', type=Path, default=root)
    parser.add_argument('--framework-dir', type=Path, default=root.parent / 'powercommframework')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--branch')
    args = parser.parse_args()
    result = freeze({'product': args.product_dir, 'framework': args.framework_dir}, args.output, args.branch)
    print(json.dumps(result, ensure_ascii=False, sort_keys=True))


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        print(f'Candidate freeze failed: {error}', file=sys.stderr)
        sys.exit(1)
