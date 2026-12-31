"""Run the same ticket allocators as NASM, emitted ELF and host-compiled C99.

Saved ZX uses single-thread linear memory. Check its results with x86-atomic.py.
"""
from pathlib import Path
import tempfile

from portable_memory import MODULE, check, run

CASES = {
    'fetch': 'mov eax,1\nlock xadd [rel tickets],eax',
    'compare': ('mov eax,[rel tickets]\nagain:\nlea ecx,[rax+1]\n'
                'lock cmpxchg [rel tickets],ecx\njnz again'),
}


def main():
    with tempfile.TemporaryDirectory(prefix='asm-threads-') as directory:
        tmp = Path(directory)
        lower, assemble = tmp / 'lower', tmp / 'assemble'
        flags = ['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-pedantic']
        tests = MODULE / 'tests'
        elf = MODULE / '../elf/ziran_elf.c'
        check(*flags, tests / 'portable_memory.c', MODULE / 'ziran_asm.c', elf,
              '-lm', '-o', lower)
        check(*flags, tests / 'nasm_data.c', elf, '-lm', '-o', assemble)
        for bad in ['lock inc eax', 'lock mov [rdi],eax', 'lock add eax,[rdi]',
                    'lock lock inc dword [rdi]', 'lock jmp main']:
            source = f'bits 64\nsection .text\nmain:\n{bad}\nret\n'.encode()
            for command in ([assemble], [lower, 'intel']):
                error = run(*command, input=source)
                assert error.returncode == 1 and error.stderr and not error.stdout, error
        for case, body in CASES.items():
            # Keep the unaligned counter in one cache line, across a word boundary.
            source = ('bits 64\nsection .text\nglobal main\nmain:\n' + body +
                      '\nret\nsection .data align=64\ndb 1,2,3,4,5,6,7\ntickets: dd 0\n').encode()
            asm, obj = tmp / 'guest.asm', tmp / 'guest.o'
            asm.write_bytes(source)
            generated = check(lower, 'intel', input=source)
            for target in ('nasm', 'elf', 'c99'):
                if target == 'c99':
                    check('cc', '-std=c99', '-O2', '-Dmain=guest', '-x', 'c', '-c', '-',
                          '-o', obj, input=generated)
                else:
                    if target == 'nasm':
                        check('nasm', '-Werror', '-felf64', asm, '-o', obj)
                    else:
                        obj.write_bytes(check(assemble, input=source))
                    check('objcopy', '--redefine-sym', 'main=guest', obj)
                check(*flags, '-pthread', '-no-pie', '-Wl,-z,noexecstack',
                      tests / 'x86-atomic-threads.c', obj, '-o', tmp / 'threads')
                check(tmp / 'threads')
                print(case, target, 'passed')


if __name__ == '__main__':
    main()
