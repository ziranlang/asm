"""AArch32 FP16 quantization loops, lane results and cumulative status."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_abi import setup
from arm32_units import CLANG, compile_unit
from arm32_vfp import BUILD, assembly

PROFILE = b'.arch armv8.2-a\n.fpu neon-fp-armv8\n.arch_extension fp16'
LOOPS = '''
#include <arm_neon.h>
void quantize(short *d, const float16_t *s, unsigned n) {
    for (; n>=8; n-=8, d+=8, s+=8)
        vst1q_s16(d, vcvtnq_s16_f16(vld1q_f16(s)));
}
void normalize(float16_t *d, const unsigned short *s, unsigned n) {
    for (; n>=4; n-=4, d+=4, s+=4)
        vst1_f16(d, vcvt_n_f16_u16(vld1_u16(s), 16));
}
'''
CALLER = '''
extern int getchar(void), putchar(int);
extern void quantize(short *,const __fp16 *,unsigned);
extern void normalize(__fp16 *,const unsigned short *,unsigned);
int main(void) {
    union {unsigned short u[32]; __fp16 h[32];} x,y;
    short q[32];
    unsigned n=getchar();
    for(unsigned i=0;i<32;i++) {
        x.u[i]=i*2113+1;
        y.u[i]=0xdead;
        q[i]=0x4567;
    }
    quantize(q,x.h,n);
    normalize(y.h,x.u,n);
    for(unsigned i=0;i<32;i++) {
        putchar(q[i]&255); putchar((unsigned short)q[i]>>8);
        putchar(y.u[i]&255); putchar(y.u[i]>>8);
    }
    return 0;
}
'''
INVALID = ('vcvt.s16.f16 q0,d1', 'vcvt.f16.u16 s0,s1', 'vcvtr.s16.f16 d0,d1',
           'vcvta.f16.u16 q0,q1', 'vcvtp.u16.f16 q0,q1,#2', 'vcvt.s16.f16 d0,d1,#17',
           'vcvt.f16.s16 q0,q1,#0', 'vcvt.s16.f16 q0,[q1]', 'vcvt.u16.f16 d1,d2!')


def cases():
    for sign in ('s', 'u'):
        for rounding in ('', 'n', 'a', 'p', 'm'):
            op = f'vcvt{rounding}.{sign}16.f16'
            for flags, bits in ((0, 0xc100be0041003800), (0x04c00002, 0x7e017c01fc007c00),
                                (0x00800002, 0xf80078007bfffbff), (0x00400000, 0x8001000183ff03ff),
                                (0x00080002, 0x8001000183ff03ff)):
                yield flags, op+' d0,d1', (0, bits, 0)
        for shift in ('', ',#1', ',#15', ',#16'):
            for flags in (0x04c00002, 0x80000):
                for ty, bits in ((f'f16.{sign}16', 0xfffffff0ffef0801),
                                 (f'f16.{sign}16', 0x0001000200030000),
                                 (f'{sign}16.f16', 0x80013c0038000400)):
                    yield flags, f'vcvt.{ty} q0,q0{shift}\nvmov d0,d1', (0, bits, 0)


def compare(tmp, mode, units, inputs, size):
    ref, host = tmp/'ref', tmp/'host'
    objects = []
    for i, unit in enumerate(units):
        # LLVM's .fpu resets the assembler's full FP16 feature. Re-enable
        # it only for the reference assembler. Lower the original output.
        source = unit.replace(b'.fpu\tcrypto-neon-fp-armv8', PROFILE)
        obj = tmp/f'probe{i}.o'
        run(CLANG + ['-x', 'assembler', '-c', '-', '-o', obj], input=source, check=True)
        objects.append(obj)
    run(['ld.lld-19', tmp/'start.o', *objects, '-o', ref], check=True)
    text = b'\n'.join(units)
    c = run([tmp/'lower'], input=text, check=True, stdout=-1).stdout
    run(['cc', '-std=c99', '-x', 'c', '-', '-lm', '-o', host], input=c, check=True)
    commands = [[host]]
    for suffix, data in (('arm.s', text), ('c', c)):
        src, image = tmp/('probe.'+suffix), tmp/(suffix+'.zx')
        src.write_bytes(data)
        run([BUILD/'ziran-compile', 'build', src, '-o', image], check=True, stdout=-1)
        src.unlink()
        run([BUILD.parent/'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
        commands.append([BUILD/'ziran-run', image])
    for n in inputs:
        args = dict(input=bytes([n]), check=True, capture_output=True, timeout=10)
        expected = run(['qemu-arm', '-cpu', 'max', ref], **args)
        assert len(expected.stdout) == size and not expected.stderr
        for cmd in commands:
            actual = run(cmd, **args)
            assert actual.stdout == expected.stdout and not actual.stderr, (mode, cmd, n, actual)


def suite(tmp, mode):
    loops = compile_unit(mode, LOOPS, '-O3', '-mcpu=cortex-a55', '-march=armv8.2-a+fp16',
                         '-mfloat-abi=softfp')
    assert b'vcvtn.s16.f16' in loops and b'vcvt.f16.u16' in loops
    caller = compile_unit(mode, CALLER, '-fno-vectorize', '-fno-slp-vectorize')
    compare(tmp, mode, [caller, loops], (0, 3, 4, 7, 8, 15, 16, 31, 32), 128)
    for target in (b'.fpu neon-vfpv4', PROFILE+b'\n.arch_extension nofp16'):
        text = assembly(mode, [(0, 'vcvt.f16.s16 q0,q1', (0, 0, 0))])
        bad = run([tmp/'lower'], input=text.replace(b'.fpu neon-vfpv4', target), capture_output=True)
        assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, target
    for op in INVALID:
        text = assembly(mode, [(0, op, (0, 0, 0))]).replace(b'.fpu neon-vfpv4', PROFILE)
        bad = run([tmp/'lower'], input=text, capture_output=True)
        assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, op
        if op.endswith(('#17', '#0')):
            continue
        assert run(CLANG+['-x', 'assembler', '-c', '-', '-o', tmp/'bad.o'],
                   input=text, capture_output=True).returncode, op
    rows = list(cases())
    for i in range(0, len(rows), 20):
        batch = rows[i:i+20]
        text = assembly(mode, batch).replace(b'.fpu neon-vfpv4', PROFILE)
        compare(tmp, mode, [text], (0,), 12*len(batch))
    print(mode, len(rows), 'FP16 conversions and FPSCR, 9 loop lengths and negatives passed')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-half-int-') as folder:
        tmp = Path(folder)
        setup(tmp)
        for mode in ('arm', 'thumb'):
            suite(tmp, mode)
