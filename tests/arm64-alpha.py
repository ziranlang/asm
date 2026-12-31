"""Compare compiled source-over and premultiplication with independent pixel math."""
from pathlib import Path
import runpy
import struct
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
SOURCE = b'''
#include <arm_neon.h>
// Premultiplied RGBA, permitting source and destination to be identical.
void over(float *dst, const float *src, unsigned n) {
    for (unsigned i=0; i<n; i++, dst+=4, src+=4) {
        float k=1-src[3];
        dst[0]=src[0]+dst[0]*k;
        dst[1]=src[1]+dst[1]*k;
        dst[2]=src[2]+dst[2]*k;
        dst[3]=src[3]+dst[3]*k;
    }
}
static inline uint8x8_t scale(uint8x8_t x, uint8x8_t a) {
    uint16x8_t t=vmlal_u8(vdupq_n_u16(128),x,a);
    return vshrn_n_u16(vsraq_n_u16(t,t,8),8);
}
void premul(uint8_t *p, unsigned n) {
    while (n>=8) {
        uint8x8x4_t v=vld4_u8(p);
        v.val[0]=scale(v.val[0],v.val[3]);
        v.val[1]=scale(v.val[1],v.val[3]);
        v.val[2]=scale(v.val[2],v.val[3]);
        vst4_u8(p,v);
        p+=32; n-=8;
    }
    while (n--) {
        for (int c=0; c<3; c++) p[c]=(p[c]*p[3]+127)/255;
        p+=4;
    }
}
'''


def compiled():
    raw = fx['checked']('clang-19', '--target=arm64-apple-darwin', '-std=c99',
                        '-ffreestanding', '-O3', '-ffp-contract=off', '-fno-unroll-loops',
                        '-S', '-x', 'c', '-', '-o', '-', data=SOURCE)
    lines = [line.split(';')[0].strip() for line in raw.decode().splitlines()]
    return '\n'.join(line for line in lines if line and not line.startswith('.')) + '\n'


BAD = ['fadd.4s v0,v1,v2[1]', 'fsub.8b v0,v1,v2', 'fadd.1d v0,v1,v2',
       'fsub.4s v0,v1.4s,v2', 'fadd.4s v0,v1', 'fmov.4s v0,#0.0',
       'fmov.2d v1,#1.1', 'fmov.4s v0,#32.0', 'fmov.4s v0,v1', 'fmov.1d v0,#1.0',
       'mov s0,v1[4]', 'mov w0,v1[1]', 'mov v0.4s,v1[1]']
# Exact binary fractions make the expected source-over pixels independent of
# intermediate FP rounding. Inputs are premultiplied, including alpha zero.
ALPHA = (0, 256, 1, 255, 128, 127, 129, 64, 192)
SRC = [(a/256, a/512, a/1024, a/256) for a in ALPHA]
DST = [(a/1024, a/256, a/512, a/256) for a in reversed(ALPHA)]
BYTES = [(255, (37*i+1) % 256, (129*i+127) % 256, a)
         for i, a in enumerate((0, 255, 1, 254, 127, 128, 129, 2, 253, 85, 170,
                                64, 192, 3, 252, 0, 255))]


def floats(pixels):
    return b''.join(struct.pack('<4f', *pixel) for pixel in pixels)


def guard(data, start, size):
    return bytes([0xa5])*start + data + bytes([0x59])*(size-start-len(data))


def label(name, data):
    return f'.p2align 4\n{name}:\n' + ''.join(
        '.byte ' + ','.join(map(str, data[i:i+16])) + '\n' for i in range(0, len(data), 16))


DATA = ('\n.section .rodata\n' + label('srcpix', guard(floats(SRC), 12, 160)) +
        label('dstpix', guard(floats(DST), 4, 160)) +
        label('rgba', guard(bytes(x for p in BYTES for x in p), 3, 80)) + '.text\n')


def observe_buffer(name, call, expected):
    # Keep the whole allocation, including the prefix, tail and suffix guards.
    size = len(expected)
    setup = f'sub sp,sp,#{size}; adr x3,{name}; '
    for off in range(0, size, 16):
        setup += f'ldr q0,[x3,#{off}]; str q0,[sp,#{off}]; '
    for off in range(0, size, 16):
        prefix = setup + call + '; ' if off == 0 else ''
        suffix = f'; add sp,sp,#{size}' if off+16 == size else ''
        yield prefix + f'ldr q0,[sp,#{off}]' + suffix, expected[off:off+16]


def cases():
    for count in (0, 1, 4, 5, 7, 8, 9):
        for alias in (False, True) if count == 9 else (False,):
            src = DST if alias else SRC
            result = list(DST)
            for i in range(count):
                result[i] = tuple(s+d*(1-src[i][3]) for s, d in zip(src[i], DST[i]))
            source = 'mov x1,x0' if alias else 'adr x1,srcpix; add x1,x1,#12'
            call = f'add x0,sp,#4; {source}; mov w2,#{count}; bl _over'
            yield from observe_buffer('dstpix', call, guard(floats(result), 4, 160))
    for count in (0, 1, 7, 8, 9, 15, 16, 17):
        result = bytearray()
        for i, (r, g, b, a) in enumerate(BYTES):
            for c in (r, g, b):
                result.append((c*a+127)//255 if i < count else c)
            result.append(a)
        call = f'add x0,sp,#3; mov w1,#{count}; bl _premul'
        yield from observe_buffer('rgba', call, guard(result, 3, 80))
    for imm, value in [('0x70', 1.), ('0x00', 2.), ('0xff', -1.9375), ('#31.0', 31.)]:
        yield 'fmov.4s v0,' + imm, struct.pack('<4f', *([value]*4))
    yield 'ldr q0,dstpix+4; mov s0,v0[3]', struct.pack('<f12x', DST[0][3])
    yield 'fmov.2d v0,#1.0; fadd.2d v0,v0,v0', struct.pack('<2d', 2., 2.)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-alpha-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, BAD, DATA)
        asm = compiled()
        for op in ('fmov.4s', 'fsub.4s', 'fadd.4s', 'ld4.4s', 'st4.4s', 'umlal.8h',
                   'addhn.8b', 'ld4.8b', 'st4.8b'):
            assert op + '\t' in asm, op
        probes, expected = zip(*cases())
        fx['verify'](tmp, True, lower, *fx['observations'](probes, DATA, asm))
        raw = fx['checked']('qemu-aarch64', tmp / 'native')
        for i, want in enumerate(expected):
            # Each observed doubleword is followed by a separate NZCV byte.
            off = 18*i
            got = raw[off:off+8] + raw[off+9:off+17]
            if got != want:
                raise AssertionError(f'chunk {i}: {got.hex()} != {want.hex()}')
        print(f'{len(expected)} full chunks matched independent Python results')
