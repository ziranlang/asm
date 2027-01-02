"""Exercise the large-body path against independent NASM and GNU builds."""
from pathlib import Path
import tempfile

from nasm_link import SDK, check, compare, run
from nasm_voyager_linux import build_api


def main():
    with tempfile.TemporaryDirectory(prefix='asm-share-') as folder:
        work = Path(folder)
        api = build_api(work)
        # Cross the sharing threshold with distinct immediates. A direct call
        # nests an indirect one and both resume at different continuations.
        count = 4000
        start = '''global main
extern add_one
main:
    xor eax,eax
    call sum
    lea rdx,[rel expected]
    cmp eax,[rdx]
    jne failed
    mov eax,73
    ret
failed:
    xor eax,eax
    ret
sum:
'''
        body = ''.join(f'    add eax,{n}\n' for n in range(1, count + 1))
        end = f'''    lea rdx,[rel add_one]
    call rdx
    ret
section .rodata
expected: dd {count * (count + 1) // 2 + 1}
'''
        compare(api, work, 'shared calls and forward data',
                [start + body + end, 'global add_one\nadd_one: inc eax\nret\n'], 73)
        assert (work / 'program.zx').stat().st_size < 200000

        # Force the shared path and cross both immediate-width boundaries.
        # Check full-width results and vary the vector source and destination.
        vectors = '''global main
main:
    mov rax,65535
    mov rdx,65536
    inc rax
    cmp rax,rdx
    jne failed
    mov rax,0xffffffff
    mov rdx,0x100000000
    inc rax
    cmp rax,rdx
    jne failed
    mov eax,17
    movd xmm1,eax
    mov eax,23
    movd xmm12,eax
    paddd xmm12,xmm1
    paddd xmm1,xmm12
    movd eax,xmm1
    cmp eax,57
    jne failed
    movd eax,xmm12
    cmp eax,40
    jne failed
    ret
failed:
    xor eax,eax
    ret
'''
        compare(api, work, 'shared vector operands and immediate widths',
                [vectors, 'global filler\nfiller:\n' + body + 'ret\n'], 40)

        # Exercise partial and full address groups and indirect calls across
        # their boundaries. Use high register numbers on both sides of an
        # immediate displacement, including two uses of the same register.
        calls = ''.join(f'    lea r11,[rel step{i}]\n    call r11\n' for i in range(130))
        steps = ''.join(f'step{i}: lea r10,[r10+r9*2+{i}]\n    ret\n' for i in range(130))
        grouped = ('global main\nmain: xor r10d,r10d\n    mov r9d,3\n' + calls +
                   '    mov eax,r10d\n    ret\n' + steps)
        compare(api, work, 'grouped continuations and packed register pairs',
                [grouped, 'global filler\nfiller:\n' + body + 'ret\n'],
                sum(i + 6 for i in range(130)) % 256)

        # A large gap in the first group requires full-width offsets.
        sparse = ('global main\nmain: lea r11,[rel distant]\n    call r11\n    ret\n'
                  'gap:\n' + body * 6 + '    ret\ndistant: mov eax,91\n    ret\n')
        compare(api, work, 'sparse indirect targets', [sparse], 91)

        # No stack, helpers or indirect targets. Exercise a backwards edge,
        # a full-width constant, and arithmetic on every pass.
        source = work / 'loop.s'
        source.write_text('.text\n.globl main\nmain:\nmov $2,%ecx\n'
                          'movabs $0x12345678abcdef01,%rax\nagain:\n' +
                          'add $7,%rax\n' * count + 'dec %ecx\njnz again\nshr $8,%rax\nret\n')
        native, image = work / 'loop', work / 'loop.zx'
        check('cc', '-no-pie', '-Wl,-z,noexecstack', source, '-o', native)
        check(SDK / 'build/ziran-compile', 'build', source, '--target', 'zx', '-o', image)
        check(SDK / 'spec/zx-spec/build/zx01-check', image)
        source.unlink()
        expected, actual = run(native), run(SDK / 'build/ziran-run', image)
        assert actual.returncode == expected.returncode >= 0 and not actual.stderr, actual
        assert image.stat().st_size < 200000
        print('Shared GNU loop matched native execution:', actual.returncode)


if __name__ == '__main__':
    main()
