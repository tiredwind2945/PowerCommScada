#!/usr/bin/env python3
"""Install an extracted local-forward development candidate into new directories."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess


def absolute_new(value):
    path=Path(value)
    if not path.is_absolute() or '..' in path.parts or path.exists() or path.is_symlink():
        raise ValueError('path must be an absolute, new directory')
    if not path.parent.is_dir() or path.parent.resolve()!=path.parent:
        raise ValueError('parent must exist and contain no symlinks')
    return path


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prefix',required=True,help='new program directory')
    parser.add_argument('--data-dir',required=True,help='new private data directory')
    parser.add_argument('--origin',required=True,help='exact loopback entry Origin')
    parser.add_argument('--port',type=int,default=8000,help='internal HTTP port')
    args=parser.parse_args()
    source=Path(__file__).resolve().parent
    prefix=absolute_new(args.prefix); data=absolute_new(args.data_dir)
    if prefix==data or prefix in data.parents or data in prefix.parents:
        raise ValueError('program and data directories must be separate')
    manifest=json.loads((source/'manifest.json').read_text(encoding='utf-8'))
    if manifest.get('schemaVersion')!=1 or manifest.get('profile')!='forward-local' or manifest.get('releaseEligible') is not False:
        raise ValueError('unsupported development package manifest')
    expected=manifest.get('files')
    if not isinstance(expected,dict) or not expected:
        raise ValueError('invalid package file list')
    actual=set()
    for path in source.rglob('*'):
        if path.is_symlink(): raise ValueError('package may not contain symbolic links')
        if path.is_file() and path!=source/'manifest.json': actual.add(path.relative_to(source).as_posix())
        elif not path.is_dir() and not path.is_file(): raise ValueError('package contains a non-regular file')
    if actual!=set(expected): raise ValueError('package file list mismatch')
    for name,digest in expected.items():
        path=Path(name)
        if path.is_absolute() or '..' in path.parts or any(s in name.lower() for s in ('mysql','mariadb','migrate')):
            raise ValueError('invalid package entry')
        with (source/path).open('rb') as stream:
            digest_state=hashlib.sha256()
            for block in iter(lambda: stream.read(1024*1024),b''): digest_state.update(block)
            actual_digest=digest_state.hexdigest()
        if actual_digest!=digest: raise ValueError('package checksum mismatch')
    # Both destinations are required to be new. If a later copy fails, retain
    # the newly created directory for inspection; never delete unrelated files.
    prefix.mkdir(mode=0o755)
    for name in sorted(actual):
        target=prefix/name; target.parent.mkdir(parents=True,exist_ok=True)
        shutil.copy2(source/name,target,follow_symlinks=False)
    shutil.copy2(source/'manifest.json',prefix/'manifest.json')
    data.mkdir(mode=0o700)
    if stat.S_IMODE(data.stat().st_mode)!=0o700: raise ValueError('private data directory permissions invalid')
    env=dict(os.environ,LD_LIBRARY_PATH=str(prefix/'lib'))
    env.pop('QT_PLUGIN_PATH',None);env.pop('QT_QPA_PLATFORM_PLUGIN_PATH',None)
    subprocess.run([str(prefix/'bin/powercommscada-server'),'--instance','--initialize-instance','--initialize-only',
                    '--data-dir',str(data),'--origin',args.origin,'--port',str(args.port)],env=env,check=True)
    print(f'程序目录: {prefix}\n数据目录: {data}')
    print(f'运行: {prefix}/run.sh {data} {args.origin} {args.port}')


if __name__=='__main__':
    main()
