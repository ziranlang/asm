"""Compare NEON structure transfers, untouched lanes and base updates with QEMU."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_neon import BUILD, CLANG, HERE, START

BAD = ('vld2.8 {d0},[r0]', 'vld3.16 {d0,d2,d3},[r0]', 'vld4.32 {d0-d4},[r0]',
       'vld1.8 {d0,d2},[r0]', 'vld2.64 {d0,d1},[r0]', 'vld1.64 {d0[]},[r0]',
       'vst2.8 {d0[],d1[]},[r0]', 'vld3.8 {d0[1],d1[1],d2[2]},[r0]',
       'vld2.8 {d0[1],d2[1]},[r0]', 'vst1.32 {d0[2]},[r0]',
       'vld1.8 {d0[],d1[],d2[]},[r0]', 'vld4.8 {d29-d32},[r0]',
       'vld1.8 {d0},[r16]', 'vst1.8 {d0},[r0],sp', 'vld1.8 {d0},[r0],pc',
       'vld3.32 {d0-d2},[r0,#4]', 'vld2.16 {d0,d1},[r0]!,r1',
       'vst2.16 {d0,d1},[r0],#16', 'vld3.8 {d0-d2},[r0:128]',
       'vld3.16 {d0[],d1[],d2[]},[r0:64]', 'vst1.8 {d1[0]},[r1:16]',
       'vld1.32 {d0},[r1:32]', 'vld4.16 {d0-d3},[r0:32]')


def operations():
    for n in range(1, 5):
        for w in (8, 16, 32):
            for step in range(1, 3 if n > 1 else 2):
                for suffix in ('', f'[{64 // w - 1}]', '[]'):
                    if step == 2 and w == 8 and suffix == '[7]':
                        continue
                    regs = ','.join(f'd{i * step}{suffix}' for i in range(n))
                    for op in ('vld', 'vst'):
                        if op == 'vst' and suffix == '[]':
                            continue
                        post = ',r2' if step == 2 else '!'
                        yield f'{op}{n}.{w} {{{regs}}},[r1]{post}'
    yield from ('vld2.16 {d0-d3},[r1:256]!', 'vst2.8 {q0,q1},[r1:64]!',
                'vld1.32 {q1[]},[r1:32]!', 'vld1.64 {q0-q1},[r1:128]!',
                'vld4.32 {d0[],d1[],d2[],d3[]},[r1:128]',
                'vst2.16 {d0[2],d1[2]},[r1,:32]', 'vld1.8 d0,[r1]',
                'vld1.16 {d1-d3},[r1:64]!', 'vld2.8 {d0[]-d1[]},[r1]!',
                'vld1.f64 {d0},[r1:64]', 'vst2.p16 {d1,d3},[r1:128]!')


def assembly(mode, batch):
    lines = ['.text', '.syntax unified', '.fpu neon', '.' + mode, '.global main']
    if mode == 'thumb':
        lines.append('.thumb_func')
    lines += ['main:', 'push {r4,r5,r6,lr}', 'sub sp,sp,#104']
    for i, op in enumerate(batch):
        lines += ['ldr r5,=input', 'mov r1,r5', 'mov r2,#37',
                  'vld1.8 {d4-d7},[r5]', 'vld1.8 {d0-d3},[r5]', 'vmvn q0,q0', 'vmvn q1,q1',
                  op, 'sub r1,r1,r5', 'strb r1,[sp,#96]', 'mov r6,sp',
                  'vst1.8 {d0-d3},[r6]!', 'vst1.8 {d4-d7},[r6]!',
                  'vld1.8 {d0-d3},[r5]', 'vst1.8 {d0-d3},[r6]', 'mov r4,#0',
                  f'.Lout{i}:', 'ldrb r0,[sp,r4]', 'bl putchar', 'add r4,r4,#1',
                  'cmp r4,#97', f'bne .Lout{i}']
        # Restore the input after stores so subsequent loads see distinct bytes.
        if op.startswith('vst'):
            lines += ['ldr r1,=seed', 'vld1.8 {d0-d3},[r1]', 'vst1.8 {d0-d3},[r5]']
    lines += ['add sp,sp,#104', 'mov r0,#0', 'pop {r4,r5,r6,pc}', '.ltorg', '.data']
    for label in ('input', 'seed'):
        lines += ['.balign 32', label + ':', '.byte ' + ','.join(map(str, range(16))),
                  '.byte ' + ','.join(map(str, range(16, 32)))]
    return ('\n'.join(lines) + '\n').encode()


def check(tmp):
    module = HERE.parent
    lower, start, obj, ref, host, src, image = (tmp / name for name in
        ('lower', 'start.o', 'memory.o', 'reference', 'host', 'memory.arm.s', 'memory.zx'))
    run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-I', module, '-x', 'c', '-',
         module / '../elf/ziran_elf.c', '-lm', '-o', lower], check=True,
        input=b'#include "ziran_asm.c"\n#include "tests/arm32.c"\n')
    run([*CLANG, '-x', 'assembler', '-c', '-', '-o', start], input=START, check=True)
    cases = list(operations())
    for mode in ('arm', 'thumb'):
        for op in BAD:
            invalid = f'.syntax unified\n.fpu neon\n.{mode}\nmain: {op}\nbx lr\n'.encode()
            bad = run([lower], input=invalid, capture_output=True)
            clang = run([*CLANG, '-x', 'assembler', '-c', '-', '-o', obj], input=invalid, capture_output=True)
            if bad.returncode != 1 or b'ARM line' not in bad.stderr or bad.stdout or not clang.returncode:
                raise RuntimeError((mode, op, bad.returncode, clang.returncode))
        for i in range(0, len(cases), 8):
            batch = cases[i:i+8]
            text = assembly(mode, batch)
            src.write_bytes(text)
            run([*CLANG, '-c', src, '-o', obj], check=True)
            run(['ld.lld-19', start, obj, '-o', ref], check=True)
            expected = run(['qemu-arm', '-cpu', 'cortex-a15', ref], stdout=-1, check=True).stdout
            if len(expected) != 97 * len(batch):
                raise RuntimeError((mode, batch, len(expected)))
            code = run([lower], input=text, stdout=-1, check=True).stdout
            run(['cc', '-std=c99', '-x', 'c', '-', '-lm', '-o', host], input=code, check=True)
            run([BUILD / 'ziran-compile', 'build', src, '-o', image], check=True, stdout=-1)
            src.unlink()
            run([BUILD.parent / 'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
            for cmd in ([host], [BUILD / 'ziran-run', image]):
                actual = run(cmd, stdout=-1, check=True, timeout=10).stdout
                if actual != expected:
                    pos = next((j for j, (a, b) in enumerate(zip(expected, actual)) if a != b), 0)
                    raise RuntimeError((mode, cmd, batch[pos // 97], pos % 97, expected[pos:pos+8], actual[pos:pos+8]))
            image.unlink()
        print(mode, len(cases), 'transfers matched QEMU, C99 and saved ZX,', len(BAD), 'invalid forms rejected')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-structure-') as folder:
        check(Path(folder))
