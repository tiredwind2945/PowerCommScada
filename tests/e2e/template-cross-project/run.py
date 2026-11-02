#!/usr/bin/env python3
"""Run the unchanged installed template chain plus explicitly recorded UI reuse."""

# Explicit test support paths; no production import depends on these modules.
import sys
from pathlib import Path
_test_root = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(_test_root / "tests/support"))
sys.path.insert(0, str(_test_root / "tests/acceptance"))
import argparse
from datetime import datetime, timezone
import difflib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / 'tests/acceptance'))
import run_unified_deployment as installed


def write_json(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + '\n')
    path.chmod(0o600)


def installed_program_hashes(report):
    return {item['path']: item['sha256']
        for item in report.get('cases', {}).get('template-lifecycle', {}).get('programs', {}).values()
        if item.get('role') == 'installed-product' and 'path' in item and 'sha256' in item}


def generate_harness(destination):
    destination.mkdir(mode=0o700)
    original = ROOT / 'tests/e2e/minimal_loop.cjs'
    text = original.read_text()
    supplement = HERE / 'cross-project.cjs'
    replacements = [
        ('"use strict";\n', '"use strict";\nrequire = require("node:module").createRequire(' + json.dumps(str(original)) + ');\n'),
        ('    await clickApi("#save-password-button", "/api/v1/auth/password", "POST");\n',
         '    await clickApi("#save-password-button", "/api/v1/auth/password", "POST");\n    await require(' + json.dumps(str(HERE / 'seed.cjs')) + ')();\n'),
        ('      if(projectTemplates)await projectTemplates.createDraft({page,context,origin,clickApi,until});\n',
         '      if(projectTemplates){await projectTemplates.createDraft({page,context,origin,clickApi,until});await require(' + json.dumps(str(supplement)) + ').exportSource({page,context,origin});}\n'),
        ('      await projectTemplates.verifyPublished({page,context,origin,until,control});\n',
         '      await projectTemplates.verifyPublished({page,context,origin,until,control});\n      await require(' + json.dumps(str(supplement)) + ').supplement({page,context,origin,until,control});\n'),
    ]
    generated = text
    for before, after in replacements:
        if generated.count(before) != 1:
            raise RuntimeError('Exact original harness insertion point changed; refuse to run')
        generated = generated.replace(before, after)
    output = destination / 'minimal_loop.cross.cjs'
    output.write_text(generated)
    output.chmod(0o600)
    delta = destination / 'minimal-loop-supplement.diff'
    delta.write_text(''.join(difflib.unified_diff(text.splitlines(True), generated.splitlines(True), fromfile=str(original), tofile=str(output))))
    delta.chmod(0o600)
    return original, output, {'sourcePath': str(original), 'sourceSha256': installed.sha256_file(original),
        'generatedPath': str(output), 'generatedSha256': installed.sha256_file(output),
        'diff': str(delta), 'diffSha256': installed.sha256_file(delta), 'exactInsertionPoints': len(replacements),
        'productResponsesAndStateMocked': False, 'existingTestSourcesModified': False}


class SupplementalAcceptance(installed.Acceptance):
    def __init__(self, args, supplemental_env, supplemental_inputs):
        super().__init__(args)
        self.supplemental_env = supplemental_env
        self.supplemental_inputs = supplemental_inputs

    def browser(self):
        self.report['acceptanceInputsSha256'].update({str(path.relative_to(ROOT)): installed.sha256_file(path)
            for path in self.supplemental_inputs})
        self.flush()
        super().browser()

    def command(self, label, command, **kwargs):
        if label == 'template-lifecycle-installed-loop':
            command = list(command) + ['--node', str(HERE / 'node-wrapper.py')]
            kwargs['env'] = {**kwargs.get('env', {}), **self.supplemental_env}
        return super().command(label, command, **kwargs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', type=Path, required=True)
    parser.add_argument('--build-dir', type=Path, default=ROOT / '.build/linux')
    parser.add_argument('--browser', default='/usr/bin/google-chrome')
    parser.add_argument('--output-dir', type=Path, required=True, help='New protected evidence directory; never overwrite a prior operation')
    args = parser.parse_args()
    args.package, args.build_dir, args.output_dir = args.package.resolve(), args.build_dir.resolve(), args.output_dir.resolve()
    if not args.package.is_file():
        parser.error('--package must identify an existing immutable candidate archive')
    wrapper = HERE / 'node-wrapper.py'
    if not wrapper.is_file() or not os.access(wrapper, os.X_OK):
        parser.error('The recorded node-wrapper.py must be an executable test entry')
    args.output_dir.mkdir(mode=0o700, parents=True, exist_ok=False)
    output = args.output_dir
    artifacts = output / 'supplemental-artifacts'
    artifacts.mkdir(mode=0o700)
    original, generated, transformation = generate_harness(output / 'harness')
    node = shutil.which('node')
    if not node:
        raise RuntimeError('A real Node executable is required')
    supplemental_env = {'POWERCOMM_TEMPLATE_CROSS_ORIGINAL': str(original),
        'POWERCOMM_TEMPLATE_CROSS_SCRIPT': str(generated), 'POWERCOMM_TEMPLATE_CROSS_NODE': node,
        'POWERCOMM_TEMPLATE_CROSS_OUTPUT': str(artifacts), 'POWERCOMM_TEMPLATE_CROSS_MYSQL': '/usr/bin/mysql'}
    inputs = [path for path in HERE.iterdir() if path.is_file()] + [original, generated, output / 'harness/minimal-loop-supplement.diff']
    before = {str(path): installed.sha256_file(path) for path in inputs}
    receipt = {'schemaVersion': 1, 'purpose': 'installed-template-cross-project-supplement', 'passed': False,
        'complete': False, 'cleanupCompleted': False, 'ephemeralDataAndSecretsDeleted': False,
        'acceptanceInputsUnchanged': False, 'inputsUnchanged': False,
        'startedAtUtc': datetime.now(timezone.utc).isoformat(), 'package': str(args.package),
        'packageSha256': installed.sha256_file(args.package), 'runnerReceipt': 'runner/result.json',
        'businessEvidence': 'supplemental-artifacts/supplement.json', 'exportedDefinition': 'supplemental-artifacts/exported-template.json',
        'generatedHarnessTransform': transformation, 'inputSha256Before': before}
    write_json(output / 'result.json', receipt)
    runner_args = argparse.Namespace(**{**vars(args), 'output_dir': output / 'runner', 'skip_browser': False,
        'cases': installed.parse_cases('template-lifecycle')})
    acceptance = SupplementalAcceptance(runner_args, supplemental_env, inputs)
    try:
        acceptance.run()
    except BaseException as error:
        acceptance.report['failure'] = str(error)
        acceptance.flush()
        receipt['failure'] = str(error)
    finally:
        acceptance.close()
    report = acceptance.report
    # Include the original acceptance sources, fixture binaries and archive in
    # the supplemental before/after map, preserving their original run hashes.
    for name, digest in report.get('acceptanceInputsSha256', {}).items():
        before.setdefault(str(ROOT / name), digest)
    for name, digest in report.get('acceptanceBinariesSha256', {}).items():
        before.setdefault(name, digest)
    before[str(args.package)] = receipt['packageSha256']
    after = {name: installed.sha256_file(Path(name)) if Path(name).is_file() else None for name in before}
    stable = before == after and report.get('acceptanceInputsUnchanged') is True
    receipt.update(inputSha256Before=before, inputSha256After=after, acceptanceInputsUnchanged=stable, inputsUnchanged=stable,
        sourceManifestSha256=report.get('sourceManifestSha256'), releaseEligible=report.get('releaseEligible'),
        cleanupCompleted=report.get('cleanupCompleted') is True,
        ephemeralDataAndSecretsDeleted=report.get('ephemeralDataAndSecretsDeleted') is True,
        installedProgramSha256=installed_program_hashes(report))
    supplement_path = artifacts / 'supplement.json'
    if supplement_path.is_file():
        supplement = json.loads(supplement_path.read_text())
        receipt['crossProjectReuse'] = supplement
    else:
        supplement = {}
    complete = (installed.result_exit_code(report, partial=True) == 0 and stable
        and receipt['cleanupCompleted'] and receipt['ephemeralDataAndSecretsDeleted']
        and supplement.get('complete') is True and supplement.get('sourceUnchanged') is True
        and supplement.get('draftOnly') is True and supplement.get('noAutomaticActivation') is True
        and not supplement.get('failure') and not receipt.get('failure'))
    receipt.update(passed=complete, complete=complete, completedAtUtc=datetime.now(timezone.utc).isoformat(),
        retainedFiles=[{'path': str(path.relative_to(output)), 'sha256': installed.sha256_file(path)}
            for path in sorted(output.rglob('*')) if path.is_file() and path != output / 'result.json'])
    write_json(output / 'result.json', receipt)
    print('Supplemental evidence: ' + str(output / 'result.json'))
    return 0 if complete else 1


if __name__ == '__main__':
    raise SystemExit(main())
