"""Voyager scalar SSE lanes and flags against NASM and saved ZX."""
from portable_memory import compare
from portable_vector_float import checked

DATA = ('; section .data; lanes: dd 1,2,3,4; other: dd 0x7fa12345,0x80000000,8,9; '
        'section .bss; output: resb 16')


def lanes(body, expected, data=DATA):
    return checked(body + '; movups [rel output],xmm0',
                   [f'dword [rel output+{4*i}],0x{bits:x}'
                    for i, bits in enumerate(expected)], data)


NASM = {
    'css_sign': checked(
        'movsd xmm0,[rel value]; xorpd xmm1,xmm1; subsd xmm1,xmm0; movsd xmm0,xmm1; '
        'ucomisd xmm0,[rel zero]; setb cl; cvttsd2si eax,xmm0', ['cl,1', 'eax,-42'],
        '; section .rodata; value: dq 0x4045000000000000; zero: dq 0'),
    'movss_bits': lanes('movups xmm0,[rel lanes]; movups xmm1,[rel other]; movss xmm0,xmm1',
                        [0x7fa12345, 2, 3, 4]),
    'movsd_bits': lanes('movups xmm0,[rel lanes]; movups xmm1,[rel other]; movsd xmm0,xmm1',
                        [0x7fa12345, 0x80000000, 3, 4]),
    'movss_alias': lanes('movups xmm0,[rel lanes]; movss xmm0,xmm0', [1, 2, 3, 4]),
    'signed_memory': lanes('movups xmm0,[rel lanes]; cvtsi2ss xmm0,dword [rel whole]',
                           [0xc2280000, 2, 3, 4], DATA + '; section .data; whole: dd -42'),
    'vm_value': lanes('movups xmm0,[rel lanes]; lea rdi,[rel val]; '
                      'cvtsi2sd xmm0,qword [rdi+8]', [0, 0xc0450000, 3, 4],
                      DATA + '; section .data; val: dq 0,-42'),
    'register_i32': lanes('movups xmm0,[rel lanes]; mov eax,-7; cvtsi2ss xmm0,eax',
                          [0xc0e00000, 2, 3, 4]),
    'narrow_alias': lanes('movups xmm0,[rel val]; cvtsd2ss xmm0,xmm0',
                          [0x40200000, 0x40040000, 3, 4],
                          DATA + '; section .data; val: dd 0,0x40040000,3,4'),
    'widen_indexed': lanes('movups xmm0,[rel lanes]; mov ecx,1; lea rdx,[rel val]; '
                           'cvtss2sd xmm0,[rdx+rcx*4]', [0, 0x40040000, 3, 4],
                           DATA + '; section .data; val: dd 0,0x40200000'),
    'narrow_zero': lanes('movups xmm0,[rel lanes]; cvtsd2ss xmm0,[rel negzero]',
                         [0x80000000, 2, 3, 4], DATA + '; section .data; negzero: dq 0x8000000000000000'),
    'unordered_single': checked(
        'pxor xmm0,xmm0; movss xmm1,[rel nanval]; ucomiss xmm0,xmm1; '
        'setp al; setz cl; setc dl', ['al,1', 'cl,1', 'dl,1'],
        '; section .rodata; nanval: dd 0x7fc00001'),
    'equal_double': checked(
        'pxor xmm0,xmm0; movsd xmm1,[rel negzero]; ucomisd xmm0,xmm1; '
        'setp al; setz cl; setc dl', ['al,0', 'cl,1', 'dl,0'],
        '; section .rodata; negzero: dq 0x8000000000000000'),
    'greater_single': checked(
        'mov eax,5; cvtsi2ss xmm0,eax; ucomiss xmm0,[rel one]; '
        'setp al; setz cl; setc dl', ['al,0', 'cl,0', 'dl,0'],
        '; section .rodata; one: dd 0x3f800000'),
}

if __name__ == '__main__':
    compare({}, NASM, {})
