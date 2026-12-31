"""Run Voyager's X11 client on an isolated Xvfb and verify PutImage via GetImage."""
from contextlib import contextmanager
import os
from pathlib import Path
import select
import subprocess
import sys
import tempfile

from nasm_link import SDK, check
from nasm_voyager_linux import build_api, lower

HERE = Path(__file__).resolve().parent
UNITS = ['src/render/x11.asm', 'src/sys.asm', 'src/mem.asm', 'src/util.asm']


@contextmanager
def display(work):
    env = dict(os.environ, ZIRAN_ROOT=str(SDK), HOME=str(work), HARMONY_DESKTOP_RECOVERY='0')
    for key in ('DISPLAY', 'WAYLAND_DISPLAY', 'XAUTHORITY', 'DBUS_SESSION_BUS_ADDRESS'):
        env.pop(key, None)
    with subprocess.Popen(['Xvfb', '-displayfd', '1', '-screen', '0', '96x96x24',
                           '-nolisten', 'tcp', '-noreset', '-extension', 'GLX'], env=env, stdout=subprocess.PIPE) as server:
        try:
            assert select.select([server.stdout], [], [], 10)[0], 'Xvfb startup timeout'
            number = server.stdout.readline().strip()
            assert number.isdigit() and server.poll() is None
            yield dict(env, DISPLAY=':' + number.decode())
        finally:
            server.terminate()
            server.wait(timeout=5)


def main(root, work):
    driver = HERE / 'portable_x11.asm'
    objects = []
    for i, path in enumerate([driver, *(root / unit for unit in UNITS)]):
        obj = work / f'unit{i}.o'
        check('nasm', '-felf64', '-I' + str(root / 'include') + '/', path, '-o', obj)
        objects.append(obj)
    ref, source, native, image = [work / name for name in ('ref', 'client.c', 'native', 'client.zx')]
    check('ld', '-z', 'noexecstack', *objects, '-o', ref)
    sources = {driver.name: driver.read_bytes(), **{u: (root / u).read_bytes() for u in UNITS}}
    error = lower(build_api(work), root, sources, source)
    assert not error, error
    check('cc', '-std=c99', '-D_POSIX_C_SOURCE=200809L', '-O0', source, '-o', native)
    check(SDK / 'build/ziran-compile', 'build', source, '--target', 'zx', '-o', image)
    check(SDK / 'spec/zx-spec/build/zx01-check', image)
    with display(work) as env:
        for cmd in [[ref], [native], [SDK / 'build/ziran-run', image]]:
            result = subprocess.run(cmd, env=env, timeout=20, capture_output=True)
            assert (result.returncode, result.stdout, result.stderr) == (0, b'\xe5\x31\x7a', b''), (
                cmd[0], result.returncode, result.stdout[:16], result.stderr[:400])
            print(cmd[0].name, 'Voyager X11 connect, poll, PutImage, pixel readback and close passed', flush=True)


if __name__ == '__main__':
    voyager = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else SDK.parents[1] / 'kryon/voyager'
    with tempfile.TemporaryDirectory(prefix='asm-x11-') as folder:
        main(voyager, Path(folder))
