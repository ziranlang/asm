"""Voyager SIMD forms compared with native NASM, host C99 and two saved ZX paths."""
from portable_memory import compare


def checked(body, conditions, data=''):
    # Exit status alone loses all but eight bits. Check complete results and
    # inactive lane bits. A bad native expectation faults and fails the harness.
    checks = '; '.join(f'cmp {condition}; jne failed' for condition in conditions)
    return (f'{body}; {checks}; mov eax,73; ret; failed: xor edx,edx; div edx; ret' + data)


NASM = {
    'movd_gpr': checked(
        'pcmpeqd xmm1,xmm1; mov r9,-1; movd xmm1,r9d; mov rax,-1; movd eax,xmm1; '
        'movdqu [rel output],xmm1; mov edx,0xffffffff',
        ['rax,rdx', 'qword [rel output+8],0', 'qword [rel output],rdx'],
        '; section .bss; output: resb 16'),
    'movq_gpr': checked(
        'mov rsi,0x80000000fedcba98; movq xmm0,rsi; pcmpeqd xmm1,xmm1; '
        'movq xmm1,xmm0; movq rdx,xmm1; movups [rel output],xmm1',
        ['rdx,rsi', 'qword [rel output+8],0'], '; section .bss; output: resb 16'),
    'audio_mulps': checked(
        'movaps xmm0,[rel inputs]; mulps xmm0,[rel af_two_ps]; movups [rel output],xmm0',
        [f'dword [rel output+{4*i}],0x{value:x}' for i, value in
         enumerate([0x40000000, 0xc0800000, 0x40c00000, 0x41000000])],
        '; section .rodata align=16; inputs: dd 0x3f800000,0xc0000000,0x40400000,0x40800000; '
        'af_two_ps: dd 0x40000000,0x40000000,0x40000000,0x40000000; '
        'section .bss; output: resb 16'),
    'scalar_lanes': checked(
        'movups xmm3,[rel lanes]; mulss xmm3,[rel factor]; movups [rel output],xmm3',
        ['dword [rel output],0x40c00000', 'dword [rel output+4],0x7fc01234',
         'dword [rel output+8],0x80000000', 'dword [rel output+12],0x12345678'],
        '; section .data; lanes: dd 0x40400000,0x7fc01234,0x80000000,0x12345678; '
        'factor: dd 0x40000000; section .bss; output: resb 16'),
    'vm_truncate': checked(
        'lea rdi,[rel value]; cvttsd2si rax,qword [rdi+8]', ['rax,-42'],
        '; section .data; value: dq 0,0xc045600000000000'),
    'stack_size': checked(
        'sub rsp,32; mov rdx,0x4045e00000000000; mov [rsp+16],rdx; '
        'cvttsd2si eax,[rsp+16]; add rsp,32', ['rax,43']),
    'rounding': checked(
        'cvttss2si eax,[rel value]; cvtss2si ecx,[rel value]', ['eax,3', 'ecx,4'],
        '; section .rodata; value: dd 0x40600000'),
    'overflow32': checked(
        'cvttsd2si eax,[rel value]; cvttsd2si rcx,[rel value]; mov edx,0x80000000',
        ['rax,rdx', 'rcx,rdx'], '; section .rodata; value: dq 0x41e0000000000000'),
    'nan_compare': checked(
        'pxor xmm0,xmm0; ucomisd xmm0,[rel nanval]; setp al; setz cl; setc dl',
        ['al,1', 'cl,1', 'dl,1'], '; section .rodata; nanval: dq 0x7ff8000000000001'),
}

for name, value in [('nan', 0x7ff8000000000001), ('infinity', 0x7ff0000000000000),
                    ('limit', 0x43e0000000000000), ('negative', 0xc3e0000000000001)]:
    NASM[name] = checked(
        'mov rax,-1; cvttsd2si eax,[rel value]; cvttsd2si rcx,[rel value]; '
        'mov edx,0x80000000; mov r8,0x8000000000000000', ['rax,rdx', 'rcx,r8'],
        f'; section .rodata; value: dq 0x{value:x}')

FAULTS = {
    'short_double': 'cvttsd2si value(%rip),%rax; ret; .data; value: .zero 7',
    'misaligned_mulps': ('mulps value+1(%rip),%xmm0; ret; .data; .balign 16; '
                         'value: .zero 17'),
}

if __name__ == '__main__':
    compare({}, NASM, FAULTS)
