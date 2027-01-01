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
