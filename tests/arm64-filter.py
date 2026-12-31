"""Optimized 2x2 box filter and BF16 image packing, including scalar tails."""
import os
from pathlib import Path
import runpy
import struct
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
alpha = runpy.run_path(str(Path(__file__).with_name('arm64-alpha.py')))
label, observe = alpha['label'], alpha['observe_buffer']
ARCH = 'armv8.6-a+bf16'
SOURCE = b'''
#include <arm_neon.h>
void brighten(unsigned char *d, const unsigned char *a, const unsigned char *b,
              unsigned blocks, unsigned char bias) {
    for (; blocks; blocks--, d+=8, a+=16, b+=16) {
        uint16x8_t sum = vpaddlq_u8(vld1q_u8(a));
        sum = vpadalq_u8(sum, vld1q_u8(b));
        vst1_u8(d, vqadd_u8(vrshrn_n_u16(sum, 2), vdup_n_u8(bias)));
    }
}
void pack(bfloat16_t *d, const float *p, unsigned n) {
    for (; n>=8; n-=8, p+=8, d+=8) {
        bfloat16x4_t lo = vcvt_bf16_f32(vld1q_f32(p));
        vst1q_bf16(d, vcvtq_high_bf16_f32(vcombine_bf16(lo,lo), vld1q_f32(p+4)));
    }
    while (n--) *d++ = vcvth_bf16_f32(*p++);
}
'''


def compiled():
    gcc = os.environ.get('AARCH64_GCC', 'aarch64-linux-gnu-gcc')
    bodies = []
    for compiler in ([gcc], ['clang-19', '--target=arm64-apple-darwin']):
        raw = fx['checked'](*compiler, '-march='+ARCH, '-std=c99', '-ffreestanding',
                            '-O3', '-fno-unroll-loops', '-S', '-x', 'c', '-', '-o', '-', data=SOURCE)
        lines = [line.split(';')[0].strip() for line in raw.decode().splitlines()]
        body = '\n'.join(s for s in lines if s and (s.endswith(':') or not s.startswith('.')))
        ops = {line.split()[0].split(".")[0] for line in body.splitlines()}
        assert {"uaddlp", "uadalp", "rshrn", "uqadd", "bfcvt", "bfcvtn", "bfcvtn2"} <= ops
        bodies.append(body + '\n')
    return ''.join(bodies)


PAD = bytes(range(48))
TOP = bytes([0, 0, 255, 255] + [(i*73+1) % 256 for i in range(44)])
BOTTOM = bytes([0, 2, 255, 255] + [(i*17+5) % 256 for i in range(44)])
BITS = [0x3f808000, 0x3f818000, 0xbf808001, 0xbf817fff,
        0x7f7fffff, 0xff7fffff, 0x7f800000, 0xff800000,
        1, 0x80008000, 0x007fffff, 0x80800000,
        0x7f800001, 0xffc12345, 0, 0x80000000,
        0x3f800000, 0xc0000000, 0x40400000, 0x40800000]
DATA = ('\n.section .rodata\n' + label('blank', PAD) + label('toprow', TOP) +
        label('bottomrow', BOTTOM) + label('samples', struct.pack('<20I', *BITS)) + '.text\n')
BAD = ['bfcvt s0,s1', 'bfcvt h0,d1', 'bfcvt h0,v1.s[0]', 'bfcvtn v0.8h,v1.4s',
       'bfcvtn2 v0.4h,v1.4s', 'bfcvtn v0.4h,v1.2s', 'bfcvtn.4h v0,v1[0]',
       'bfcvtn2.8h v0,v1,v2', 'uadalp v0.8h,v1.8b', 'rshrn v0.8b,v1.8h,#9',
       'uqadd v0.8b,v1.8b,v2.16b']


def cases():
    for prefix in ('', '_'):
        for blocks, bias in ((0, 1), (1, 0), (3, 97)):
            want = bytearray(PAD)
            for i in range(8*blocks):
                j = 2*i
                total = sum(TOP[j:j+2]) + sum(BOTTOM[j:j+2])
                want[3+i] = min(255, (total+2)//4 + bias)
            call = (f'add x0,sp,#3; adr x1,toprow; adr x2,bottomrow; mov w3,#{blocks}; '
                    f'mov w4,#{bias}; bl {prefix}brighten')
            yield from observe('blank', call, want)
        for count in (0, 1, 7, 8, 19):
            want = bytearray(PAD)
            for i, bits in enumerate(BITS[:count]):
                if bits & 0x7fffffff > 0x7f800000:
                    packed = (bits >> 16) | 64
                else:
                    packed = (bits + 0x7fff + ((bits >> 16) & 1)) >> 16
                struct.pack_into('<H', want, 2+2*i, packed)
            call = f'add x0,sp,#2; adr x1,samples; mov w2,#{count}; bl {prefix}pack'
            yield from observe('blank', call, want)


def edges():
    for mode in (0, 1, 2, 3, 4, 8):
        for offset in (0, 16, 32, 48):
            yield (f'mov x4,#{mode << 22}; msr fpcr,x4; mov x4,#2; msr fpsr,x4; '
                   f'ldr q0,samples+{offset}; bfcvtn2 v0.8h,v0.4s')
            yield 'mrs x4,fpsr; fmov d0,x4'
            yield f'ldr q0,samples+{offset}; bfcvtn v0.4h,v0.4s'
            yield f'ldr q0,samples+{offset}; bfcvt h0,s0'


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-filter-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['CLANG'].append('-march='+ARCH)
        fx['reject_forms'](lower, BAD, DATA)
        loops, expected = zip(*cases())
        source, probes = fx['observations']([*loops, *edges()], DATA, compiled())
        source = source.replace(b'.arch armv8-a', b'.arch ' + ARCH.encode())
        fx['verify'](tmp, True, lower, source, probes)
        raw = fx['checked']('qemu-aarch64', tmp / 'native')
        for i, want in enumerate(expected):
            off = 18*i
            got = raw[off:off+8] + raw[off+9:off+17]
            if got != want:
                raise AssertionError(f'chunk {i}: {got.hex()} != {want.hex()}')
        print(f'{len(expected)} chunks matched Python filter and packing math')
