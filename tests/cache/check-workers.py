#!/usr/bin/env python3
"""Exercise pending entries and real child exit statuses without a Redis server."""

import contextlib
import importlib.machinery
import importlib.util
import io
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    script = Path(sys.argv[1]).resolve()
    sys.argv = [str(script), "-n", "2"]
    loader = importlib.machinery.SourceFileLoader("cache_infer_test", str(script))
    spec = importlib.util.spec_from_loader(loader.name, loader)
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    loader.exec_module(module)

    entries = {
        "success": {"rewrite": "<pending>", "version": module.CACHE_VERSION},
        "failure": {"version": "old"},
        "timeout": {},
        "processed": {"rewrite": "<no-sol>", "version": module.CACHE_VERSION},
    }

    class Cache:
        def ping(self):
            return "PONG"

        def keys(self, _pattern):
            return list(entries)

        def hmget(self, key, *fields):
            return [entries[key].get(field) for field in fields]

        def hset(self, key, values):
            entries[key].update(values)

        def close(self):
            pass

    module.connect_redis = Cache
    with tempfile.TemporaryDirectory() as tmp:
        def launch(key):
            code = {"success": 0, "failure": 17, "timeout": 124}[key]
            path = Path(tmp, key)
            path.write_text(key)
            source = path.open("rb")
            output = Path(tmp, key + ".log").open("wb")
            proc = subprocess.Popen(
                [sys.executable, "-c", f"raise SystemExit({code})"],
                stdin=source, stdout=output, stderr=subprocess.STDOUT)
            return module.Worker(key, str(path), str(output.name), source, output, proc)

        module.launch_worker = launch
        captured = io.StringIO()
        with contextlib.redirect_stdout(captured):
            module.main()

    output = captured.getvalue()
    for expected in ("1 completed worker exits", "1 timed out worker exits",
                     "1 failed worker exits", "1 skipped already-processed"):
        assert expected in output, output
    assert entries["timeout"]["rewrite"] == "<timeout>"
    assert entries["timeout"]["version"] == module.CACHE_VERSION
    assert entries["processed"]["rewrite"] == "<no-sol>"
    result = subprocess.run([sys.executable, str(script), "-n", "0"],
                            capture_output=True, text=True)
    assert result.returncode == 2 and "at least 1" in result.stderr
    print("PASS: pending cuts, processed cuts, worker statuses and invalid concurrency")


if __name__ == "__main__":
    main()
