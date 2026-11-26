#!/usr/bin/env python3
"""Install a fresh PowerCommSCADA instance; reinstall erases its entire directory."""
from pathlib import Path
import sys

sys.dont_write_bytecode = True
base = Path(__file__).resolve().parents[2]
source = base / "packaging/product"
if not source.is_dir():
    source = base / "share/powercomm/product"
sys.path.insert(0, str(source))
from installer import main

if __name__ == "__main__":
    sys.exit(main())
