"""Compare NASM PUSH with generated C99 and a verified, saved ZX image."""
from pathlib import Path
import tempfile

from nasm_link import SDK, check, run
from nasm_voyager_linux import build_api, lower

HEADER = 'bits 64\nsection .text\nglobal main\nmain:\n'
CASES = {
    'zero': ('push qword 0\npop rax', 0),
    'positive': ('push qword 4\npop rax', 4),
    'negative': ('push qword -129\npop rax\nshr rax, 56', 255),
    'minimum': ('push qword -2147483648\npop rax\nshr rax, 31', 255),
    'maximum': ('push qword 2147483647\npop rax\nshr rax, 30', 1),
    'expression': ('push QWORD (10 + 14)\npop rax', 24),
    'stack': ('push qword 53\npush qword [rsp]\npop rax\npop rcx', 53),
    'old_rsp': ('push rsp\npop rcx\nsub rcx, rsp\nmov eax, ecx', 0),
    'offset': ('push qword 17\npush qword 22\npush qword [rsp + 8]\n'
               'pop rax\npop rcx\npop rdx', 17),
    'large_offset': ('push qword 79\nsub rsp, 4144\npush qword [rsp + 16 + 4128]\n'
                     'pop rax\nadd rsp, 4144\npop rcx', 79),
    'vm': ('push rbx\nsub rsp, 32\nmov rbx, rsp\nmov rax, 0x123456789abcdef0\n'
           'mov [rbx + 24], rax\nstc\npush qword [rbx + 24]\npop rax\n'
           'setc cl\nshr rax, 56\nadd al, cl\nadd rsp, 32\npop rbx', 19),
}
BAD = ('qword', 'qword eax', 'word [rsp]', 'dword [rsp]', 'byte [rsp]', '[rsp]',
       'qword dword [rsp]', 'qword qword [rsp]', 'word 1', 'qword 2147483648', 'qword -2147483649', 'qword 1, 2')


def test(api, work):
    asm, obj, native = work / 'main.asm', work / 'main.o', work / 'native'
    source, compiled, image = work / 'main.c', work / 'compiled', work / 'main.zx'
    for name, (body, expected) in CASES.items():
        asm.write_text(HEADER + body + '\nret\n')
        check('nasm', '-Werror', '-felf64', asm, '-o', obj)
        check('cc', '-no-pie', '-Wl,-z,noexecstack', obj, '-o', native)
        error = lower(api, work, {asm.name: asm.read_bytes()}, source)
        assert not error, (name, error)
        check('cc', '-std=c99', source, '-o', compiled)
        check(SDK / 'build/ziran-compile', 'build', source, '--target', 'zx', '-o', image)
        check(SDK / 'spec/zx-spec/build/zx01-check', image)
        for result in (run(native), run(compiled), run(SDK / 'build/ziran-run', image)):
            assert (result.returncode, result.stdout, result.stderr) == (expected, b'', b''), (name, result)
    for operand in BAD:
        text = HEADER + 'push ' + operand + '\nret\n'
        error = lower(api, work, {asm.name: text.encode()})
        assert 'expanded line' in error and 'push' in error, (operand, error)
    print(f'{len(CASES)} PUSH programs matched NASM, C99 and ZX, {len(BAD)} rejected')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as folder:
        work = Path(folder)
        test(build_api(work), work)
