"""Compare ARMv7 VFP/NEON saved ZX programs with Clang and Linux qemu-arm."""
from pathlib import Path
import tempfile

from portable import COMPILER, READER, RUNNER, run

HEADER = '.syntax unified\n.arch armv7-a\n.fpu neon\n.arm\n.text\n.global main\nmain:\n'
CASES = {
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
    'stack': ('sub sp,sp,#16; vmov.i8 q1,#73; vst1.8 {d2,d3},[sp]; '
              'vldr s1,[sp,#12]; vmov r0,s1; add sp,sp,#16'),
}


def main():
    with tempfile.TemporaryDirectory(prefix='arm32-vector-') as temp:
        binary = Path(temp) / 'reference'
        module = Path(__file__).resolve().parents[1]
        lower = Path(temp) / 'lower'
        result = run('cc', '-std=c99', '-Wall', '-Wextra', '-Werror',
                     '-DZIRAN_ASM_ARM32_VECTOR', '-include', module / 'ziran_asm.c',
                     '-c', module / 'tests/arm32.c', '-o', lower.with_suffix('.o'))
        assert not result.returncode, result.stderr[:1000]
        run('cc', lower.with_suffix('.o'), module / '../elf/ziran_elf.c', '-lm', '-o', lower, check=True)
        for name, body in CASES.items():
            source = Path(temp) / (name + '.s')
            program = HEADER + body.replace('; ', '\n') + '\nbx lr\n'
            source.write_text(program)
            wrapper = '.global _start\n_start:\nbl main\nmov r7,#1\nsvc #0\n'
            run('clang-19', '--target=armv7-linux-gnueabihf', '-nostdlib', '-static',
                '-fuse-ld=lld', '-x', 'assembler', '-', '-o', binary,
                input=(program + wrapper).encode(), check=True)
            expected = run('qemu-arm', '-cpu', 'cortex-a15', binary)
            assert expected.returncode >= 0 and not expected.stderr, (name, expected)
            image = source.with_suffix('.zx')
            lowered = run(lower, input=program.encode())
            assert not lowered.returncode, (name, lowered.stderr)
            c = source.with_suffix('.c')
            c.write_bytes(lowered.stdout)
            build = run(COMPILER, 'build', c, '--target', 'zx', '-o', image)
            assert not build.returncode, (name, build.stderr)
            source.unlink()
            c.unlink()
            run(READER, image, check=True)
            actual = run(RUNNER, image)
            assert (actual.returncode, actual.stdout, actual.stderr) == (
                expected.returncode, expected.stdout, b''), (name, expected, actual)
    print(f'{len(CASES)} ARMv7 VFP/NEON saved images match qemu-arm')


if __name__ == '__main__':
    main()
