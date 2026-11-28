"""Provision the auxiliary PDF worker from verified, offline Python wheels."""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import platform
import re
import resource
import shutil
import subprocess
import sys
import tempfile
import venv

sys.dont_write_bytecode = True
import runtime
import pdf_permissions

PAYLOAD = Path('share/powercomm/pdf')
WORKER = Path('share/powercommscada/import/pdf_structure_worker.py')
MARKER = '.powercomm-pdf.json'
MINIMAL_PDF = (b'%PDF-1.4\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n'
               b'2 0 obj<</Type/Pages/Kids[3 0 R]/Count 1>>endobj\n'
               b'3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 300 200]>>endobj\n'
               b'trailer<</Root 1 0 R>>\n%%EOF\n')


def digest(path: Path) -> str:
    value = hashlib.sha256()
    with path.open('rb') as source:
        for block in iter(lambda: source.read(1024 * 1024), b''):
            value.update(block)
    return value.hexdigest()


def python_identity() -> dict:
    return {'implementation': sys.implementation.name,
            'python': f'{sys.version_info.major}.{sys.version_info.minor}',
            'machine': platform.machine()}


def collect_payload(root: Path, build: Path, materialize) -> None:
    """Build-time download only; installed instances never use a package index."""
    lock = root / 'packaging/dependencies/pdf-ocr.lock.txt'
    key = digest(lock) + '-' + sys.implementation.cache_tag + '-' + platform.machine()
    supplied = os.environ.get('POWERCOMM_PDF_WHEELHOUSE')
    wheels = Path(supplied).resolve() if supplied else build / 'pdf-wheels' / key
    if not supplied and not (wheels / '.complete').is_file():
        tools = build / 'pdf-build-tools'
        pip = [sys.executable, '-m', 'pip']
        result = subprocess.run([*pip, '--version'], capture_output=True, text=True)
        if result.returncode:
            uv = shutil.which('uv')
            if not uv:
                raise ValueError('PDF 打包需要 pip，或指定 POWERCOMM_PDF_WHEELHOUSE 离线依赖目录')
            if not (tools / 'bin/python').is_file():
                subprocess.run([uv, 'venv', '--python', sys.executable, '--seed', str(tools)], check=True)
            pip = [str(tools / 'bin/python'), '-m', 'pip']
        wheels.mkdir(parents=True, exist_ok=True)
        subprocess.run([*pip, 'download', '--only-binary=:all:', '--dest', str(wheels),
                        '--requirement', str(lock)], check=True)
        (wheels / '.complete').write_text(key)
    items = sorted(wheels.glob('*.whl'))
    if not items or len(items) > 64 or not any(p.name.startswith('pip-') for p in items):
        raise ValueError('PDF 离线依赖目录不完整，须包含锁定依赖及 pip wheel')
    metadata = {'schemaVersion': 1, **python_identity(), 'requirementsSha256': digest(lock),
                'wheels': {p.name: digest(p) for p in items}}
    metadata_path = build / 'pdf-wheels.json'
    metadata_path.write_text(json.dumps(metadata, sort_keys=True, indent=2) + '\n')
    materialize(lock, str(PAYLOAD / 'requirements.lock'), 'Scada')
    materialize(metadata_path, str(PAYLOAD / 'wheels.json'), 'Scada')
    for item in items:
        materialize(item, str(PAYLOAD / 'wheels' / item.name), 'Scada')


def payload(release: Path) -> tuple[dict, str]:
    base = release / PAYLOAD
    try:
        metadata = runtime.load_json_object(base / 'wheels.json')
        if metadata.get('schemaVersion') != 1:
            raise ValueError('PDF 离线依赖格式不支持')
        if any(metadata.get(k) != v for k, v in python_identity().items()):
            raise ValueError('PDF 离线运行包与当前 Python 版本或机器架构不匹配')
        if digest(base / 'requirements.lock') != metadata.get('requirementsSha256'):
            raise ValueError('PDF 依赖锁摘要不匹配')
        items = metadata.get('wheels')
        if not isinstance(items, dict) or not 1 <= len(items) <= 64:
            raise ValueError('PDF 离线依赖清单无效')
        actual = {p.name for p in (base / 'wheels').iterdir()}
        if actual != set(items) or not any(name.startswith('pip-') for name in items):
            raise ValueError('PDF 离线依赖清单不完整')
        for name, sha in items.items():
            if (not re.fullmatch(r'[A-Za-z0-9_.+-]+\.whl', name) or not isinstance(sha, str)
                    or not re.fullmatch(r'[a-f0-9]{64}', sha)):
                raise ValueError('PDF 离线依赖路径或摘要无效')
            item = base / 'wheels' / name
            if item.is_symlink() or digest(item) != sha:
                raise ValueError('PDF 离线依赖文件摘要不匹配')
        if not (release / WORKER).is_file():
            raise ValueError('交付包缺少 PDF 解析脚本')
        return metadata, digest(base / 'wheels.json')
    except OSError as error:
        raise ValueError('交付包缺少 PDF 离线运行依赖，请使用新版完整包') from error


def environment_variables() -> dict:
    return {'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8', 'HOME': '/work',
            'OPENBLAS_NUM_THREADS': '1', 'OMP_NUM_THREADS': '1', 'MKL_NUM_THREADS': '1'}


def sandbox_arguments(environment: Path, worker: Path, work: Path) -> list[str]:
    interpreter = (environment / 'bin/python').resolve(strict=True)
    arguments = ['--unshare-all', '--die-with-parent', '--ro-bind', '/usr', '/usr',
                 '--ro-bind-try', '/bin', '/bin', '--ro-bind-try', '/lib', '/lib',
                 '--ro-bind-try', '/lib64', '/lib64', '--ro-bind-try', '/etc/ld.so.cache', '/etc/ld.so.cache',
                 '--ro-bind', str(environment), '/runtime', '--ro-bind', str(worker), '/worker.py',
                 '--proc', '/proc', '--dev', '/dev', '--tmpfs', '/tmp', '--dir', '/work',
                 '--bind', str(work), '/work', '--chdir', '/work']
    if not interpreter.is_relative_to('/usr'):
        base = interpreter.parent.parent
        if base == Path('/'):
            raise ValueError('PDF Python 基础环境路径无效')
        arguments += ['--ro-bind', str(base), str(base)]
    return arguments


def worker_limits():
    for kind, limit in ((resource.RLIMIT_AS, 3 * 1024**3), (resource.RLIMIT_CPU, 180),
                        (resource.RLIMIT_FSIZE, 8 * 1024**2), (resource.RLIMIT_NOFILE, 64),
                        (resource.RLIMIT_CORE, 0)):
        resource.setrlimit(kind, (limit, limit))


def check_environment(release: Path, environment: Path) -> dict:
    """Exercise OCR models and the actual worker under the production boundary."""
    sandbox = shutil.which('bwrap')
    if sys.platform != 'linux' or not sandbox:
        raise ValueError('辅控 PDF 导入需要 Linux bubblewrap 隔离宿主')
    worker = (release / WORKER).resolve(strict=True)
    probe = ("import json,importlib.metadata as m,pymupdf,numpy,onnxruntime;"
             "from rapidocr_onnxruntime import RapidOCR;"
             "RapidOCR(intra_op_num_threads=1,inter_op_num_threads=1);"
             "print(json.dumps({n:m.version(n) for n in ['pymupdf','rapidocr-onnxruntime','onnxruntime']}))")
    with tempfile.TemporaryDirectory(prefix='powercomm-pdf-check-') as temporary:
        work = Path(temporary)
        arguments = sandbox_arguments(environment, worker, work)
        def run(tail):
            result = subprocess.run([sandbox, *arguments, '--', '/runtime/bin/python', '-B', '-I', *tail],
                                    env=environment_variables(), capture_output=True, text=True,
                                    timeout=190, start_new_session=True, preexec_fn=worker_limits)
            if result.returncode:
                raise ValueError('PDF 隔离解析自检失败，请核对 Python 依赖、OCR 模型及用户命名空间')
            return result.stdout
        try:
            versions = json.loads(run(['-c', probe]).splitlines()[-1])
            (work / 'source.pdf').write_bytes(MINIMAL_PDF)
            run(['/worker.py', '/work/source.pdf', '/work/result.json'])
            document = runtime.load_json_object(work / 'result.json')
            if document.get('schemaVersion') != 1 or document.get('pageCount') != 1:
                raise ValueError('PDF 解析自检未返回有效文档')
        except (OSError, subprocess.SubprocessError, IndexError, json.JSONDecodeError) as error:
            raise ValueError('PDF 隔离解析自检未完成') from error
    return {'versions': versions, 'sandbox': str(Path(sandbox).resolve()), 'pageCount': 1}


def prepare(release: Path, environment: Path) -> Path:
    """Prepare before erasing any old instance; no network and no global pip."""
    metadata, sha = payload(release)
    if sys.platform != 'linux' or not shutil.which('bwrap'):
        raise ValueError('辅控 PDF 导入需要 Linux bubblewrap 隔离宿主，尚未清理旧实例')
    environment = environment.absolute()
    if environment.exists() or environment.is_symlink():
        raise ValueError('PDF 私有环境目标已存在')
    environment.mkdir(mode=0o700, parents=True)
    try:
        venv.EnvBuilder(with_pip=False, symlinks=True).create(environment)
        pip_wheel = next(name for name in metadata['wheels'] if name.startswith('pip-'))
        base = release / PAYLOAD
        bootstrap = "import runpy,sys;sys.path.insert(0,sys.argv.pop(1));runpy.run_module('pip',run_name='__main__')"
        result = subprocess.run([str(environment / 'bin/python'), '-B', '-I', '-c', bootstrap,
                                 str(base / 'wheels' / pip_wheel), '--isolated', '--disable-pip-version-check',
                                 'install', '--no-index', '--no-cache-dir', '--no-deps', '--no-compile',
                                 '--find-links', str(base / 'wheels'), '--requirement', str(base / 'requirements.lock')],
                                env=environment_variables(), capture_output=True, text=True, timeout=240)
        if result.returncode:
            raise ValueError('PDF 离线依赖安装失败，尚未启用解析服务')
        checked = check_environment(release, environment)
        runtime.atomic_json(environment / MARKER, {'schemaVersion': 1, 'payloadSha256': sha,
                                                 **python_identity(), **checked})
        return environment
    except BaseException:
        shutil.rmtree(environment)
        raise


def check_user_service_environment(release: Path, environment: Path) -> dict:
    # A desktop app may have a userns permit that the user service does not.
    # Exercise the manager's actual launch context before deleting old data.
    result = subprocess.run(['systemd-run', '--user', '--quiet', '--wait', '--pipe', '--collect',
                             sys.executable, '-B', str(release / 'share/powercomm/product/pdf_runtime.py'),
                             '--check', str(release), str(environment)],
                            capture_output=True, text=True, timeout=240)
    if result.returncode:
        raise ValueError('PDF 用户服务隔离预检失败，尚未清理旧实例；请核对 bubblewrap 的 AppArmor 授权')
    try:
        proof = json.loads(result.stdout.splitlines()[-1])
    except (IndexError, json.JSONDecodeError) as error:
        raise ValueError('PDF 用户服务隔离预检回执无效，尚未清理旧实例') from error
    if (not isinstance(proof, dict) or proof.get('pageCount') != 1
            or not isinstance(proof.get('versions'), dict) or not isinstance(proof.get('sandbox'), str)
            or not Path(proof['sandbox']).is_absolute()):
        raise ValueError('PDF 用户服务隔离预检回执无效，尚未清理旧实例')
    return proof


def configure(record: dict, release: Path, *, prepared: Path | None = None) -> dict | None:
    if record.get('scenario') != 'auxiliary':
        return None
    _, sha = payload(release)
    pdf_permissions.prepare(release / 'share/powercomm/product/pdf_permissions.py')
    parent = Path(record['configDir']) / 'scada'
    environment = parent / ('pdf-runtime-' + sha[:16])
    created = False
    if environment.is_symlink():
        raise ValueError('PDF 私有环境不能是符号链接')
    if environment.exists():
        marker = runtime.load_json_object(environment / MARKER)
        if marker.get('payloadSha256') != sha:
            raise ValueError('PDF 私有环境来源无法核验')
    elif prepared is not None:
        marker = runtime.load_json_object(prepared / MARKER)
        if marker.get('payloadSha256') != sha:
            raise ValueError('PDF 预检环境与交付包不一致')
        shutil.move(str(prepared), str(environment))
        created = True
    else:
        prepare(release, environment)
        created = True
    try:
        checked = check_environment(release, environment)
        settings = runtime.load_json_object(Path(record['configRefs']['scada']))
        enabled = {'enabled': True, 'pythonEnvironmentPath': str(environment),
                   'workerPath': str(release / WORKER), 'bubblewrapPath': checked['sandbox']}
        settings['pdfImport'] = enabled
        runtime.atomic_json(Path(record['configRefs']['scada']), settings)
        return enabled
    except BaseException:
        if created:
            shutil.rmtree(environment)
        raise


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', nargs=2, type=Path, metavar=('RELEASE', 'ENVIRONMENT'), required=True)
    arguments = parser.parse_args()
    print(json.dumps(check_environment(*arguments.check)))
