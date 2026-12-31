"""Differential checks for AArch64 structure transfers and post-index addressing."""
from pathlib import Path
import tempfile

from arm64_vector import check
from portable import COMPILER, READER, RUNNER, run

# Keep the initial register values and the stack layout distinct. Read back stores
# through scalar loads, so inverse errors in LDn and STn cannot cancel out.
SETUP = '''
.equ STEP, 24
.equ LAST, 7
.text
.global main
main:
    sub sp,sp,#64
    mov x5,sp
    mov x6,x5
    movi v30.16b,#11
    movi v31.16b,#23
    movi v0.16b,#37
    movi v1.16b,#53
    stp q30,q31,[sp]
    stp q0,q1,[sp,#32]
'''
END = '''
    sub x5,x5,x6
    add w0,w0,w5
    add sp,sp,#64
    ret
'''
START = '''
.global _start
_start:
    bl main
    mov x8,#93
    svc #0
'''

CASES = {
    'load_two': 'ld2 {v31.8h-v0.8h},[x5],#32; umov w0,v0.b[4]',
    'load_three': 'ld3 {v30.16b-v0.16b},[x5],xzr; umov w0,v31.b[14]',
    'load_four': 'mov x7,#9; ld4 {v30.2s-v1.2s},[x5],x7; umov w0,v1.b[3]',
    'store_two': 'st2 {v31.2d-v0.2d},[x5],xzr; ldrb w0,[sp,#8]',
    'store_three': 'st3 {v30.4h-v0.4h},[x5],#STEP; ldrb w0,[sp,#5]',
    'store_four': 'mov fp,#17; st4 {v30.4s-v1.4s},[x5],fp; ldrb w0,[sp,#15]',
    'lane_two': 'ld2 {v31.d-v0.d}[1],[x5],#16; umov w0,v0.b[8]; '
                'umov w1,v0.b[7]; eor w0,w0,w1',
    'lane_three': 'add x5,x5,#14; ld3 {v30.h-v0.h}[LAST],[x5],#6; umov w0,v0.b[15]',
    'lane_four': 'add x5,x5,#28; ld4 {v30.s-v1.s}[3],[x5],xzr; umov w0,v1.b[12]',
    'store_lane_two': 'st2 {v31.b-v0.b}[0xf],[x5],#2; ldrb w0,[sp,#1]',
    'store_lane_three': 'st3 {v30.d-v0.d}[1],[x5],#24; ldrb w0,[sp,#23]',
    'store_lane_four': 'st4 {v30.h-v1.h}[7],[x5],#8; ldrb w0,[sp,#6]',
    'double_list': 'ld1 {v30.1d-v1.1d},[x5],#32; umov w0,v1.b[7]; '
                   'umov w1,v1.b[8]; add w0,w0,w1',
    'double_store': 'st1 {v31.1d,v0.1d},[x5],#16; ldrb w0,[sp,#8]',
    'single_double': 'ld1r {v0.1d},[x5],xzr; umov w0,v0.b[7]',
    'replicate_two': 'mov x9,lr; mov lr,#13; ld2r {v31.1d,v0.1d},[x5],lr; '
                     'mov lr,x9; umov w0,v0.b[0]',
    'replicate_three': 'ld3r {v30.1d-v0.1d},[x5],#24; umov w0,v0.b[7]',
    'replicate_four': 'ld4r {v30.1d-v1.1d},[x5],xzr; umov w0,v1.b[7]',
    'replicate_stride': 'add x5,x5,#14; ld3r {v30.8h-v0.8h},[x5],xzr; umov w0,v0.b[15]',
    # Use the original base as the offset too. Remove the extra base from the
    # final delta so neither the Linux nor ZX stack address affects the result.
    'base_alias': 'ld2 {v31.8b-v0.8b},[x5],x5; sub x5,x5,x6; umov w0,v0.b[7]',
    'table_range': 'movi v2.8b,#49; tbl v0.8b,{v30.16b-v1.16b},v2.8b; umov w0,v0.b[7]',
}

REJECT = (
    'ld2 {v0.1d-v1.1d},[sp]', 'st3 {v0.1d,v1.1d,v2.1d},[sp]',
    'ld4 {v0.1d-v3.1d},[sp]', 'add v0.1d,v1.1d,v2.1d',
    'ld1 {v0.8b-v0.8b},[sp]', 'ld1 {v0.8b-v4.8b},[sp]',
    'ld1 {v0.8b-v1.16b},[sp]', 'ld2 {v0.8b-v2.8b},[sp]',
    'st3 {v0.b-v2.h}[0],[sp]', 'ld4 {v30.s-v1.s}[4],[sp]',
    'ld3r {v0.d-v2.d}[0],[sp]', 'st2 {v0.d-v1.d}[1],[sp],#32',
    'ld2 {v0.8b-v1.8b},[sp],w3', 'ld3r {v0.8h-v2.8h},[sp],#48',
    'st4 {v0.4s-v3.4s},[sp]!', 'ld1 {v0.1d},[sp,#0]',
    'st3 {v1.h-v3.h}[#7],[x5]', 'ld2 {v1.b,v2.b}[-1],[x5]',
    'ld1 {d0},[x5]', 'ld1 {v1.b[3]},[x5]', 'ld1 {v0.8b-v1.8b,v2.8b},[sp]',
)


def main():
    with tempfile.TemporaryDirectory(prefix='arm64-structured-') as folder:
        tmp = Path(folder)
        ref = tmp / 'ref'
        for name, body in CASES.items():
            source = SETUP + body.replace('; ', '\n') + END
            check('clang-19', '--target=aarch64-linux-gnu', '-nostdlib', '-static',
                  '-fuse-ld=lld-19', '-x', 'assembler', '-', '-o', ref,
                  input=(source + START).encode())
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
                          'assembler', '-', '-o', tmp / 'bad.o', input=(body + '\n').encode())
            assert invalid.returncode > 0, body
            src, image = tmp / 'bad.aarch64.s', tmp / 'bad.zx'
            src.write_text('main:\n' + body + '\nret\n')
            result = run(COMPILER, 'build', src, '--target', 'zx', '-o', image)
            assert result.returncode > 0 and b'AArch64' in result.stderr and not image.exists(), (body, result)
    print(f'{len(CASES)} structured images match QEMU, {len(REJECT)} invalid forms rejected')


if __name__ == '__main__':
    main()
