"""Compare AArch64 scalar FP and Advanced SIMD with Linux user-mode QEMU."""
from pathlib import Path
import tempfile

from portable import COMPILER, READER, RUNNER, run

CASES = {
    'clang_gain': 'mov x9,x30; movi v0.8h,#129; movi v1.8h,#64,lsl #8; bl gain; mov x30,x9; umov w0,v0.b[14]',
    'mul_min': 'mov w1,#0x80000000; fmov s1,w1; sqrdmulh s1,s1,s1; umov w0,v1.b[3]',
    'mul_negative': 'mov w1,#-3; dup v0.4h,w1; movi v1.4h,#64,lsl #8; sqdmulh v0.4h,v0.4h,v1.4h; umov w0,v0.b[6]',
    'shift_insert': 'movi v0.16b,#171; movi v1.16b,#205; sli v0.16b,v1.16b,#4; sri v0.16b,v1.16b,#5; umov w0,v0.b[15]',
    'insert_width': 'mov x1,#37; fmov d1,x1; sri d1,d1,#64; fmov x0,d1',
    'round_width': 'mov x1,#-1; fmov d1,x1; urshr d0,d1,#64; srshr d1,d1,#64; add d0,d0,d1; fmov x0,d0',
    'round_acc': 'movi v0.8h,#23; movi v1.8h,#248; ursra v0.8h,v1.8h,#4; umov w0,v0.b[14]',
    'negative_acc': 'movi v0.8b,#19; movi v1.8b,#253; srsra v0.8b,v1.8b,#1; ssra v0.8b,v1.8b,#8; umov w0,v0.b[3]',
    'sat_left': 'movi v0.16b,#64; sqshl v0.16b,v0.16b,#1; umov w0,v0.b[15]',
    'sat_signed_unsigned': 'movi v0.8b,#128; sqshlu v0.8b,v0.8b,#0; umov w0,v0.b[7]',
    'sat_negative': 'mov x1,#-3; fmov d0,x1; sqshl d0,d0,#63; umov w0,v0.b[7]',
    'variable_low_byte': 'mov w1,#511; dup v1.8h,w1; movi v0.8h,#7; sqrshl v0.8h,v0.8h,v1.8h; umov w0,v0.h[7]',
    'variable_overshift': 'movi v0.8b,#128; movi v1.8b,#127; sqshl v0.8b,v0.8b,v1.8b; sshl v0.8b,v0.8b,v0.8b; umov w0,v0.b[0]',
    'variable_round': 'movi v0.16b,#255; movi v1.16b,#248; uqrshl v0.16b,v0.16b,v1.16b; umov w0,v0.b[15]',
    'variable_scalar': 'mov w1,#17; fmov s0,w1; uqshl b0,b0,b0; umov w0,v0.b[0]',
    'high_round': 'movi v0.8h,#64; raddhn v0.8b,v0.8h,v0.8h; umov w0,v0.b[7]',
    'high_sub': 'movi v0.4s,#33; movi v1.4s,#1,lsl #16; subhn2 v0.8h,v0.4s,v1.4s; umov w0,v0.b[14]; umov w1,v0.b[0]; eor w0,w0,w1',
    'high_wrap': 'mov x1,#-1; dup v0.2d,x1; raddhn v0.2s,v0.2d,v0.2d; umov w0,v0.b[7]',

    'popcount': 'mov w1,#255; fmov s0,w1; cnt v0.8b,v0.8b; uaddlv h0,v0.8b; fmov w0,s0',
    'wide_sum': 'movi v0.16b,#255; uaddlv h0,v0.16b; umov w0,v0.b[1]',
    'signed_sum': 'mov w1,#-32768; dup v0.4h,w1; saddlv s0,v0.4h; umov w0,v0.b[2]',
    'wide_words': 'mov w1,#-1; dup v0.4s,w1; uaddlv d0,v0.4s; umov w0,v0.b[4]',
    'pair_acc': 'movi v0.8b,#255; saddlp v1.4h,v0.8b; uadalp v1.4h,v0.8b; umov w0,v1.b[1]',
    'pair_alias': 'movi v0.16b,#128; sadalp v0.8h,v0.16b; umov w0,v0.b[15]',

    'clang_pack': 'mov x9,x30; movi v0.8h,#129; movi v1.8h,#7; bl pack; mov x30,x9; umov w0,v0.b[6]',
    'lane_pair': 'mov w1,#0x3129; str w1,[sp,#-16]!; ld2 {v31.b,v0.b}[15],[sp]; add sp,sp,#16; umov w0,v0.b[15]',
    'table': 'movi v31.16b,#13; movi v0.16b,#29; movi v1.16b,#31; tbl v0.16b,{v31.16b,v0.16b},v1.16b; umov w0,v0.b[15]',
    'table_bound': 'movi v1.16b,#16; movi v0.16b,#37; tbx v0.8b,{v1.16b},v1.8b; tbl v2.8b,{v0.16b},v1.8b; add v0.8b,v0.8b,v2.8b; umov w0,v0.b[7]',
    'interleave': 'sub sp,sp,#32; movi v0.8h,#17; movi v1.8h,#41; st2 {v0.8h,v1.8h},[sp]; ldr q2,[sp,#16]; add sp,sp,#32; umov w0,v2.h[5]',
    'deinterleave': 'movi v0.16b,#17; movi v1.16b,#33; stp q0,q1,[sp,#-32]!; ld4 {v2.8b,v3.8b,v4.8b,v5.8b},[sp],#32; addv b0,v5.8b; umov w0,v0.b[0]',
    'replicate': 'mov w1,#0x2137; str w1,[sp,#-16]!; ld2r {v0.16b,v1.16b},[sp]; add sp,sp,#16; umov w0,v1.b[15]',
    'lane_memory': 'sub sp,sp,#16; movi v0.8h,#11; movi v1.8h,#39; st1 {v0.h}[5],[sp]; ld1 {v1.h}[7],[sp]; add sp,sp,#16; addv h0,v1.8h; umov w0,v0.h[0]',
    'long_high': 'movi v0.16b,#1; mov w1,#-7; ins v0.b[13],w1; sxtl2 v0.8h,v0.16b; smov w0,v0.h[5]; neg w0,w0',
    'long_mul': 'movi v0.8h,#9; movi v1.8b,#253; smlsl v0.8h,v1.8b,v1.8b; umov w0,v0.b[0]',
    'long_shift': 'movi v0.4s,#255; ushll2 v0.2d,v0.4s,#31; umov w0,v0.b[12]',
    'long_add': 'movi v0.8b,#255; uaddl v0.8h,v0.8b,v0.8b; umov w0,v0.b[1]',
    'pack': 'movi v0.8h,#130; sqxtn2 v0.16b,v0.8h; umov w0,v0.b[12]; umov w1,v0.b[0]; eor w0,w0,w1',
    'negative_pack': 'mov w1,#-129; dup v0.8h,w1; sqxtn v0.8b,v0.8h; umov w0,v0.b[4]',
    'unsigned_pack': 'mov w1,#-1; dup v0.8h,w1; sqxtun v1.8b,v0.8h; uqxtn v0.8b,v0.8h; eor v0.8b,v1.8b,v0.8b; umov w0,v0.b[7]',
    'round_shift': 'mov x1,#-1; dup v0.2d,x1; uqrshrn v0.2s,v0.2d,#32; umov w0,v0.b[7]',
    'round_signed': 'mov w1,#-3; dup v0.4s,w1; sqrshrn v0.4h,v0.4s,#1; umov w0,v0.b[1]',
    'scalar_pack': 'mov w1,#511; fmov s0,w1; sqrshrun b0,h0,#1; umov w0,v0.b[0]',
    'sat64': 'mov x1,#0x8000000000000000; fmov d0,x1; sqabs d1,d0; sqsub d0,d0,d1; umov w0,v0.b[7]',
    'sat8': 'movi v0.16b,#120; sqadd v0.16b,v0.16b,v0.16b; uqadd v0.16b,v0.16b,v0.16b; umov w0,v0.b[15]',
    'ties': 'fmov d0,#2.5; fcvtns w0,d0; fcvtau w1,d0; add w0,w1,w0,lsl #3',
    'directed': 'fmov s0,#-2.5; fcvtms w1,s0; fcvtps w0,s0; sub w0,w0,w1',
    'round_vector': 'fmov v0.4s,#-2.5; frintn v1.4s,v0.4s; frinta v0.4s,v0.4s; fsub v1.4s,v1.4s,v0.4s; fcvtpu v0.4s,v1.4s; umov w0,v0.s[3]',
    'float_pack': 'fmov v0.4s,#3.5; fcvtl2 v1.2d,v0.4s; fadd v1.2d,v1.2d,v1.2d; fcvtn2 v0.4s,v1.2d; fcvtas v0.4s,v0.4s; addv s0,v0.4s; fmov w0,s0',
    'nan_convert': 'fmov d0,xzr; fdiv d0,d0,d0; fcvtas x0,d0',
    'float': 'mov w1,#-17; scvtf s0,w1; fmov s1,#2.0; fdiv s2,s0,s1; fabs s3,s2; fcvtzu w0,s3',
    'double': 'fmov d0,#9.0; fsqrt d0,d0; fmul d1,d0,d0; fadd d1,d1,d0; fcvt s2,d1; fcvtzs w0,s2',
    'fused': 'fmov s1,#3.0; fmov s2,#5.0; fmsub s1,s2,s1,s2; fneg s1,s1; fcvtzs w0,s1',
    'flags': 'fmov d1,#-2.0; fmov d2,#7.0; fcmp d1,#0.0; fcsel d0,d2,d1,lt; fcvtzs w0,d0',
    'unordered': 'fmov d1,xzr; fdiv d2,d1,d1; fcmp d2,d1; cset w0,vs; cset w1,hi; add w0,w0,w1',
    'saturate': 'fmov s0,#1.0; fmov s1,wzr; fdiv s0,s0,s1; fcvtzs w0,s0; lsr w0,w0,#24',
    'clear': 'movi v1.16b,#135; fmov s1,#5.0; umov w0,v1.b[12]; fcvtzs w2,s1; add w0,w0,w2',
    'wrap': 'movi v1.16b,#250; movi v2.16b,#13; add v1.16b,v1.16b,v2.16b; umov w0,v1.b[15]',
    'insert': 'movi v1.8h,#31; mov w2,#42; ins v1.h[7],w2; ins v1.h[2],v1.h[7]; addv h2,v1.8h; umov w0,v2.h[0]',
    'signed': 'mov w1,#-8; dup v2.8b,w1; sshr v2.8b,v2.8b,#2; smov w0,v2.b[7]; neg w0,w0',
    'vector_fp': 'fmov v0.4s,#3.0; fmov v1.4s,#4.0; fmla v1.4s,v0.4s,v1.4s; fcvtzs v2.4s,v1.4s; umov w0,v2.s[3]',
    'zip': 'movi v1.4s,#3; movi v2.4s,#7; zip2 v1.4s,v1.4s,v2.4s; addp v1.4s,v1.4s,v2.4s; umov w0,v1.s[1]',
    'reverse': 'movi v0.4s,#29,lsl #16; rev32 v0.16b,v0.16b; umov w0,v0.b[13]',
    'count': 'movi v0.16b,#231; cnt v0.16b,v0.16b; addv b0,v0.16b; umov w0,v0.b[0]',
    'extract': 'movi v0.16b,#9; movi v1.16b,#17; ext v0.16b,v0.16b,v1.16b,#3; addv b0,v0.16b; umov w0,v0.b[0]',
    'mask': 'movi v1.2d,#0xff00ff00ff00ff00; movi v2.16b,#49; and v1.16b,v1.16b,v2.16b; umov w0,v1.b[15]',
    'stack': 'movi v0.16b,#33; movi v1.16b,#78; stp q0,q1,[sp,#-32]!; ldp q1,q0,[sp],#32; umov w0,v0.b[13]',
    'list': 'sub sp,sp,#32; movi v0.16b,#33; movi v1.16b,#78; st1 {v0.16b,v1.16b},[sp]; ld1 {v2.16b,v3.16b},[sp],#32; umov w0,v3.b[13]',
}
REJECT = ('sshr s0,s1,#3', 'shl h0,h1,#0', 'sli v0.8b,v1.8b,#8', 'sri d0,d1,#0',
          'sqshlu v0.4s,v1.4s,v2.4s', 'sqrshl v0.8h,v1.8h,#3', 'ushl v0.4s,v1.4s,v2.2s',
          'sqdmulh v0.16b,v1.16b,v2.16b', 'sqrdmulh d0,d1,d2', 'urshr v0.4s,v1.4s,#33',
          'raddhn v0.16b,v1.8h,v2.8h', 'subhn2 v0.8h,v1.4s,v2.2s',
          'uaddlv s0,v0.8b', 'saddlv d0,v1.2s', 'uaddlv v0.4h,v1.8b',
          'sadalp v0.8h,v1.8b', 'uaddlp d0,v1.2s',
          'tbl v0.16b,{v1.8b},v0.16b', 'tbx v1.8b,{v0.16b,v2.16b},v1.8b',
          'ld3 {v0.4s,v1.4s},[sp]', 'ld1r {v0.4s},[sp],#16', 'st1 {v0.b}[16],[sp]',
          'ld2 {v0.8b,v1.8b},[sp,#16]', 'st2 {v0.8b,v1.8b},[sp],#8',
          'xtn2 v1.8b,v0.8h', 'sxtl v1.8h,v0.16b', 'saddl2 v0.8h,v1.8b,v2.8b',
          'uqshrn v0.8b,v1.8h,#0', 'shrn v0.8b,v1.8h,#9', 'sqxtn2 b0,h0',
          'fcvtn v0.4s,v1.2d', 'frinta v0.8h,v1.4h', 'fcvtau x0,v1.2d',
          'add v1.4s,v2.4s,v3.8h', 'umov w0,v1.b[16]', 'fmov d32,#1.0',
          'fadd s1,s2,d3', 'ins v1.s[4],w0', 'shl v1.4s,v2.4s,#32', 'ldr q32,[sp]')


def check(*args, **kwargs):
    result = run(*args, **kwargs)
    assert result.returncode == 0, (args, result.stderr[:1200], result.stdout[:500])
    return result.stdout


def main():
    with tempfile.TemporaryDirectory(prefix='arm64-vector-') as folder:
        tmp = Path(folder)
        ref = tmp / 'ref'
        for name, body in CASES.items():
            source = '.arch armv8-a\n.text\n.global main\nmain:\n' + body.replace('; ', '\n') + '\nret\n'
            if name in ('clang_pack', 'clang_gain'):
                source += check('clang-19', '--target=aarch64-linux-gnu', '-ffreestanding',
                                '-O2', '-S', '-x', 'c', '-o', '-', '-', input=b"""
#include <arm_neon.h>
uint16x8_t gain(int16x8_t x, int16x8_t gain) {
    return vqshluq_n_s16(vqrdmulhq_s16(x, gain), 2);
}
uint8x8_t pack(int16x8_t a, int16x8_t b) {
    return vqrshrun_n_s16(vqaddq_s16(a, b), 4);
}
""").decode()
                source += '\n.text\n'
            wrapper = '.global _start\n_start:\nbl main\nmov x8,#93\nsvc #0\n'
            check('clang-19', '--target=aarch64-linux-gnu', '-nostdlib', '-static',
                  '-fuse-ld=lld-19', '-x', 'assembler', '-', '-o', ref,
                  input=(source + wrapper).encode())
            expected = run('qemu-aarch64', ref)
            assert expected.returncode >= 0 and not expected.stderr, (name, expected)
            src, image = tmp / (name + '.aarch64.s'), tmp / (name + '.zx')
            src.write_text(source)
            check(COMPILER, 'build', src, '--target', 'zx', '-o', image)
            src.unlink()
            check(READER, image)
            actual = run(RUNNER, image)
            assert (actual.returncode, actual.stdout, actual.stderr) == (
                expected.returncode, b'', b''), (name, expected, actual)
        for body in REJECT:
            invalid = run('clang-19', '--target=aarch64-linux-gnu', '-c', '-x',
                          'assembler', '-', '-o', tmp / 'invalid.o', input=(body + '\n').encode())
            assert invalid.returncode > 0, body
            src, image = tmp / 'invalid.arm64.s', tmp / 'invalid.zx'
            src.write_text('main:\n' + body + '\nret\n')
            result = run(COMPILER, 'build', src, '--target', 'zx', '-o', image)
            assert result.returncode > 0 and b'AArch64' in result.stderr and not image.exists(), (body, result)
    print(f'{len(CASES)} saved images match qemu-aarch64, {len(REJECT)} invalid inputs rejected')


if __name__ == '__main__':
    main()
