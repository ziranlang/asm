"""Run Clang NEON functions and overlapping-register cases in ARM and Thumb state."""
from pathlib import Path
from struct import pack
from subprocess import run
from tempfile import TemporaryDirectory

from arm32 import BUILD, HERE, START

CLANG = ['clang-19', '--target=armv7-linux-gnueabihf', '-mfpu=neon']
INTRINSICS = '''
#include <arm_neon.h>
uint8x8_t pack(int16x8_t a){return vqmovun_s16(a);}
uint8x8_t scale(int16x8_t a){return vqrshrun_n_s16(a,4);}
uint32x2_t clamp64(uint64x2_t a){return vqmovn_u64(a);}
int16x4_t rounded(int32x4_t a){return vqrshrn_n_s32(a,16);}
uint8x16_t extract(uint8x16_t a,uint8x16_t b){return vextq_u8(a,b,7);}
uint8x8_t lookup(uint8x8x2_t a,uint8x8_t b){return vtbl2_u8(a,b);}
uint8x8_t extend(uint8x8_t d,uint8x8x2_t a,uint8x8_t b){return vtbx2_u8(d,a,b);}
'''
CASES = {
    'pack': 'vqmovun.s16', 'scale': 'vqrshrun.s16',
    'clamp64': 'vqmovn.u64', 'rounded': 'vqrshrn.s32',
    'extract': 'vext.8', 'lookup': 'vtbl.8', 'extend': 'vtbx.8',
}
EXTRA = [
    'vqmovn.s16 d1,q0', 'vqmovun.s64 d0,q1', 'vqshrun.s32 d0,q0,#15',
    'vshrn.i16 d0,q0,#8', 'vrshrn.i32 d0,q1,#15', 'vqshrn.u16 d0,q0,#8',
    'vqshrn.s64 d0,q0,#32', 'vqrshrn.u64 d1,q0,#31', 'vqrshrn.s16 d0,q0,#8',
    'vmov.i8 q0,#255\nvqrshrn.u64 d0,q0,#32',
    'vmov.i8 q0,#255\nvqrshrun.s16 d0,q0,#1',
    'vqmovn.u16 d0,q0\nvmov.i8 q0,#0\nvqmovn.u16 d0,q0',
    'vext.16 d0,d1,d0,#3', 'vext.32 q0,q1,q0,#3', 'vext.64 q0,q0,q0,#1',
    'vtbl.8 d0,{d1},d0', 'vtbx.8 d0,{d0-d2},d2', 'vtbl.8 d0,{d0,d1,d2,d3},d3',
]
BAD = ['vqmovn.i16 d0,q0', 'vqmovun.u16 d0,q0', 'vqmovn.s8 d0,q0',
       'vqshrn.s16 d0,q0,#9', 'vrshrn.i64 d0,q0,#0', 'vqrshrun.u32 d0,q0,#1',
       'vqmovn.s32 q0,q0', 'vshrn.i16 d0,d0,#1', 'vqshrun.s16 d0,q0',
       'vext.8 d0,d0,d1,#8', 'vext.16 q0,q0,d0,#1', 'vext.32 q0,q0,q1,#4',
       'vtbl.16 d0,{d0},d1', 'vtbl.8 d0,{d1,d3},d2', 'vtbx.8 d0,{d1-d5},d2',
       'vtbl.8 d0,{d2-d1},d1', 'vtbx.8 d0,{d31,d0},d2', 'vtbl.8 q0,{d0},d1']
DATA = bytes([7, 8, 31, 2, 13, 255, 16, 0] + list(range(41, 49)) +
             [15, 16, 0, 1, 7, 8, 255, 5, 0, 2, 8, 15, 16, 23, 31, 32])


# Pairs differ at the first value that sets QC, even when the result bytes
# are identical. Compute the rounded result in unbounded Python integers.
EDGES = [
    ('vqmovn.s16', 0, -128, [-128, -127, -1, 0, 1, 2, 126, 127]),
    ('vqmovn.s16', 0, -128, [-129, -127, -1, 0, 1, 2, 126, 127]),
    ('vqrshrn.s16', 1, -128, [-257, -256, -3, -1, 0, 1, 253, 254]),
    ('vqrshrn.s16', 1, -128, [-257, -256, -3, -1, 0, 1, 253, 255]),
    ('vqrshrun.s16', 4, 0, [-8, -1, 0, 7, 8, 9, 4080, 4087]),
    ('vqrshrun.s16', 4, 0, [-9, -1, 0, 7, 8, 9, 4080, 4087]),
    ('vqrshrun.s16', 4, 0, [-8, -1, 0, 7, 8, 9, 4080, 4088]),
]


def edge_result(shift, low, lanes):
    rounded = [(v + ((1 << shift) // 2)) >> shift for v in lanes]
    clipped = [max(low, min(low + 255, v)) for v in rounded]
    return bytes(v & 255 for v in clipped) + pack('<4h', *lanes[4:]) + bytes([rounded != clipped])


def assembly(mode, functions, operations):
    lines = ['.text', '.syntax unified', '.fpu neon', '.' + mode, '.global main']
    if mode == 'thumb':
        lines.append('.thumb_func')
    lines += ['main:', 'push {r4,r5,r6,lr}', 'sub sp,sp,#24']
    for i, operation in enumerate(operations):
        lines += ['ldr r1,=input', 'vld1.8 {d0-d3},[r1]', 'mov r0,#0', 'vmsr fpscr,r0',
                  operation, 'vst1.8 {d0,d1},[sp]', 'vmrs r0,fpscr', 'lsr r0,r0,#27',
                  'strb r0,[sp,#16]', 'mov r4,#0', f'.Lout{i}:', 'ldrb r0,[sp,r4]',
                  'bl putchar', 'add r4,r4,#1', 'cmp r4,#17', f'bne .Lout{i}']
    lines += ['add sp,sp,#24', 'mov r0,#0', 'pop {r4,r5,r6,pc}', '.ltorg', '.data',
              'input: .byte ' + ','.join(map(str, DATA[:16])), '.byte ' + ','.join(map(str, DATA[16:])), '']
    for i, (_, _, _, lanes) in enumerate(EDGES):
        lines.append(f'edge{i}: .byte ' + ','.join(map(str, pack('<8h', *lanes))))
    return functions + '\n'.join(lines).encode()


def check(work):
    lower, obj, start, ref, host, src, image = (work / p for p in
        ('lower', 'test.o', 'start.o', 'native', 'host', 'generated.c', 'test.zx'))
    module = HERE.parent
    run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-I', module, '-x', 'c', '-',
         module / '../elf/ziran_elf.c', '-lm', '-o', lower], check=True,
        input=b'#include "ziran_asm.c"\n#include "tests/arm32.c"\n')
    run([*CLANG, '-x', 'assembler', '-c', '-', '-o', start], input=START, check=True)
    for op in BAD:
        bad = run([lower], input=f'main: {op}; bx lr'.encode(), capture_output=True)
        assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, op
    for mode in ('arm', 'thumb'):
        functions = run([*CLANG, '-m' + mode, '-O2', '-ffreestanding', '-S', '-x', 'c',
                         '-', '-o', '-'], input=INTRINSICS.encode(), stdout=-1, check=True).stdout
        for name, op in CASES.items():
            assert op.encode() in functions.split((name + ':').encode())[1].split(b'.fnend')[0], name
        operations = ['bl ' + name for name in CASES] + EXTRA
        first_edge = len(operations)
        for i, (op, shift, _, _) in enumerate(EDGES):
            amount = f',#{shift}' if shift else ''
            operations.append(f'ldr r1,=edge{i}\nvld1.8 {{d0,d1}},[r1]\n{op} d0,q0{amount}')
        text = assembly(mode, functions, operations)
        run([*CLANG, '-x', 'assembler', '-c', '-', '-o', obj], input=text, check=True)
        run(['ld.lld-19', start, obj, '-o', ref], check=True)
        expected = run(['qemu-arm', '-cpu', 'cortex-a15', ref], stdout=-1, check=True).stdout
        assert len(expected) == 17 * len(operations)
        for i, (_, shift, low, lanes) in enumerate(EDGES, first_edge):
            assert expected[17*i:17*i+17] == edge_result(shift, low, lanes), operations[i]
        src.write_bytes(run([lower], input=text, stdout=-1, check=True).stdout)
        run(['cc', '-std=c99', src, '-lm', '-o', host], check=True)
        run([BUILD / 'ziran-compile', 'build', src, '-o', image], check=True, stdout=-1)
        src.unlink()
        run([BUILD.parent / 'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
        for cmd in ([host], [BUILD / 'ziran-run', image]):
            actual = run(cmd, stdout=-1, check=True, timeout=10).stdout
            for i, op in enumerate(operations):
                span = slice(17*i, 17*i+17)
                assert actual[span] == expected[span], (cmd, op, actual[span], expected[span])
            assert actual == expected
        print(mode, len(operations), 'NEON results and QC matched QEMU, C99 and ZX')
    print(len(BAD), 'invalid forms rejected')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='neon-') as folder:
        check(Path(folder))
