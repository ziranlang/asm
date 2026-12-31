"""Compare identical GNU ARM sources on Linux user-mode QEMU and saved ZX."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
BUILD = HERE.parents[2] / 'build'
GENERATED = b"""
volatile unsigned seed = 7;
__attribute__((noinline)) unsigned squares(unsigned x) {
    unsigned sum = 0;
    while (x) { sum += x*x; --x; }
    return sum;
}
int main(void) { return squares(seed) + 2; }
"""
CASES = {
    'quoted': 'ldr r1,=msg; ldrb r0,[r1,#5]; bx lr; .data; msg: .asciz "a@;//Z"; .text',
    'escape': r'ldr r1,=msg; ldrb r0,[r1,#1]; bx lr; .data; msg: .ascii "x\123\n"; .text',
    'common': '.comm buf,16,4; ldr r1,=buf; mov r2,#51; str r2,[r1]; ldr r0,[r1]',
    'reloc': 'movw r2,#:lower16:tab; movt r2,#:upper16:tab; ldr r0,[r2]; bx lr; .data; tab: .word 79; .text',
    'pointer': 'ldr r1,=ptr; ldr r2,[r1]; ldrb r0,[r2,#1]; bx lr; .data; ptr: .word tab; tab: .byte 9,87; .text',
    'constant': '.equ val, 59; mov r0,#val; add r0,r0,#3',
    'literal': 'adr r2,tab; ldrh r0,[r2]; bx lr; .align 2; tab: .hword 68; .align 2',
    'rotate_carry': 'mov r0,#0; cmp r0,#1; movs r1,#0x80000000; adc r0,r0,#33',
    'multiple': 'sub sp,sp,#16; mov r1,sp; mov r2,#18; mov r3,#21; stmia r1!,{r2-r3}; ldmdb r1!,{r4-r5}; add r0,r4,r5; add sp,sp,#16',
    'divide': 'mvn r1,#122; mov r2,#3; sdiv r0,r1,r2; udiv r3,r1,r2; eor r0,r0,r3',
    'long': 'mvn r1,#1; mov r2,#7; smull r3,r4,r1,r2; umlal r3,r4,r1,r2; add r0,r3,r4',
    'accumulate': 'mov r1,#5; mov r2,#8; mla r3,r1,r2,r1; mls r0,r1,r2,r3',
    'pair': 'mov r2,#29; mov r3,#13; strd r2,r3,[sp,#-8]!; ldrd r0,r1,[sp],#8; sub r0,r0,r1',
    'bits': 'movw r1,#0xabcd; ubfx r0,r1,#4,#8; bfc r0,#5,#3; bfi r0,r1,#6,#2; sbfx r2,r0,#3,#5; eor r0,r0,r2',
    'reverse': 'movw r1,#0x8100; rev r0,r1; rbit r2,r0; clz r3,r1; add r0,r2,r3',
    'extend': 'movw r1,#0x8bff; sxtb r2,r1,ror #8; sxth r3,r1; add r0,r2,r3,asr #8',
    'borrow': 'mov r0,#1; cmp r0,#2; sbcs r1,r0,#1; adc r0,r1,#29',
    'loop': 'mov r0,#0; mov r1,#9; 1: add r0,r0,r1; subs r1,r1,#1; bne 1b',
    'carry': 'mvn r1,#0; adds r1,r1,#1; adc r0,r1,#37',
    'shift': 'mov r0,#5; mov r2,#32; lsrs r3,r0,r2; adc r0,r3,r0,lsl #3',
    'overflow': 'ldr r1,=0x7fffffff; adds r2,r1,#1; mov r0,#0; bvc 1f; mov r0,#47; 1:',
    'call': 'push {r4,lr}; mov r0,#7; bl twice; bl twice; pop {r4,pc}; twice: add r0,r0,r0',
    'memory': 'sub sp,sp,#16; mov r1,#88; str r1,[sp,#4]!; ldrb r0,[sp],#4; add sp,sp,#8',
    'data': 'ldr r2,=table; mov r1,#1; ldr r0,[r2,r1,lsl #2]; bx lr; .data; .align 2; table: .word 7,93; .text',
    'signed': 'mov r1,#255; push {r1,r2}; ldrsb r0,[sp]; add sp,sp,#8; asr r0,r0,#3',
}


def compare(tmp, name, mode, body):
    prefix = '.syntax unified\n.arch armv7-a\n.arch_extension idiv\n.text\n'
    prefix += '.thumb\n.thumb_func\n' if mode == 'thumb' else '.arm\n'
    src = tmp / f'{name}-{mode}.arm.s'
    if body is None:
        run(['clang-19', '--target=armv7-linux-gnueabi', '-m' + mode, '-fno-pic',
             '-' + name, '-S', '-x', 'c', '-', '-o', src], input=GENERATED, check=True)
    else:
        src.write_text(prefix + '.global main\nmain:\n' + body.replace('; ', '\n') + '\nbx lr\n')
    obj = tmp / 'arm.o'
    run(['clang-19', '--target=armv7-linux-gnueabi', '-c', src, '-o', obj], check=True)
    run(['ld.lld-19', '-m', 'armelf_linux_eabi', tmp / 'start.o', obj, '-o', tmp / 'ref'], check=True)
    expected = run(['qemu-arm', tmp / 'ref'], timeout=5)
    assert expected.returncode >= 0, src
    image = src.with_suffix('.zx')
    run([BUILD / 'ziran-compile', 'build', src, '--target', 'zx', '-o', image], check=True, stdout=-1)
    src.unlink()
    run([BUILD.parent / 'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
    actual = run([BUILD / 'ziran-run', image], timeout=5, capture_output=True)
    assert actual.returncode == expected.returncode and not actual.stderr, (src, expected, actual)


if __name__ == '__main__':
    with TemporaryDirectory() as folder:
        tmp = Path(folder)
        run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c', '-o', tmp / 'lower'], check=True)
        run(['clang-19', '--target=armv7-linux-gnueabi', '-x', 'assembler', '-c', '-', '-o', tmp / 'start.o'],
            input=b'.global _start\n_start: bl main\nmov r7,#1\nsvc #0\n', check=True)
        for mode in ('arm', 'thumb'):
            for level in ('O0', 'O2', 'Os'):
                compare(tmp, level, mode, None)
            for name, body in CASES.items():
                compare(tmp, name, mode, body)
            tag = '.thumb_func; ' if mode == 'thumb' else ''
            compare(tmp, 'indirect', mode, 'push {r4,lr}; ldr r4,=func; blx r4; pop {r4,pc}; ' + tag + 'func: mov r0,#55')
            pred = 'ite eq; ' if mode == 'thumb' else ''
            compare(tmp, 'predicate', mode, 'mov r0,#0; cmp r0,#0; ' + pred + 'moveq r0,#37; movne r0,#12')
        for bad in ('', 'udf #0', 'b missing', 'ldr r0,[r20]', 'it eq', 'mov r0,invalid',
                    'ldr r0,[r1', 'push {r1', '.ascii "unterminated', 'pop r2}'):
            result = run([tmp / 'lower'], input=bad.encode(), capture_output=True)
            assert result.returncode == 1 and not result.stdout and b'ARM line' in result.stderr
    print(f'{2 * (len(CASES) + 5)} ARM/Thumb images match QEMU')
