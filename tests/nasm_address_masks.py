"""Check NASM grouped indices and complemented masks against real machine code."""
import argparse

from portable_memory import compare


NASM = {
    'html_stack': ('push rbp; mov rbp,rsp; sub rsp,1024; mov dword [rsp+4],97; '
                   'mov r8d,2; mov eax,[rbp-1024+(r8-1)*4]; leave; ret'),
    'positive_delta': ('mov eax,5; mov r9d,2; lea eax,[rax+8*(r9+3)]; ret'),
    'address32': ('mov eax,9; mov ecx,2; lea eax,[eax+(ecx-6)*2]; ret'),
    'scaled_negative': ('xor ecx,ecx; lea eax,[(rcx-2)*8+33]; ret'),
    'css_byte': ('sub rsp,256; mov r8,rsp; mov byte [r8+251],255; '
                 'and byte [r8+251],~0x80; movzx eax,byte [r8+251]; add rsp,256; ret'),
    'word_mask': 'mov eax,-1; and ax,~(0x8000|0x4000); shr eax,8; ret',
    'dword_mask': 'mov eax,-1; xor eax,~0x81000000; shr eax,24; ret',
    'test_mask': 'mov eax,255; test al,~255; setz al; ret',
    'mask_low': 'mov eax,0; or al,~(128|32); ret',
}
BAD = ('mov eax,[rax+(rcx-1)*3]', 'mov eax,[rax+(ecx-1)*4]',
       'mov eax,[rax+(rsp+1)*2]', 'mov eax,[rax+(rdx+rcx)*4]',
       'mov eax,[rax+(rcx+1)*4+r8*2]', 'mov eax,[rax-(rcx-1)*4]',
       'mov eax,[rax+(rip-1)*4]', 'mov eax,[rax+(rcx-)*4]',
       'and al,256', 'and al,-129', 'and al,~0x100', 'and rax,~0xffffffff')

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--module-only', action='store_true')
    args = parser.parse_args()
    compare({}, NASM, {}, invalid_nasm=BAD, direct_sdk=not args.module_only)
