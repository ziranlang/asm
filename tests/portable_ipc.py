"""Compare Voyager's actual socketpair and message wrappers with Linux."""
from pathlib import Path
import tempfile

from nasm_link import SDK, check, run
from nasm_voyager_linux import build_api, lower
from portable_files import call
from portable_memfd import ROOT


def fixture(checked):
    code = '''%include "syscall.inc"
global main
extern ipc_create_pair, ipc_create_memfd, ipc_send_msg, ipc_recv_msg
section .rodata
name: db "ipc-test",0
payload: db 65,0,255,66
section .bss
ends: resd 2
kind: resd 1
received: resd 1
buf: resb 8
msg: resb 56
vec: resb 32
control: resb 24
large: resb 65536
section .text
main:
    push rbx
    mov ebx,1
'''
    if checked:
        code += 'mov r10,-1\n' + call(53, 1, 5, 0, -14)
        code += 'lea r10,[rel ends]\n' + call(53, 2, 5, 0, -97) + call(53, 1, 5, 1, -93)
    code += '''
    lea rdi,[rel ends]
    call ipc_create_pair
    test rax,rax
    jnz failed
    cmp dword [rel ends],3
    jne failed
    cmp dword [rel ends+4],4
    jne failed
    lea rdi,[rel name]
    mov esi,4096
    call ipc_create_memfd
    cmp rax,5
    jne failed
'''
    code += call(1, 5, '@payload', 4, 4)

    def send(fd, size=4, right=-1, expected=0):
        return f'''mov edi,{fd}
    mov esi,42
    lea rdx,[rel payload]
    mov ecx,{size}
    mov r8d,{right}
    call ipc_send_msg
    cmp rax,{expected}
    jne failed
'''

    def receive(fd, size, expected, right=-1, wanted=True):
        out = 'lea r8,[rel received]' if wanted else 'xor r8d,r8d'
        text = f'''mov edi,{fd}
    lea rsi,[rel kind]
    lea rdx,[rel buf]
    mov ecx,{size}
    {out}
    xor r9d,r9d
    call ipc_recv_msg
    cmp rax,{expected}
    jne failed
'''
        if wanted:
            text += f'cmp dword [rel received],{right}\njne failed\n'
        if expected >= 0:
            text += 'cmp dword [rel kind],42\njne failed\n'
        return text

    code += 'mov ebx,2\n' + receive(4, 4, -11)
    if checked:
        code += send(3, right=3, expected=-9) + send(3, right=1, expected=-9)
        code += call(46, 5, '@msg', 0, -88) + call(47, 3, -1, 0, -14)
        code += '''lea rax,[rel vec]
    mov [rel msg+16],rax
    mov qword [rel msg+24],2
    lea rax,[rel buf]
    mov [rel vec],rax
    mov qword [rel vec+8],1
    mov qword [rel vec+16],-1
    mov qword [rel vec+24],4
'''
        code += call(46, 3, '@msg', 0, -14) + receive(4, 4, -11)
        code += 'mov qword [rel vec+24],131072\n' + call(46, 3, '@msg', 0, -90)
        code += 'mov qword [rel vec+24],4\n'
    code += '''mov ebx,8
    mov byte [rel large+65535],123
    mov edi,3
    mov esi,42
    lea rdx,[rel large]
    mov ecx,65536
    mov r8d,-1
    call ipc_send_msg
    test rax,rax
    jnz failed
    mov byte [rel large+65535],0
    mov edi,4
    lea rsi,[rel kind]
    lea rdx,[rel large]
    mov ecx,65536
    xor r8d,r8d
    xor r9d,r9d
    call ipc_recv_msg
    cmp rax,65536
    jne failed
    cmp byte [rel large+65535],123
    jne failed
'''
    code += 'mov ebx,3\n' + send(3, right=5) + call(3, 5, 0, 0, 0)
    code += call(319, '@name', 0, 0, 5)
    if checked:
        code += call(47, 4, '@msg', 64, -14)
        code += 'mov qword [rel msg+24],1\nmov qword [rel msg+32],-1\nmov qword [rel msg+40],24\n'
        code += call(47, 4, '@msg', 64, -14)
        code += 'lea rax,[rel control]\nmov [rel msg+32],rax\n' + call(46, 3, '@msg', 0, -22)
    code += receive(4, 4, 4, 6) + call(1, 1, '@buf', 4, 4)
    code += call(8, 6, 0, 1, 4) + call(8, 5, 0, 2, 0)
    code += 'mov ebx,4\n' + send(4, 0, 6) + receive(3, 4, 0, 7)
    code += call(8, 7, 0, 0, 0) + call(0, 6, '@buf', 4, 4) + call(8, 7, 0, 1, 4)
    code += call(1, 1, '@buf', 4, 4) + call(3, 6, 0, 0, 0)
    code += send(3, right=7) + receive(4, 2, 2, wanted=False) + call(1, 1, '@buf', 2, 2)
    code += call(319, '@name', 0, 0, 6) + call(3, 6, 0, 0, 0)
    # A short data vector and undersized control buffer discard this packet's
    # remaining bytes and rights, setting MSG_TRUNC and MSG_CTRUNC together.
    code += send(3, right=7)
    code += '''lea rax,[rel vec]
    mov [rel msg+16],rax
    mov qword [rel msg+24],1
    lea rax,[rel buf]
    mov [rel vec],rax
    mov qword [rel vec+8],2
    lea rax,[rel control]
    mov [rel msg+32],rax
    mov qword [rel msg+40],16
'''
    code += call(47, 4, '@msg', 0, 2)
    code += '''cmp dword [rel msg+48],40
    jne failed
    cmp qword [rel msg+40],0
    jne failed
'''
    code += receive(4, 4, -11)
    code += 'mov ebx,5\n' + send(3, right=7) + call(3, 7, 0, 0, 0)
    code += call(3, 3, 0, 0, 0) + receive(4, 4, 4, 3) + receive(4, 4, -1)
    code += call(3, 3, 0, 0, 0) + call(3, 4, 0, 0, 0) + call(3, 5, 0, 0, 0)
    code += 'mov ebx,6\nlea r10,[rel ends]\n' + call(53, 1, 2049, 0, 0)
    code += call(0, 3, '@buf', 1, -11) + call(1, 3, '@payload', 4, 4)
    code += call(0, 4, '@buf', 2, 2) + call(0, 4, '@buf+2', 2, 2) + call(1, 1, '@buf', 4, 4)
    code += send(4) + receive(3, 4, 4) + call(3, 4, 0, 0, 0)
    code += send(3, expected=-32) + call(3, 3, 0, 0, 0) + call(47, 3, '@msg', 0, -9)
    # Close a receiver with a queued right and ensure its replacement has
    # neither the old packet nor the descriptor, even after complete reuse.
    code += 'mov ebx,7\nlea r10,[rel ends]\n' + call(53, 1, 5, 0, 0)
    code += call(319, '@name', 0, 0, 5) + send(3, right=5)
    code += call(3, 5, 0, 0, 0) + call(3, 4, 0, 0, 0) + call(3, 3, 0, 0, 0)
    code += 'lea r10,[rel ends]\n' + call(53, 1, 5, 0, 0) + send(3) + receive(4, 4, 4)
    code += call(3, 3, 0, 0, 0) + call(3, 4, 0, 0, 0)
    return code + 'xor ebx,ebx\nfailed: mov eax,ebx\npop rbx\nret\n'


def verify(work, *cmd):
    result = run(*cmd, cwd=work)
    mark = b'A\0\xffB'
    assert (result.returncode, result.stdout, result.stderr) == (0, mark*2 + mark[:2] + mark, b''), (
        cmd[0], result.returncode, result.stdout, result.stderr[:400])
    print(cmd[0].name, 'Voyager IPC, queued rights, close/reuse and stream boundaries passed')


def main(work):
    files = ['src/sys.asm', 'src/sys/ipc.asm']
    driver = work / 'driver.asm'
    driver.write_text(fixture(False))
    objects = []
    for path in [driver, *(ROOT / f for f in files)]:
        obj = work / (path.stem + '.o')
        check('nasm', '-felf64', '-I' + str(ROOT / 'include') + '/', path, '-o', obj)
        objects.append(obj)
    ref = work / 'reference'
    check('cc', '-no-pie', '-Wl,-z,noexecstack', *objects, '-o', ref)
    verify(work, ref)
    sources = {'driver.asm': fixture(True).encode(), **{f: (ROOT / f).read_bytes() for f in files}}
    source, native, image = work / 'ipc.c', work / 'native', work / 'ipc.zx'
    error = lower(build_api(work), ROOT, sources, source)
    assert not error, error
    check('cc', '-std=c99', '-pedantic-errors', source, '-lm', '-o', native)
    verify(work, native)
    check(SDK / 'build/ziran-compile', 'build', source, '--target', 'zx', '-o', image)
    check(SDK / 'spec/zx-spec/build/zx01-check', image)
    verify(work, SDK / 'build/ziran-run', image)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='portable-ipc-') as folder:
        main(Path(folder))
