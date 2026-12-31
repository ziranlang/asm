"""Compare AArch32 FP16 integral rounding, scalar register writes and FPSCR."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_abi import setup
from arm32_neon_half_integer import PROFILE, compare
from arm32_units import CLANG, compile_unit
from arm32_vfp import assembly

LOOPS = '''
#include <arm_neon.h>
void snap(float16_t *d, const float16_t *s, unsigned n) {
    for (; n>=8; n-=8, d+=8, s+=8)
        vst1q_f16(d, vrndnq_f16(vld1q_f16(s)));
    if (n>=4) vst1_f16(d, vrndn_f16(vld1_f16(s)));
}
'''
CALLER = '''
extern int getchar(void), putchar(int);
extern void snap(__fp16 *,const __fp16 *,unsigned);
int main(void) {
    union {unsigned short u[34]; __fp16 h[34];} x,y;
    unsigned n=getchar();
    for(unsigned i=0;i<34;i++) {
        x.u[i]=(i*997+0x3000)^((i&1)<<15);
        y.u[i]=0xdead;
    }
    snap(y.h+1,x.h+1,n);
    for(unsigned i=0;i<34;i++) {
        putchar(y.u[i]&255); putchar(y.u[i]>>8);
    }
    return 0;
}
'''
INVALID = ('vrintr.f16 d0,d1', 'vrintr.f16 q0,q1', 'vrintn.f16 d0,q1',
           'vrintm.f16 q0,d0', 'vrintp.f16 s0,d0', 'vrintx.f16 s0,s32',
           'vrinta.f16.f32 q0,q1', 'vrintz.f16 q0,q1,#1', 'vrintx.f16 s0,[s1]',
           'vrintp.f16 d1,d2!', 'vrintn.f16 q16,q0')


def probes():
    # Halfway values, both zero signs, subnormals, infinities, and NaN payloads.
    values = (0x3800, 0xbe00, 0x4100, 0xb401, 0, 0x8000, 1, 0x83ff,
              0x7c00, 0xfc00, 0x7d01, 0xfe42, 0x7bff, 0x6401, 0x3bff, 0xc180)
    groups = [sum(x << (16*j) for j, x in enumerate(values[i:i+4]))
              for i in range(0, len(values), 4)]
    for mode in 'anpmzrx':
        op = f'vrint{mode}.f16'
        for i, bits in enumerate(values):
            flags = 0x08000002 | ((i % 4) << 22)
            # Odd S destination aliases the high word of D0. Verify that
            # both the untouched word and the cleared upper half survive.
            yield flags, op+' s1,s2', (0xdeadbeef12345678, 0xaaaa0000 | bits, 0)
        for control in (0, 0x400000, 0x800000, 0xc00000):
            for bits in (0x3800, 0xb800, 0x3e00, 0xc100):
                yield control, op+' s0,s0', (0xabcddcba55550000 | bits, 0, 0)
        for control in (0x80000, 0x2000000, 0x4000000):
            for bits in (1, 0x83ff, 0x7d11, 0xfe42):
                yield control, op+' s0,s3', (0, bits << 32, 0)
        if mode == 'r':
            continue
        for flags in (0, 0x04c00002, 0x480000, 0x00800001):
            for i, bits in enumerate(groups):
                yield flags, op+' d0,d1', (0, bits, 0)
                yield flags, op+'.f16 q0,q0\nvmov d0,d1', (groups[i-1], bits, 0)


def suite(tmp, mode):
    loops = compile_unit(mode, LOOPS, '-O3', '-mcpu=cortex-a55', '-march=armv8.2-a+fp16',
                         '-mfloat-abi=softfp')
    assert all(b'vrintn.f16\t'+reg in loops for reg in (b'd', b'q'))
    caller = compile_unit(mode, CALLER, '-fno-vectorize', '-fno-slp-vectorize')
    compare(tmp, mode, [caller, loops], (0, 3, 4, 7, 8, 12, 15, 16, 28, 31, 32), 68)
    for target in (b'.fpu neon-vfpv4', PROFILE+b'\n.arch_extension nofp16', PROFILE):
        for op in INVALID if target == PROFILE else ('vrintn.f16 q0,q1', 'vrintx.f16 s0,s1'):
            text = assembly(mode, [(0, op, (0, 0, 0))]).replace(b'.fpu neon-vfpv4', target)
            bad = run([tmp/'lower'], input=text, capture_output=True)
            assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, op
            assert run(CLANG + ['-x', 'assembler', '-c', '-', '-o', tmp/'bad.o'],
                       input=text, capture_output=True).returncode, op
    rows = list(probes())
    for i in range(0, len(rows), 24):
        batch = rows[i:i+24]
        text = assembly(mode, batch).replace(b'.fpu neon-vfpv4', PROFILE)
        compare(tmp, mode, [text], (0,), 12*len(batch))
    print(mode, len(rows), 'FP16 rounding and FPSCR probes, 11 loop lengths and negatives passed')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-half-round-') as folder:
        tmp = Path(folder)
        setup(tmp)
        for mode in ('arm', 'thumb'):
            suite(tmp, mode)
