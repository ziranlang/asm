"""Compare scalar VFP result bits and complete FPSCR in both instruction sets."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_neon import BUILD, CLANG, HERE, START


def cases():
    for width, frac, regs in ((32, 23, 's0,s2,s4'), (64, 52, 'd0,d1,d2')):
        sign = 1 << (width - 1)
        normal = 1 << frac
        inf = sign - normal
        one = sign // 2 - normal
        half, two = one - normal, one + normal
        snan = sign | inf | 123
        qnan = snan | (normal >> 1)
        for mode in range(4):
            control = mode << 22
            for op in ('vadd', 'vsub', 'vmla', 'vmls', 'vnmla', 'vnmls',
                       'vfma', 'vfms', 'vfnma', 'vfnms'):
                yield control, f'{op}.f{width} {regs}', (one, one, 1)
            for op, x, y in (('vmul', one+1, one+1), ('vnmul', one+1, one+1),
                             ('vmul', inf-1, two), ('vmul', normal, one-1),
                             ('vadd', one, sign | one), ('vdiv', one, two + (normal >> 1)),
                             ('vfma', one+1, one-1), ('vmla', one+1, one-1)):
                yield control, f'{op}.f{width} {regs}', (sign | one, x, y)
            yield control, f'vsqrt.f{width} {regs[:-3]}', (0, two, 0)
        for flags in (0, 1 << 24, 1 << 25, 3 << 24):
            for op, x, y in (('vadd', snan, qnan), ('vdiv', one, 1), ('vmul', normal, half),
                             ('vsub', one, qnan), ('vfma', inf, 0), ('vadd', 1, sign | 1)):
                yield flags | 2, f'{op}.f{width} {regs}', (qnan, x, y)
            yield flags, f'vcmp.f{width} {regs[:5]}', (1, 0, 0)
            yield flags, f'vcvt.f{96-width}.f{width} ' + ('d0,s2' if width == 32 else 's0,d1'), (0, snan, 0)
            yield flags, f'vcvt.s32.f{width} s0,{regs[3:5]}', (0, 1, 0)


def assembly(mode, batch):
    lines = ['.text', '.syntax unified', '.fpu neon-vfpv4', '.' + mode, '.global main']
    if mode == 'thumb':
        lines.append('.thumb_func')
    lines += ['main:', 'push {r4,r5,r6,lr}', 'sub sp,sp,#16', 'ldr r5,=inputs']
    data = ['.data', '.balign 8', 'inputs:']
    for i, (control, op, values) in enumerate(batch):
        data.append('.word ' + ','.join(str(part) for v in values for part in (v & 0xffffffff, v >> 32)))
        lines += ['vld1.64 {d0-d2},[r5]!', f'movw r1,#{control & 65535}',
                  f'movt r1,#{control >> 16}', 'vmsr fpscr,r1', op, 'vstr d0,[sp]',
                  'vmrs r1,fpscr', 'str r1,[sp,#8]', 'mov r4,#0', f'.Lout{i}:',
                  'ldrb r0,[sp,r4]', 'bl putchar', 'add r4,r4,#1', 'cmp r4,#12', f'bne .Lout{i}']
    lines += ['add sp,sp,#16', 'mov r0,#0', 'pop {r4,r5,r6,pc}', '.ltorg']
    return ('\n'.join(lines + data) + '\n').encode()


def check(tmp, cases=cases, invalid=(), gnu_invalid=(), functions=None, armv8=False):
    module = HERE.parent
    lower, start, obj, ref, host, src, image = (tmp / name for name in
        ('lower', 'start.o', 'vfp.o', 'reference', 'host', 'vfp.arm.s', 'vfp.zx'))
    run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-I', module, '-x', 'c', '-',
         module / '../elf/ziran_elf.c', '-lm', '-o', lower], check=True,
        input=b'#include "ziran_asm.c"\n#include "tests/arm32.c"\n')
    run([*CLANG, '-x', 'assembler', '-c', '-', '-o', start], input=START, check=True)
    probes = list(cases())
    fpu = b'.arch armv8-a\n.fpu neon-fp-armv8' if armv8 else b'.fpu neon-vfpv4'
    cpu = 'max' if armv8 else 'cortex-a15'
    for mode in ('arm', 'thumb'):
        prefix = functions(mode) if functions else b''
        for op in invalid + gnu_invalid:
            text = f'.syntax unified\n.fpu neon-vfpv4\n.{mode}\nmain: {op}\nbx lr\n'.encode()
            text = text.replace(b'.fpu neon-vfpv4', fpu)
            bad = run([lower], input=text, capture_output=True)
            assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, op
            if op in invalid:
                clang = run([*CLANG, '-x', 'assembler', '-c', '-', '-o', obj], input=text, capture_output=True)
                assert clang.returncode, op
        for i in range(0, len(probes), 24):
            batch = probes[i:i+24]
            text = prefix + assembly(mode, batch).replace(b'.fpu neon-vfpv4', fpu)
            src.write_bytes(text)
            run([*CLANG, '-c', src, '-o', obj], check=True)
            run(['ld.lld-19', start, obj, '-o', ref], check=True)
            expected = run(['qemu-arm', '-cpu', cpu, ref], stdout=-1, check=True).stdout
            code = run([lower], input=text, stdout=-1, check=True).stdout
            run(['cc', '-std=c99', '-x', 'c', '-', '-lm', '-o', host], input=code, check=True)
            run([BUILD / 'ziran-compile', 'build', src, '-o', image], check=True, stdout=-1)
            src.unlink()
            run([BUILD.parent / 'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
            for cmd in ([host], [BUILD / 'ziran-run', image]):
                actual = run(cmd, stdout=-1, check=True, timeout=10).stdout
                assert len(actual) == len(expected) == 12 * len(batch)
                for j, probe in enumerate(batch):
                    row = slice(j * 12, j * 12 + 12)
                    if actual[row] != expected[row]:
                        raise RuntimeError((mode, cmd, probe, expected[row].hex(), actual[row].hex()))
            image.unlink()
        print(mode, len(probes), 'VFP results and FPSCR matched QEMU, C99 and saved ZX')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-vfp-') as folder:
        check(Path(folder))
