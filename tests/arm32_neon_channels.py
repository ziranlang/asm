"""Clang RGB16 to BGRA8 conversion and interleaved channel list aliases."""
from pathlib import Path
from tempfile import TemporaryDirectory

from arm32_abi import setup
from arm32_units import compile_unit, verify
from arm32_vfp import check

CONVERT = '''
#include <arm_neon.h>
static inline uint8x8x4_t bgra(int16x8x3_t x) {
    return (uint8x8x4_t){{vqrshrun_n_s16(x.val[2],6), vqrshrun_n_s16(x.val[1],6),
                         vqrshrun_n_s16(x.val[0],6), vdup_n_u8(255)}};
}
void convert(unsigned char *d, const short *p, unsigned n) {
    while (n>=8) {
        vst4_u8(d,bgra(vld3q_s16(p)));
        d+=32; p+=24; n-=8;
    }
    while (n--) {
        int16x4x3_t x=vld3_dup_s16(p);
        int16x8x3_t y;
        for (int i=0;i<3;i++) y.val[i]=vcombine_s16(x.val[i],x.val[i]);
        vst4_lane_u8(d,bgra(y),0);
        d+=4; p+=3;
    }
}
'''
CALLER = '''
extern int getchar(void),putchar(int);
extern void convert(unsigned char *, const short *, unsigned);
int main(void) {
    short src[3*33]; unsigned char out[4*33+2];
    unsigned n=getchar(), flags;
    for (unsigned i=0;i<99;i++) src[i]=(short)(i*3761+32);
    src[0]=-32; src[1]=31; src[2]=16351;
    src[3]=-33; src[4]=16352; src[5]=32767;
    for (unsigned i=0;i<sizeof out;i++) out[i]=0x55;
    __asm__ volatile("vmsr fpscr,%0"::"r"(0));
    convert(out+1,src,n);
    __asm__ volatile("vmrs %0,fpscr":"=r"(flags));
    putchar((flags>>27)&1);
    for (unsigned i=0;i<sizeof out;i++) putchar(out[i]);
    return 0;
}
'''
INVALID = ('vld3.8 {d0,q1},[r0]', 'vst4.8 {d0-d1,d3-d4},[r0]',
           'vld3.16 {q0,d1},[r0]', 'vst4.8 {d0-d2,d3-d4},[r0]',
           'vld3.16 {d0[1]-d1[1],d2[2]},[r0]', 'vst4.8 {q0,d2,d4},[r0]')


def cases():
    values = (0x0123456789abcdef, 0x76543210fedcba98, 0x1122334455667788)
    for count, regs in ((3, 'q0,d2'), (3, 'd1,q1'), (3, 'd0-d1,d2'),
                        (4, 'd0,d1-d3'), (4, 'd0-d1,d2-d3'), (4, 'q0-d3')):
        for width in (8, 16, 32):
            prefix = 'sub sp,sp,#32\nmov r1,sp\nvmov d3,d0\n'
            for load in (True, False):
                op = (f'vst1.8 {{d0-d3}},[r1]\nvld{count}.{width} {{{regs}}},[r1]!'
                      if load else f'vst{count}.{width} {{{regs}}},[r1]!')
                for i in range(count):
                    read = (f'vmov d0,d{i+int(regs.startswith("d1"))}' if load
                            else f'vldr d0,[sp,#{i*8}]')
                    yield 2, prefix+op+'\n'+read+'\nadd sp,sp,#32', values
    yield 2, ('mov r1,sp\nvmov d3,d1\nvstr d2,[r1]\nvstr d1,[sp,#8]\nvld3.16 {d0[]-d1[],d2[]},[r1]!\n'
              'vst4.8 {d0[0]-d1[0],d2[0]-d3[0]},[r1]\nvldr d0,[sp,#4]'), values


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-channels-') as folder:
        tmp = Path(folder)
        setup(tmp)
        for mode in ('arm', 'thumb'):
            opts = ('-mfpu=neon', '-mfloat-abi=softfp')
            loops = compile_unit(mode, CONVERT, '-O3', *opts)
            for token in (b'vld3.16', b'vqrshrun.s16', b'vst4.8', b'[]', b'[0]'):
                assert token in loops, (mode, token)
            caller = compile_unit(mode, CALLER, '-fno-vectorize', '-fno-slp-vectorize', *opts)
            count = verify(tmp, [caller, loops], (0, 1, 2, 7, 8, 9, 15, 16, 17, 23, 24, 31, 32, 33))
            print(mode, count, 'BGRA outputs, guards and QC matched QEMU, C99 and both saved ZX paths')
        check(tmp, cases, INVALID)
