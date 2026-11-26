#!/usr/bin/env python3
"""Grant system mysqld access only to the chosen instance's private data tree."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

PROFILE = Path('/etc/apparmor.d/usr.sbin.mysqld')
LOCAL = Path('/etc/apparmor.d/local/usr.sbin.mysqld')
ENABLED = Path('/sys/module/apparmor/parameters/enabled')


def rules(root: Path) -> str:
    if (not root.is_absolute() or len(root.parts)<3 or '..' in root.parts
            or any(ord(character)<32 or ord(character)==127 for character in str(root))
            or any(character in str(root) for character in '*?[]{}^"\\')
            or any(path.is_symlink() for path in [root,*root.parents])):
        raise ValueError('数据库目录授权路径无效')
    directory = root / 'data/scada/mysql'
    return f'owner "{directory}/" r,\nowner "{directory}/**" rwk,\n'


def required(root: Path, *, profile=PROFILE, local=LOCAL, enabled=ENABLED) -> bool:
    expected = rules(root)
    if not profile.is_file() or not enabled.is_file() or enabled.read_text().strip()!='Y':
        return False
    text=profile.read_text()
    if '#include <local/usr.sbin.mysqld>' not in text:
        raise ValueError('MySQL AppArmor 配置没有本地目录授权入口，请由系统管理员检查')
    if root.is_relative_to('/tmp') and '#include <abstractions/user-tmp>' in text:
        return False
    return not (local.is_file() and expected in local.read_text())


def grant(root: Path, *, profile=PROFILE, local=LOCAL) -> None:
    if os.geteuid()!=0:
        raise ValueError('数据库目录授权需要系统管理员权限')
    text=rules(root)
    if (profile.is_symlink() or not profile.is_file() or local.is_symlink()
            or not local.parent.is_dir() or local.parent.is_symlink()):
        raise ValueError('MySQL AppArmor 配置路径无法核验')
    if '#include <local/usr.sbin.mysqld>' not in profile.read_text():
        raise ValueError('MySQL AppArmor 配置没有本地目录授权入口')
    previous=local.read_bytes() if local.exists() else None
    if previous is not None and text.encode() in previous:
        return
    if local.exists() and (local.stat().st_uid!=0 or local.stat().st_nlink!=1):
        raise ValueError('MySQL AppArmor 本地配置归属无效')
    def replace(content):
        descriptor,name=tempfile.mkstemp(prefix='.powercomm-mysql-',dir=local.parent)
        try:
            with os.fdopen(descriptor,'wb') as stream:
                os.fchmod(stream.fileno(),0o644)
                stream.write(content);stream.flush();os.fsync(stream.fileno())
            os.replace(name,local)
        finally:
            Path(name).unlink(missing_ok=True)
    replace((previous or b'')+b'\n# PowerCommSCADA instance database directory\n'+text.encode())
    try:
        subprocess.run(['/usr/sbin/apparmor_parser','-r','-T',str(profile)],check=True,
                       stdout=subprocess.DEVNULL,stderr=subprocess.PIPE,timeout=30)
    except BaseException:
        if previous is None:local.unlink(missing_ok=True)
        else:replace(previous)
        raise


def prepare(root: Path, helper: Path) -> None:
    if not required(root):
        return
    print('MySQL 需要系统管理员授权访问该实例的私有数据库目录；正在请求系统安装权限…',flush=True)
    if os.geteuid()==0:
        grant(root)
    else:
        command=['sudo',*([] if sys.stdin.isatty() else ['-n']),'/usr/bin/python3',str(helper),'--root',str(root)]
        try:
            subprocess.run(command,check=True,timeout=120)
        except (OSError,subprocess.SubprocessError):
            raise ValueError('系统数据库目录授权未完成，尚未清理旧实例；请在终端完成系统安装权限授权后重试') from None
    if required(root):
        raise ValueError('数据库目录授权未能核验，尚未清理旧实例')


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root',type=Path,required=True)
    args=parser.parse_args()
    try:grant(args.root)
    except (OSError,ValueError,subprocess.SubprocessError):
        print('实例数据库目录系统授权失败；MySQL 限制保持启用。',file=sys.stderr)
        return 1
    return 0


if __name__=='__main__':sys.exit(main())
