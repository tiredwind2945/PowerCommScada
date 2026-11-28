#!/usr/bin/env python3
"""Allow the PDF sandbox tool to create user namespaces on restricted Ubuntu."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

PROFILE = Path('/etc/apparmor.d/powercomm-pdf-bwrap')
ENABLED = Path('/sys/module/apparmor/parameters/enabled')
RESTRICTED = Path('/proc/sys/kernel/apparmor_restrict_unprivileged_userns')
RULES = b'''# PowerCommSCADA PDF sandbox; host user-namespace restrictions remain enabled.
abi <abi/4.0>,
include <tunables/global>

profile powercomm-pdf-bwrap /usr/bin/bwrap flags=(unconfined) {
  userns,
}
'''


def required(*, profile=PROFILE, enabled=ENABLED, restricted=RESTRICTED) -> bool:
    if (not enabled.is_file() or enabled.read_text().strip() != 'Y'
            or not restricted.is_file() or restricted.read_text().strip() != '1'):
        return False
    if profile.is_symlink() or profile.exists() and (
            not profile.is_file() or profile.read_bytes() != RULES
            or profile.stat().st_uid != 0 or profile.stat().st_nlink != 1 or profile.stat().st_mode & 0o022):
        raise ValueError('PDF AppArmor 专用配置已存在但无法核验，请由系统管理员检查')
    return not profile.is_file()


def grant(*, profile=PROFILE) -> None:
    if os.geteuid() != 0:
        raise ValueError('PDF 隔离工具系统授权需要管理员权限')
    if profile.is_symlink() or not profile.parent.is_dir() or profile.parent.is_symlink():
        raise ValueError('PDF AppArmor 配置路径无法核验')
    previous = profile.read_bytes() if profile.exists() else None
    if previous is not None and (previous != RULES or profile.stat().st_uid != 0
                                 or profile.stat().st_nlink != 1 or profile.stat().st_mode & 0o022):
        raise ValueError('保留已有 PDF AppArmor 配置，请由系统管理员检查')
    descriptor, name = tempfile.mkstemp(prefix='.powercomm-pdf-', dir=profile.parent)
    try:
        with os.fdopen(descriptor, 'wb') as stream:
            os.fchmod(stream.fileno(), 0o644)
            stream.write(RULES); stream.flush(); os.fsync(stream.fileno())
        os.replace(name, profile)
        try:
            subprocess.run(['/usr/sbin/apparmor_parser', '-r', '-T', str(profile)],
                           check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=30)
        except BaseException:
            if previous is None:
                profile.unlink(missing_ok=True)
            raise
    finally:
        Path(name).unlink(missing_ok=True)


def prepare(helper: Path) -> None:
    if not required():
        return
    print('正在准备 PDF 隔离工具的 AppArmor 系统授权…', flush=True)
    if os.geteuid() == 0:
        grant()
    else:
        try:
            subprocess.run(['sudo', *([] if sys.stdin.isatty() else ['-n']),
                            '/usr/bin/python3', str(helper)], check=True, timeout=120)
        except (OSError, subprocess.SubprocessError):
            raise ValueError('PDF 隔离工具系统授权未完成，尚未清理旧实例；请在终端完成安装权限授权后重试') from None
    if required():
        raise ValueError('PDF 隔离工具系统授权无法核验，尚未清理旧实例')


if __name__ == '__main__':
    try:
        grant()
    except (OSError, ValueError, subprocess.SubprocessError):
        print('PDF 隔离工具系统授权失败；已有系统策略保持。', file=sys.stderr)
        sys.exit(1)
