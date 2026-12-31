"""Checked SIMD memory transfers, native GNU/NASM vs host C99 and saved ZX."""
from pathlib import Path

from portable_memory import compare

GAS = {
    'fp_scalar': ('movss value(%rip),%xmm1; movss value(%rip),%xmm0; '
                  'mulss half(%rip),%xmm0; addss value(%rip),%xmm0; addss %xmm1,%xmm0; '
                  'cvttss2si %xmm0,%eax; ret; .section .rodata; value: .long 0x41400000; '
                  'half: .long 0x3f000000'),
    'fp_double': ('movsd value(%rip),%xmm0; push $0; movsd %xmm0,(%rsp); '
                  'addsd (%rsp),%xmm0; pop %rdx; cvttsd2si %xmm0,%eax; ret; '
                  '.data; value: .quad 0x4035000000000000'),
    'stack_cross': ('push $6; push $9; push $2; movups 1(%rsp),%xmm0; '
                    'movups %xmm0,3(%rsp); pop %rax; pop %rdx; pop %rcx; '
                    'shr $16,%rdx; shr $16,%rcx; add %edx,%eax; add %ecx,%eax; ret'),
    'indexed': ('lea src(%rip),%rdx; mov $2,%ecx; movdqu -3(%rdx,%rcx,2),%xmm1; '
                'movupd %xmm1,out+1(%rip); movzbl out+16(%rip),%eax; '
                'add out+1(%rip),%al; ret; .section .rodata; src: .byte 0,31; '
                '.zero 14; .byte 42; .bss; out: .zero 17'),
    'aligned': ('movaps src(%rip),%xmm0; paddq src(%rip),%xmm0; '
                'movdqa %xmm0,dst(%rip); mov dst+8(%rip),%eax; ret; '
                '.section .rodata; .balign 16; src: .quad 11,57; '
                '.data; .balign 16; dst: .zero 16'),
    'narrow': ('pcmpeqd %xmm0,%xmm0; movss input(%rip),%xmm0; '
               'movss %xmm0,output(%rip); push $1; push $1; movups %xmm0,(%rsp); '
               'pop %rax; pop %rcx; shr $32,%rax; add %ecx,%eax; add output(%rip),%eax; '
               'ret; .data; input: .long 76; .bss; output: .zero 4'),
    'double': ('movsd value(%rip),%xmm1; movsd %xmm1,target(%rip); '
               'mov target+7(%rip),%al; ret; .data; value: .quad 0x5400000000000000; '
               '.bss; target: .zero 8'),
    'mmx': ('movq input(%rip),%mm0; push $0; movq %mm0,(%rsp); pop %rax; '
            'emms; ret; .data; input: .quad 67'),
}
NASM = {
    'rel': ('movdqu xmm2,[rel table+1]; movdqu [rel result],xmm2; '
            'mov eax,[rel result+12]; ret; section .rodata; table: db 0; '
            'dd 1,2,3,101; section .bss; result: resb 16'),
}
FAULTS = {
    'unaligned_load': ('movdqa src+1(%rip),%xmm1; ret; .data; .balign 16; src: .zero 17'),
    'unaligned_store': 'sub $32,%rsp; movaps %xmm0,8(%rsp); add $32,%rsp; ret',
    'short_stack': 'movups -15(%rsp),%xmm0; ret',
    'short_buffer': 'movdqu %xmm1,dst(%rip); ret; .bss; dst: .zero 15',
    'readonly_vector': 'movups %xmm1,dst(%rip); ret; .section .rodata; dst: .zero 16',
    'wrap_vector': 'mov $-8,%rdx; movdqu (%rdx),%xmm1; ret',
}

if __name__ == '__main__':
    flags = Path('/proc/cpuinfo').read_text().split('\n\n', 1)[0].split()
    if 'avx2' in flags:
        GAS['ymm'] = ('vmovups src+1(%rip),%ymm1; vpaddq src+1(%rip),%ymm1,%ymm1; '
                      'vmovdqu %ymm1,out+3(%rip); mov out+27(%rip),%eax; ret; '
                      '.data; src: .byte 0; .quad 1,2,3,59; .bss; out: .zero 35')
    if 'avx512f' in flags:
        GAS['zmm'] = ('vmovdqa64 src(%rip),%zmm1; vmovdqu64 %zmm1,out+1(%rip); '
                      'mov out+57(%rip),%eax; ret; .data; .balign 64; '
                      'src: .quad 1,2,3,4,5,6,7,88; .bss; out: .zero 65')
    compare(GAS, NASM, FAULTS)
