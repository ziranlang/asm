"""Measure six full Voyager builds on Linux. Run with python3 benchmarks/voyager.py."""
import hashlib
import os
from pathlib import Path
from statistics import median
import subprocess
import time

SDK = Path(__file__).resolve().parents[3]
APP = SDK.parents[1] / 'kryon/voyager'
COMPILER = SDK / 'build/ziran-compile'
IMAGE = APP / 'build/Voyager.zx'


def build():
    before = COMPILER.stat().st_mtime_ns if COMPILER.exists() else None
    start = time.monotonic()
    with subprocess.Popen(['make', 'all'], cwd=APP, env=dict(os.environ, ZIRAN_ROOT=str(SDK))) as p:
        _, status, usage = os.wait4(p.pid, 0)
        p.returncode = os.waitstatus_to_exitcode(status)
        if p.returncode:
            raise subprocess.CalledProcessError(p.returncode, p.args)
    elapsed = time.monotonic() - start
    rebuilt = before != COMPILER.stat().st_mtime_ns
    digest = hashlib.sha256()
    with IMAGE.open('rb') as stream:
        for data in iter(lambda: stream.read(65536), b''):
            digest.update(data)
    print(f'{elapsed:.3f} s  {usage.ru_maxrss} KiB  {IMAGE.stat().st_size} bytes  '
          f'{digest.hexdigest()[:16]}  SDK rebuilt={rebuilt}', flush=True)
    return elapsed, usage.ru_maxrss, digest.digest(), rebuilt


def main():
    print('Warm-up', flush=True)
    build()
    print('Measured builds', flush=True)
    runs = [build() for _ in range(5)]
    times, peaks, hashes, rebuilt = zip(*runs)
    if any(rebuilt) or len(set(hashes)) != 1:
        raise SystemExit('Compiler changed or builds differed during measurement')
    print(f'Medians {median(times):.3f} s  {median(peaks)} KiB')
    subprocess.run([SDK / 'spec/zx-spec/build/zx01-check', IMAGE], check=True)


if __name__ == '__main__':
    main()
