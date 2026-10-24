#!/usr/bin/env python3
"""Select the explicitly recorded supplemental copy of the existing test entry."""
import os
from pathlib import Path
import sys

original = Path(os.environ['POWERCOMM_TEMPLATE_CROSS_ORIGINAL']).resolve()
if len(sys.argv) != 3 or Path(sys.argv[1]).resolve() != original:
    raise SystemExit('Supplement wrapper accepts only the exact minimal-loop entry and fixture')
node = os.environ['POWERCOMM_TEMPLATE_CROSS_NODE']
script = os.environ['POWERCOMM_TEMPLATE_CROSS_SCRIPT']
os.execv(node, [node, script, sys.argv[2]])
