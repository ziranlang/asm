"""Check every packed comparison predicate and rounding mode against NASM."""
import argparse
from portable_memory import compare
from portable_vector_float import checked


def result(body, expected, data):
    store = 'vmovups [rel output],ymm0' if len(expected) == 8 else 'movups [rel output],xmm0'
    return checked(f'{body}; {store}',
                   [f'dword [rel output+{4*i}],0x{x:x}' for i, x in enumerate(expected)],
                   '; section .rodata; align 32; ' + data + '; section .bss; output: resb 32')


NASM = {
    'webgl_edge': checked(
        'movups xmm0,[rel weights]; mov eax,-1; movmskps eax,xmm0; test eax,7; setnz dl',
        ['rax,5', 'dl,1'], '; section .rodata; weights: dd 0x80000000,0x3f800000,0xbf800000,0'),
    'html_utf8': checked('mov r9,-1; movdqu xmm0,[rel bytes]; pmovmskb r9d,xmm0',
                         ['r9,0x8185'], '; section .rodata; bytes: dq 0x8000000000807fff,0xff00000000000080'),
    'mmx_mask': checked('movq mm3,[rel bytes]; pmovmskb eax,mm3; emms', ['eax,0x81'],
                        '; section .rodata; bytes: dq 0x80000000000000ff'),
    'wide_mask': checked('vmovdqu ymm1,[rel bytes]; vpmovmskb edx,ymm1; mov eax,0x80010081',
                         ['rdx,rax'], '; section .rodata; bytes: dq 0x80000000000000ff,0,128,0xff00000000000000'),
}
# Negative zero, signaling NaNs and infinities contribute only their sign.
for suffix, data, masks in (
        ('ps', 'dd 1,0xff812345,0x7f800000,0x80000000,0xff800000,0,1,0xffffffff', (10, 154)),
        ('pd', 'dq 0x8000000000000000,0x7ff0000000000001,1,0xfff0000000000000', (1, 9))):
    for prefix, reg, mask in (('', 'xmm', masks[0]), ('v', 'xmm', masks[0]), ('v', 'ymm', masks[1])):
        op = f'{prefix}movmsk{suffix}'
        NASM[f'{op}_{reg}'] = checked(
            f'{prefix}movups {reg}9,[rel signs]; mov r10,-1; cmp r10,r10; '
            f'{op} r10d,{reg}9; sete cl', [f'r10,{mask}', 'cl,1'],
            f'; section .rodata; signs: {data}')

# Lanes are less, equal (opposite zeros), greater and unordered, respectively.
PAIRS = ('lhs: dd 0xbf800000,0x80000000,0x7f800000,0x7fc00004; '
         'rhs: dd 0,0,0x3f800000,0x40000000')
NAMES = ('eq', 'lt', 'le', 'unord', 'neq', 'nlt', 'nle', 'ord')
for pred in range(32):
    truth = ('E', 'L', 'LE', 'U', 'LGU', 'EGU', 'GU', 'LEG',
             'EU', 'LU', 'LEU', '', 'LG', 'EG', 'G', 'LEGU')[pred % 16]
    expected = [0xffffffff if relation in truth else 0 for relation in 'LEGU']
    NASM[f'vcompare_{pred}'] = result(
        f'movups xmm0,[rel rhs]; movups xmm1,[rel lhs]; vcmpps xmm0,xmm1,xmm0,{pred}',
        expected, PAIRS)
    if pred < 8:
        NASM[f'compare_{pred}'] = result(
            f'movups xmm0,[rel lhs]; cmp{NAMES[pred]}ps xmm0,[rel rhs]', expected, PAIRS)

ROUND = 'values: dd 0x3fc00000,0xc0200000,0x3f000000,0x80000001,0x7f800000,0xff812345,0x80000000,0x4b000001'
for imm in range(16):
    mode = 0 if imm & 4 else imm & 3
    expected = ([0x40000000, 0xc0000000, 0, 0x80000000],
                [0x3f800000, 0xc0400000, 0, 0xbf800000],
                [0x40000000, 0xc0000000, 0x3f800000, 0x80000000],
                [0x3f800000, 0xc0000000, 0, 0x80000000])[mode]
    NASM[f'round_{imm}'] = result(
        f'vmovups ymm0,[rel values]; vroundps ymm0,ymm0,{imm}',
        expected + [0x7f800000, 0xffc12345, 0x80000000, 0x4b000001], ROUND)

NASM['round_memory'] = result('roundps xmm0,[rel values],0',
                              [0x40000000, 0xc0000000, 0, 0x80000000], ROUND)
NASM['compare_upper'] = result(
    'vmovups ymm0,[rel lhs]; cmpps xmm0,[rel rhs],249',
    [0xffffffff, 0, 0, 0, 0, 0, 0x3f800000, 0x40000000], PAIRS)
NASM['round_upper'] = result(
    'vmovups ymm0,[rel values]; vroundps xmm0,xmm0,0',
    [0x40000000, 0xc0000000, 0, 0x80000000, 0, 0, 0, 0], ROUND)
NASM['compare_wide'] = result(
    'vmovups ymm0,[rel lhs]; vcmpltps ymm0,ymm0,[rel one+1]',
    [0xffffffff, 0, 0, 0, 0, 0, 0, 0], PAIRS + '; one: db 0; times 8 dd 0')
FAULTS = {
    'compare_alignment': 'cmpltps -17(%rsp),%xmm0; ret',
    'round_range': 'vroundps $1,-16(%rsp),%ymm0; ret',
}

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--module-only', action='store_true',
                        help='test current module and C99-to-ZX before SDK regeneration')
    invalid = ('movmskps eax,mm0', 'movmskpd ax,xmm0', 'vmovmskps eax,zmm0',
               'movmskps eax,[rsp]', 'movmskpd eax,ymm0',
               'vroundps zmm0,zmm1,1', 'pmovmskb ax,xmm1', 'vcmpps k1,ymm2,ymm3,2',
               'cmpltps xmm0,xmm1,1', 'vroundps xmm0,ymm1,0', 'cmpps xmm0,xmm1,main')
    compare({}, NASM, FAULTS, direct_sdk=not parser.parse_args().module_only,
            invalid_nasm=invalid)
