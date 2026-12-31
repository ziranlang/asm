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


PRODUCTS = b"""
#include <arm_neon.h>
int16x8_t scale_add(int16x8_t a, int16x8_t b, int16x8_t c) { return vqrdmlahq_s16(a,b,c); }
int32x4_t scale_sub(int32x4_t a, int32x4_t b, int32x4_t c) {
    return vqrdmlshq_laneq_s32(a,b,c,3);
}
int32x4_t add_product(int32x4_t a, int32x4_t b, int32x4_t c) {
    return vmlaq_laneq_s32(a,b,c,2);
}
"""
BAD_PRODUCTS = ('sqrdmlah v0.8b,v1.8b,v2.8b', 'sqrdmlsh d0,d1,d2',
                'sqrdmlah v0.4h,v1.4h,v16.h[0]', 'sqrdmlsh s0,s1,v2.s[4]',
                'sqrdmlah v0.4s,v1.2s,v2.s[0]', 'sqrdmlsh h0,h1,v2.s[1]',
                'sqrdmlah.4s v0,v1,v2.s[1]', 'mul.4h v0,v1,v16[0]',
                'mla v0.8b,v1.8b,v2.b[0]', 'mls v0.4s,v1.4s,v2.s[-1]',
                'mul v0.8h,v1.8h,v2.h[8]', 'mla v0.4s,v1.4s,v2.s[1]x',
                'sqrdmlsh.8h v0,v1,v2[8]', 'sqrdmlah v0.2d,v1.2d,v2.2d')


def product_cases():
    # Accumulator -1 plus MIN*MIN should give MAX without saturation.
    # Both signs of half-way products distinguish rounding before subtraction.
    for ins, op, bits, count, lane, y in [
            ('bl scale_add', 'add', 16, 8, None, 2),
            ('bl scale_sub', 'sub', 32, 4, 3, 2),
            ('sqrdmlah h0,h1,h2', 'add', 16, 1, None, 2),
            ('sqrdmlsh s0,s1,s2', 'sub', 32, 1, None, 2),
            ('sqrdmlah s0,s1,v2.s[0]', 'add', 32, 1, 0, 2),
            ('sqrdmlsh h0,h1,v2.h[7]', 'sub', 16, 1, 7, 2),
            ('sqrdmlsh.4h v0,v1,v2[7]', 'sub', 16, 4, 7, 2),
            ('sqrdmlah.2s v0,v1,v0[3]', 'add', 32, 2, 3, 0),
            ('sqrdmlsh v0.8h,v1.8h,v2.8h', 'sub', 16, 8, None, 2),
            ('sqrdmlah v0.4s,v1.4s,v2.s[1+1]', 'add', 32, 4, 2, 2),
            ('bl add_product', 'mla', 32, 4, 2, 2),
            ('mul.4h v0,v1,v0[7]', 'mul', 16, 4, 7, 0),
            ('mls v0.2s,v1.2s,v2.s[3]', 'mls', 32, 2, 3, 2),
            ('mla.8h v0,v1,v2[6]', 'mla', 16, 8, 6, 2),
            ('mul v0.4s,v1.4s,v2.s[1]', 'mul', 32, 4, 1, 2)]:
        top = 1 << (bits-1)
        values = [[-1, top-1, -top, 0, 1, -1, 0, -3],
                  [-top, 1, -1, top-1, 1, -1, -top, 3],
                  [-top, top//2, top//2, -top, -top//2, -top//2, 1, top//2]]
        regs = [pack('<8h', *r) if bits == 16 else pack('<4i', *r[:4]) for r in values]
        result, qc = bytearray(), 0
        for i in range(count):
            acc = values[0][i]
            prod = values[1][i] * values[y][i if lane is None else lane]
            if op in ('add', 'sub'):
                scaled = acc*top + (prod if op == 'add' else -prod)
                raw = (scaled + top//2) // top
                value = min(top-1, max(-top, raw))
                qc |= int(value != raw)
            else:
                value = {'mla': acc+prod, 'mls': acc-prod, 'mul': prod}[op]
            result.extend((value % (2*top)).to_bytes(bits//8, 'little'))
        yield ins, regs, result.ljust(16, b'\0'), qc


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
    suites = {'matrix': (BAD_MATRIX, MATRIX, ('smmla', 'ummla', 'usmmla'), matrix_cases),
              'products': (BAD_PRODUCTS, PRODUCTS, ('sqrdmlah', 'sqrdmlsh', 'mla'), product_cases)}
    for name in sys.argv[1:] or suites:
        bad, functions, operations, cases = suites[name]
        with TemporaryDirectory(prefix='arm64-products-') as tmp:
            check(Path(tmp), name, bad, functions, operations, cases())
