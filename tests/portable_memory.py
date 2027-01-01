"""Compare native GNU/NASM assembly with the same lowering run as C99 and ZX."""
from pathlib import Path
import signal
import tempfile

from portable import COMPILER, READER, ROOT, RUNNER, run

MODULE = ROOT / 'modules/asm'
GAS = {
    'unaligned': ('push $0; push $0; movabs $0x786543210abcde01,%rdx; mov %rdx,5(%rsp); '
                  'movw $0x729a,7(%rsp); mov 5(%rsp),%rax; shr $24,%rax; '
                  'pop %rcx; pop %rdx; shr $32,%rdx; xor %dl,%al; shr $56,%rcx; xor %cl,%al; ret'),
    'vector': ('push $3; push $11; movb $47,8(%rsp); movdqu (%rsp),%xmm0; '
               'paddq %xmm0,%xmm0; movdqu %xmm0,(%rsp); movzbl 8(%rsp),%eax; '
               'pop %rdx; pop %rcx; add %edx,%eax; ret'),
    'call': ('push $42; call read; pop %rdx; add %edx,%eax; ret; '
             'read: push %rbp; mov %rsp,%rbp; mov 16(%rbp),%eax; '
             'movb $51,16(%rbp); leave; ret'),
    'modify': ('push $-1; addb $1,3(%rsp); setc %al; movzbl %al,%eax; '
               'movzwl 2(%rsp),%edx; shr $8,%edx; add %edx,%eax; pop %rcx; ret'),
    'index': ('lea table(%rip),%rdx; mov $2,%ecx; movswl -1(%rdx,%rcx,2),%eax; '
              'shr $16,%eax; xor $31,%eax; ret; .section .rodata; table: .byte 0,0,0,0,183'),
    'rip': ('mov data+1(%rip),%eax; mov %eax,slot+3(%rip); movb $91,slot+4(%rip); '
            'movzwl slot+4(%rip),%eax; xor %ah,%al; ret; .data; '
            'data: .byte 1,2,3,4,5; .bss; slot: .zero 7'),
    'pointer': ('mov ptr(%rip),%rdx; movzbl (%rdx),%eax; ret; .data; '
                'ptr: .quad msg+2; .section .rodata; msg: .asciz "abc"'),
    'absolute': ('mov $buf,%edx; movw $0x3241,1(%rdx); movzbl buf+2,%eax; '
                 'add buf,%al; ret; .bss; buf: .zero 3'),
}
NASM = {
    'literal_bytes': ('lea rdx,[rel bytes]; xor ecx,ecx; xor eax,eax; .next: movzx eax,byte [rdx+rcx]; '
                      'cmp al,cl; jne .bad; inc ecx; cmp ecx,1024; jne .next; ret; '
                      '.bad: xor eax,eax; ret; section .data; '
                      'bytes: times 4 db ' + ','.join(map(str, range(256)))),
    'nasm_stack': ('push 0; mov word [rsp+3],0x3456; movzx eax,byte [rsp+4]; pop rdx; ret'),
    'nasm_data': ('movzx eax,byte [rel letters+1]; mov [rel result],eax; mov ecx,[result]; '
                  'mov [saved],cl; movzx eax,byte [saved]; ret; section .rodata; '
                  'letters: db 7,83; section .data; saved: db 0; section .bss; result: resd 1'),
}
FAULTS = {
    'gap': 'mov $50000,%edx; mov (%rdx),%eax; xor %eax,%eax; ret',
    'end': 'movw -1(%rsp),%ax; xor %eax,%eax; ret',
    'wrap': 'mov $-1,%rdx; movq %rax,(%rdx); xor %eax,%eax; ret',
    'readonly': 'movb $1,item(%rip); xor %eax,%eax; ret; .section .rodata; item: .byte 0',
    'overrun': 'movl $1,item(%rip); xor %eax,%eax; ret; .data; item: .byte 0,1,2',
}


def check(*args, **kwargs):
    result = run(*args, **kwargs)
    assert result.returncode == 0, (args, result.stderr[:1000], result.stdout[:500])
    return result.stdout


def compare(gas, nasm, faults, *, direct_sdk=True, invalid_nasm=()):
    with tempfile.TemporaryDirectory(prefix='asm-memory-') as folder:
        tmp = Path(folder)
        lower, ref, host = tmp / 'lower', tmp / 'ref', tmp / 'host'
        check('cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-pedantic',
              MODULE / 'tests/portable_memory.c', MODULE / 'ziran_asm.c',
              MODULE / '../elf/ziran_elf.c', '-lm', '-o', lower)
        for invalid in ('mov main(%rip),%eax', 'mov 1(%rip),%eax',
                        'mov $getchar,%eax', 'ret\n.data\n.quad main\n.text'):
            bad = run(lower, input=f'main:\n{invalid}\nret\n'.encode())
            assert bad.returncode == 1 and not bad.stdout, (invalid, bad)
        for invalid in invalid_nasm:
            bad = run(lower, 'intel', input=f'bits 64\nmain:\n{invalid}\nret\n'.encode())
            assert bad.returncode == 1 and not bad.stdout, (invalid, bad)
        for name, body in {**gas, **nasm, **faults}.items():
            intel = name in nasm
            prefix = 'bits 64\nsection .text\nglobal main' if intel else '.text\n.globl main'
            source = (prefix + '\nmain:\n' + body.replace('; ', '\n') + '\n').encode()
            if name not in faults:
                obj = tmp / 'reference.o'
                if intel:
                    asm = tmp / 'reference.asm'
                    asm.write_bytes(source)
                    check('nasm', '-felf64', asm, '-o', obj)
                else:
                    check('cc', '-x', 'assembler', '-c', '-', '-o', obj, input=source)
                check('cc', '-no-pie', '-Wl,-z,noexecstack', obj, '-o', ref)
                expected = run(ref)
                assert expected.returncode >= 0 and not expected.stderr, name
            src, image = tmp / (name + '.c'), tmp / (name + '.zx')
            src.write_bytes(check(lower, 'intel' if intel else 'gas', input=source))
            check('cc', '-std=c99', '-pedantic-errors', src, '-lm', '-o', host)
            check(COMPILER, 'build', src, '--target', 'zx', '-o', image)
            check(READER, image)
            results = [run(host), run(RUNNER, image)]
            if direct_sdk:
                assembly = tmp / (name + ('.asm' if intel else '.s'))
                assembly.write_bytes(source)
                direct = tmp / (name + '-direct.zx')
                check(COMPILER, 'build', assembly, '--target', 'zx', '-o', direct)
                assembly.unlink()
                check(READER, direct)
                results.append(run(RUNNER, direct))
            if name in faults:
                for actual in results:
                    assert actual.returncode == -signal.SIGABRT, (name, actual)
            else:
                for actual in results:
                    assert (actual.returncode, actual.stdout, actual.stderr) == (
                        expected.returncode, expected.stdout, b''), (name, actual, expected)
            print(name, *(actual.returncode for actual in results))


if __name__ == '__main__':
    compare(GAS, NASM, FAULTS)
