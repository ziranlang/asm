"""Compare ARMv7 VFP/NEON saved ZX programs with Clang and Linux qemu-arm."""
from pathlib import Path
import tempfile

from portable import COMPILER, READER, RUNNER, run

HEADER = '.syntax unified\n.arch armv7-a\n.fpu neon\n.arm\n.text\n.global main\nmain:\n'
CASES = {
    'negative_product': ('vmov.f64 d1,#3.5; vmov.f64 d2,#2.0; vnmul.f64 d1,d1,d2; '
                         'vcvt.s32.f64 s0,d1; vmov r0,s0'),
    'negative_single': ('vmov.f32 s1,#-4.5; vnmul.f32 s1,s1,s1; '
                        'vcvt.s32.f32 s0,s1; vmov r0,s0'),
    'fixed_scalar': 'vmov.f32 s1,#-3.5; vcvt.s32.f32 s1,s1,#4; vmov r0,s1',
    'fixed_vector': 'vmov.f32 q0,#2.5; vcvt.u32.f32 q1,q0,#3; vmov.32 r0,d3[1]',
    'fixed_input': ('vmov.i32 d1,#112; vcvt.f32.u32 d0,d1,#4; '
                    'vcvt.s32.f32 d0,d0; vmov r0,s1'),
    'fixed_full': ('mov r1,#0x80000000; vdup.32 q1,r1; vcvt.f32.s32 q0,q1,#32; '
                   'vcvt.s32.f32 q0,q0,#4; vmov r0,s3'),
    'extend_alias': 'vmov.i8 d1,#254; vmovl.s8 q0,d1; vmov.u8 r0,d1[7]',
    'narrow_alias': ('vmov.i16 q1,#41; mov r1,#93; vmov.16 d3[3],r1; '
                     'vmovn.i16 d2,q1; vmov.u8 r0,d2[7]'),
    'long_sum': 'vmov.i8 d0,#250; vmov.i8 d1,#95; vaddl.u8 q0,d0,d1; vmov.u8 r0,d1[1]',
    'long_diff': 'vmov.i16 d0,#4; vmov.i16 d1,#8; vsubl.s16 q0,d0,d1; vmov r0,s3',
    'long_product': ('mvn r1,#0; vdup.32 d0,r1; vmov.i32 d1,#7; vmull.u32 q0,d0,d1; '
                     'vmov r0,s3'),
    'long_accumulate': ('vmov.i16 q0,#12; vmov.i8 d2,#251; vmov.i8 d3,#7; '
                        'vmlal.s8 q0,d2,d3; vmov.u16 r0,d1[3]'),
    'long_subtract': ('vmov.i32 q0,#102; vmov.i16 d2,#5; vmov.i16 d3,#7; '
                      'vmlsl.u16 q0,d2,d3; vmov r0,s3'),
    'zip': ('vmov.i8 q0,#7; vmov.i8 q1,#23; mov r1,#52; vmov.8 d1[4],r1; '
            'vzip.8 q0,q1; vmov.u8 r0,d3[0]; vmov.u8 r1,d0[1]; add r0,r0,r1'),
    'unzip': ('vmov.i16 d0,#7; vmov.i16 d1,#23; mov r1,#52; vmov.16 d1[3],r1; '
              'vuzp.16 d0,d1; vmov.u16 r0,d1[3]; vmov.u16 r1,d0[2]; add r0,r0,r1'),
    'transpose': ('vmov.i32 q0,#17; vmov.i32 q1,#49; mov r1,#92; vmov.32 d1[1],r1; '
                  'vtrn.32 q0,q1; vmov r0,s6; vmov r1,s3; add r0,r0,r1'),
    'tiny_up': ('mov r1,#0x400000; vmsr fpscr,r1; mov r2,#1; mov r3,#0; vmov d0,r2,r3; '
                'vmul.f64 d1,d0,d0; vmov r0,r1,d1; vmrs r2,fpscr; eor r0,r0,r2'),
    'double_up': ('mov r1,#0x400000; vmsr fpscr,r1; vmov.f64 d0,#1.0; vmov.f64 d1,#3.0; '
                  'vdiv.f64 d2,d0,d1; vmov r0,r1,d2; vmrs r2,fpscr; eor r0,r0,r2'),
    'double_add': ('mov r1,#0x400000; vmsr fpscr,r1; vmov.f64 d0,#1.0; mov r2,#1; '
                   'mov r3,#0; vmov d1,r2,r3; vadd.f64 d2,d0,d1; vmov r0,r1,d2'),
    'double_sqrt': 'vmov.f64 d0,#2.0; vsqrt.f64 d1,d0; vmrs r0,fpscr',
    'double_overflow': ('mov r1,#0; movt r1,#0x7fe0; mov r2,#0; vmov d1,r2,r1; '
                        'vmul.f64 d2,d1,d1; vmrs r0,fpscr'),
    'sticky': ('veor d0,d0,d0; vmov.f32 s2,#1.0; vdiv.f32 s3,s2,s0; '
               'vdiv.f32 s4,s0,s1; vcmp.f32 s2,s2; vmrs r0,fpscr'),
    'invalid': 'vmov.f64 d0,#-1.0; vsqrt.f64 d1,d0; vmrs r0,fpscr',
    'quiet': 'mov r1,#0; movt r1,#0x7fc0; vmov s0,r1; vcmp.f32 s0,#0; vmrs r0,fpscr',
    'signal': 'mov r1,#0; movt r1,#0x7fc0; vmov s0,r1; vcmpe.f32 s0,#0; vmrs r0,fpscr',
    'snan': 'mov r1,#0; movt r1,#0x7fa0; vmov s0,r1; vcmp.f32 s0,#0; vmrs r0,fpscr',
    'inexact': 'vmov.f32 s0,#3.0; vmov.f32 s1,#1.0; vdiv.f32 s2,s1,s0; vmrs r0,fpscr',
    'overflow': 'mov r1,#0x7f000000; vmov s0,r1; vmul.f32 s1,s0,s0; vmrs r0,fpscr',
    'underflow': 'mov r1,#0x00800000; vmov s0,r1; vmul.f32 s1,s0,s0; vmrs r0,fpscr',
    'unsigned_invalid': 'vmov.f64 d0,#-1.0; vcvt.u32.f64 s2,d0; vmrs r0,fpscr',
    'ties': 'vmov.f64 d0,#2.5; vcvtr.s32.f64 s2,d0; vmov r0,s2',
    'up_single': ('mov r1,#0x400000; vmsr fpscr,r1; mov r1,#0x1000000; add r1,r1,#1; '
                  'vmov s0,r1; vcvt.f32.s32 s1,s0; vmov r0,s1'),
    'absolute': 'vmov.f32 q0,#-4.0; vmov.f32 q1,#3.0; vacge.f32 q1,q0,q1; vmov r0,s7',
    'zero_mask': 'vmov.f32 q0,#-2.0; vclt.f32 q0,q0,#0; vmov r0,s3',
    'signed_mask': 'vmov.i8 d0,#255; vcle.s8 d0,d0,#0; vmov.u8 r0,d0[7]',
    'reverse': 'vmov.i8 q0,#1; mov r1,#76; vmov.8 d1[0],r1; vrev64.8 q0,q0; vmov.u8 r0,d1[7]',
    'sat': 'vmov.i8 d0,#120; vqadd.s8 d0,d0,d0; vmov.u8 r0,d0[6]',
    'qc': 'vmov.i8 q0,#200; vmov.i8 q1,#1; vqsub.u8 q1,q1,q0; vmrs r0,fpscr; lsr r0,r0,#27',
    'rounded_half': 'vmov.i8 q0,#253; vmov.i8 q1,#2; vrhadd.u8 q0,q0,q1; vmov.u8 r0,d1[1]',
    'half_sub': 'vmov.i16 d0,#1; vmov.i16 d1,#6; vhsub.s16 d0,d0,d1; vmov.u16 r0,d0[1]',
    'overlap': 'mov r1,#31; mov r2,#43; vmov d1,r1,r2; vmov s2,r2; vmov r0,s3',
    'single': ('mov r1,#13; vmov s1,r1; vcvt.f32.s32 s1,s1; vmov.f32 s2,#2.0; '
               'vdiv.f32 s3,s1,s2; vcvt.s32.f32 s4,s3; vmov r0,s4'),
    'double': ('vmov.f64 d17,#4.0; vsqrt.f64 d18,d17; vmul.f64 d19,d18,d17; '
               'vadd.f64 d20,d19,d18; vcvt.u32.f64 s0,d20; vmov r0,s0'),
    'compare': ('vmov.f32 s0,#-1.0; vcmp.f32 s0,#0.0; vmrs apsr_nzcv,fpscr; '
                'mov r0,#0; movlt r0,#71'),
    'unordered': ('veor d0,d0,d0; vdiv.f32 s0,s0,s1; vcmp.f32 s0,s1; '
                  'vmrs r0,fpscr; lsr r0,r0,#28'),
    'bytes': ('vmov.i8 q2,#250; vmov.i8 q3,#15; vadd.i8 q2,q2,q3; '
              'vmov.u8 r0,d5[7]'),
    'signed': ('mov r1,#239; vdup.8 q8,r1; vmov.i8 q9,#13; vmax.s8 q8,q8,q9; '
               'vmov.s8 r0,d17[5]'),
    'lanes': ('mov r1,#51; vmov.i16 q1,#10; vmov.16 d3[1],r1; vdup.16 q1,d3[1]; '
              'vshl.i16 q1,q1,#2; vmov.u16 r0,d2[3]'),
    'logic': ('vmov.i32 q0,#255; vmov.i32 q1,#65; vbic q0,q0,q1; vmov r0,s3'),
    'float_vector': ('vmov.f32 q8,#3.0; vmov.f32 q9,#4.0; vmla.f32 q8,q8,q9; '
                     'vcvt.s32.f32 q8,q8; vmov.32 r0,d17[1]'),
    'predicate': ('mov r0,#0; cmp r0,#0; vmoveq.f32 s1,#5.0; vmovne.f32 s1,#8.0; '
                  'vcvt.s32.f32 s1,s1; vmov r0,s1'),
    'range': ('vmov.i8 q0,#45; vpush {d0-d1}; veor q0,q0,q0; vpop {d4-d5}; '
              'vmov.u8 r0,d5[7]'),
    'writeback': ('sub sp,sp,#16; mov r1,sp; vmov.i8 q0,#35; vst1.8 {d0-d1},[r1]!; '
                  'vld1.8 {d4,d5},[sp]!; vmov.u8 r0,d5[6]; mov r2,sp; sub r1,r1,r2; add r0,r0,r1'),
    'signed_shift': ('vmov.i8 d1,#192; vshr.s8 d2,d1,#3; vmov.s8 r0,d2[7]; '
                     'lsr r0,r0,#24'),
    'convert': ('vmov.f32 s1,#-7.0; vcvt.f64.f32 d1,s1; vabs.f64 d0,d1; '
                'vcvt.s32.f64 s0,d0; vmov r0,s0'),
    'stack': ('sub sp,sp,#16; vmov.i8 q1,#73; vst1.8 {d2,d3},[sp]; '
              'vldr s1,[sp,#12]; vmov r0,s1; add sp,sp,#16'),
}


for mode in range(4):
    for sign, value in [('positive', '3.5'), ('negative', '-3.5')]:
        CASES[f'round_{mode}_{sign}'] = (
            f'mov r1,#{mode << 22}; vmsr fpscr,r1; vmov.f32 s0,#{value}; '
            'vcvtr.s32.f32 s1,s0; vmov r0,s1; vmrs r2,fpscr; eor r0,r0,r2')


INVALID = ('vmov r0,s32', 'vadd.i8 q16,q1,q2', 'vadd.i8 q0,d1,q2',
           'vmov.u8 r0,d0[8]', 'vdup.16 q0,d1[4]', 'vpush {d4-d1}',
           'vshl.i16 q0,q1,#16', 'vcvt.f32.f64 s0,s1',
           'vcvtr.s32.f32 q0,q1', 'vrev16.16 d0,d1', 'vacge.s32 q0,q1,q2',
           'vaddl.s8 d0,d1,d2', 'vmull.i16 q0,d0,d1', 'vmlal.u64 q0,d0,d1',
           'vmovl.s8 q0,q1', 'vmovn.i8 d0,q0', 'vzip.64 q0,q1',
           'vtrn.8 d0,q1', 'vcvt.f32.u32 q0,q1,#33', 'vcvtr.s32.f32 s0,s0,#1',
           'vnmul.f32 q0,q1,q2')


def verify(cases, invalid_cases, fpu):
    base = HEADER.replace(".fpu neon", ".fpu " + fpu)
    with tempfile.TemporaryDirectory(prefix='arm32-vector-') as temp:
        binary = Path(temp) / 'reference'
        source = Path(temp) / 'invalid.arm.s'
        image = source.with_suffix('.zx')
        for invalid in invalid_cases:
            source.write_text(base + invalid + '\nbx lr\n')
            rejected = run(COMPILER, 'build', source, '--target', 'zx', '-o', image)
            assert rejected.returncode > 0 and not image.exists(), (invalid, rejected)
        for mode in ('arm', 'thumb'):
            for name, body in cases.items():
                header = base.replace('.arm', '.thumb\n.thumb_func') if mode == 'thumb' else base
                if mode == 'thumb' and name == 'predicate':
                    body = body.replace('vmoveq', 'ite eq; vmoveq')
                if mode == 'thumb' and name == 'compare':
                    body = body.replace('movlt', 'it lt; movlt')
                source = Path(temp) / f'{name}-{mode}.arm.s'
                program = header + body.replace('; ', '\n') + '\nbx lr\n'
                source.write_text(program)
                wrapper = '.arm\n.balign 4\n.global _start\n_start:\nbl main\nmov r7,#1\nsvc #0\n'
                assembled = run(
                    'clang-19', '--target=armv7-linux-gnueabihf', '-nostdlib', '-static',
                    '-fuse-ld=lld', '-x', 'assembler', '-', '-o', binary,
                    input=(program + wrapper).encode())
                assert not assembled.returncode, (mode, name, assembled.stderr)
                expected = run('qemu-arm', '-cpu', 'cortex-a15', binary)
                assert expected.returncode >= 0 and not expected.stderr, (name, expected)
                image = source.with_suffix('.zx')
                build = run(COMPILER, 'build', source, '--target', 'zx', '-o', image)
                assert not build.returncode, (name, build.stderr)
                source.unlink()
                run(READER, image, check=True)
                actual = run(RUNNER, image)
                assert (actual.returncode, actual.stdout, actual.stderr) == (
                    expected.returncode, expected.stdout, b''), (name, expected, actual)
    print(f'{2 * len(cases)} ARMv7 VFP/NEON saved images match qemu-arm')


if __name__ == '__main__':
    verify(CASES, INVALID, 'neon')
