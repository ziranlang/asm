"""Check Landlock and seccomp independently in a disposable Linux process."""
from pathlib import Path
import tempfile

from nasm_link import run
from portable_files import call
from voyager_syscalls import compare


def fixture(checked):
    code = '''%include "syscall.inc"
global main
extern sys_exit_group, sys_landlock_create_ruleset, sys_landlock_add_rule
extern sys_landlock_restrict_self, sys_prctl, sys_seccomp
section .rodata
folder: db "allowed",0
inside: db "allowed/page",0
outside: db "other",0
handled: dq LANDLOCK_ACCESS_FS_ALL_V1
invalid: dq 0x2000
; Return EACCES on openat. The same allowed file opens before this filter.
filter:
    dw BPF_LD_W_ABS
    db 0,0
    dd 0
    dw BPF_JMP_JEQ_K
    db 0,1
    dd SYS_openat
    dw BPF_RET_K
    db 0,0
    dd 0x0005000d
    dw BPF_RET_K
    db 0,0
    dd SECCOMP_RET_ALLOW
section .data
rule: dq LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR
      dd -1
program: dq 0, 0
section .text
main:
    push rbx
    push r12
    push r13
    mov ebx,1
'''
    code += call(257, -100, '@outside', 0, 3) + call(3, 3, 0, 0, 0)
    if checked:
        code += call(444, -1, 8, 0, -14) + call(444, '@handled', 16, 0, -22)
        code += call(444, '@invalid', 8, 0, -22) + call(317, 1, 0, -1, -14)
        code += call(317, 1, 1, '@program', -22) + call(317, 1, 0, '@program', -22)
        code += 'mov word [rel program],4097\n' + call(317, 1, 0, '@program', -22)
        code += 'mov word [rel program],4\n' + call(317, 1, 0, '@program', -14)
        code += call(272, 0, 0, 0, -22) + call(157, 38, 0, 0, -22)
    code += '''
    mov ebx,2
    lea rdi,[rel handled]
    mov esi,8
    xor edx,edx
    call sys_landlock_create_ruleset
    test rax,rax
    js failed
    mov r12,rax
'''
    code += call(257, -100, '@folder', 0x200000, 4)
    code += 'mov r13,rax\nmov ebx,3\nxor r10d,r10d\n'
    if checked:
        code += call(445, 'r12', 1, -1, -14) + call(445, 'r12', 1, '@rule', -9)
        code += call(446, 'r13', 0, 0, -9) + call(0, 'r13', '@rule', 1, -9)
    code += '''
    mov [rel rule+8],r13d
    mov rdi,r12
    mov esi,LANDLOCK_RULE_PATH_BENEATH
    lea rdx,[rel rule]
    xor ecx,ecx
    call sys_landlock_add_rule
    test rax,rax
    jnz failed
    mov ebx,4
'''
    code += call(3, 'r13', 0, 0, 0)
    code += '''
    mov edi,PR_SET_NO_NEW_PRIVS
    mov esi,1
    xor edx,edx
    xor ecx,ecx
    xor r8d,r8d
    call sys_prctl
    test rax,rax
    jnz failed
    mov rdi,r12
    xor esi,esi
    call sys_landlock_restrict_self
    test rax,rax
    jnz failed
    mov ebx,5
'''
    code += call(3, 'r12', 0, 0, 0)
    code += call(257, -100, '@outside', 0, -13) + call(257, -100, '@inside', 1, -13)
    code += call(257, -100, '@inside', 0, 3) + call(3, 3, 0, 0, 0)
    code += '''
    mov ebx,6
    mov word [rel program],4
    lea rax,[rel filter]
    mov [rel program+8],rax
    mov edi,SECCOMP_SET_MODE_FILTER
    xor esi,esi
    lea rdx,[rel program]
    call sys_seccomp
    test rax,rax
    jnz failed
    mov ebx,7
'''
    code += call(257, -100, '@inside', 0, -13)
    return code + 'xor ebx,ebx\nfailed: mov edi,ebx\njmp sys_exit_group\n'


def verify(work, *cmd):
    result = run(*cmd, cwd=work)
    assert (result.returncode, result.stdout, result.stderr) == (0, b'', b''), (
        cmd[0], result.returncode, result.stdout, result.stderr[:400])
    print(cmd[0].name, 'Landlock read-only subtree and additional seccomp denial passed')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='portable-sandbox-') as folder:
        work = Path(folder)
        (work / 'allowed').mkdir()
        (work / 'allowed/page').write_text('visible')
        (work / 'other').write_text('outside')
        compare(work, fixture, verify)
