"""Differential checks for NEON integer products and accumulators."""
from pathlib import Path
from struct import pack, unpack
import sys
from tempfile import TemporaryDirectory

from portable import COMPILER, READER, ROOT, RUNNER, run

sys.path.insert(0, str(ROOT / 'tests/asm-roundtrip'))
import verify

ARCH = 'armv8.6-a+i8mm+rdm'
MATRIX = b'''
#include <arm_neon.h>
int32x4_t signed_mm(int32x4_t a, int8x16_t b, int8x16_t c) { return vmmlaq_s32(a,b,c); }
uint32x4_t unsigned_mm(uint32x4_t a, uint8x16_t b, uint8x16_t c) { return vmmlaq_u32(a,b,c); }
int32x4_t mixed_mm(int32x4_t a, uint8x16_t b, int8x16_t c) { return vusmmlaq_s32(a,b,c); }
'''
BAD_MATRIX = ('smmla v0.2s,v1.8b,v2.8b', 'ummla v0.4s,v1.8b,v2.8b',
              'usmmla v0.4s,v1.16b,v2.4b[1]', 'smmla v0.4s,v1.16b,v2.8b[0]',
              'summla v0.4s,v1.16b,v2.16b', 'ummla v0.4s,v1.16b,v32.16b',
              'smmla v0.4s,v1.8h,v2.8h', 'ummla v0.4s,v1.16b',
              'smmla.4s v0,v1,v2', 'usmmla v0.4s,v1.16b,v2.16b,v3.16b')


def matrix_cases():
    regs = [pack('<4I', 0xffffffff, 0x80000000, 0, 0x7fffffff),
            bytes([128, 255, 127, 1, 254, 2, 3, 0] + [255]*8),
            bytes([128]*8 + [1, 2, 4, 8, 16, 32, 64, 127])]
    for op, fn in [('smmla', 'signed_mm'), ('ummla', 'unsigned_mm'), ('usmmla', 'mixed_mm')]:
        for x, y in [(1, 2), (0, 2), (1, 0), (0, 0)]:
            a = unpack('16b' if op == 'smmla' else '16B', regs[x])
            b = unpack('16B' if op == 'ummla' else '16b', regs[y])
            values = []
            for row in (0, 8):
                for column in (0, 8):
                    acc = unpack('<4I', regs[0])[len(values)]
                    total = sum(i*j for i, j in zip(a[row:row+8], b[column:column+8]))
                    values.append((acc + total) & 0xffffffff)
            ins = f'{op} v0.4s,v{x}.16b,v{y}.16b'
            if x and y:
                ins = 'bl ' + fn
            elif not (x or y):
                ins = ins.upper()
            yield ins, regs, pack('<4I', *values), 0


def program(functions, operations, cases):
    listing = verify.run(verify.CLANG, '--target=aarch64-linux-gnu', '-march=' + ARCH,
                         '-std=c99', '-O2', '-ffreestanding', '-S', '-x', 'c', '-', '-o', '-',
                         data=functions).stdout.decode()
    for op in operations:
        if f'\t{op}\t' not in listing:
            raise RuntimeError(f'Clang no longer emits {op}')
    lines = ['.arch ' + ARCH, '.text', '.global main', 'main:', 'stp x20,x30,[sp,#-272]!',
             'bl getchar', 'mov x20,x0']
    data = ['.section .rodata', '.p2align 4']
    results, flags = bytearray(), bytearray()
    for i, (ins, regs, value, qc) in enumerate(cases):
        assert len(value) == 16 and all(len(reg) == 16 for reg in regs)
        data.extend([f'args{i}:', '.byte ' + ','.join(map(str, b''.join(regs)))])
        lines.extend([f'ldr q0,args{i}', f'ldr q1,args{i}+16', f'ldr q2,args{i}+32',
                      'msr fpsr,xzr', ins, f'str q0,[sp,#{16+len(results)}]',
                      'mrs x3,fpsr', 'lsr x3,x3,#27', f'strb w3,[sp,#{256+i}]'])
        results.extend(value)
        flags.append(qc)
    assert 0 < len(flags) <= 15
    lines.extend(['add x1,sp,#16', 'ldrb w0,[x1,x20]', 'ldp x20,x30,[sp],#272', 'ret'])
    expected = {bytes([i]): x for i, x in enumerate(results)}
    expected.update({bytes([240+i]): x for i, x in enumerate(flags)})
    return '\n'.join(lines + data + [listing]), expected


def check(work, name, bad, functions, operations, cases):
    source = work / (name + '.aarch64.s')
    obj, image = work / 'ref.o', work / 'saved.zx'
    for op in bad:
        source.write_text('.arch ' + ARCH + '\nmain:\n' + op + '\nret\n')
        native = run(verify.CLANG, '--target=aarch64-linux-gnu', '-c', source, '-o', obj)
        zx = run(COMPILER, 'build', source, '--target', 'zx', '-o', image)
        if (native.returncode != 1 or b':3:' not in native.stderr or zx.returncode <= 0
                or b'AArch64 line 3:' not in zx.stderr or image.exists()):
            raise RuntimeError((op, native.stderr, zx.stderr))
    print(name, f'{len(bad)} malformed forms rejected by Clang and ZX', flush=True)
    text, expected = program(functions, operations, cases)
    source.write_text(text)
    verify.assemble('aarch64', source, obj)
    status = verify.execute('aarch64', obj, expected)
    verify.run(COMPILER, 'build', source, '--target', 'zx', '-o', image)
    source.unlink()
    verify.run(READER, image)
    for data, value in status.items():
        verify.run(RUNNER, image, data=data, expected=value)
    print(name, f'{len(status)} Python, QEMU and source-free ZX results matched', flush=True)
    runtimes = {arch: verify.runtime_objects(arch, work) for arch in verify.TARGETS}
    verify.verify_exports(image, source.name, status, runtimes)
    print(name, f'{len(status)*len(verify.EXPORTS)} linked executions passed', flush=True)


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm64-products-') as tmp:
        check(Path(tmp), 'matrix', BAD_MATRIX, MATRIX, ('smmla', 'ummla', 'usmmla'), matrix_cases())
