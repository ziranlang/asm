"""Verify shift and mixed saturation results, including each FPSR.QC transition."""
from pathlib import Path
from struct import pack
import sys
from tempfile import TemporaryDirectory

from portable import COMPILER, READER, ROOT, RUNNER, run

sys.path.insert(0, str(ROOT / 'tests/asm-roundtrip'))
import verify

FUNCTIONS = b'''
#include <arm_neon.h>
int8x16_t brighten(int8x16_t x, uint8x16_t y) { return vuqaddq_s8(x, y); }
uint8x16_t bias(uint8x16_t x, int8x16_t y) { return vsqaddq_u8(x, y); }
uint8x8_t quantize(int16x8_t x, int16x8_t y) {
    return vqrshrun_n_s16(vqrshlq_s16(x, y), 3);
}
'''
BAD = ('sqrshrun.8h v0,v1,#3', 'sshll2.16b v0,v1,#5', 'sqshl.8b v0,v1,#8',
       'sqrshl.8h v0,v1,#1', 'sqrshl.8h v0,v1,v2.8h', 'usqadd.16b v0,v1,v2',
       'suqadd v0.8h,v1.4h', 'usqadd s0,h1', 'suqadd v0.8b,v1.b[0]',
       'uqxtn2.8b v0,v1', 'uqshrn.4h v0,v1,#0', 'sqshlu.4s v0,v1,v2',
       'ushll v0.8h,v1.8b,#(4+4)', 'shrn v0.8b,v1.8h,#(5+4)')


def cases():
    x = bytes([0, 1, 127, 128, 255, 254, 64, 192] * 2)
    y = bytes([128, 255, 1, 255, 127, 1, 63, 192] * 2)
    signed = lambda a: a - 256 if a >= 128 else a
    positive = bytes(min(127, signed(a) + b) & 255 for a, b in zip(x, y))
    biased = bytes(max(0, min(255, a + signed(b))) for a, b in zip(x, y))
    yield 'bl brighten', x, y, positive, 1
    yield 'bl bias', x, y, biased, 1
    yield 'suqadd.16b v0,v0', x, y, bytes(min(127, signed(a)+a) & 255 for a in x), 1
    # Exact 64-bit endpoints must leave QC clear, even at the signed minimum.
    top = 1 << 63
    for op, a, b, result, qc in [('suqadd', top, 2*top-1, top-1, 0),
                                 ('suqadd', top+1, 2*top-1, top-1, 1),
                                 ('usqadd', top, top, 0, 0),
                                 ('usqadd', top-1, top, 0, 1),
                                 ('usqadd', 2*top-1, 1, 2*top-1, 1)]:
        yield op + ' d0,d1', pack('<Q', a), pack('<Q', b), pack('<Q', result), qc
    # Counts use the signed low byte, including overshifts in both directions.
    values = [-32768, -3, 0, 1, 7, 4095, 16384, 32767]
    shifts = [-128, 255, 127, 16, -1, 2, 1, -16]
    rounded = [(a << k) if k >= 0 else (a + (1 << (-k-1))) >> -k
               for a, k in zip(values, [signed(i & 255) for i in shifts])]
    clamped = [min(32767, max(-32768, a)) for a in rounded]
    a, b = pack('<8h', *values), pack('<8h', *shifts)
    yield 'sqrshl.8h v0,v0,v1', a, b, pack('<8h', *clamped), 1
    quantized = bytes(max(0, min(255, (i+4) >> 3)) for i in clamped)
    yield 'bl quantize', a, b, quantized, 1
    narrow = bytes(max(0, min(255, (i+4) >> 3)) for i in values)
    yield 'sqrshrun2.16b v0,v0,#Scale', a, b, a[:8] + narrow, 1
    yield 'sqrshrun v0.8b,v0.8h,#(Scale+0)', a, b, narrow, 1
    yield 'sshll2.8h v0,v0,#Scale', x, y, pack('<8h', *(signed(i)<<3 for i in x[8:])), 0
    yield 'urshr.16b v0,v0,#(Scale+5)', x, y, bytes(i>>7 for i in x), 0
    yield 'uqrshl.16b v0,v0,v1', x, bytes([248]*16), bytes(i>>7 for i in x), 0


def program():
    listing = verify.run(verify.CLANG, '--target=aarch64-linux-gnu', '-O2', '-ffreestanding',
                         '-S', '-x', 'c', '-', '-o', '-', data=FUNCTIONS).stdout.decode()
    for op in ('suqadd', 'usqadd', 'sqrshl', 'sqrshrun'):
        if f'\t{op}\t' not in listing:
            raise RuntimeError(f'Clang no longer emits {op}')
    lines = ['.equ Scale,3', '.text', '.global main', 'main:', 'stp x20,x30,[sp,#-272]!',
             'bl getchar', 'mov x20,x0']
    data = ['.section .rodata', '.p2align 4']
    results, flags = bytearray(), bytearray()
    for i, (op, a, b, value, qc) in enumerate(cases()):
        inputs = a.ljust(16, b'\xff') + b.ljust(16, b'\xff')
        data.extend([f'pair{i}:', '.byte ' + ','.join(map(str, inputs))])
        lines.extend([f'ldr q0,pair{i}', f'ldr q1,pair{i}+16', 'msr fpsr,xzr', op,
                      f'str q0,[sp,#{16+len(results)}]', 'mrs x3,fpsr', 'lsr x3,x3,#27',
                      f'strb w3,[sp,#{256+i}]'])
        results.extend(value.ljust(16, b'\0'))
        flags.append(qc)
    assert len(results) == 240 and len(flags) <= 16
    lines.extend(['add x1,sp,#16', 'ldrb w0,[x1,x20]', 'ldp x20,x30,[sp],#272', 'ret'])
    return '\n'.join(lines + data + [listing]), {bytes([i]): x for i, x in enumerate(results + flags)}


def check(work):
    source = work / 'shifts.aarch64.s'
    obj, image = work / 'ref.o', work / 'saved.zx'
    for op in BAD:
        source.write_text('.text\nmain:\n' + op + '\nret\n')
        native = run(verify.CLANG, '--target=aarch64-linux-gnu', '-c', source, '-o', obj)
        zx = run(COMPILER, 'build', source, '--target', 'zx', '-o', image)
        if (native.returncode != 1 or b':3:' not in native.stderr or zx.returncode <= 0
                or b'AArch64 line 3:' not in zx.stderr or image.exists()):
            raise RuntimeError((op, native.stderr, zx.stderr))
    print(f'{len(BAD)} malformed forms rejected by Clang and ZX', flush=True)
    text, expected = program()
    source.write_text(text)
    verify.assemble('aarch64', source, obj)
    status = verify.execute('aarch64', obj, expected)
    verify.run(COMPILER, 'build', source, '--target', 'zx', '-o', image)
    source.unlink()
    verify.run(READER, image)
    for data, value in status.items():
        verify.run(RUNNER, image, data=data, expected=value)
    print(f'{len(status)} Python, QEMU and source-free ZX results matched', flush=True)
    runtimes = {arch: verify.runtime_objects(arch, work) for arch in verify.TARGETS}
    verify.verify_exports(image, source.name, status, runtimes)
    print(f'{len(status)*len(verify.EXPORTS)} linked executions passed on {", ".join(verify.EXPORTS)}')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm64-neon-shifts-') as tmp:
        check(Path(tmp))
