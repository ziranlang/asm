"""Run Voyager's renderer process, shared-frame and message primitives on Linux."""
from pathlib import Path
import tempfile

from nasm_link import run
from portable_files import call
from voyager_syscalls import compare


def fixture(checked):
    code = '''%include "syscall.inc"
global main
extern ipc_create_pair, ipc_create_memfd, ipc_send_msg, ipc_recv_msg
extern sys_fork, sys_getpid, sys_wait4, sys_kill, sys_nanosleep, sys_exit_group
extern sys_mmap, sys_munmap, sys_close
section .rodata
name: db "renderer-test",0
bad_time: dq 0, 1000000000
zero_time: dq 0, 0
child_timeout: dq 5, 0
ping: dd 0x12345678
section .data
status: dd 0x44332211
private_word: dd 1
section .bss
ends: resd 2
kind: resd 1
buf: resd 1
usage: resb 144
section .text
main:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov ebx,1
    call sys_getpid
    test rax,rax
    jle failed
    mov r12,rax
    lea rdi,[rel bad_time]
    xor esi,esi
    call sys_nanosleep
    cmp rax,-22
    jne failed
    lea rdi,[rel zero_time]
    xor esi,esi
    call sys_nanosleep
    test rax,rax
    jnz failed
'''
    if checked:
        code += call(35, -1, 0, 0, -14) + call(62, 'r12', 0, 0, -3)
    code += '''
    mov ebx,2
    lea rdi,[rel ends]
    call ipc_create_pair
    test rax,rax
    jnz failed
    lea rdi,[rel name]
    mov esi,4096
    call ipc_create_memfd
    test rax,rax
    js failed
    mov r15,rax
'''
    code += call(72, 'r15', 1034, 0, 0) + call(72, 'r15', 1033, 7, 0)
    code += call(72, 'r15', 1034, 0, 7) + call(72, 'r15', 1033, 2, -1)
    code += call(77, 'r15', 8192, 0, -1) + call(77, 'r15', 128, 0, -1)
    code += '''
    xor edi,edi
    mov esi,4096
    mov edx,PROT_RW
    mov ecx,MAP_SHARED
    mov r8,r15
    xor r9d,r9d
    call sys_mmap
    cmp rax,-4096
    jae failed
    mov r14,rax
    mov rdi,r15
    call sys_close
    test rax,rax
    jnz failed
    mov ebx,3
    call sys_fork
    test rax,rax
    js failed
    jz child
    mov r13,rax
    mov edi,[rel ends+4]
    call sys_close
    mov rdi,r13
    xor esi,esi
    call sys_kill
    test rax,rax
    jnz cleanup
    mov ebx,4
    mov rdi,r13
    lea rsi,[rel status]
    mov edx,1
    lea rcx,[rel usage]
    call sys_wait4
    test rax,rax
    jnz cleanup
    cmp dword [rel status],0x44332211
    jne cleanup
'''
    if checked:
        code += ('''    xor r10d,r10d
''' + call(61, 'r13', '@ping', 1, -14) + '''    lea r10,[rel usage+1]
''' + call(61, 'r13', 0, 1, -14)).replace('jne failed', 'jne cleanup')
    code += '''
    mov ebx,5
    mov edi,[rel ends]
    mov esi,42
    lea rdx,[rel ping]
    mov ecx,4
    mov r8d,-1
    call ipc_send_msg
    test rax,rax
    jnz cleanup
    mov ebx,6
    mov edi,[rel ends]
    call receive
    cmp rax,4
    jne cleanup
    cmp dword [rel kind],43
    jne cleanup
    cmp [rel buf],r13d
    jne cleanup
    cmp dword [rel private_word],1
    jne cleanup
    cmp dword [r14],0x12345678
    jne cleanup
    mov rax,0xFEDCBA9876543210
    cmp [r14+13],rax
    jne cleanup
    mov ebx,7
    mov rdi,r13
    lea rsi,[rel status]
    xor edx,edx
    lea rcx,[rel usage]
    call sys_wait4
    cmp rax,r13
    jne cleanup
    cmp dword [rel status],9472
    jne failed
    cmp qword [rel usage+8],1000000
    jae failed
    cmp qword [rel usage+24],1000000
    jae failed
    mov ebx,8
    mov rdi,r13
    xor esi,esi
    xor edx,edx
    xor ecx,ecx
    call sys_wait4
    cmp rax,-10
    jne failed
'''
    if checked:
        code += call(62, 'r13', 0, 0, -3)
    code += '''
    mov edi,[rel ends]
    call sys_close
    mov rdi,r14
    mov esi,4096
    call sys_munmap
    test rax,rax
    jnz failed
    mov ebx,9
    call sys_fork
    test rax,rax
    js failed
    jz sleepy
    mov r13,rax
    mov rdi,r13
    mov esi,9
    call sys_kill
    test rax,rax
    jnz cleanup
    mov ebx,10
    mov edi,-1
    lea rsi,[rel status]
    xor edx,edx
    xor ecx,ecx
    call sys_wait4
    cmp rax,r13
    jne cleanup
    cmp dword [rel status],9
    jne failed
    xor ebx,ebx
    jmp failed
cleanup:
    mov rdi,r13
    mov esi,9
    call sys_kill
    mov rdi,r13
    xor esi,esi
    xor edx,edx
    xor ecx,ecx
    call sys_wait4
failed:
    mov eax,ebx
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret
receive:
    lea rsi,[rel kind]
    lea rdx,[rel buf]
    mov ecx,4
    xor r8d,r8d
    mov r9d,3000
    jmp ipc_recv_msg
child:
    mov edi,[rel ends]
    call sys_close
    call sys_getpid
    cmp rax,r12
    je child_fail
    mov [rel private_word],eax
    mov edi,[rel ends+4]
    call receive
    cmp rax,4
    jne child_fail
    cmp dword [rel kind],42
    jne child_fail
    mov eax,[rel buf]
    mov [r14],eax
    mov rax,0xFEDCBA9876543210
    mov [r14+13],rax
    mov edi,[rel ends+4]
    mov esi,43
    lea rdx,[rel private_word]
    mov ecx,4
    mov r8d,-1
    call ipc_send_msg
    test rax,rax
    jnz child_fail
    mov edi,37
    jmp sys_exit_group
sleepy:
    lea rdi,[rel child_timeout]
    xor esi,esi
    call sys_nanosleep
child_fail:
    mov edi,99
    jmp sys_exit_group
'''
    return code


def verify(work, *cmd):
    result = run(*cmd, cwd=work)
    assert (result.returncode, result.stdout, result.stderr) == (0, b'', b''), (
        cmd[0], result.returncode, result.stdout, result.stderr[:400])
    print(cmd[0].name, 'Voyager fork, ping, shared frame, wait4 and signal cleanup passed')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='portable-process-') as folder:
        compare(Path(folder), fixture, verify)
