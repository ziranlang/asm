"""Compare Voyager preprocessing with NASM, including its real include graph.

cc -std=c99 -Wall -Wextra -Werror tests/nasm_expand.c -o /tmp/test-nasm-expand
python3 tests/nasm_voyager.py /tmp/test-nasm-expand /path/to/kryon/voyager
"""
import re
import subprocess
import sys
from pathlib import Path

exe = Path(sys.argv[1]).resolve()
root = Path(sys.argv[2]).resolve()
include = re.compile(rb'(?m)^\s*%include\s+"([^"]+)"[ \t]*(?:;.*)?$')


def inline(path):
    def resolve(match):
        name = match[1].decode()
        target = root / name
        return inline(target if target.exists() else root / 'include' / name) + b'\n'

    return include.sub(resolve, path.read_bytes())


def normalize(data, fmt):
    # NASM also rewrites assembler directives. Let it apply those same rewrites
    # to both streams, ignoring only source locations and macro serial numbers.
    result = subprocess.run(['nasm', '-E', '-f', fmt, '-Iinclude/', '/dev/stdin'],
                            cwd=root, input=data, stdout=subprocess.PIPE, check=True)
    ids = {}

    def serial(match):
        return ids.setdefault(match[0], b'..@%d.' % len(ids))

    lines = re.sub(rb"(?m)^([.\w@]+:) *", rb"\1\n", result.stdout).splitlines()
    return [re.sub(rb'\.\.@\d+\.', serial, line.strip())
            for line in lines if line.strip() and not line.startswith(b'%line')]


def compare(path, fmt):
    prefix = b'' if fmt == 'elf64' else b'%define __OUTPUT_FORMAT__ win64\n'
    result = subprocess.run([exe, '-'], input=prefix + inline(path), stdout=subprocess.PIPE)
    assert result.returncode == 0, (path, fmt)
    assert not re.search(rb'(?m)^\s*%', result.stdout), path
    expected = normalize(path.read_bytes(), fmt)
    actual = normalize(result.stdout, fmt)
    if actual != expected:
        i = next((i for i, (a, b) in enumerate(zip(actual, expected)) if a != b),
                 min(len(actual), len(expected)))
        raise AssertionError((path, fmt, i, actual[i:i+2], expected[i:i+2]))


files = sorted((root / 'src').rglob('*.asm')) + sorted((root / 'include').glob('*.inc'))
assert root / 'src/main.asm' in files and root / 'include/abi.inc' in files
for fmt in ('elf64', 'win64'):
    for path in files:
        compare(path, fmt)
    print(f'{len(files)} Voyager files match NASM preprocessing for {fmt}')
