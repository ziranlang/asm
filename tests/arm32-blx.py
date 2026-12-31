"""Verify that LR records caller state across BL/BLX, independent of padding."""
from itertools import product
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32 import BUILD, START

CLANG = ['clang-19', '--target=armv7-linux-gnueabi']


def function(mode, name):
    directives = ['.thumb', '.thumb_func'] if mode == 'thumb' else ['.arm']
    return [*directives, name + ':']


def assembly(caller, call, ret, padding):
    callee = caller if call == 'bl' else ('thumb' if caller == 'arm' else 'arm')
    lines = ['.syntax unified', '.text', '.global main', *function(caller, 'main'),
             'push {r4, lr}', *(['nop'] * padding)]
    if call == 'register':
        lines.extend(['ldr r4, =probe', 'blx r4'])
    else:
        lines.append(f'{call} probe')
    lines.extend(['add r0, r0, #40', 'pop {r4, pc}', '.balign 4', *function(callee, 'probe')])
    if ret == 'pop':
        lines.append('push {r4, lr}')
    lines.extend(['and r0, lr, #1', 'bx lr' if ret == 'bx' else 'pop {r4, pc}'])
    return '\n'.join(lines) + '\n'


def execute(command):
    result = run(command, capture_output=True, timeout=5)
    if result.returncode < 0 or result.stdout or result.stderr:
        raise RuntimeError(result)
    return result.returncode


def main():
    failures = []
    total = 0
    with TemporaryDirectory(prefix='arm32-blx-') as folder:
        tmp = Path(folder)
        run([*CLANG, '-x', 'assembler', '-c', '-', '-o', tmp / 'start.o'],
            input=START, check=True)
        for caller, call, ret, padding in product(('arm', 'thumb'), ('blx', 'register', 'bl'),
                                                 ('bx', 'pop'), range(4)):
            name = f'{caller}-{call}-{ret}-pad{padding}'
            src = tmp / f'{name}.arm.s'
            image = src.with_suffix('.zx')
            src.write_text(assembly(caller, call, ret, padding))
            run([*CLANG, '-c', src, '-o', tmp / 'probe.o'], check=True)
            run(['ld.lld-19', '-m', 'armelf_linux_eabi', tmp / 'start.o', tmp / 'probe.o',
                 '-o', tmp / 'ref'], check=True)
            expected = execute(['qemu-arm', tmp / 'ref'])
            if expected != (41 if caller == 'thumb' else 40):
                raise RuntimeError(f'{name}: unexpected QEMU exit {expected}')
            run([BUILD / 'ziran-compile', 'build', src, '--target', 'zx', '-o', image],
                check=True, stdout=-1)
            src.unlink()
            run([BUILD.parent / 'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
            actual = execute([BUILD / 'ziran-run', image])
            total += 1
            if actual != expected:
                failures.append(f'{name}: QEMU {expected}, saved ZX {actual}')
    if failures:
        raise SystemExit('\n'.join([*failures, f'{len(failures)}/{total} return states failed']))
    print(f'{total} BL/BLX return states match QEMU on saved ZX')


if __name__ == '__main__':
    main()
