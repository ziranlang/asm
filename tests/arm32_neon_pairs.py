"""Widening shifts and integer pairwise reductions for ARMv7 and Thumb-2."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_neon import BUILD, CLANG, HERE, START, assembly

INTRINSICS = b'''
#include <arm_neon.h>
int32x4_t widen(int16x4_t a) {return vshll_n_s16(a,3);}
uint16x8_t pair(uint8x16_t a) {return vpaddlq_u8(a);}
int32x4_t accumulate(int32x4_t a,int16x8_t b) {return vpadalq_s16(a,b);}
int16x4_t wrap(int16x4_t a,int16x4_t b) {return vpadd_s16(a,b);}
int8x8_t maximum(int8x8_t a,int8x8_t b) {return vpmax_s8(a,b);}
uint32x2_t minimum(uint32x2_t a,uint32x2_t b) {return vpmin_u32(a,b);}
uint8x8_t addhigh(uint16x8_t a,uint16x8_t b) {return vaddhn_u16(a,b);}
int16x4_t subhigh(int32x4_t a,int32x4_t b) {return vsubhn_s32(a,b);}
uint32x2_t roundadd(uint64x2_t a,uint64x2_t b) {return vraddhn_u64(a,b);}
int8x8_t roundsub(int16x8_t a,int16x8_t b) {return vrsubhn_s16(a,b);}
'''
OPS = dict(widen='vshll.s16', pair='vpaddl.u8', accumulate='vpadal.s16',
           wrap='vpadd.i16', maximum='vpmax.s8', minimum='vpmin.u32',
           addhigh='vaddhn.i16', subhigh='vsubhn.i32', roundadd='vraddhn.i64',
           roundsub='vrsubhn.i16')
BAD = ('vshll.s16 q0,d1,#0', 'vshll.u8 q0,d0,#9', 'vshll.i32 q0,d0,#31',
       'vshll.s64 q0,d0,#1', 'vshll.s8 d0,d1,#1', 'vshll.u16 q0,q1,#2',
       'vshll.s32 q0,d0,#-1', 'vshll.s16 q0,d0,r1', 'vpaddl.i8 d0,d1',
       'vpadal.u64 q0,q1', 'vpadal.s16 q0,d1', 'vpaddl.s8 q0,q1,q2',
       'vpadd.i32 q0,q1,q2', 'vpmax.i16 d0,d1,d2', 'vpmin.s8 d0,q1,d2',
       'vpmax.u64 d0,d1,d2', 'vpadd.i8 d0', 'vaddhn.i8 d0,q0,q1',
       'vsubhn.i16 q0,q1,q2', 'vraddhn.i32 d0,d1,q1', 'vrsubhn.i64 d0,q0,d1',
       'vaddhn.f32 d0,q0,q1')


def operations():
    for name in OPS:
        yield 'bl ' + name
    for w in (16, 32, 64):
        for op in ('vaddhn', 'vsubhn', 'vraddhn', 'vrsubhn'):
            yield f'{op}.s{w} d1,q0,q1'
            yield f'{op}.u{w} d0,q1,q0'
            yield f'vmov.i8 q0,#255\n{op}.i{w} d0,q0,q0'
    yield 'mov r2,#0x08000000\nvmsr fpscr,r2\nvrsubhn.i64 d1,q0,q1'
    yield from ('vpadd.i8 d0,d1', 'vpmin.u16 d0,d2', 'vpmax.s32 d1,d0')
    for w in (8, 16, 32):
        yield f'vshll.i{w} q0,d1,#{w}'
        yield f'vpadd.i{w} d0,d0,d1'
        for kind in ('s', 'u'):
            for amount in (1, w - 1, w):
                yield f'vshll.{kind}{w} q0,d0,#{amount}'
            for reg in ('d0', 'q0'):
                for op in ('vpaddl', 'vpadal'):
                    yield f'{op}.{kind}{w} {reg},{reg}'
            for op in ('vpmax', 'vpmin'):
                yield f'{op}.{kind}{w} d1,d0,d1'
    # Force sign boundaries, accumulator wrap and a pre-existing QC bit.
    yield 'vmov.i8 q0,#255\nvpadal.u32 q0,q0'
    yield 'vmov.i8 q0,#255\nvpaddl.s32 q0,q0'
    yield 'mov r2,#0x80000000\nvdup.32 d1,r2\nvshll.s32 q0,d1,#31'
    yield 'mov r2,#0x08000000\nvmsr fpscr,r2\nvpadal.s16 q0,q0'


def fixtures(mode):
    functions = run([*CLANG, '-m' + mode, '-O2', '-ffreestanding', '-fno-addrsig',
                     '-S', '-x', 'c', '-', '-o', '-'], input=INTRINSICS, stdout=-1, check=True).stdout
    for name, op in OPS.items():
        body = functions.split((name + ':').encode())[1].split(b'.fnend')[0]
        if op.encode() not in body:
            raise RuntimeError((name, body))
    cases = list(operations())
    for i in range(0, len(cases), 12):
        batch = cases[i:i+12]
        yield batch, assembly(mode, functions, batch) + b"\n"


def check(tmp, batches=fixtures, invalid_forms=BAD):
    module = HERE.parent
    lower, start, obj, ref, host, src, image = (tmp / name for name in
        ('lower', 'start.o', 'pairs.o', 'reference', 'host', 'pairs.arm.s', 'pairs.zx'))
    run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-I', module, '-x', 'c', '-',
         module / '../elf/ziran_elf.c', '-lm', '-o', lower], check=True,
        input=b'#include "ziran_asm.c"\n#include "tests/arm32.c"\n')
    run([*CLANG, '-x', 'assembler', '-c', '-', '-o', start], input=START, check=True)
    for mode in ('arm', 'thumb'):
        for op in invalid_forms:
            invalid = f'.syntax unified\n.fpu neon\n.{mode}\nmain: {op}\nbx lr\n'.encode()
            bad = run([lower], input=invalid, capture_output=True)
            clang = run([*CLANG, '-x', 'assembler', '-c', '-', '-o', obj], input=invalid, capture_output=True)
            if bad.returncode != 1 or b'ARM line' not in bad.stderr or bad.stdout or not clang.returncode:
                raise RuntimeError((mode, op, bad.returncode, clang.returncode))
        total = 0
        for batch, text in batches(mode):
            src.write_bytes(text)
            run([*CLANG, '-c', src, '-o', obj], check=True)
            run(['ld.lld-19', start, obj, '-o', ref], check=True)
            expected = run(['qemu-arm', '-cpu', 'cortex-a15', ref], stdout=-1, check=True).stdout
            if len(expected) != 17 * len(batch):
                raise RuntimeError((mode, batch, len(expected)))
            code = run([lower], input=text, stdout=-1, check=True).stdout
            run(['cc', '-std=c99', '-x', 'c', '-', '-lm', '-o', host], input=code, check=True)
            run([BUILD / 'ziran-compile', 'build', src, '-o', image], check=True, stdout=-1)
            src.unlink()
            run([BUILD.parent / 'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
            for cmd in ([host], [BUILD / 'ziran-run', image]):
                actual = run(cmd, stdout=-1, check=True, timeout=10).stdout
                if actual != expected:
                    raise RuntimeError((mode, cmd, batch, expected, actual))
            image.unlink()
            total += len(batch)
        print(mode, total, 'results and QC matched QEMU, C99 and saved ZX;', len(invalid_forms), 'invalid forms rejected')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-pairs-') as folder:
        check(Path(folder))
