"""Check each byte of NEON dot accumulators against Python and native AArch64."""
from pathlib import Path
from struct import pack, unpack
import sys
from tempfile import TemporaryDirectory

from portable import COMPILER, READER, ROOT, RUNNER, run

sys.path.insert(0, str(ROOT / 'tests/asm-roundtrip'))
import verify

ARCH = 'armv8.6-a+dotprod+i8mm'
FUNCTIONS = b'''
#include <arm_neon.h>
int32x4_t weighted(int32x4_t acc, uint8x16_t x, int8x16_t y) {
    return vusdotq_s32(acc, x, y);
}
int32x4_t broadcast(int32x4_t acc, int8x16_t x, uint8x16_t y) {
    return vsudotq_laneq_s32(acc, x, y, 3);
}
'''
BAD = ('sudot v0.4s,v1.16b,v2.16b', 'sdot v0.2s,v1.16b,v2.16b',
       'udot v0.4s,v1.16b,v2.8b', 'usdot v0.4s,v1.16b,v2.4b[4]',
       'sudot v0.2s,v1.8b,v2.4b[-1]', 'sdot v0.4s,v1.16b,v2.b[1]',
       'udot v0.4s,v1.16b,v2.16b[0]', 'sdot v0.2s,v1.8b,v2.4b',
       'udot v0.4s,v1.16b,v32.4b[0]', 'usdot v0.4s,v1.16b,v2.4b[1]x',
       'sdot v0.4s,v1.16b', 'udot v0.2s,v1.8b,v2.8b,v3.8b',
       'sdot s0,v1.8b,v2.8b', 'udot.4s v0,v1,v2', 'sdot v0.4s,v1.8h,v2.8h')

REGS = {0: pack('<4I', 0xffffffff, 0, 0x7fffffff, 0x80000000),
        1: bytes([255, 255, 255, 255, 128, 127, 0, 1, 128, 128, 128, 128, 1, 3, 254, 63]),
        2: bytes([255, 255, 255, 255, 127, 128, 1, 0, 128, 128, 128, 128, 254, 2, 64, 129])}


def dot(op, count, x, y, lane):
    def widen(value, signed):
        return value - 256 if signed and value >= 128 else value

    result = bytearray(16)
    for i, acc in enumerate(unpack('<4I', REGS[0])[:count]):
        group = i if lane is None else lane
        for j in range(4):
            a = widen(REGS[x][4*i+j], op in ('sdot', 'sudot'))
            b = widen(REGS[y][4*group+j], op in ('sdot', 'usdot'))
            acc += a*b
        result[4*i:4*i+4] = pack('<I', acc & 0xffffffff)
    return result


def cases():
    for count in (2, 4):
        width = 4*count
        for op in ('sdot', 'udot', 'usdot'):
            yield f'{op} v0.{count}s,v1.{width}b,v2.{width}b', dot(op, count, 1, 2, None)
        # Include both kinds of source overlap and all three registers equal.
        for op, x, y, lane in [('sdot', 0, 2, 0), ('udot', 1, 0, 3),
                               ('usdot', 0, 0, 2), ('sudot', 1, 2, 1)]:
            index = 'Group+1' if lane == 2 else str(lane)
            ins = f'{op} v0.{count}s,v{x}.{width}b,v{y}.4b[{index}]'
            yield ins.upper() if lane == 0 else ins, dot(op, count, x, y, lane)
    yield 'bl weighted', dot('usdot', 4, 1, 2, None)
    yield 'bl broadcast', dot('sudot', 4, 1, 2, 3)


def program():
    listing = verify.run(verify.CLANG, '--target=aarch64-linux-gnu', '-march=' + ARCH,
                         '-O2', '-ffreestanding', '-S', '-x', 'c', '-', '-o', '-',
                         data=FUNCTIONS).stdout.decode()
    for op in ('usdot', 'sudot'):
        if f'\t{op}\t' not in listing:
            raise RuntimeError(f'Clang no longer emits {op}')
    lines = ['.arch ' + ARCH, '.equ Group,1', '.text', '.global main', 'main:',
             'stp x20,x30,[sp,#-272]!', 'bl getchar', 'mov x20,x0']
    results = bytearray()
    for op, value in cases():
        lines.extend(['ldr q0,inputs', 'ldr q1,inputs+16', 'ldr q2,inputs+32', op,
                      f'str q0,[sp,#{16+len(results)}]'])
        results.extend(value)
    assert len(results) == 256
    lines.extend(['add x1,sp,#16', 'ldrb w0,[x1,x20]', 'ldp x20,x30,[sp],#272', 'ret',
                  '.section .rodata', '.p2align 4', 'inputs:',
                  '.byte ' + ','.join(map(str, b''.join(REGS.values()))), listing])
    return '\n'.join(lines), {bytes([i]): x for i, x in enumerate(results)}


def check(work):
    source = work / 'dot.aarch64.s'
    obj, image = work / 'ref.o', work / 'saved.zx'
    for op in BAD:
        source.write_text('.arch ' + ARCH + '\nmain:\n' + op + '\nret\n')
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
    with TemporaryDirectory(prefix='arm64-neon-dot-') as tmp:
        check(Path(tmp))
