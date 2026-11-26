#!/usr/bin/env python3
"""Create or run a local SQLite instance; no database or MySQL preflight."""
import argparse
import os
from pathlib import Path
import subprocess


def command(binary, directory, origin, port, *, business, scada_config=None, scada_secrets=None, managed_forward_config=None):
    result = [str(binary), '--instance', '--business', business, '--data-dir', str(directory), '--origin', origin, '--port', str(port)]
    if scada_config:
        result += ['--scada-config', str(scada_config)]
    if scada_secrets:
        result += ['--scada-secrets', str(scada_secrets)]
    if managed_forward_config:
        result += ['--managed-forward-config', str(managed_forward_config)]
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['init', 'run'])
    parser.add_argument('--binary', type=Path, required=True)
    parser.add_argument('--data-dir', type=Path, required=True)
    parser.add_argument('--origin', required=True)
    parser.add_argument('--port', type=int, default=8000)
    parser.add_argument('--business', choices=['forward','auxiliary','central'], required=True)
    parser.add_argument('--scada-config', type=Path)
    parser.add_argument('--scada-secrets', type=Path)
    parser.add_argument('--managed-forward-config', type=Path)
    args = parser.parse_args()
    if not args.binary.is_absolute() or not args.data_dir.is_absolute() or not 1 <= args.port <= 65535:
        parser.error('absolute binary/data paths and a valid port are required')
    if args.action == 'init':
        # Never silently recreate an existing installation after state loss.
        args.data_dir.mkdir(mode=0o700, exist_ok=False)
    argv = command(args.binary, args.data_dir, args.origin, args.port, business=args.business,
                   scada_config=args.scada_config, scada_secrets=args.scada_secrets, managed_forward_config=args.managed_forward_config)
    if args.action == 'init':
        subprocess.run([*argv, '--initialize-instance', '--initialize-only'], check=True)
    else:
        os.execv(str(args.binary), argv)


if __name__ == '__main__':
    main()
