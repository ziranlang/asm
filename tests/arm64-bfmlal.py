"""Compare Clang BF16 widening multiply-accumulates with QEMU and saved ZX."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
ARCH = 'armv8.6-a+bf16'
SOURCE = b'''
#include <arm_neon.h>
float32x4_t pairs(float32x4_t d, bfloat16x8_t x, bfloat16x8_t y) {
    return vbfmlaltq_f32(vbfmlalbq_f32(d, x, y), x, y);
}
float32x4_t weights(float32x4_t d, bfloat16x8_t x, bfloat16x8_t y) {
    return vbfmlaltq_laneq_f32(vbfmlalbq_laneq_f32(d, x, y, 7), x, y, 2);
}
'''
DATA = '''
.section .rodata
.p2align 4
pixels:
.hword 0x3f80,0x4000,0xc040,0x4080,0x40a0,0xc0c0,0x40e0,0x4100
.hword 0x4100,0x40e0,0x40c0,0x40a0,0x4080,0x4040,0x4000,0x3f80
.word 0,0x3f800000,0xbf800000,0x40000000
ties:
.hword 0x3980,0x3981,0x3980,0x397f,0xb980,0xb981,0xb980,0xb97f
.hword 0x3980,0x3980,0x3980,0x3980,0x3980,0x3980,0x3980,0x3980
.word 0x3f800000,0x3f800001,0xbf800000,0xbf800001
limits:
.hword 0x7f7f,0xff7f,0x0001,0x8001,0x0080,0x8080,0x3f80,0xbf80
.hword 0x4000,0x4000,0x3f80,0x3f80,0x3300,0x3300,0xbf80,0x3f80
.word 0xff7fffff,0,0,0x3f800000
special:
.hword 0x7f81,0xffc3,0x7f80,0xff80,0x8000,0,0x7fc1,0xff82
.hword 0x3f80,0x7f81,0,0x3f80,0xff80,0x8000,0xff82,0x7fc2
.word 0,0x7f800000,0x80000000,0x7fc12345
.text
'''
BAD = ['bfmlalb v0.2s,v1.4h,v2.4h', 'bfmlalt v0.4s,v1.4h,v2.8h',
       'bfmlalb v0.4s,v1.8h,v2.4h', 'bfmlalt v0.4s,v1.8h,v16.h[0]',
       'bfmlalb v0.4s,v1.8h,v15.h[8]', 'bfmlalt v0.4s,v1.8h,v2.s[1]',
       'bfmlalb v0.4s,v1.h[0],v2.8h', 'bfmlalt v0.4s,v1.8h',
       'bfmlalb.4s v0,v1,v2', 'bfmlalt v0.4s,v1.8h,v2.8h,v3.8h']


def compiled():
    asm = fx['checked'](*fx['CLANG'], '-ffreestanding', '-O3', '-S', '-x', 'c',
                        '-', '-o', '-', data=SOURCE).decode()
    for op, lane in [('bfmlalb', 7), ('bfmlalt', 2)]:
        for operand in ('v2.8h', f'v2.h[{lane}]'):
            assert f'{op}\tv0.4s, v1.8h, {operand}' in asm
    return asm


def probes():
    for name in ('pixels', 'ties', 'limits', 'special'):
        load = f'ldr q1,{name}; ldr q2,{name}+16; ldr q0,{name}+32; '
        # Keep a pre-existing divide-by-zero flag through each operation.
        for mode in ([0] if name == 'pixels' else [0, 1<<22, 2<<22, 3<<22, 1<<24, 1<<25, 1<<19]):
            for op in ('bl pairs', 'bl weights', 'bfmlalb v0.4s,v1.8h,v2.8h',
                       'bfmlalt v0.4s,v1.8h,v2.8h'):
                yield f'mov x4,#{mode}; msr fpcr,x4; mov x4,#2; msr fpsr,x4; ' + load + op
                yield 'mrs x4,fpsr; fmov d0,x4'
    yield 'msr fpcr,xzr; ldr q0,pixels; ldr q31,pixels+16; bfmlalb v0.4s,v0.8h,v31.8h'
    yield 'ldr q0,pixels; ldr q1,pixels+16; bfmlalt v0.4s,v1.8h,v0.8h'
    for op in ('bfmlalb', 'bfmlalt'):
        for lane in range(8):
            yield f'ldr q0,pixels; {op} v0.4s,v0.8h,v0.h[{lane}]'
        yield f'ldr q0,pixels; ldr q15,pixels+16; {op} v0.4s,v0.8h,v15.h[7]'


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-bfmlal-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['CLANG'].append('-march='+ARCH)
        fx['reject_forms'](lower, BAD, DATA)
        source, cases = fx['observations'](list(probes()), DATA, compiled())
        source = source.replace(b'.arch armv8-a', b'.arch ' + ARCH.encode())
        fx['verify'](tmp, True, lower, source, cases)
