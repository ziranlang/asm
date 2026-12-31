"""Compare register clears, self-tests and loads with native NASM flags and values."""
from pathlib import Path
import tempfile

from nasm_link import compare
from nasm_voyager_linux import build_api


def flags(value, bits):
    # For x86 TEST, parity covers only the low byte, sign the highest bit.
    checks = ['jc', 'jo', 'jnz' if value == 0 else 'jz',
              'jns' if value >> (bits - 1) else 'js',
              'jp' if bin(value & 255).count('1') % 2 else 'jnp']
    return [f'{op} fail' for op in checks]


def self_ops():
    code = ['global main', 'section .text', 'main:']
    for reg, bits, shift in [('al', 8, 0), ('ah', 8, 8), ('ax', 16, 0),
                             ('eax', 32, 0), ('rax', 64, 0)]:
        mask = (1 << bits) - 1
        for value in (0, 1, 0x83, 1 << (bits - 1), mask):
            raw = (0x8333ff01ee44ccfe & ~(mask << shift)) | (value << shift)
            for op in ('xor', 'sub', 'cmp', 'test'):
                code += [f'mov rax,{raw:#x}', 'stc', f'{op} {reg},{reg}']
                code += flags(value if op == 'test' else 0, bits)
                expected = raw
                if op in ('xor', 'sub'):
                    expected = 0 if bits >= 32 else raw & ~(mask << shift)
                code += [f'mov rcx,{expected:#x}', 'cmp rax,rcx', 'jne fail']
    code += ['mov eax,51', 'ret', 'fail: xor eax,eax', 'ret']
    return '\n'.join(code) + '\n'


LOADS = '''global main
section .rodata
bytes: dq 0xfedcba988712fbae
section .text
main:
    mov rax,-1
    mov eax,-1
    mov rcx,0xffffffff
    cmp rax,rcx
    jne fail
    mov ah,-7
    movzx edx,ah
    cmp rdx,249
    jne fail
    mov ax,-7
    movzx rdx,ax
    cmp rdx,65529
    jne fail
    lea r8,[rel bytes]
    mov rcx,r8
    mov rax,-1
    mov eax,[rcx]
    mov edx,0x8712fbae
    cmp rax,rdx
    jne fail
    movzx ecx,byte [rcx+1]
    cmp rcx,251
    jne fail
    mov rdx,2
    movzx rax,word [r8+rdx*2-2]
    cmp rax,0x8712
    jne fail
    mov r8,[r8]
    mov rcx,0xfedcba988712fbae
    cmp r8,rcx
    jne fail
    mov eax,39
    ret
fail:
    xor eax,eax
    ret
'''


def main(work):
    api = build_api(work)
    compare(api, work, '100 self-operations with all five defined flags', [self_ops()], 51)
    compare(api, work, 'register width, immediate and address aliasing', [LOADS], 39)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='nasm-compact-') as folder:
        main(Path(folder))
