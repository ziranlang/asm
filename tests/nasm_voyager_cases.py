"""Run with python3 -B tests/nasm_voyager_cases.py in the asm module.

Keep the individual NASM comparisons independent so a rejected declaration
cannot mask failures in quoted operands or the ELF reference audit.
"""
from pathlib import Path
import tempfile
import unittest

from nasm_link import compare, files, lower
from nasm_voyager_linux import build_api, reference


class VoyagerCases(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        folder = tempfile.TemporaryDirectory(prefix='voyager-cases-')
        cls.addClassCleanup(folder.cleanup)
        cls.work = Path(folder.name)
        cls.api = build_api(cls.work)

    def test_reference(self):
        paths = files(self.work, ['''
extern unused, required, optional:weak, present
%ifidn __OUTPUT_FORMAT__, elf64
extern present_weak:weak
%else
extern inactive
%endif
section .data
addresses: dq required, optional, present, present_weak
''', '''global present, present_weak
section .data
present: dd 1
present_weak: dd 2
'''])
        sources = [str(p.relative_to(self.work)) for p in paths]
        _, selected, audit = reference(self.api, self.work, sources, self.work)
        consumer, provider = sources
        self.assertEqual(selected, {'present': provider, 'present_weak': provider})
        self.assertEqual(audit['declarations'][consumer]['extern'], {
            'unused': 'GLOBAL', 'required': 'GLOBAL', 'optional': 'WEAK',
            'present': 'GLOBAL', 'present_weak': 'WEAK'})
        self.assertCountEqual(audit['references'], [
            dict(consumer=consumer, symbol=name, binding=binding, provider=source)
            for name, binding, source in [('present', 'GLOBAL', provider),
                                          ('present_weak', 'WEAK', provider),
                                          ('required', 'GLOBAL', None),
                                          ('optional', 'WEAK', None)]])
        self.assertCountEqual([r['symbol'] for r in audit['unresolved']], ['required', 'optional'])
        self.assertEqual([s for s in audit['issues'] if 'unresolved extern' in s],
                         [f'{consumer}: unresolved extern required'])

    def test_console(self):
        caller = """
extern getchar, putchar
global main
main:
    sub rsp, 8
    call getchar
    mov edi, eax
    call putchar
    cmp eax, 255
    jne .bad
    call getchar
    cmp eax, -1
    jne .bad
    mov edi, 298
    add rsp, 8
    jmp putchar
.bad:
    add rsp, 8
    xor eax, eax
    ret
"""
        compare(self.api, self.work, 'console bytes and EOF',
                [caller, 'extern putchar\n'], 42, stdin=b'\xff')
        compare(self.api, self.work, 'local console override',
                ['global main\nextern putchar\nmain: jmp putchar\n',
                 'global putchar\nputchar: mov eax, 37\nret\n'], 37)

    def test_bindings(self):
        weak = 'extern item:weak\nglobal main\nmain: mov eax, [rel item]\nret\n'
        provider = 'global item\nsection .data\nitem: dd 37\n'
        compare(self.api, self.work, 'provided weak data', [weak, provider], 37)
        strong = 'extern item\nsection .data\npointer: dq item\n'
        for order in ([weak, strong], [strong, weak]):
            lower(self.api, files(self.work, order), b'unresolved extern: item')
        lower(self.api, files(self.work, ['extern item:weakness']), b'invalid NASM declaration')

    def test_absent_weak(self):
        # audio_dec.asm tests the address before using the optional decoder.
        compare(self.api, self.work, 'absent weak function', ['''
%ifidn __OUTPUT_FORMAT__, elf64
extern aac_init_asc:weak, aac_decode_frame:weak, aac_get_info:weak
%else
extern aac_init_asc, aac_decode_frame, aac_get_info
%endif
global main
main:
    lea rax, [rel aac_init_asc]
    test rax, rax
    jz .no_aac
    mov eax, 1
    ret
.no_aac:
    xor eax, eax
    ret
'''], 0)

    def test_present_weak(self):
        compare(self.api, self.work, 'provided weak function', ['''
extern optional:weak
global main
main:
    lea rax, [rel optional]
    test rax, rax
    jz .absent
    jmp rax
.absent:
    xor eax, eax
    ret
''', 'global optional\noptional: mov eax, 42\nret\n'], 42)

    def test_guarded_weak_transfer(self):
        for transfer in ('call optional', 'jmp optional', 'jnz optional'):
            caller = f"""
extern optional:weak
global main
main:
    lea rax, [rel optional]
    test rax, rax
    jz .absent
    {transfer}
    ret
.absent:
    mov eax, 42
    ret
"""
            compare(self.api, self.work, transfer, [caller, 'extern optional\n'], 42)
            compare(self.api, self.work, transfer,
                    [caller, 'global optional\noptional: mov eax, 37\nret\n'], 37)

    def test_weak_call(self):
        caller = """
extern optional:weak
section .data
pointer: dq optional
section .text
global main
main:
    mov rax, [rel pointer]
    test rax, rax
    jz .absent
    call rax
    add eax, 2
.absent:
    ret
"""
        compare(self.api, self.work, 'weak pointer without provider',
                [caller, 'extern optional\n'], 0)
        compare(self.api, self.work, 'weak pointer with provider',
                [caller, 'global optional\noptional: mov eax, 40\nret\n'], 42)

    def test_literals(self):
        # Numeric inputs make the byte order independent of string decoding.
        for setup, instruction, expected in [
            ('mov eax, 92', r"cmp al, '\'", 1),                 # cli/markdown.asm
            ('mov eax, 39', '''cmp al, "'"''', 1),             # dom/css.asm
            ('lea r12, [rel url]', 'cmp word [r12], "//"', 1),  # util.asm
            ('lea rdi, [rel gif]', "cmp dword [rdi], 'GIF8'", 1),  # render/gif.asm
            ('mov eax, 0x52444849', 'cmp eax, "IHDR"', 1),      # render/png.asm
            ('mov eax, 0x49484452', 'cmp eax, "IHDR"', 0),
            ('lea rdi, [rel gif]', "mov dword [rdi], 'data'\n    cmp dword [rdi], 0x61746164", 1),
        ]:
            with self.subTest(setup=setup, instruction=instruction):
                compare(self.api, self.work, instruction, [f'''
section .data
url: db 47, 47
gif: db 71, 73, 70, 56
section .text
global main
main:
    push r12
    {setup}
    {instruction}
    sete al
    movzx eax, al
    pop r12
    ret
'''], expected)


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('NASM comparisons require Python assertions')
    unittest.main()
