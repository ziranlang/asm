"""Differential AArch64 execution against Linux user-mode QEMU."""
import os
from pathlib import Path
import subprocess
import tempfile

MODULE = Path(__file__).resolve().parents[1]
ROOT = MODULE.parents[1]
CASES = {
    'nzcv': 'mov x2,#0xa0000000; msr NZCV,x2; cset w0,mi; mrs x3,NZCV; add x0,x0,x3,lsr #28; ret',
    'retreg': 'adr x1,next; ret x1; mov w0,#0; ret; next: mov w0,#66; ret',
    'tail': 'mov w0,#9; b fn; mov w0,#0; fn: add w0,w0,#7; ret',

    'string': 'adrp x1,msg; add x1,x1,:lo12:msg; ldrb w0,[x1,#5]; ret; .section .rodata; msg: .asciz "a //;Z"',
    'common': '.equ VALUE,71; mov w2,#VALUE; adrp x1,buf; add x1,x1,:lo12:buf; str w2,[x1]; ldr w0,[x1]; ret; .comm buf,16,8',

    'field': 'mov x0,#-1; mov x1,#5; bfi x0,x1,#9,#4; bfc x0,#13,#4; ubfx x0,x0,#8,#8; ret',
    'signedfield': 'mov w0,#13; sbfiz w0,w0,#2,#4; sbfx w0,w0,#1,#5; ret',
    'extract': 'mov x0,#11; movz x1,#0x9000,lsl #48; extr x0,x0,x1,#60; ret',
    'count': 'mov x0,#-4; cls x0,x0; clz w1,wzr; add w0,w0,w1; ret',
    'reverse': 'mov w0,#43; rbit w0,w0; rev w0,w0; ret',
    'high': 'mov x1,#-3; mov x2,#-45; umulh x0,x1,x2; smulh x3,x1,x2; sub x0,x0,x3; ret',
    'branch': 'mov w0,#4; tbz w0,#2,2f; cbnz w0,1f; 2: mov w0,#0; 1: add w0,w0,#1; ret',
    'borrow': 'mov x1,#-1; cmp xzr,x1; sbcs x2,xzr,x1; cset w0,cc; cinc w0,w0,eq; ret',

    'loop': 'mov w0, #3; mov w1,#5; 1: add w0,w0,w1,lsl #1; subs w1,w1,#1; b.ne 1b; ret',
    'flags': 'mov w1,#-1; adds w2,w1,#1; adcs w0,w2,w2; cset w3,cc; add w0,w0,w3; ret',
    'overflow': 'mov w0,#0x7fffffff; adds w0,w0,#1; b.vc 1f; cset w0,ge; add w0,w0,#33; 1: ret',
    'frame': 'stp x29,x30,[sp,#-16]!; mov x29,sp; mov x0,#14; bl foo; ldp x29,x30,[sp],#16; ret; foo: mul x0,x0,x0; ret',
    'data': 'adrp x1,item; add x1,x1,:lo12:item; mov w2,#1; ldrsh x0,[x1,w2,uxtw #1]; neg x0,x0; ret; .data; .balign 4; item: .short 0,-121',
    'wide': 'movz x0,#0x8765,lsl #48; movk x0,#43; ror x0,x0,#48; ret',
    'divide': 'mov x1,#-91; mov x2,#7; sdiv x0,x1,x2; udiv x1,x2,xzr; add x0,x0,x1; ret',
    'stack': 'sub sp,sp,#16; mov w0,#98; strb w0,[sp,#7]; ldurh w1,[sp,#6]; lsr w0,w1,#8; add sp,sp,#16; ret',
    'indirect': 'mov x9,x30; adr x10,fn; blr x10; ret x9; fn: mov w0,#23; ret',
    'select': 'mov w1,#11; cmp w1,#7; ccmp w1,#10,#4,ls; csinc w0,wzr,w1,ne; ret',
}


def run(*args, **kw):
    p = subprocess.run(args, cwd=ROOT, timeout=30, capture_output=True,
                       env=dict(os.environ, ZIRAN_ROOT=str(ROOT)), **kw)
    return p


def check(*args, **kw):
    p = run(*args, **kw)
    assert p.returncode == 0, (args, p.stderr[:1200], p.stdout[:500])
    return p.stdout


with tempfile.TemporaryDirectory(prefix='arm64-zx-') as folder:
    tmp = Path(folder)
    lower, ref = tmp / 'lower', tmp / 'ref'
    check('cc', '-std=c99', '-Wall', '-Wextra', '-Werror', MODULE / 'tests/arm64.c', '-o', lower)
    for invalid in ['b missing', 'mov w0,#oops', 'ldr x1,[x2', 'svc #0', 'ret w1', 'mrs x0,ttbr0_el1', 'add x0,x0,x1,lsl #64']:
        assert run(lower, input=invalid.encode()).returncode == 1
    diagnostic = run(lower, input=b'main: nop; nop\n  nop\n  brk #1\n')
    assert diagnostic.returncode == 1 and b'line 3' in diagnostic.stderr and b'brk' in diagnostic.stderr
    invalid_asm = tmp / 'exception.aarch64.s'
    invalid_asm.write_text('main: nop; nop\n  nop\n  brk #1\n')
    rejected = run(ROOT / 'build/ziran-compile', 'build', invalid_asm, '--target', 'zx',
                   '-o', tmp / 'exception.zx')
    assert rejected.returncode > 0 and b'line 3' in rejected.stderr and b'brk' in rejected.stderr, rejected
    assert not (tmp / 'exception.zx').exists()
    clang_input = b"""
    static volatile int a[4] = {12, 8, 2, 10};
    __attribute__((noinline)) int f(int x, int y) { return (x*23 + y)/3; }
    int main(void) { return f(a[0], a[1]) + f(a[2], a[3]); }
    """
    for name, body in list(CASES.items()) + [('O0', None), ('O2', None)]:
        src, image = tmp / (name + '.c'), tmp / (name + '.zx')
        if body is None:
            source = check('clang-19', '--target=aarch64-linux-gnu', '-' + name, '-S', '-x', 'c',
                           '-', '-o', '-', input=clang_input).decode()
        else:
            source = '.text\n.global main\nmain: ' + body.replace('; ', '\n') + '\n'
        wrapper = '.text\n.global _start\n_start: bl main\nmov x8,#93\nsvc #0\n'
        check('clang-19', '--target=aarch64-linux-gnu', '-nostdlib', '-static', '-fuse-ld=lld-19',
              '-x', 'assembler', '-', '-o', ref, input=(wrapper + source).encode())
        expected = run('qemu-aarch64', ref)
        assert expected.returncode >= 0 and not expected.stderr, expected
        asm = tmp / (name + '.aarch64.s')
        asm.write_text(source)
        src.write_bytes(check(lower, input=source.encode()))
        for entry in (src, asm):
            check(ROOT / 'build/ziran-compile', 'build', entry, '--target', 'zx', '-o', image)
            entry.unlink()
            check(ROOT / 'spec/zx-spec/build/zx01-check', image)
            actual = run(ROOT / 'build/ziran-run', image)
            assert (actual.returncode, actual.stdout, actual.stderr) == (
                expected.returncode, b'', b''), (entry, expected, actual)
            image.unlink()
        print(name, actual.returncode)
