"""Compare all result bytes with Clang/QEMU, source-free ZX and four exports."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from portable import COMPILER, READER, ROOT, RUNNER, run

sys.path.insert(0, str(ROOT / 'tests/asm-roundtrip'))
import verify

FUNCTIONS = b'''
#include <arm_neon.h>
uint8x16_t reflect(uint8x16_t a) { return vrbitq_u8(a); }
uint16x8_t zeros(uint16x8_t a) { return vclzq_u16(a); }
int32x4_t signs(int32x4_t a) { return vclsq_s32(a); }
uint64_t reduce(uint64x2_t a) { return vaddvq_u64(a); }
'''
# The two 64-bit lanes overflow when summed. Smaller lanes exercise zeros,
# negative one, the most negative value, and asymmetric bit patterns.
DATA = bytes.fromhex('0000ffff01000080 ffffffff817f23c5')
BAD = ('addp s0,v1.2s', 'addp d0,v1.4s', 'addp d0,v1.d[0]', 'addp d0,d1,d2',
       'addp v0.2d,v1.2d', 'rbit v0.8h,v1.8h', 'rbit v0.16b,v1.8b', 'rbit b0,b1',
       'cls v0.2d,v1.2d', 'clz v0.4s,v1.2s', 'cls s0,s1', 'clz v0.4h,v1.h[0]',
       'ext v0.8b,v1.16b,v2.8b,#3', 'ext v0.8h,v1.8h,v2.8h,#1')


def probes():
    yield 'bl reflect', bytes(int(f'{x:08b}'[::-1], 2) for x in DATA)
    yield 'rbit v0.8b,v0.8b', bytes(int(f'{x:08b}'[::-1], 2) for x in DATA[:8])
    for size, kind in [(1, 'b'), (2, 'h'), (4, 's')]:
        for length in (8, 16):
            shape = f'{length // size}{kind}'
            for op in ('cls', 'clz'):
                instruction = {('cls', '4s'): 'bl signs', ('clz', '8h'): 'bl zeros'}.get(
                    (op, shape), f'{op} v0.{shape},v0.{shape}')
                result = bytearray()
                for i in range(0, length, size):
                    value = int.from_bytes(DATA[i:i+size], 'little', signed=op == 'cls')
                    significant = (~value if value < 0 else value).bit_length()
                    count = size * 8 - significant - (op == 'cls')
                    result.extend(count.to_bytes(size, 'little'))
                yield instruction, bytes(result)
    total = int.from_bytes(DATA[:8], 'little') + int.from_bytes(DATA[8:], 'little')
    yield 'bl reduce', (total % (1 << 64)).to_bytes(8, 'little')
    yield 'ext v0.16b,v0.16b,v0.16b,#ROTATION', DATA[13:] + DATA[:13]


def program():
    listing = verify.run(verify.CLANG, '--target=aarch64-linux-gnu', '-O2', '-ffreestanding',
                         '-S', '-x', 'c', '-', '-o', '-', data=FUNCTIONS).stdout.decode()
    for op in ('addp', 'rbit', 'clz', 'cls'):
        if f'\t{op}\t' not in listing:
            raise RuntimeError(f'Clang no longer emits {op}')
    # One input selects one output byte, including the cleared upper register.
    lines = ['.equ ROTATION,13', '.text', '.global main', 'main:', 'stp x20,x30,[sp,#-272]!',
             'bl getchar', 'mov x20,x0']
    expected = bytearray()
    for op, value in probes():
        lines.extend(['ldr q0,values', op, f'str q0,[sp,#{16+len(expected)}]'])
        expected.extend(value.ljust(16, b'\0'))
    lines.extend(['add x1,sp,#16', 'ldrb w0,[x1,x20]', 'ldp x20,x30,[sp],#272',
                  'ret', '.section .rodata', '.p2align 4', 'values:',
                  '.byte ' + ','.join(map(str, DATA)), listing])
    return '\n'.join(lines), {bytes([i]): x for i, x in enumerate(expected)}


DARWIN = rb"""
#include <arm_neon.h>
uint8x8_t lookup(uint8x16x3_t a, uint8x8_t b) { return vqtbl3_u8(a,b); }
uint8x16_t shuffle(uint8x16_t a, uint8x16_t b) { return vzip2q_u8(a,b); }
#define TRANSFER(N) \
void lanes##N(const uint8_t *p, uint8_t *out, uint8x16x##N##_t a) { \
    a = vld##N##q_lane_u8(p,a,15); \
    a = vld##N##q_lane_u8(p+N,a,0); \
    vst##N##q_lane_u8(out,a,0); \
    vst##N##q_lane_u8(out+N,a,15); \
}
TRANSFER(2)
TRANSFER(3)
TRANSFER(4)
"""
BAD_SHUFFLES = ('tbl.8b v0,{v1.16b},v2', 'tbx.16b v0,{v31,v32},v2',
                'tbl.8b v0,{v1-v5},v2', 'tbx.4h v0,{v1},v2',
                'zip2.1d v0,v1,v2', 'trn1.8h v0,v1,v2.8h', 'uzp2.4s v0,v1',
                'rev32.4s v0,v1', 'ext.8b v0,v1,v2,x3', 'ext.4s v0,v1,v2,#1',
                'ld3.b {v0-v2}[15],[x0],#4', 'st4.b {v0-v3}[0],[x1],sp',
                'st2.b {v0-v1}[16],[x1],#2', 'ld2.b {v0-v1}[0],[x0],w1')


def shuffles():
    # Assemble the actual Darwin instructions with ELF section directives
    # so the same program can execute under Linux user-mode QEMU.
    listing = verify.run(verify.CLANG, '--target=arm64-apple-darwin', '-std=c99', '-O2',
                         '-ffreestanding', '-S', '-x', 'c', '-', '-o', '-', data=DARWIN).stdout.decode()
    body = [line.split(';')[0].strip() for line in listing.splitlines()]
    body = [line for line in body if line and not line.startswith('.')]
    for n in (2, 3, 4):
        for op in (f'ld{n}.b', f'st{n}.b'):
            if not any(line.startswith(op) and line.endswith(f', #{n}') for line in body):
                raise RuntimeError(f'missing post-indexed {op} in {body}')
    a, b = bytes(range(16)), bytes(range(16, 32))
    indices = bytes([0, 15, 16, 31, 32, 47, 48, 255, 63, 64, 7, 8, 9, 10, 11, 12])
    inputs = bytes(range(48)) + indices
    lines = ['.text', '.equ Offset,7', '.global main', 'main:', 'stp x20,x30,[sp,#-272]!',
             'bl getchar', 'mov x20,x0']
    expected = bytearray()
    for op, value in [
            ('bl _lookup', bytes(i if i < 48 else 0 for i in indices[:8])),
            ('TBX.16B V0,{V0-V3},V3', bytes(inputs[i] if i < 64 else j for j, i in enumerate(indices))),
            ('bl _shuffle', bytes(x for pair in zip(a[8:], b[8:]) for x in pair)),
            ('zip1.2d v0,v0,v1', a[:8]+b[:8]),
            ('uzp1.8b v0,v0,v1', a[:8:2]+b[:8:2]),
            ('uzp2.16b v0,v0,v1', a[1::2]+b[1::2]),
            ('trn1.4s v0,v0,v1', a[:4]+b[:4]+a[8:12]+b[8:12]),
            ('trn2.4h v0,v0,v1', a[2:4]+b[2:4]+a[6:8]+b[6:8]),
            ('ext.8b v0,v0,v1,#Offset', a[7:8]+b[:7]),
            ('rev16.8b v0,v0', bytes(i^1 for i in range(8))),
            ('rev32.8h v0,v0', bytes(i^2 for i in range(16))),
            ('rev64.4s v0,v0', bytes(i^4 for i in range(16))),
            ('cnt.16b v0,v0', bytes(i.bit_count() for i in a)),
            ('rbit.8b v0,v0', bytes(int(f'{i:08b}'[::-1], 2) for i in a[:8]))]:
        lines.extend(['adr x0,inputs', 'ld1.16b {v0-v3},[x0]', op,
                      f'str q0,[sp,#{16+len(expected)}]'])
        expected.extend(value.ljust(16, b'\0'))
    for n in (2, 3, 4):
        lines.extend(['adr x0,inputs', f'add x1,sp,#{16+len(expected)}', f'bl _lanes{n}'])
        expected.extend(a[n:2*n]+a[:n])
    assert len(expected) <= 256
    lines.extend(['add x1,sp,#16', 'ldrb w0,[x1,x20]', 'ldp x20,x30,[sp],#272', 'ret',
                  *body, '.section .rodata', '.p2align 4', 'inputs:',
                  '.byte ' + ','.join(map(str, inputs))])
    return '\n'.join(lines) + '\n', {bytes([i]): x for i, x in enumerate(expected)}


def check(work, generate, bad):
    source = work / 'bits.aarch64.s'
    obj, image = work / 'ref.o', work / 'saved.zx'
    for op in bad:
        source.write_text('.text\nmain:\n' + op + '\nret\n')
        native = run(verify.CLANG, '--target=aarch64-linux-gnu', '-c', source, '-o', obj)
        zx = run(COMPILER, 'build', source, '--target', 'zx', '-o', image)
        if (native.returncode != 1 or b':3:' not in native.stderr or zx.returncode <= 0
                or b'AArch64 line 3:' not in zx.stderr or image.exists()):
            raise RuntimeError((op, native.stderr, zx.stderr))
    print(f'{len(bad)} malformed forms rejected by Clang and ZX', flush=True)
    text, expected = generate()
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
    suites = {'bits': (program, BAD), 'shuffles': (shuffles, BAD_SHUFFLES)}
    for name in sys.argv[1:] or suites:
        with TemporaryDirectory(prefix='arm64-neon-permute-') as tmp:
            check(Path(tmp), *suites[name])
