"""Check Voyager directory reads and 64-bit seek cookies across three targets."""
import os
from pathlib import Path
import struct
import tempfile

from nasm_link import run
from portable_files import call
from voyager_syscalls import compare


def fixture(checked):
    code = '''%include "syscall.inc"
global main
extern sys_getdents64, sys_lseek, sys_close
section .rodata
folder: db "pages",0
entry: db "pages/0.kv",0
readonly: times 384 db 7
section .bss
buf: resb 384
section .text
main:
push r12
push r13
push r14
'''
    code += call(257, -100, '@folder', 65536, 3) + call(257, -100, '@entry', 0, 4)
    code += call(217, 66, '@buf', 384, -9) + call(217, 4, '@buf', 384, -20)
    code += call(217, 3, '@buf', 1, -22)
    if checked:
        code += call(217, 3, '@readonly', 384, -14) + call(217, 3, '@buf', 385, -14)
    return code + '''
xor r13d,r13d
xor r14d,r14d
again:
lea rdi,[rel buf]
mov ecx,384
xor eax,eax
rep stosb
mov edi,3
lea rsi,[rel buf]
mov edx,384
call sys_getdents64
test rax,rax
js failed
jz eof
mov r12,rax
test r14,r14
jnz emit
mov r14,[rel buf+8]
emit:
mov eax,1
mov edi,1
lea rsi,[rel buf]
mov rdx,r12
syscall
cmp rax,r12
jne failed
jmp again
eof:
inc r13d
cmp r13d,3
je done
cmp r13d,1
jne rewind
mov edi,3
call sys_close
''' + call(257, -100, '@folder', 0, 3) + '''mov r12,r14
jmp seek
rewind:
xor r12d,r12d
seek:
mov edi,3
mov rsi,r12
xor edx,edx
call sys_lseek
cmp rax,r12
jne failed
mov edi,3
xor esi,esi
mov edx,1
call sys_lseek
cmp rax,r12
jne failed
jmp again
done:
mov edi,3
call sys_close
mov edi,4
call sys_close
xor eax,eax
jmp finish
failed:
mov eax,1
finish:
pop r14
pop r13
pop r12
ret
'''


def verify(work, *cmd):
    result = run(*cmd, cwd=work)
    assert result.returncode == 0, (cmd, result.returncode, result.stderr[:200])
    raw = result.stdout
    records = []
    offset = 0
    while offset < len(raw):
        ino, cookie, size, kind = struct.unpack_from('<QqHB', raw, offset)
        assert size >= 24 and size % 8 == 0 and offset + size <= len(raw)
        name, tail = raw[offset + 19:offset + size].split(b'\0', 1)
        assert not any(tail), (name, tail)
        records.append((name, ino, cookie, kind))
        offset += size
    path = bytes(work / 'pages')
    names = {b'.', b'..', *os.listdir(path)}
    first = records[:len(names)]
    assert {row[0] for row in first} == names
    assert records == first + first[1:] + first
    for name, ino, _, kind in first:
        stat = os.lstat(os.path.join(path, name))
        assert stat.st_ino == ino and kind in (0, stat.st_mode >> 12), name
    if cmd[-1].suffix == '.zx':
        print(f'PASS {len(first)} directory entries, resume and rewind on Linux, C99 and saved ZX')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='portable-directory-') as folder:
        root = Path(folder)
        pages = root / 'pages'
        pages.mkdir()
        for i in range(187):
            (pages / f'{i}.kv').touch()
        (pages / 'nested').mkdir()
        (pages / 'alias').symlink_to('0.kv')
        (pages / ('x' * 255)).touch()
        (pages / os.fsdecode(b'raw-\xff')).touch()
        compare(root, fixture, verify)
