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


def check(work):
    source = work / 'bits.aarch64.s'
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
    with TemporaryDirectory(prefix='arm64-neon-permute-') as tmp:
        check(Path(tmp))
