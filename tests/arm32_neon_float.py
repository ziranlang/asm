"""Compare ARMv7 Advanced SIMD binary32 lane bits and complete FPSCR with QEMU."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_vfp import CLANG, check

INTRINSICS = b'''
#include <arm_neon.h>
float32x2_t distance(float32x2_t a,float32x2_t b){return vabd_f32(a,b);}
float32x2_t pairadd(float32x2_t a,float32x2_t b){return vpadd_f32(a,b);}
float32x2_t pairmin(float32x2_t a,float32x2_t b){return vpmin_f32(a,b);}
float32x2_t pairmax(float32x2_t a,float32x2_t b){return vpmax_f32(a,b);}
uint32x2_t unsigned_fixed(float32x2_t a){return vcvt_n_u32_f32(a,7);}
float32x2_t signed_fixed(int32x2_t a){return vcvt_n_f32_s32(a,5);}
int32x2_t truncate(float32x2_t a){return vcvt_s32_f32(a);}
float32x2_t convert(uint32x2_t a){return vcvt_f32_u32(a);}
float32x2_t reciprocal(float32x2_t a,float32x2_t b){return vrecps_f32(a,b);}
float32x2_t rootstep(float32x2_t a,float32x2_t b){return vrsqrts_f32(a,b);}
'''
OPS = dict(distance='vabd.f32', pairadd='vpadd.f32', pairmin='vpmin.f32',
           pairmax='vpmax.f32', unsigned_fixed='vcvt.u32.f32', signed_fixed='vcvt.f32.s32',
           truncate='vcvt.s32.f32', convert='vcvt.f32.u32',
           reciprocal='vrecps.f32', rootstep='vrsqrts.f32')
INVALID = ('vpadd.f32 q0,q1,q2', 'vpmax.f64 d0,d1,d2', 'vpmin.f32 d0,d1,q1',
           'vabd.f64 d0,d1,d2', 'vmax.f32 s0,s1,s2', 'vmin.f64 q0,q1,q2',
           'vcvt.f64.f32 q0,d1', 'vcvt.s32.f64 d0,q1', 'vcvt.f32.f64 d0,q1',
           'vmla.f32 d0,d1', 'vclt.f32 d0,d1', 'vfms.f32 q0,q1',
           'vrecps.f64 d0,d1,d2', 'vrsqrts.f32 s0,s1,s2', 'vrecps.f32 q0,d1,q2')


def functions(mode):
    text = run([*CLANG, '-m' + mode, '-O2', '-ffreestanding', '-fno-addrsig',
                '-S', '-x', 'c', '-', '-o', '-'], input=INTRINSICS, stdout=-1, check=True).stdout
    for name, op in OPS.items():
        body = text.split(('\n' + name + ':').encode())[1].split(b'.fnend')[0]
        assert op.encode() in body, (name, body)
    return text


def lanes(lo, hi):
    return lo | hi << 32


def cases():
    sign, one, inf = 0x80000000, 0x3f800000, 0x7f800000
    normal, quiet, signaling = 0x800000, 0xffc12345, 0x7f800123
    inputs = [(lanes(sign, 0), lanes(0, sign), lanes(sign, sign)),
              (lanes(quiet, signaling), lanes(one, quiet), lanes(signaling, one)),
              (lanes(1, sign | 1), lanes(normal, sign | normal), lanes(one-1, one-1)),
              (lanes(inf, sign | inf), lanes(inf, 0), lanes(inf | sign, inf)),
              (lanes(inf-1, one+1), lanes(one+1, one+1), lanes(0x40000000, one-2)),
              (lanes(0xcf000001, 0x4f800000), lanes(0x33800000, 0x3fc00000), lanes(one, one))]
    for values in inputs:
        for name in OPS:
            yield 0x08c00002, 'bl ' + name, values
        for op in ('vadd', 'vsub', 'vmul', 'vmla', 'vmls', 'vfma', 'vfms', 'vabd',
                   'vmin', 'vmax', 'vcge', 'vceq', 'vacgt', 'vpmin', 'vpmax', 'vpadd'):
            yield 0x00400002, f'{op}.f32 d0,d1,d2', values
        for op in ('vadd', 'vmul', 'vabd', 'vmin', 'vcge', 'vaclt', 'vpadd', 'vpmax'):
            yield 0, f'{op}.f32 d0,d1', values
        yield 0, 'vmla.f32 d0,d1,d2[1]', values
        yield 0, 'vceq.f32 d0,#0', values
    for op in ('vrecps', 'vrsqrts'):
        for a, b in ((lanes(0, sign | 1), lanes(inf, inf | sign)),
                     (lanes(normal, inf-1), lanes(normal, 0x40000000)),
                     (lanes(one+1, one+2), lanes(0x3ffffffe, 0x403ffffd)),
                     (lanes(signaling, quiet), lanes(0, sign))):
            yield 0x00c00002, f'{op}.f32 d0,d1', (a, b, 0)
            yield 0, f'{op}.f32 q0,q0,q0', (a, b, 0)
    for mode in range(4):
        for op in ('vcvt.f32.u32', 'vcvt.f32.s32', 'vcvt.u32.f32', 'vcvt.s32.f32'):
            for x in (lanes(0x01000001, 0xffffffff), lanes(0xbfc00000, 0x3fc00000),
                      lanes(1, sign | 1), lanes(quiet, signaling)):
                yield mode << 22, op + ' d0,d0', (x, 0, 0)
        yield mode << 22, 'vadd.f32 s0,s1', (lanes(one, 0x33800000), 0, 0)


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-neon-float-') as folder:
        check(Path(folder), cases, INVALID, functions=functions)
