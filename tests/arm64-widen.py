"""Compare widening NEON arithmetic with Python integers, QEMU, C99 and saved ZX."""
from pathlib import Path
import runpy
import tempfile

HERE = Path(__file__).resolve().parent
MODULE = HERE.parent
fx = runpy.run_path(str(HERE / 'arm64-fp-extra.py'))
checked, clang = fx['checked'], fx['CLANG']
SOURCE = b'''
#include <arm_neon.h>
int16x8_t expand(int16x8_t a, int8x16_t b) { return vaddw_high_s8(a,b); }
uint16x8_t shift(uint8x8_t b) { return vshll_n_u8(b,8); }
int32x4_t mac(int32x4_t a, int16x8_t b, int16x8_t c) { return vqdmlal_high_laneq_s16(a,b,c,7); }
int16x8_t gain(int16x8_t a, int16x8_t b) { return vqrdmulhq_laneq_s16(a,b,6); }
'''
BAD = ['saddw v0.8h,v1.8h,v2.16b', 'usubw2 v0.4s,v1.4s,v2.4h',
       'ssubw v0.2d,v1.2s,v2.2s', 'uaddw v0.4h,v1.4h,v2.8b',
       'shll v0.8h,v1.8b,#7', 'shll2 v0.4s,v1.4h,#16', 'shll v0.2d,v1.2s,#33',
       'sqdmull v0.8h,v1.8b,v2.8b', 'sqdmlal2 v0.4s,v1.4h,v2.4h',
       'sqdmlsl d0,s1,h2', 'sqdmull2 d0,s1,s2', 'sqdmulh s0,s1,v2.s[4]',
       'sqrdmulh v0.4h,v1.4h,v16.h[1]', 'smull v0.4s,v1.4h,v19.h[4]',
       'umlal2 v0.2d,v1.4s,v2.h[1]', 'smlsl s0,h1,v2.h[0]']
KIND = {8: 'b', 16: 'h', 32: 's', 64: 'd'}
# The first elements exercise MIN*MIN and accumulation into -1, followed by
# signed extrema, carry, rounding ties and distinct upper lanes.
WORDS = [0xffffffffffffffff, 0x800000007fffffff,
         0x7fff800080008000, 0x800000017fffffff,
         0x80007fff80008000, 0x80004000ffff0001]
DATA = '\n.section .rodata\n.p2align 4\ninputs:\n' + ''.join(
    f'.xword {word:#x}\n' for word in WORDS) + '.text\n'
REGS = [WORDS[i] | WORDS[i+1] << 64 for i in (0, 2, 4)]
LOAD = 'ldr q0,inputs; ldr q1,inputs+16; ldr q2,inputs+32; '


def lower_driver(tmp):
    # Inject the dispatch only into cc's stdin while production inputs are held.
    core = (MODULE / 'arm64.inc').read_text()
    anchor = '#include "arm64_vector.inc"'
    call = 'vector_result = a64_vector(u, op, v, n);'
    if core.count(anchor) != 1 or core.count(call) != 1:
        raise RuntimeError('Review AArch64 dispatch before testing')
    core = core.replace(anchor, anchor + '\n#include "arm64_widen.inc"')
    core = core.replace(call, '''vector_result = a64_widen(u, op, v, n);
    if (vector_result < 0) vector_result = a64_vector(u, op, v, n);''')
    unit = (MODULE / 'ziran_asm.c').read_text().replace('#include "arm64.inc"', core)
    lower = tmp / 'lower'
    checked('cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-DA64_TEST_MODULE',
            '-ffunction-sections', '-Wl,--gc-sections', HERE / 'arm64.c', '-I', MODULE,
            '-x', 'c', '-', '-lm', '-o', lower, data=unit.encode())
    return lower


def lane(reg, bits, i, signed=True):
    value = (REGS[reg] >> (bits*i)) & ((1 << bits)-1)
    return value - (1 << bits) if signed and value >= 1 << (bits-1) else value


def sat(value, bits):
    limit = 1 << (bits-1)
    return max(-limit, min(limit-1, value))


def workload():
    asm = checked(*clang, '-O3', '-ffreestanding', '-S', '-x', 'c', '-', '-o', '-',
                  data=SOURCE).decode()
    for op in ('saddw2', 'shll', 'sqdmlal2', 'sqrdmulh'):
        if f'\t{op}\t' not in asm:
            raise RuntimeError(f'Clang no longer emits {op}')
    probes, expected = [], []

    def record(instruction, bits, values):
        probes.append(LOAD + 'mov x4,#0xb0000000; msr nzcv,x4; ' + instruction)
        packed = sum((v % (1 << bits)) << (i*bits) for i, v in enumerate(values))
        expected.append(packed.to_bytes(16, 'little'))

    for w in (8, 16, 32):
        count = 64//w
        dest = f'v0.{count}{KIND[2*w]}'
        for high in (0, 1):
            suffix = '2' if high else ''
            shape = f'{count*(1+high)}{KIND[w]}'
            offset = high*count
            values = [lane(0, w, offset+i, False) << w for i in range(count)]
            record(f'shll{suffix} {dest},v0.{shape},#{w}', 2*w, values)
            if w == 8 and not high:
                record('bl shift', 2*w, values)
            for op in ('saddw', 'uaddw', 'ssubw', 'usubw'):
                sign = -1 if 'sub' in op else 1
                values = [lane(0, 2*w, i) + sign*lane(1, w, offset+i, op[0] == 's')
                          for i in range(count)]
                record(f'{op}{suffix} {dest},{dest},v1.{shape}', 2*w, values)
                if w == 8 and high and op == 'saddw':
                    record('bl expand', 2*w, values)
    for w in (16, 32):
        count, kind, wide = 64//w, KIND[w], KIND[2*w]
        for op in ('sqdmull', 'sqdmlal', 'sqdmlsl', 'smull', 'umull', 'smlal', 'umlal',
                   'smlsl', 'umlsl'):
            doubling = op.startswith('sqd')
            for form in (['scalar', 'low', 'high'] if doubling else ['low', 'high']):
                scalar, high = form == 'scalar', form == 'high'
                dst = f'{wide}0' if scalar else f'v0.{count}{wide}'
                src = f'{kind}1' if scalar else f'v1.{count*(1+high)}{kind}'
                for index in ([None, 0, 2*count-1] if doubling else [0, 2*count-1]):
                    rhs = src.replace('1', '2', 1) if index is None else f'v2.{kind}[{index}]'
                    values = []
                    for i in range(1 if scalar else count):
                        j = i+count*high
                        a = lane(1, w, j, op[0] == 's')
                        b = lane(2, w, j if index is None else index, op[0] == 's')
                        product = sat(2*a*b, 2*w) if doubling else a*b
                        if 'mlal' in op:
                            product = lane(0, 2*w, i) + product
                        elif 'mlsl' in op:
                            product = lane(0, 2*w, i) - product
                        values.append(sat(product, 2*w) if doubling else product)
                    record(f'{op}{"2" if high else ""} {dst},{src},{rhs}', 2*w, values)
                    if high and w == 16 and op == 'sqdmlal' and index == 7:
                        record('bl mac', 2*w, values)
        for op in ('sqdmulh', 'sqrdmulh'):
            rounding = 1 << (w-2) if op == 'sqrdmulh' else 0
            for length in (1, count, 2*count):
                dst = f'{kind}0' if length == 1 else f'v0.{length}{kind}'
                for idx in (0, 2*count-2):
                    values = [sat((lane(0,w,i)*lane(1,w,idx)+rounding) >> (w-1), w)
                              for i in range(length)]
                    record(f'{op} {dst},{dst},v1.{kind}[{idx}]', w, values)
                    if w == 16 and length == 8 and idx == 6 and rounding:
                        record('bl gain', w, values)
    # Exact signed minima exercise separate product and accumulator clamps.
    # The indexed register aliases the destination on the last two probes.
    for w in (16, 32):
        k, out, count = KIND[w], KIND[2*w], 64//w
        setup = f'mov w5,#{1 << (w-1)}; dup v1.{2*count}{k},w5; '
        for op, bias in [('sqdmlal', -1), ('sqdmlsl', 0)]:
            acc = 'movi v0.16b,#255; ' if bias else 'movi v0.16b,#0; '
            product = sat(2*(1 << (w-1))**2, 2*w)
            value = bias + (product if op == 'sqdmlal' else -product)
            record(setup + acc + f'{op} v0.{count}{out},v1.{count}{k},v1.{count}{k}',
                   2*w, [value]*count)
        for op in ('sqdmulh', 'sqrdmulh'):
            record(setup + f'dup v0.{2*count}{k},w5; {op} v0.{2*count}{k},v1.{2*count}{k},v0.{k}[0]',
                   w, [(1 << (w-1))-1]*(2*count))
    source, probes = fx['observations'](probes, DATA, asm)
    return source, probes, expected


def main(tmp):
    lower = lower_driver(tmp)
    fx['reject_forms'](lower, BAD, DATA)
    source, probes, expected = workload()
    fx['verify'](tmp, False, lower, source, probes)
    output = checked('qemu-aarch64', tmp / 'native')
    for i, wanted in enumerate(expected):
        sample = output[18*i:18*i+18]
        actual = sample[:8] + sample[9:17]
        if actual != wanted or sample[8] != 11:
            raise RuntimeError(f'{probes[i]}: QEMU {sample.hex()} vs model {wanted.hex()}')
    print(f'{len(expected)} independent integer results and NZCV matched')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-widen-') as folder:
        main(Path(folder))
