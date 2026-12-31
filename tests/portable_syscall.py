"""Linux x86-64 console calls against NASM and the current module's saved ZX."""
from pathlib import Path
import resource
import signal
import tempfile

from nasm_voyager_linux import build_api, lower
from portable import COMPILER, READER, RUNNER, run
from portable_memory import check


HEADER = 'bits 64\nglobal main\nsection .text\nmain:\n'
ECHO = ('xor eax,eax; xor edi,edi; mov edx,16; syscall; mov rdx,rax; '
        'mov eax,1; mov edi,1; syscall; mov edi,eax; mov eax,60; syscall')
DATA = '\nsection .rodata\nmsg: db 65,0,255,10\nsection .bss\nbuf: resb 16\n'
CASES = {
    'echo': ('lea rsi,[rel buf]; ' + ECHO, b'abc\x00\xff\n', (6, b'abc\x00\xff\n', b'')),
    'stack': ('sub rsp,16; mov rsi,rsp; ' + ECHO, bytes(range(16)), (16, bytes(range(16)), b'')),
    'eof': ('lea rsi,[rel buf]; ' + ECHO, b'', (0, b'', b'')),
    'stderr': ('mov eax,1; mov edi,2; lea rsi,[rel msg]; mov edx,4; syscall; ret',
               b'', (4, b'', b'A\x00\xff\n')),
    'exit_group': ('mov eax,231; mov edi,321; syscall; hlt', b'', (65, b'', b'')),
    'bad_fd': ('mov eax,1; mov edi,-1; xor edx,edx; syscall; neg eax; ret', b'', (9, b'', b'')),
    'zero': ('mov eax,1; mov edi,1; xor esi,esi; xor edx,edx; syscall; ret', b'', (0, b'', b'')),
    'zero_invalid': ('mov eax,1; mov edi,1; mov rsi,-1; xor edx,edx; syscall; neg eax; ret',
                     b'', (14, b'', b'')),
    'invalid': ('mov eax,1; mov edi,1; mov rsi,-1; mov edx,2; syscall; neg eax; ret',
                b'', (14, b'', b'')),
    'pid': ('mov eax,39; syscall; test eax,eax; setle al; movzx eax,al; ret', b'', (0, b'', b'')),
    'unknown': ('mov eax,-1; syscall; neg eax; ret', b'', (38, b'', b'')),
}
# Only ZX enforces the guest section boundaries and this restricted call set.
RESTRICTED = {
    'denied': ('mov eax,56; syscall; neg eax; ret', 38),
    'overrun': ('mov eax,1; mov edi,1; lea rsi,[rel msg+1]; mov edx,4; syscall; neg eax; ret', 14),
    'stack_end': ('mov eax,1; mov edi,1; lea rsi,[rsp-1]; mov edx,2; syscall; neg eax; ret', 14),
    'oversize': ('mov eax,1; mov edi,1; lea rsi,[rel msg]; mov rdx,-1; syscall; neg eax; ret', 22),
    'readonly': ('xor eax,eax; xor edi,edi; lea rsi,[rel msg]; mov edx,1; syscall; neg eax; ret', 14),
    'preflight': ('xor eax,eax; xor edi,edi; lea rsi,[rel buf+15]; mov edx,2; syscall; '
                  'cmp rax,-14; jne failed; xor eax,eax; mov edx,1; syscall; '
                  'movzx eax,byte [rel buf+15]; ret; failed: mov eax,1; ret', 90),
    'fallthrough': ('mov eax,39; syscall', -signal.SIGABRT),
    'halt': ('hlt', -signal.SIGABRT),
    'invalid_opcode': ('ud2', -signal.SIGABRT),
    'trap_before_return': ('ud2; xor eax,eax; ret', -signal.SIGABRT),
}


def result(*args, data):
    proc = run(*args, input=data)
    return proc.returncode, proc.stdout, proc.stderr


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    with tempfile.TemporaryDirectory(prefix='asm-console-') as folder:
        tmp = Path(folder)
        api = build_api(tmp)
        obj, ref = tmp / 'native.o', tmp / 'native'
        cases = {**CASES, **{k: (op, b'Z', (status, b'', b''))
                             for k, (op, status) in RESTRICTED.items()}}
        for name, (body, data, expected) in cases.items():
            asm = tmp / (name + '.asm')
            asm.write_text(HEADER + body.replace('; ', '\n') + DATA)
            if name in CASES:
                check('nasm', '-felf64', asm, '-o', obj)
                check('cc', '-no-pie', '-Wl,-z,noexecstack', obj, '-o', ref)
                native = result(ref, data=data)
                assert native == expected, (name, native, expected)
            src, image = asm.with_suffix('.c'), asm.with_suffix('.zx')
            error = lower(api, tmp, {asm.name: asm.read_bytes()}, src)
            assert not error, (name, error)
            for source in (src, asm):
                check(COMPILER, 'build', source, '--target', 'zx', '-o', image)
                check(READER, image)
                actual = result(RUNNER, image, data=data)
                assert actual == expected, (source, actual, expected)
                image.unlink()
            print(name, actual[0])


if __name__ == '__main__':
    main()
