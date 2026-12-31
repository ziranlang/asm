"""Exercise optimized GCC and Clang resampling and straight-alpha conversion."""
import os
from pathlib import Path
import runpy
import struct
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
SOURCE = b'''
// Two adjacent source rows, two horizontal samples per output pixel.
void resize(float *restrict out, const float *restrict a, const float *restrict b,
            unsigned n, float x, float y) {
    for (unsigned long i=0; i<n; i++) {
        float p=a[2*i]+x*(a[2*i+1]-a[2*i]);
        float q=b[2*i]+x*(b[2*i+1]-b[2*i]);
        out[i]=__builtin_roundevenf(p+y*(q-p));
    }
}
// Convert nontransparent premultiplied RGBA to straight RGBA.
void straight(float *restrict dst, const float *restrict src, unsigned n) {
    for (unsigned i=0; i<n; i++,dst+=4,src+=4) {
        float a=src[3];
        dst[0]=src[0]/a;
        dst[1]=src[1]/a;
        dst[2]=src[2]/a;
        dst[3]=a;
    }
}
'''


alpha = runpy.run_path(str(Path(__file__).with_name('arm64-alpha.py')))
label, observe = alpha['label'], alpha['observe_buffer']
BAD = ['frintn.8b v0,v1', 'frintp.1d v0,v1', 'frinta.4s v0,v1.4s',
       'frintm.4s v0,v1[0]', 'frintn.2s s0,s1', 'frintz.4s v0,v1,v2',
       'fdiv.4s v0,v1,v2[1]', 'fdiv.4s v0,v1', 'fdiv.16b v0,v1,v2',
       'fdiv.2d v0,v1,v2.2d', 'fdiv.1d v0,v1,v2']


def compiled():
    gcc = os.environ.get('AARCH64_GCC', 'aarch64-linux-gnu-gcc')
    bodies = []
    for compiler, suffix in [([gcc], ''), (['clang-19', '--target=arm64-apple-darwin',
                                            '-fno-unroll-loops'], '.4s')]:
        raw = fx['checked'](*compiler, '-std=c99', '-ffreestanding', '-O3',
                            '-ffp-contract=fast', '-S', '-x', 'c', '-', '-o', '-', data=SOURCE)
        # Retain all instructions and local branches under ELF directives.
        lines = [line.split(';')[0].strip() for line in raw.decode().splitlines()]
        body = '\n'.join(s for s in lines if s and (s.endswith(':') or not s.startswith('.')))
        for op in ('ld2', 'fmla', 'frintn', 'ld4', 'fdiv', 'st4'):
            assert op + suffix + '\t' in body, (compiler, op)
        bodies.append(body + '\n')
    return ''.join(bodies)


# The first two footprints hit 0.5 and 1.5 at the center. Others include
# opposite gradients, the byte limits and a nonuniform final scalar tail.
TOP = [0, 1, 1, 2, 255, 0, 0, 255, 255, 255, 2, 6, 25, 93, 129, 127, 3, 241]
BOTTOM = [1, 0, 2, 1, 0, 255, 254, 0, 255, 255, 9, 33, 72, 183, 1, 128, 64, 7]
PIXELS = [(a/4, a/2, a, a) for a in (1, .5, .25, .125, .75, 1/256, 255/256, 1, .375)]
PAD = bytes([0xa5])*160
DATA = ('\n.section .rodata\n' + label('row0', bytes(4)+struct.pack('<18f', *TOP)) +
        label('row1', bytes(12)+struct.pack('<18f', *BOTTOM)) + label('blank', PAD) +
        label('premul', bytes(8)+alpha['floats'](PIXELS)) +
        label('ties', struct.pack('<4f', -.5, 1.5, 2.5, -3.5)) +
        label('divisors', struct.pack('<4f', 0., -0., 3., float('inf'))) +
        label('special', struct.pack('<4I', 0, 0x3f800000, 0x7f800001, 0x80000000)) + '.text\n')


def cases():
    for prefix in ('', '_'):
        for count in (0, 1, 3, 4, 5, 7, 8, 9):
            offset = 4 if count % 2 else 0
            for x, y in ((.5, .5), (.25, .75)):
                want = bytearray(PAD[:48])
                for i in range(count):
                    j = 2*i
                    value = ((1-x)*(1-y)*TOP[j] + x*(1-y)*TOP[j+1] +
                             (1-x)*y*BOTTOM[j] + x*y*BOTTOM[j+1])
                    struct.pack_into('<f', want, offset+4*i, round(value))
                call = (f'add x0,sp,#{offset}; adr x1,row0; add x1,x1,#4; adr x2,row1; '
                        f'add x2,x2,#12; mov w3,#{count}; fmov s0,#{x}; fmov s1,#{y}; '
                        f'bl {prefix}resize')
                yield from observe('blank', call, want)
            want = bytearray(PAD)
            for i, (_, _, _, a) in enumerate(PIXELS[:count]):
                struct.pack_into('<4f', want, offset+16*i, .25, .5, 1, a)
            call = (f'add x0,sp,#{offset}; adr x1,premul; add x1,x1,#8; '
                    f'mov w2,#{count}; bl {prefix}straight')
            yield from observe('blank', call, want)


def edge_cases():
    # Check sign-preserving zero, rounding ties, invalid divisions and sticky FPSR.
    for mode in 'napmzix':
        for shape in ('2s', '4s'):
            yield f'msr fpsr,xzr; ldr q0,ties; frint{mode}.{shape} v0,v0'
            yield 'mrs x4,fpsr; fmov d0,x4'
    for source in ('ties', 'special'):
        yield (f'msr fpsr,xzr; ldr q1,{source}; ldr q0,divisors; '
               'fdiv.4s v0,v1,v0')
        yield 'mrs x4,fpsr; fmov d0,x4'


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-bilinear-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, BAD, DATA)
        probes, expected = zip(*cases())
        fx['verify'](tmp, True, lower, *fx['observations']([*probes, *edge_cases()], DATA, compiled()))
        raw = fx['checked']('qemu-aarch64', tmp / 'native')
        for i, want in enumerate(expected):
            off = 18*i
            got = raw[off:off+8] + raw[off+9:off+17]
            if got != want:
                raise AssertionError(f'chunk {i}: {got.hex()} != {want.hex()}')
        print(f'{len(expected)} full chunks matched independent Python pixel math')
