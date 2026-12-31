"""Compare every result byte and QC for ARMv7/Thumb NEON bit and shift operations."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_neon import CLANG, assembly
from arm32_neon_pairs import check

INTRINSICS = b'''
#include <arm_neon.h>
uint8x16_t population(uint8x16_t a) {return vcntq_u8(a);}
int16x8_t signs(int16x8_t a) {return vclsq_s16(a);}
uint32x4_t zeros(uint32x4_t a) {return vclzq_u32(a);}
int32x4_t absolute(int32x4_t a) {return vqabsq_s32(a);}
int8x16_t negate(int8x16_t a) {return vqnegq_s8(a);}
uint16x8_t insert(uint16x8_t a,uint16x8_t b) {return vsliq_n_u16(a,b,7);}
int32x4_t rounded(int32x4_t a,int32x4_t b) {return vrsraq_n_s32(a,b,13);}
int16x8_t variable(int16x8_t a,int16x8_t b) {return vshlq_s16(a,b);}
uint64x2_t nearest(uint64x2_t a,int64x2_t b) {return vrshlq_u64(a,b);}
int8x16_t clamp(int8x16_t a,int8x16_t b) {return vqshlq_s8(a,b);}
uint32x4_t both(uint32x4_t a,int32x4_t b) {return vqrshlq_u32(a,b);}
uint16x8_t positive(int16x8_t a) {return vqshluq_n_s16(a,3);}
'''
OPS = dict(population='vcnt.8', signs='vcls.s16', zeros='vclz.i32', absolute='vqabs.s32',
           negate='vqneg.s8', insert='vsli.16', rounded='vrsra.s32',
           variable='vshl.s16', nearest='vrshl.u64', clamp='vqshl.s8',
           both='vqrshl.u32', positive='vqshlu.s16')
BAD = ('vcnt.16 d0,d1', 'vclz.i64 q0,q1', 'vcls.u16 q0,q1', 'vqabs.s64 d0,d1',
       'vqneg.s32 s0,s1', 'vqabs.s8 d0,q1', 'vclz.i8 q0,q1,q2', 'vsli.8 d0,q1,#1',
       'vsri.64 q0,q1,#0', 'vrshr.s16 d0,d1,#17', 'vrsra.u32 d0,q1,#1',
       'vsra.s8 d0,d1,r2', 'vshr.u64 q0,q1,#65', 'vsli.16 d0,d1,r2',
       'vshl.i8 q0,q1,q2', 'vqshl.s16 q0,q1,d2', 'vqrshl.s32 s0,s1,s2',
       'vrshl.s8 d0,d1,#3', 'vqshlu.u8 d0,d1,#1', 'vqshlu.s32 q0,q1,q2',
       'vqrshl.u64 d0,d1,#1', 'vqshl.i32 d0,d1,#2', 'vshl.f32 q0,q1,q2')


def operations():
    for name in OPS:
        yield 'bl ' + name
    yield 'vshl.i8 d0,#1'
    yield 'vrshl.s16 q0,q1'
    yield 'vqrshl.u32 d1,d0'
    yield 'mov r2,#0x08000000\nvmsr fpscr,r2\nvqshl.s16 q0,q1,#0'
    for w in (8, 16, 32, 64):
        # Replicate nonzero upper bytes to catch counts read as whole lanes.
        for op in ('vshl', 'vrshl', 'vqshl', 'vqrshl'):
            for kind in ('s', 'u'):
                yield f'{op}.{kind}{w} q0,q1,q0'
                for n in (-128, -w, -1, w, 127):
                    yield (f'vmov.i8 d0,#255\nvmov.i8 d1,#{n & 255}\n'
                           f'{op}.{kind}{w} d0,d0,d1')
        for op in ('vqshl.s', 'vqshl.u', 'vqshlu.s'):
            for n in (0, w-1):
                yield f'{op}{w} q0,q0,#{n}'
        # -1 shifted to the sign bit fits exactly. -2 must set QC.
        for value in (255, 254):
            yield (f'vmov.i8 d0,#255\nmov r2,#{value}\nvmov.8 d0[0],r2\n'
                   f'vqshl.s{w} d0,d0,#{w-1}')
    yield 'vcnt.8 d0,d0'
    for w in (8, 16, 32):
        for op in ('vcls.s', 'vclz.i', 'vqabs.s', 'vqneg.s'):
            yield f'{op}{w} q0,q0'
            yield f'{op}{w} d1,d2'
        for op in ('vqabs', 'vqneg'):
            yield f'mov r2,#{1 << (w-1)}\nvdup.{w} q0,r2\n{op}.s{w} q0,q0'
    yield 'mov r2,#0x08000000\nvmsr fpscr,r2\nvqabs.s8 q0,q1'
    for w in (8, 16, 32, 64):
        for n in (0, 1, w-1):
            yield f'vsli.{w} q0,q1,#{n}'
            yield f'vsri.{w} d0,d1,#{w-n}'
        for op in ('vshr', 'vrshr', 'vsra', 'vrsra'):
            for kind in ('s', 'u'):
                yield f'{op}.{kind}{w} q0,q0,#{w}'
                yield f'{op}.{kind}{w} d1,d0,#{w//2}'
    yield 'vmov.i8 q0,#255\nvrshr.u64 q0,q0,#1'
    yield 'vmov.i8 q0,#255\nvrsra.s64 q0,q0,#64'


def batches(mode):
    functions = run([*CLANG, '-m' + mode, '-O2', '-ffreestanding', '-fno-addrsig',
                     '-S', '-x', 'c', '-', '-o', '-'], input=INTRINSICS, stdout=-1, check=True).stdout
    for name, op in OPS.items():
        body = functions.split((name + ':').encode())[1].split(b'.fnend')[0]
        assert op.encode() in body, (name, body)
    cases = list(operations())
    for i in range(0, len(cases), 12):
        batch = cases[i:i+12]
        yield batch, assembly(mode, functions if i == 0 else b'', batch) + b'\n'


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-bits-') as folder:
        check(Path(folder), batches, BAD)
