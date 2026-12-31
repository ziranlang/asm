"""Exercise Voyager's Linux IPC memory file and shared framebuffer lifecycle."""
from pathlib import Path
import resource
import tempfile

from nasm_link import SDK, check, run
from nasm_voyager_linux import build_api, lower
from portable_files import call

ROOT = SDK.parents[1] / 'kryon/voyager'


def fixture(checked):
    code = '''%include "syscall.inc"
extern ipc_create_memfd, sys_mmap, sys_munmap, sys_ftruncate, sys_close
global main
section .rodata
name: db "voyager-shm",0
longname: times 250 db 88
    db 0
mark: db 65,0,255,66
section .bss
buf: resb 8
section .text
main:
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov ebx,1
    lea rdi,[rel name]
    mov rsi,-1
    call ipc_create_memfd
    cmp rax,-22
    jne failed
'''
    code += call(319, '@longname', 0, 0, -22) + call(319, '@name', 128, 0, -22)
    if checked:
        code += call(319, -1, 0, 0, -14) + call(319, '@mark+3', 0, 0, -14)
    code += '''
    mov ebx,2
    lea rdi,[rel name]
    mov esi,8192
    call ipc_create_memfd
    cmp rax,3
    jne failed
    mov r12,rax
    xor edi,edi
    mov esi,8192
    mov edx,PROT_RW
    mov ecx,MAP_SHARED
    mov r8,r12
    xor r9d,r9d
    call sys_mmap
    cmp rax,-4096
    jae failed
    mov r13,rax
    mov ebx,3
    cmp qword [r13+4093],0
    jne failed
    xor edi,edi
    mov esi,4096
    mov edx,PROT_RW
    mov ecx,MAP_SHARED
    mov r8,r12
    mov r9d,4096
    call sys_mmap
    cmp rax,-4096
    jae failed
    mov r14,rax
    mov rax,0x4847464544434241
    mov [r13+4093],rax
    cmp dword [r14],0x47464544
    jne failed
    mov ebx,4
    mov r10d,4093
'''
    code += call(17, 3, '@buf', 8, 8) + call(1, 1, '@buf', 8, 8)
    code += 'mov r10d,4096\n' + call(18, 3, '@mark', 4, 4) + call(8, 3, 0, 1, 0)
    code += '''
    cmp dword [r14],0x42ff0041
    jne failed
    mov ebx,5
    mov rdi,r12
    mov esi,4096
    call sys_ftruncate
    test rax,rax
    jnz failed
'''
    if checked:
        code += call(1, 1, 'r14', 1, -14)
    # A short positioned write revalidates this page. Padding is shared
    # between aliases but must not extend the file past its logical end.
    code += 'mov r10d,4096\n' + call(18, 3, '@mark', 1, 1)
    code += '''
    cmp byte [r14],65
    jne failed
    mov dword [r14],0x31323334
    cmp dword [r13+4096],0x31323334
    jne failed
'''
    code += call(8, 3, 0, 2, 4097) + call(77, 3, 4096, 0, 0)
    code += '''
    mov rdi,r12
    mov esi,8192
    call sys_ftruncate
    test rax,rax
    jnz failed
    cmp qword [r14],0
    jne failed
    mov ebx,6
    xor edi,edi
    mov esi,4096
    mov edx,PROT_RW
    mov ecx,2
    mov r8,r12
    xor r9d,r9d
    call sys_mmap
    cmp rax,-4096
    jae failed
    mov r15,rax
    mov byte [r15],90
    cmp byte [r13],0
    jne failed
    mov rdi,r12
    call sys_close
    test rax,rax
    jnz failed
    cmp byte [r15],90
    jne failed
    mov rdi,r15
    mov esi,4096
    call sys_munmap
    test rax,rax
    jnz failed
    mov r10d,1
    mov r8d,3
    xor r9d,r9d
'''
    code += call(9, 0, 4096, 3, -9)
    code += '''
    lea rdi,[rel name]
    mov esi,8192
    call ipc_create_memfd
    cmp rax,3
    jne failed
    mov dword [r14],0x31323334
    cmp dword [r13+4096],0x31323334
    jne failed
    mov r10d,4096
'''
    code += call(17, 3, '@buf', 4, 4) + call(1, 1, '@buf', 4, 4)
    code += '''
    mov ebx,7
    lea rdi,[r13+4096]
    mov esi,4096
    call sys_munmap
    test rax,rax
    jnz failed
    cmp dword [r14],0x31323334
    jne failed
'''
    if checked:
        code += 'lea r15,[r13+4095]\n' + call(1, 1, 'r15', 2, -14)
        code += 'mov r10d,1\nmov r8d,3\nmov r9d,1\n' + call(9, 0, 4096, 3, -22)
        code += 'xor r9d,r9d\nlea r15,[r13+4096]\n' + call(9, 0, 4096, 1, 'r15')
        code += call(0, 3, 'r15', 1, -14) + call(11, 'r15', 4096, 0, 0)
    code += call(1, 1, 'r14', 4, 4) + call(11, 'r14', 4096, 0, 0)
    code += call(11, 'r13', 4096, 0, 0) + call(3, 3, 0, 0, 0)
    return code + '''
    ; Repeated close-before-unmap must release backing descriptors, too.
    mov ebx,8
    mov r12d,96
.repeat:
    lea rdi,[rel name]
    mov esi,4096
    call ipc_create_memfd
    cmp rax,3
    jne failed
    xor edi,edi
    mov esi,4096
    mov edx,PROT_RW
    mov ecx,MAP_SHARED
    mov r8d,3
    xor r9d,r9d
    call sys_mmap
    cmp rax,-4096
    jae failed
    mov r13,rax
    mov edi,3
    call sys_close
    test rax,rax
    jnz failed
    mov rdi,r13
    mov esi,4096
    call sys_munmap
    test rax,rax
    jnz failed
    dec r12d
    jnz .repeat
    xor ebx,ebx
failed:
    mov eax,ebx
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret
'''


def verify(work, *cmd):
    def bound_descriptors():
        soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
        resource.setrlimit(resource.RLIMIT_NOFILE, (min(soft, 64), hard))
    result = run(*cmd, cwd=work, preexec_fn=bound_descriptors)
    assert (result.returncode, result.stdout, result.stderr) == (0, b'ABCDEFGH'+bytes(4)+b'4321', b''), (
        cmd[0], result.returncode, result.stdout, result.stderr[:400])
    print(cmd[0].name, 'Voyager memfd aliases, resize, partial unmap and descriptor reuse passed')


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
    with tempfile.TemporaryDirectory(prefix='portable-memfd-') as folder:
        main(Path(folder))
