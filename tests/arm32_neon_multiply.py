"""Clang-generated and overlapping NEON multiply forms, including sticky QC."""
from pathlib import Path
from struct import pack
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_neon import BUILD, CLANG, HERE, START, assembly

FUNCTIONS = '''
#include <arm_neon.h>
poly16x8_t poly(poly8x8_t a,poly8x8_t b){return vmull_p8(a,b);}
int32x4_t addwide(int32x4_t a,int16x4_t b){return vaddw_s16(a,b);}
uint64x2_t subwide(uint64x2_t a,uint32x2_t b){return vsubw_u32(a,b);}
uint16x8_t distance(int8x8_t a,int8x8_t b){return vabdl_s8(a,b);}
uint32x4_t total(uint32x4_t a,uint16x4_t b,uint16x4_t c){return vabal_u16(a,b,c);}
int32x4_t widen(int16x4_t a,int16x4_t b){return vmull_lane_s16(a,b,2);}
uint32x4_t add(uint32x4_t a,uint16x4_t b,uint16x4_t c){return vmlal_lane_u16(a,b,c,3);}
uint64x2_t sub(uint64x2_t a,uint32x2_t b,uint32x2_t c){return vmlsl_lane_u32(a,b,c,1);}
int32x4_t twice(int16x4_t a,int16x4_t b){return vqdmull_lane_s16(a,b,1);}
int32x4_t plus(int32x4_t a,int16x4_t b,int16x4_t c){return vqdmlal_lane_s16(a,b,c,3);}
int64x2_t minus(int64x2_t a,int32x2_t b,int32x2_t c){return vqdmlsl_lane_s32(a,b,c,0);}
int16x8_t high(int16x8_t a,int16x4_t b){return vqdmulhq_lane_s16(a,b,2);}
int32x4_t rounded(int32x4_t a,int32x2_t b){return vqrdmulhq_lane_s32(a,b,1);}
int16x8_t mac(int16x8_t a,int16x8_t b,int16x4_t c){return vmlaq_lane_s16(a,b,c,2);}
'''
OPS = dict(widen='vmull.s16', add='vmlal.u16', sub='vmlsl.u32', twice='vqdmull.s16',
           plus='vqdmlal.s16', minus='vqdmlsl.s32', high='vqdmulh.s16',
           rounded='vqrdmulh.s32', mac='vmla.i16')
WIDE = dict(poly='vmull.p8', addwide='vaddw.s16', subwide='vsubw.u32',
            distance='vabdl.s8', total='vabal.u16')
BAD = ('vmull.p8 q0,d1,d2[0]', 'vaddw.s16 q0,d1,d2', 'vabal.u32 d0,d1,d2', 'vmull.s8 q0,d1,d2[1]', 'vmlal.u32 q0,d1,d16[0]', 'vmlsl.s16 q0,d1,d8[0]',
       'vmul.i16 q0,q1,d2[4]', 'vmla.i32 d0,d1,d2[2]', 'vmls.i16 q0,q1,d2,1',
       'vqdmull.u16 q0,d1,d2', 'vqdmulh.s8 d0,d1,d2', 'vqrdmulh.s32 d0,q1,d2[1]',
       'vqdmlal.s32 q0,q1,d2', 'vqdmlsl.s16 d0,d1,d2', 'vqdmlal.s16 q0,d1,d2[-1]')


def edges():
    for w in (16, 32):
        limit = 1 << (w - 1)
        wide = 1 << (2 * w - 1)
        for op in ('vqdmull', 'vqdmlal', 'vqdmlsl', 'vqdmulh', 'vqrdmulh'):
            for a, b, acc in ((-limit, -limit, -1), (-limit, limit - 1, 0),
                              (1, 1, wide - 1), (-1, 1, -wide), (-1, limit // 2, 0),
                              (1, limit // 2, 0)):
                def dup(reg, value):
                    return f'movw r2,#{value & 65535}\nmovt r2,#{(value >> 16) & 65535}\nvdup.{w} {reg},r2'
                words = pack('<q' if w == 32 else '<ii', *([acc] * (32 // w)))
                lo, hi = (int.from_bytes(words[i:i+4], 'little') for i in (0, 4))
                init = f'movw r2,#{lo & 65535}\nmovt r2,#{lo >> 16}\nmovw r3,#{hi & 65535}\nmovt r3,#{hi >> 16}'
                high = op.endswith('h')
                left = 'q1' if high else 'd2'
                code = [init, 'vmov d0,r2,r3', 'vmov d1,r2,r3', dup(left, a), dup('d4', b),
                        f'{op}.s{w} q0,{left},d4[0]']
                product = 2 * a * b
                clipped = min(product, wide - 1)
                value = {'vqdmlal': acc + clipped, 'vqdmlsl': acc - clipped}.get(op, clipped)
                result = max(-wide, min(wide - 1, value))
                qc = product != clipped or result != value
                if high:
                    result = min(limit - 1, (product + (limit if op == 'vqrdmulh' else 0)) >> w)
                lane = result.to_bytes(w // 8 if high else w // 4, 'little', signed=True)
                yield '\n'.join(code), lane * (16 // len(lane)) + bytes([qc])


def check(tmp):
    module = HERE.parent
    lower, obj, start, ref, host, src, image = (tmp / name for name in
        ('lower', 'test.o', 'start.o', 'native', 'host', 'multiply.arm.s', 'test.zx'))
    run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-I', module, '-x', 'c', '-',
         module / '../elf/ziran_elf.c', '-lm', '-o', lower], check=True,
        input=b'#include "ziran_asm.c"\n#include "tests/arm32.c"\n')
    run([*CLANG, '-x', 'assembler', '-c', '-', '-o', start], input=START, check=True)
    for op in BAD:
        bad = run([lower], input=f'main: {op}; bx lr'.encode(), capture_output=True)
        if bad.returncode != 1 or b'ARM line' not in bad.stderr or bad.stdout:
            raise RuntimeError(op)
    for mode in ('arm', 'thumb'):
        functions = run([*CLANG, '-m' + mode, '-O2', '-ffreestanding', '-S', '-x', 'c',
                         '-', '-o', '-'], input=FUNCTIONS.encode(), stdout=-1, check=True).stdout
        for name, op in {**OPS, **WIDE}.items():
            body = functions.split((name + ':').encode())[1].split(b'.fnend')[0]
            if op.encode() not in body or (name in OPS and b'[' not in body):
                raise RuntimeError((name, body))
        cases = [(('vmov.i16 d4,#5\n' if name == 'mac' else '') + 'bl ' + name, None)
                 for name in (*OPS, *WIDE)]
        # A later exact multiply must not clear QC. An explicit VMSR must.
        saturate = 'mov r2,#32768\nvdup.16 d2,r2\nvqdmull.s16 q0,d2,d2\n'
        exact = 'vmov.i16 d2,#1\nvqdmull.s16 q0,d2,d2'
        cases += [(saturate + reset + exact, pack('<4IB', 2, 2, 2, 2, qc))
                  for reset, qc in (('', 1), ('mov r2,#0\nvmsr fpscr,r2\n', 0))]
        cases += [(op, None) for op in ('vabal.s32 q0,d0,d1', 'vaddw.u8 q0,q0,d1',
                  'vsubw.s32 q0,q0,d0', 'vabdl.u32 q0,d0,d1', 'vmul.i16 q0,q0,d1[3]', 'vmls.i32 d0,d1,d0[0]',
                  'vmlal.s32 q0,d1,d0[1]', 'vqdmull.s32 q0,d0,d1', 'vqdmlal.s16 q0,d1,d0',
                  'vqdmlsl.s32 q0,d1,d0', 'vqdmulh.s16 d0,d1,d0', 'vqrdmulh.s32 q0,q0,q1',
                  'vmov.f32 q0,#2.0\nvmov.f32 d2,#3.0\nvmla.f32 q0,q0,d2[1]')]
        cases += list(edges())
        for offset in range(0, len(cases), 12):
            batch = cases[offset:offset+12]
            text = assembly(mode, functions, [op for op, _ in batch])
            src.write_bytes(text)
            run([*CLANG, '-c', src, '-o', obj], check=True)
            run(['ld.lld-19', start, obj, '-o', ref], check=True)
            code = run([lower], input=text, stdout=-1, check=True).stdout
            run(['cc', '-std=c99', '-x', 'c', '-', '-lm', '-o', host], input=code, check=True)
            run([BUILD / 'ziran-compile', 'build', src, '-o', image], check=True, stdout=-1)
            src.unlink()
            run([BUILD.parent / 'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
            expected = run(['qemu-arm', '-cpu', 'cortex-a15', ref], stdout=-1, check=True).stdout
            for cmd in ([host], [BUILD / 'ziran-run', image]):
                actual = run(cmd, stdout=-1, check=True, timeout=10).stdout
                for i, (op, oracle) in enumerate(batch):
                    span = slice(17*i, 17*i+17)
                    if actual[span] != expected[span] or (oracle and oracle != expected[span]):
                        raise RuntimeError((mode, cmd, op, actual[span], expected[span], oracle))
                if len(expected) != 17 * len(batch) or actual != expected:
                    raise RuntimeError((cmd, len(actual), len(expected)))
            image.unlink()
        print(mode, len(cases), 'multiply results and QC matched QEMU, C99 and saved ZX')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='neon-multiply-') as folder:
        check(Path(folder))
