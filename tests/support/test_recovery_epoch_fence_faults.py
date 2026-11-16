#!/usr/bin/env python3
"""Linux-only standalone fsync fault injection for the local epoch primitive.

Run in a real uid/ownership environment with strace ptrace permission:
  python3 tests/support/test_recovery_epoch_fence_faults.py \
      .build/linux/tests/unit/powercommscada_unit_recovery_epoch_fence
This tests single injected fsync errors, not physical power loss, repeated
storage failures, or any production integration.
"""
import os
import pathlib
import subprocess
import sys
import tempfile


def run(*args):
    return subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)


def main():
    if len(sys.argv) != 2:
        raise SystemExit("expected epoch fence test binary")
    binary = str(pathlib.Path(sys.argv[1]).resolve(strict=True))
    with tempfile.TemporaryDirectory(prefix="epoch-faults-") as base:
        # Lock, pending marker, pending directory, epoch, rename directory,
        # and finally removal of the pending marker. No failed initialization
        # may admit a fresh process, and no retry may silently reprovision it.
        for number in range(1, 7):
            root = pathlib.Path(base) / ("provision-" + str(number))
            root.mkdir(mode=0o700)
            log = pathlib.Path(base) / ("provision-" + str(number) + ".log")
            result = run("strace", "-qq", "-e", "trace=fsync", "-e",
                         f"inject=fsync:error=EIO:when={number}", "-o", str(log),
                         binary, "--provision", str(root))
            assert result.returncode != 0, f"provision {number}: unexpected success"
            assert log.exists() and "EIO" in log.read_text(), f"provision {number}: injection not observed"
            assert run(binary, "--epoch", str(root)).returncode != 0, f"provision {number}: incomplete state accepted"
            assert run(binary, "--provision", str(root)).returncode != 0, f"provision {number}: unexpected automatic retry"
            if number >= 3:
                assert (root / "epoch.rotation.pending").exists(), f"provision {number}: missing interruption marker"
            print(f"provision fsync injection {number}: passed")
        for number in range(1, 6):
            root = pathlib.Path(base) / str(number)
            root.mkdir(mode=0o700)
            assert run(binary, "--provision", str(root)).returncode == 0
            old = run(binary, "--epoch", str(root))
            assert old.returncode == 0 and len(old.stdout) == 64
            log = pathlib.Path(base) / (str(number) + ".log")
            result = run("strace", "-qq", "-e", "trace=fsync", "-e",
                         f"inject=fsync:error=EIO:when={number}", "-o", str(log),
                         binary, "--rotate", str(root))
            assert result.returncode != 0, f"point {number}: unexpected successful rotation"
            assert log.exists() and "EIO" in log.read_text(), f"point {number}: injection not observed: {result.stderr!r}"
            observed = run(binary, "--epoch", str(root))
            if number < 5:
                assert (root / "epoch.rotation.pending").exists()
                assert observed.returncode != 0, f"point {number}: lease accepted with pending marker"
            else:
                assert not (root / "epoch.rotation.pending").exists()
                assert observed.returncode == 0 and observed.stdout != old.stdout, "durable new epoch not visible"
            print(f"fsync injection {number}: passed")
    print("five fault-injection cases passed")


if __name__ == "__main__":
    main()
