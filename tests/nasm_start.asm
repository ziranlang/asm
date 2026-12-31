; Native Linux process entry reference. Print argv[1..] and just the controlled
; test marker with NUL delimiters. Walk to the end of both vectors.
global _start
section .text
_start:
    test rsp, 15
    jnz fail
    mov r12, [rsp]
    test r12, r12
    jz fail
    mov rsi, [rsp + 8]
    test rsi, rsi
    jz fail
    cmp byte [rsi], 0
    je fail
    lea r13, [rsp + 16]
.args:
    dec r12
    jz .endargs
    mov rsi, [r13]
    call emit
    add r13, 8
    jmp .args
.endargs:
    cmp qword [r13], 0
    jne fail
    xor r14d, r14d
.env:
    add r13, 8
    mov rsi, [r13]
    test rsi, rsi
    jz .endenv
    lea rdi, [rel marker]
    mov ecx, marker_size
    repe cmpsb
    jne .env
    inc r14d
    mov rsi, [r13]
    call emit
    jmp .env
.endenv:
    cmp r14d, 1
    jne fail
    xor edi, edi
    jmp exit
emit:
    xor edx, edx
.next:
    inc edx
    cmp byte [rsi + rdx - 1], 0
    jne .next
    mov edi, 1
    mov eax, 1
    syscall
    cmp rax, rdx
    jne fail
    ret
fail:
    mov edi, 1
exit:
    mov eax, 60
    syscall
section .rodata
marker: db 'NASM_START_MARKER='
marker_size equ $ - marker
