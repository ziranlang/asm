"""Compare text literals with NASM objects without executing the native code.

Run python3 -B tests/nasm_literal_tables.py [path/to/kryon/voyager].
"""
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unittest

from nasm_link import MODULE, SDK


def command(*args, **kwargs):
    return subprocess.run(args, check=True, stdout=subprocess.PIPE, timeout=30, **kwargs).stdout


class Tables(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        folder = tempfile.TemporaryDirectory(prefix='nasm-tables-')
        cls.addClassCleanup(folder.cleanup)
        cls.work = Path(folder.name)
        cls.exe = cls.work / 'tables'
        command('cc', '-std=c99', '-pedantic', '-Wall', '-Wextra', '-Werror',
                'tests/nasm_literal_tables.c', '../elf/ziran_elf.c', '-lm', '-o', cls.exe,
                cwd=MODULE)

    def native(self, src, cwd):
        obj, text = self.work / 'input.o', self.work / 'text.bin'
        command('nasm', '-felf64', '-Iinclude/', '-o', obj, src, cwd=cwd)
        command('objcopy', '-O', 'binary', '-j', '.text', obj, text)
        symbols = {}
        for line in command('nm', '-n', obj).decode().splitlines():
            fields = line.split()
            if len(fields) == 3 and fields[1] in ('t', 'T'):
                symbols[fields[2]] = int(fields[0], 16)
        return text.read_bytes(), symbols

    def mapped(self, source, *args):
        output = command(self.exe, *args, input=source.encode()).decode()
        return {name: (int(offset), bytes.fromhex(data)) for name, offset, data in
                (row.split(' ', 2) for row in output.splitlines())}

    def test_large_scopes(self):
        # Keep the original scope alive while qualifying local labels larger
        # than a whole spelling block. Then bind a new short scope.
        scope = 'scope' + 'a' * 17000
        source = f'{scope}:\n    lea rax, [rel .table]\n    ret\n.table:\n    db 42\n'
        source += 'second:\n    lea rax, [rel .table]\n    ret\n.table:\n    db 43\n'
        actual = self.mapped(source)
        self.assertEqual(actual[scope + '.table'], (8, b'*'))
        self.assertEqual(actual['second.table'], (17, b'+'))

    def test_full_layout(self):
        # The same local table spelling occurs in two independent scopes.
        source = '''bits 64
first:
    lea rcx, [rel .table]
    ret
.hit:
    ret
    align 4
.table:
    dd .hit - .table
    times 3 dd .hit - .table
second:
    lea rsi, [rel .table]
    ret
.table:
    db 0x94, 0x95, 0x9C
.after:
    lea rdx, [rel key]
    lea rdx, [rel error_key]
    ret
key: db "__v", 0
error_key: db "__err", 0
last: ret
'''
        asm = self.work / 'example.asm'
        asm.write_text(source)
        native, symbols = self.native(asm, self.work)
        actual = self.mapped(source)
        self.assertEqual({k: v[0] for k, v in actual.items()}, symbols)
        for name, size in [('first.table', 16), ('second.table', 3), ('key', 4), ('error_key', 6)]:
            offset = symbols[name]
            self.assertEqual(actual[name][1], native[offset:offset + size])

    def test_voyager(self):
        for unit, names, after in [
            ('es_std', ['s_pv_key_es', 's_dunder_err_es'], 'es_exec_hobj_ext'),
            ('wasm_jit', ['wj_compile_func.setcc_tbl'], 'wj_compile_func.op_f32_eq'),
            ('wasm', ['wasm_call_func_idx.wasm_op_table'], None),
        ]:
            with self.subTest(unit=unit):
                src = voyager / f'src/js/{unit}.asm'
                source = src.read_text()
                native, symbols = self.native(src, voyager)
                start = symbols[names[0]]
                end = symbols[after] if after else len(native)
                scope, _, local = names[0].partition('.')
                label = '.' + local if local else scope
                _, table = source.split('\n' + label + ':', 1)
                if after:
                    last = after[len(scope):] if after.startswith(scope + '.') else after
                    table = table.split('\n' + last + ':', 1)[0]
                table = label + ':' + table
                # Supply only the preceding code layout. The adapter must bind
                # all pool labels, parse every literal and calculate all deltas.
                layout = [f'{start} {scope if local else "preceding"}']
                for name, offset in symbols.items():
                    if offset < start and name.startswith(scope + '.'):
                        layout.append(f'T {offset} {name}')
                disasm = command('objdump', '-d', '--no-show-raw-insn', '--stop-address=' +
                                 str(start), self.work / 'input.o').decode()
                for name in names:
                    use = re.search(r'(?m)^\s*([\da-f]+):\s+lea\s+.*<' + re.escape(name) + '>', disasm)
                    self.assertIsNotNone(use, name)
                    layout.append(f'R {int(use[1], 16)} {name}')
                context = self.work / 'prefix.txt'
                context.write_text('\n'.join(layout) + '\n')
                actual = self.mapped(table, context)
                bounds = [symbols[n] for n in names] + [end]
                for name, lo, hi in zip(names, bounds, bounds[1:]):
                    self.assertEqual(actual[name], (lo, native[lo:hi]))
                if unit == 'wasm':
                    entries = struct.unpack('<256i', actual[names[0]][1])
                    targets = {v for k, v in symbols.items() if k.startswith(scope + '.op_')}
                    self.assertTrue(all(start + delta in targets for delta in entries))

    def test_reject(self):
        prefix = 'main:\nlea rcx, [rel .pool]\n.hit: ret\nalign 4\n'
        for text in [
            'main: ret\ndb 0xc3', 'main: ret\n.pool: db 0xc3',
            'main: lea rcx, [rel .pool]\n.pool: db 1',
            'main: jmp .pool\n.pool: db 1', 'main: call .pool\nret\n.pool: db 1',
            prefix + '.alias:\n.pool: db 0', prefix + '.pool: db 1\nnop',
            prefix + '.pool: db 256', prefix + '.pool: db 1,',
            prefix + '.pool: db main', prefix + '.pool: dq main',
            prefix + '.pool: dd .later - .pool\n.later: ret',
            prefix + '.pool: dd .pool - .pool', prefix + '.pool: dd main - .pool',
            prefix + '.pool: times 0 dd .hit - .pool',
            prefix + '.pool: times 100000000 dd .hit - .pool',
            prefix + '.pool: dd .hit - .other', prefix + '.pool: dd .missing - .pool',
            prefix + '.pool: dd .hit - .pool + 1', prefix + '.pool: dd 0x90909090',
            prefix + '.pool: dd .hit - .pool\ndb 0', prefix + '.pool: db 0\ndd .hit - .pool',
            prefix + '.pool: db 0\n.after: jmp .pool',
            prefix + '.pool: db 0\n.after: call .pool\nret',
            prefix + '.pool: db 0\n.pool: db 1',
            prefix + 'nop\nret\n.pool: dd .hit - .pool',
        ]:
            with self.subTest(text=text):
                result = subprocess.run([self.exe], input=text.encode(), capture_output=True, timeout=5)
                self.assertEqual(result.returncode, 1, result)
                self.assertTrue(result.stderr and not result.stdout, result)
                self.assertNotIn(b'unresolved test symbol', result.stderr)
                if 'jmp .pool' in text or 'call .pool' in text:
                    self.assertIn(b'branch into NASM literal pool', result.stderr)


if __name__ == '__main__':
    voyager = SDK.parents[1] / 'kryon/voyager'
    if len(sys.argv) > 1 and not sys.argv[1].startswith('-'):
        voyager = Path(sys.argv.pop(1)).resolve()
    unittest.main()
