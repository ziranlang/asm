"""Compare hardware string operations with current module C99 and saved ZX."""
from pathlib import Path
import signal
import tempfile

from portable import COMPILER, READER, RUNNER, run
from portable_memory import MODULE, check

CASES = {
    'forward_overlap': ('lea buf(%rip),%rsi; lea 1(%rsi),%rdi; mov $5,%ecx; rep movsb; '
                        'movzbl -1(%rdi),%eax; add (%rsi),%al; add %cl,%al; ret'),
    'backward_overlap': ('lea buf+6(%rip),%rsi; lea -2(%rsi),%rdi; mov $3,%ecx; std; '
                         'rep movsw; cld; movzbl 3(%rdi),%eax; add (%rsi),%al; ret'),
    'direction': ('lea buf+4(%rip),%rdi; mov $99,%eax; mov $2,%ecx; cmp %ecx,%eax; '
                  'std; rep stosw; cld; stosb; setg %al; add 1(%rdi),%al; add -1(%rdi),%al; ret'),
    'single': ('lea buf(%rip),%rsi; lea 4(%rsi),%rdi; mov $7,%ecx; movsl; '
               'mov -1(%rdi),%al; add %cl,%al; ret'),
    'stack': ('push $0; push $0; movabs $0x421234567890abcd,%rax; mov %rsp,%rdi; '
              'mov $2,%ecx; rep stosq; mov %rsp,%rsi; lodsq; shr $56,%rax; '
              'add (%rsi),%al; pop %rdx; pop %rdx; ret'),
    'load': ('lea buf(%rip),%rsi; mov $0x1200,%eax; mov $3,%ecx; rep lodsb; '
             'add %ah,%al; add (%rsi),%al; ret'),
    'load32': ('lea buf(%rip),%rsi; mov $-1,%rax; lodsl; shr $32,%rax; ret'),
    'compare': ('lea buf(%rip),%rsi; lea other(%rip),%rdi; mov $8,%ecx; repe cmpsb; '
                'setb %al; setl %dl; add %dl,%al; add %cl,%al; add (%rsi),%al; ret'),
    'scan': ('lea buf+6(%rip),%rdi; mov $0x0403,%eax; mov $4,%ecx; std; repne scasw; '
             'cld; sete %al; add %cl,%al; add (%rdi),%al; ret'),
    'no_match': ('lea buf(%rip),%rdi; mov $-1,%rax; mov $1,%ecx; repne scasq; '
                 'sets %al; add %cl,%al; ret'),
    'zero': ('mov $-1,%rsi; mov $-1,%rdi; xor %ecx,%ecx; rep movsq; rep stosb; '
             'repz cmpsl; repnz scasb; sete %al; add %sil,%al; add %dil,%al; ret'),
    'addr32_zero': ('mov $-1,%rsi; mov $-1,%rdi; movabs $0x100000000,%rcx; '
                    'addr32 rep movsb; shr $32,%rcx; shr $32,%rsi; shr $32,%rdi; '
                    'mov %ecx,%eax; add %esi,%eax; add %edi,%eax; and $255,%eax; ret'),
    'addr32': ('lea buf(%rip),%rdi; movabs $0x100000002,%rcx; mov $37,%eax; '
               'addr32 rep stosl; mov -4(%rdi),%eax; shr $32,%rcx; add %cl,%al; ret'),
}
DATA = '.data; buf: .byte 17,2,3,4,5,6,7,8; other: .byte 17,2,200,4,5,6,7,8'
FAULTS = {
    'read_end': 'lea buf+7(%rip),%rsi; mov $2,%ecx; rep lodsb; ret',
    'write_before': 'lea buf(%rip),%rdi; std; mov $2,%ecx; rep stosb; cld; ret',
    'readonly': 'lea buf(%rip),%rdi; mov $1,%ecx; rep stosq; ret',
}


def main():
    with tempfile.TemporaryDirectory(prefix='asm-string-') as folder:
        tmp = Path(folder)
        lower, ref, host = tmp / 'lower', tmp / 'ref', tmp / 'host'
        check('cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-pedantic',
              MODULE / 'tests/portable_memory.c', MODULE / 'ziran_asm.c',
              MODULE / '../elf/ziran_elf.c', '-lm', '-o', lower)
        for name, body in {**CASES, **FAULTS}.items():
            data = DATA if name in CASES else DATA.split('; other')[0]
            if name == 'readonly':
                data = data.replace('.data', '.section .rodata')
            source = ('.text; .globl main; main:; ' + body + '; ' + data + '\n').replace('; ', '\n').encode()
            expected = -signal.SIGABRT
            if name in CASES:
                check('cc', '-no-pie', '-Wl,-z,noexecstack', '-x', 'assembler', '-', '-o', ref,
                      input=source)
                expected = run(ref).returncode
                assert expected >= 0, (name, expected)
            src, image = tmp / (name + '.c'), tmp / (name + '.zx')
            src.write_bytes(check(lower, input=source))
            check('cc', '-std=c99', '-pedantic-errors', src, '-o', host)
            check(COMPILER, 'build', src, '--target', 'zx', '-o', image)
            check(READER, image)
            for actual in (run(host), run(RUNNER, image)):
                assert actual.returncode == expected, (name, expected, actual)
            print(name, expected)


if __name__ == '__main__':
    main()
