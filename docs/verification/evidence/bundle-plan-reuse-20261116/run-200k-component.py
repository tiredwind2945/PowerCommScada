#!/usr/bin/env python3
"""Run the isolated 200k/200k component test with a host-memory stop guard."""
import os
import signal
import subprocess
import time
from pathlib import Path

root = Path(__file__).resolve().parents[4]
log_path = Path(__file__).with_name('component-200k.log')
minimum_kib = 2 * 1024 * 1024

def available():
    for line in Path('/proc/meminfo').read_text().splitlines():
        if line.startswith('MemAvailable:'):
            return int(line.split()[1])
    raise RuntimeError('MemAvailable unavailable')

initial = available()
if initial < 5 * 1024 * 1024:
    raise SystemExit(f'Insufficient free memory to start: {initial} KiB')
env = os.environ.copy()
env['POWERCOMMSCADA_TEST_EXTENDED_POINTS'] = '200000'
env['QTEST_FUNCTION_TIMEOUT'] = '900000'
command = [str(root / '.build/linux/tests/unit/powercommscada_unit_runtime_bundle'),
           'unifiedOutputAcrossBlocksAndInputOnlyProjection']
started = time.monotonic()
minimum = initial
with log_path.open('w') as log:
    print(f'initial_available_kib={initial} stop_below_kib={minimum_kib}', file=log, flush=True)
    process = subprocess.Popen(command, cwd=root, env=env, stdout=log, stderr=subprocess.STDOUT,
                               start_new_session=True)
    reason = ''
    while process.poll() is None:
        current = available()
        minimum = min(minimum, current)
        if current < minimum_kib or time.monotonic() - started > 900:
            reason = 'memory_guard' if current < minimum_kib else 'time_guard'
            os.killpg(process.pid, signal.SIGTERM)
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGKILL)
            break
        time.sleep(0.5)
    code = process.wait()
    print(f'exit_code={code} guard={reason or "none"} minimum_available_kib={minimum} elapsed_s={time.monotonic()-started:.1f}', file=log, flush=True)
raise SystemExit(0 if code == 0 and not reason else 1)
