#!/usr/bin/env python3
"""Fail early if the configured compiler/MCA cost pipeline cannot run."""

from pathlib import Path
import subprocess
import sys

result = subprocess.run(
    [str(Path(sys.argv[1]).resolve()), str(Path(__file__).with_name("add.ll"))],
    capture_output=True,
    text=True,
    timeout=30,
)
cost = result.stdout.strip()
if result.returncode or not cost.isdecimal() or int(cost) <= 0:
    print("FAIL: native machine cost")
    print(result.stdout + result.stderr)
    sys.exit(1)
print(f"PASS: native machine cost ({cost} uOps)")
