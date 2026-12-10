#!/usr/bin/env python3
"""Check extraction, inference and repeat extraction using a private Redis socket."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
from minotaur_redis import RedisClient


def main():
    opt, plugin, build = sys.argv[1:]
    redis = shutil.which("redis-server")
    assert redis, "redis-server must be installed to run the cache integration test"
    with tempfile.TemporaryDirectory(prefix="minotaur-cache-") as tmp:
        sock = str(Path(tmp, "cache.sock"))
        env = dict(os.environ, MINOTAUR_REDIS_SOCKET=sock,
                   MINOTAUR_CACHE_INFER_TIMEOUT_SEC="60")
        with Path(tmp, "redis.log").open("w") as log:
            server = subprocess.Popen(
                [redis, "--port", "0", "--unixsocket", sock, "--save", "",
                 "--appendonly", "no", "--dir", tmp], stdout=log,
                stderr=subprocess.STDOUT)
            client = None
            try:
                for _ in range(100):
                    if Path(sock).exists():
                        break
                    assert server.poll() is None, "private Redis exited early"
                    time.sleep(0.05)
                client = RedisClient(sock_path=sock)
                assert client.ping() == "PONG"
                ir = Path(tmp, "input.ll")
                ir.write_text("""define i8 @src(i8 %x) {
  %a = add i8 %x, 1
  %r = add i8 %a, 1
  ret i8 %r
}
""")
                extract = [opt, f"-load={plugin}", f"-load-pass-plugin={plugin}",
                           "-passes=minotaur", "-minotaur-no-infer",
                           f"-minotaur-redis-socket={sock}", "-disable-output", str(ir)]
                subprocess.run(extract, check=True, env=env, timeout=30)
                keys = client.keys("*")
                assert keys, "extraction did not queue any cuts"
                assert all(client.hgetall(k)["rewrite"] == "<pending>" for k in keys)
                result = subprocess.run(
                    [str(Path(build, "cache-infer")), "-unix", "-n", "2"],
                    check=True, env=env, text=True, capture_output=True, timeout=90)
                assert "0 failed worker exits" in result.stdout, result.stdout
                assert "0 timed out worker exits" in result.stdout, result.stdout
                processed = {k: client.hgetall(k) for k in keys}
                assert all(v["rewrite"] != "<pending>" for v in processed.values())
                subprocess.run(extract, check=True, env=env, timeout=30)
                assert processed == {k: client.hgetall(k) for k in keys}, \
                    "repeat extraction overwrote processed results"
                second = subprocess.run(
                    [str(Path(build, "cache-infer")), "-unix", "-n", "2"],
                    check=True, env=env, text=True, capture_output=True, timeout=30)
                assert "remaining expressions = 0" in second.stdout, second.stdout
                subprocess.run([str(Path(build, "cache-dump")), "-unix", "-dumpall"],
                               check=True, env=env, capture_output=True, timeout=30)
                print(f"PASS: {len(keys)} extracted cuts processed once and preserved")
            finally:
                if client:
                    client.close()
                server.terminate()
                server.wait(timeout=10)


if __name__ == "__main__":
    main()
