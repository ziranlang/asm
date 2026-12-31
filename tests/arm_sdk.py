"""Select the input ISA from the file name, then execute the saved ZX alone."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
SOURCES = {
    'arm.s': '.syntax unified\n.arm\nmain: mov r0,#37\nbx lr',
    'arm32.s': '.syntax unified\n.thumb\nmain: movs r0,#37\nbx lr',
    'armv7.s': '.syntax unified\n.arm\nmain: mov r0,#37\nbx lr',
    'arm64.s': 'main: mov w0,#37\nret',
    'aarch64.s': 'main: mov x0,#37\nret',
    's': 'main: mov $37,%eax\nret',
    'asm': 'main: mov eax,37\nret',
}


def run(name, *args):
    return subprocess.run([ROOT / 'build' / name, *args], cwd=ROOT, timeout=30,
                          capture_output=True, env=dict(os.environ, ZIRAN_ROOT=str(ROOT)))


with tempfile.TemporaryDirectory(prefix='asm-isa-') as tmp:
    for suffix, body in SOURCES.items():
        src = Path(tmp) / ('input.' + suffix)
        image = Path(tmp) / ('saved-' + suffix + '.zx')
        src.write_text('.text\n.globl main\n' + body + '\n')
        built = run('ziran-compile', 'build', src, '--target', 'zx', '-o', image)
        assert built.returncode == 0, (suffix, built.stderr)
        src.unlink()
        result = run('ziran-run', image)
        assert (result.returncode, result.stdout, result.stderr) == (37, b'', b''), result
        image.unlink()
        src.write_text('.text\n.globl main\n' + SOURCES['arm.s' if suffix in ('s', 'asm') else 's'] + '\n')
        bad = run('ziran-compile', 'build', src, '--target', 'zx', '-o', image)
        assert bad.returncode > 0 and not image.exists() and src.name.encode() in bad.stderr, bad
print(f'{len(SOURCES)} input names executed from saved ZX and rejected wrong-ISA source')
