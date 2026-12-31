; Exercise the actual Voyager client, then read one pixel from its own window.
%include "abi.inc"
extern x11_connect, x11_poll_event, x11_present, x11_close
extern sys_write_all, sys_read_full
global _start
section .bss
client: resb X11_SIZE
event: resb EV_SIZE
reply: resb 32
section .data
frame: dq pixels, 4096
       dd 32, 32, 128, 0
pixels: times 1024 dd 0x007a31e5
get_image: db 73, 2
           dw 5
           dd 0
           dw 0, 0, 1, 1
           dd 0xffffffff
section .text
_start:
    mov rax, [rsp]
    lea rcx, [rsp + rax*8 + 16]
    lea rdi, [rel client]
    mov esi, 32
    mov edx, 32
    call x11_connect
    mov edi, 11
    test eax, eax
    jnz exit
    ; MapNotify may arrive before Expose. Voyager drains ignored events with timeout zero.
    mov ebx, 3
wait_expose:
    lea rdi, [rel client]
    mov esi, -1
    mov edx, 2000
    lea rcx, [rel event]
    call x11_poll_event
    cmp eax, 1
    je present
    mov edi, 12
    test eax, eax
    jnz exit
    dec ebx
    jnz wait_expose
    jmp exit
present:
    lea rdi, [rel client]
    lea rsi, [rel frame]
    call x11_present
    mov edi, 13
    test eax, eax
    jnz exit
    mov eax, [rel client + X11_WIN_ID]
    mov [rel get_image + 4], eax
    mov edi, [rel client + X11_FD]
    lea rsi, [rel get_image]
    mov edx, 20
    call sys_write_all
    mov edi, 14
    cmp eax, 20
    jne exit
next_packet:
    mov edi, [rel client + X11_FD]
    lea rsi, [rel reply]
    mov edx, 32
    call sys_read_full
    mov edi, 15
    cmp eax, 32
    jne exit
    cmp byte [rel reply], 0
    je exit
    cmp byte [rel reply], 1
    jne next_packet
    cmp dword [rel reply + 4], 1
    jne exit
    mov edi, [rel client + X11_FD]
    lea rsi, [rel reply]
    mov edx, 4
    call sys_read_full
    mov edi, 16
    cmp eax, 4
    jne exit
    lea rdi, [rel client]
    call x11_close
    mov edi, 17
    cmp dword [rel client + X11_FD], -1
    jne exit
    mov edi, 1
    lea rsi, [rel reply]
    mov edx, 3
    call sys_write_all
    xor edi, edi
exit:
    mov eax, 60
    syscall
