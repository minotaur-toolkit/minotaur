#!/usr/bin/env python3
"""Check both successful synthesis and rejection of an unsound NaN rewrite."""

from pathlib import Path
import subprocess
import sys


def main():
    tool = Path(sys.argv[1]).resolve()
    tests = (
        ("maxnum-snan.constsyn.ll", 0, "Transformation seems to be correct!"),
        ("maxnum-snan-invalid.constsyn.ll", 1,
         "constant synthesis model did not survive concrete re-verification"),
    )
    for name, expected_status, expected_message in tests:
        result = subprocess.run(
            [str(tool), "-smt-to=10000", str(Path(__file__).with_name(name))],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            timeout=60,
        )
        # Both cases must reach final verification with a synthesized model.
        # An early UNSAT, timeout or crash must not pass the rejection test.
        if (result.returncode != expected_status or
                ";result\n" not in result.stdout or
                expected_message not in result.stdout):
            print(f"FAIL: {name} (exit {result.returncode})")
            print(result.stdout)
            return 1
        print(f"PASS: {name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
