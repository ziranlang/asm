"""Check x87 kernels against NASM, emitted C99 and saved ZX.

Pass the Voyager checkout to verify that the tested sequences still occur
in the production sources. --sdk also tests the integrated .asm entry point.
"""
import argparse
import math
from pathlib import Path
import resource
import signal
import struct
import tempfile

from portable import COMPILER, READER, RUNNER, run
from portable_memory import MODULE, check

POWER = '''fld qword [rsp]
fld qword [rsp + 8]
fyl2x
fld st0
frndint
fsub st1, st0
fxch st1
f2xm1
fld1
faddp st1, st0
fscale
fstp st1
fstp qword [rsp]'''
CSS = '''fld qword [rsp]
fsincos
fstp qword [rsp + 8]
fstp qword [rsp + 16]'''
WEBGL = '''fld dword [rsp]
fsincos
fstp dword [rsp + 4]
fstp dword [rsp]'''
SVG = '''fld qword [rsp]
fld qword [rsp + 8]
fpatan
fstp qword [rsp]'''
SINE = 'fld qword [rsp]\nfsin\nfstp qword [rsp]'
COSINE = 'fld qword [rsp]\nfcos\nfstp qword [rsp]'


def verify_sources(root):
    for path, code in [('dom/css', POWER), ('dom/css', CSS), ('render/webgl', WEBGL),
                       ('render/svg', SVG), ('js/vm', SINE), ('js/vm', COSINE)]:
        lines = (root / 'src' / (path + '.asm')).read_text().splitlines()
        body = '\n'.join(line.split(';')[0].strip() for line in lines)
        assert code in body, (path, code)
    print('Six kernels match Voyager sources')


def assembly(code):
    return f'''bits 64
section .text
global main
extern getchar, putchar
main:
push r12
sub rsp,32
xor r12d,r12d
.read:
call getchar
mov [rsp+r12],al
inc r12d
cmp r12d,32
jb .read
{code}
xor r12d,r12d
.write:
movzx edi,byte [rsp+r12]
call putchar
inc r12d
cmp r12d,32
jb .write
add rsp,32
pop r12
xor eax,eax
ret
'''


def build(tmp, code, sdk, native=True):
    asm, obj, ref = tmp / 'case.asm', tmp / 'case.o', tmp / 'native'
    c, host, image = tmp / 'case.c', tmp / 'host', tmp / 'case.zx'
    asm.write_text(assembly(code))
    if native:
        check('nasm', '-felf64', asm, '-o', obj)
        check('cc', '-no-pie', '-Wl,-z,noexecstack', obj, '-o', ref)
    c.write_bytes(check(tmp / 'emit', input=(code.strip() + '\n').encode()))
    check('cc', '-std=c99', '-pedantic-errors', '-O1', '-fsanitize=undefined',
          '-fno-sanitize-recover=all', c, '-lm', '-o', host)
    check(COMPILER, 'build', c, '--target', 'zx', '-o', image)
    check(READER, image)
    targets = [(host,), (RUNNER, image)]
    module = tmp / 'module.c'
    integrated = tmp / 'module.zx'
    module.write_bytes(check(tmp / 'lower', 'intel', input=asm.read_bytes()))
    check(COMPILER, 'build', module, '--target', 'zx', '-o', integrated)
    check(READER, integrated)
    targets.append((RUNNER, integrated))
    if sdk:
        direct = tmp / 'direct.zx'
        check(COMPILER, 'build', asm, '--target', 'zx', '-o', direct)
        check(READER, direct)
        targets.append((RUNNER, direct))
    return ref, targets


def compare(tmp, sdk, name, code, rows, fmt='d', outputs=(0,), ulps=0):
    ref, targets = build(tmp, code, sdk)
    width = struct.calcsize(fmt)
    worst = 0
    for row in rows:
        data = struct.pack('<' + fmt * len(row), *row).ljust(32, b'\xa5')
        expected = check(ref, input=data)
        assert len(expected) == 32
        for cmd in targets:
            actual = check(*cmd, input=data)
            assert len(actual) == 32
            for i in range(0, 32, width):
                a, b = actual[i:i+width], expected[i:i+width]
                if a == b:
                    continue
                assert i in outputs, (name, row, i, cmd)
                x, y = (struct.unpack('<' + fmt, word)[0] for word in (a, b))
                if math.isnan(x) and math.isnan(y):
                    continue
                delta = abs(int.from_bytes(a, 'little') - int.from_bytes(b, 'little'))
                assert math.isfinite(x) and math.isfinite(y) and delta <= ulps, (
                    name, row, cmd, x, y, delta)
                worst = max(worst, delta)
    print(name, len(rows), 'max ULP difference', worst)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('voyager', nargs='?', type=Path)
    parser.add_argument('--sdk', action='store_true')
    args = parser.parse_args()
    if args.voyager:
        verify_sources(args.voyager)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    with tempfile.TemporaryDirectory(prefix='asm-x87-') as folder:
        tmp = Path(folder)
        check('cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-pedantic',
              MODULE / 'tests/portable_x87.c', MODULE / '../elf/ziran_elf.c', '-lm',
              '-o', tmp / 'emit')
        check('cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-pedantic',
              MODULE / 'tests/portable_memory.c', MODULE / 'ziran_asm.c',
              MODULE / '../elf/ziran_elf.c', '-lm', '-o', tmp / 'lower')
        angles = [(v,) for v in (0.0, -0.0, 0.25, -0.75, 1.25, 3.0, -6.0, math.nan)]
        compare(tmp, args.sdk, 'CSS power', POWER,
                [(3, 2), (-2, 2), (0.5, 2), (1.5, 2), (2.4, 0.5), (1/2.4, 0.0031308),
                 (2.4, 0.04045), (0.0, 1), (-1.5, 4), (0.125, 0.75)], ulps=2)
        compare(tmp, args.sdk, 'CSS sincos', CSS, angles, outputs=(8, 16), ulps=2)
        compare(tmp, args.sdk, 'WebGL sincos', WEBGL, angles, 'f', (0, 4))
        compare(tmp, args.sdk, 'SVG atan2', SVG, [(1, -1), (-1, -1), (-0.0, -1),
                                                (0.0, 0.0), (0.25, 3)], ulps=2)
        compare(tmp, args.sdk, 'JS sin', SINE, angles, ulps=2)
        compare(tmp, args.sdk, 'JS cos', COSINE, angles, ulps=2)
        for op, values in [('frndint', [-2.5, -1.5, -0.5, 0.5, 1.5, 2.5]),
                           ('f2xm1', [0.0, -0.0, 2**-60, -2**-60, -1, 1])]:
            compare(tmp, args.sdk, op, SINE.replace('fsin', op), [(v,) for v in values], ulps=1)
        compare(tmp, args.sdk, 'log product', SVG.replace('fpatan', 'fyl2x'),
                [(1, 1), (-2, 1), (1, math.nextafter(1, 2)), (3, 0.25),
                 (-1, 0), (1, -2), (1, 2**-1074), (math.inf, 1)], ulps=1)
        compare(tmp, args.sdk, 'outside trig range', SINE.replace('fsin', 'fsincos'),
                [(2**63,), (-2**63,)])
        compare(tmp, args.sdk, 'scale', SVG.replace('fpatan', 'fscale\nfstp st1'),
                [(-1.75, 5), (1.75, -5), (-1074, 1), (1e100, 1), (-1e100, -1)])
        compare(tmp, args.sdk, 'eight slots', 'fld qword [rsp]\n' + 'fld1\n' * 7 +
                'fxch st7\nfstp qword [rsp + 8]\n' + 'fstp st0\n' * 7,
                [(31.5,)], outputs=(8,))
        for invalid in ('fld tbyte [rsp]', 'fld st8', 'fstp st1,st2', 'fldcw word [rsp]',
                        'fyl2x st0', 'faddp st0,st1', 'fild qword [rsp]'):
            r = run(tmp / 'emit', input=(invalid + '\n').encode())
            assert r.returncode == 1 and not r.stdout and r.stderr, (invalid, r)
            r = run(tmp / 'lower', 'intel', input=assembly(invalid).encode())
            assert r.returncode == 1 and not r.stdout and r.stderr, (invalid, r)
            if args.sdk:
                bad, output = tmp / 'invalid.asm', tmp / 'invalid.zx'
                bad.write_text(assembly(invalid))
                r = run(COMPILER, 'build', bad, '--target', 'zx', '-o', output)
                assert r.returncode > 0 and not output.exists(), (invalid, r)
        # The complete program also saves r12 above its 32-byte buffer.
        for fault in ('fstp st0', 'fld1\nfyl2x', 'fld1\nfxch st1', 'fld1\n' * 9,
                      'fld1\n' * 8 + 'fsincos', 'fld qword [rsp + 33]'):
            _, targets = build(tmp, fault.strip(), args.sdk, False)
            for cmd in targets:
                r = run(*cmd, input=bytes(32))
                assert r.returncode == -signal.SIGABRT, (fault, r)
        print('7 rejections and 6 traps passed')


if __name__ == '__main__':
    main()
