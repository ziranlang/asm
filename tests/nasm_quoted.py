"""Run python3 -B tests/nasm_quoted.py [path/to/kryon/voyager]."""
from pathlib import Path
import re
import sys
import tempfile
import unittest

from nasm_link import SDK, compare, run
from nasm_voyager_linux import build_api, linux_sources


class Quoted(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        folder = tempfile.TemporaryDirectory(prefix='nasm-quoted-')
        cls.addClassCleanup(folder.cleanup)
        cls.work = Path(folder.name)
        cls.api = build_api(cls.work)

    def compare_immediates(self, name, literals):
        asm, binary = self.work / 'values.asm', self.work / 'values.bin'
        asm.write_text('bits 64\n' + ''.join(f'mov rax, strict qword {s}\n' for s in literals))
        result = run('nasm', '-fbin', asm, '-o', binary)
        self.assertEqual(result.returncode, 0, result.stderr)
        code = binary.read_bytes()
        self.assertEqual(len(code), len(literals) * 10)
        body = ['global main', 'main:']
        for i, token in enumerate(literals):
            instr = code[10*i:10*i+10]
            self.assertEqual(instr[:2], b'\x48\xb8')
            expected = int.from_bytes(instr[2:], 'little')
            body.extend([f'mov rax, {token}', f'mov rcx, {expected:#x}',
                         'cmp rax, rcx', 'jne .bad'])
        body.extend(['mov eax, 1', 'ret', '.bad: xor eax, eax', 'ret'])
        compare(self.api, self.work, name, ['\n'.join(body) + '\n'], 1)

    def test_voyager(self):
        # Match complete quoted tokens before stripping comments. Semicolons,
        # commas and unmatched parentheses can themselves be operand bytes.
        quoted = re.compile(r'''"[^"]*"|'[^']*'|`(?:\\.|[^`\\])*`|;.*''')
        literals = set()
        for path in linux_sources(voyager):
            for line in (voyager / path).read_text().splitlines():
                if re.match(r'\s*(?:cmp|mov|add|sub|lea)\s', line, re.I):
                    literals.update(t for t in quoted.findall(line) if not t.startswith(';'))
        self.assertTrue({r"'\'", r'"\u00"', "'GIF8'", '"IHDR"'} <= literals)
        self.compare_immediates(f'{len(literals)} Voyager literals', sorted(literals))

    def test_backticks(self):
        self.compare_immediates('escaped and raw bytes', [
            r'`\a\b\t\n\v\f\r\e`', r'`\x41a\000\777`', r'`\`\\`', r'`\u00e9\U0001f600`',
            r'`\uD800`', r'`\U00200000`', r'`\UFFFFFFFF`',
            r'"\n"', r"'\t'", "'12345678'", "'123456789'", "''"])

    def test_macro(self):
        compare(self.api, self.work, 'quoted arithmetic and macro tokens', [r'''
%assign TAG 'GIF8'
%strlen LENGTH `\x41\0\u00e9`
%if TAG == 0x38464947 && '\' == 92 && LENGTH == 4
%macro check_byte 2
    mov al, %1
    cmp al, %2
    jne .bad
%endmacro
global main
main:
    check_byte '\', 92
    check_byte ',', 44
    check_byte ';', 59 ; trailing comment
    mov eax, 'a' - 10
    ret
.bad: xor eax, eax
    ret
%else
%error invalid quoting
%endif
'''], 87)


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('NASM comparisons require Python assertions')
    voyager = SDK.parents[1] / 'kryon/voyager'
    if len(sys.argv) > 1 and not sys.argv[1].startswith('-'):
        voyager = Path(sys.argv.pop(1)).resolve()
    unittest.main()
