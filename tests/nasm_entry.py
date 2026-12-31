"""Exercise Linux process entry through both assembly frontends and saved ZX."""
import os
from pathlib import Path
import resource
import signal
import subprocess
import tempfile

from nasm_link import SDK, check, files, lower
from nasm_voyager_linux import build_api

HERE = Path(__file__).resolve().parent
START = '''global _start
extern helper
section .text
_start:
    pop rdi
    call helper
    mov edi, eax
    mov eax, 60
    syscall
'''
CALLEE = '''global helper
section .text
helper:
    lea r11, [rel plus]
    call r11
    add eax, 7
    ret
plus:
    lea eax, [rdi + 10]
    ret
'''


def compile_image(source):
    image = source.with_suffix('.zx')
    check(SDK / 'build/ziran-compile', 'build', source, '--target', 'zx', '-o', image)
    check(SDK / 'spec/zx-spec/build/zx01-check', image)
    return [SDK / 'ziran', 'run', image, '--']


def verify(command, args, code, output=b'', marker='checked'):
    env = dict(os.environ, ZIRAN_ROOT=str(SDK), NASM_START_MARKER=marker)
    run = subprocess.run([*command, *args], env=env, capture_output=True, timeout=20)
    assert (run.returncode, run.stdout) == (code, output), (
        command[0].name, len(args), run.returncode, len(run.stdout), run.stderr[:180])
    assert code < 0 or not run.stderr, run.stderr[:180]


def main(work):
    api = build_api(work)
    source, obj, ref = work / 'entry.c', work / 'start.o', work / 'start'
    original = HERE / 'nasm_start.asm'
    check('nasm', '-felf64', original, '-o', obj)
    check('ld', '-z', 'noexecstack', obj, '-o', ref)
    source.write_bytes(lower(api, [original]))
    native = work / 'compiled'
    check('cc', '-std=c99', '-O2', source, '-lm', '-o', native)
    commands = [[ref], [native], compile_image(source), compile_image(files(work, [original.read_text()])[0])]
    for args, marker in [([], 'checked'), (['', 'a b', 'λ😀', '--x', ''], 'ñ=λ'), (['a' * 4097], '')]:
        expected = b''.join(s.encode() + b'\0' for s in [*args, 'NASM_START_MARKER=' + marker])
        for command in commands:
            verify(command, args, 0, expected, marker)
    for command in commands[1:]:
        verify(command, ['a' * 32768], -signal.SIGABRT)
        verify(command, [], -signal.SIGABRT, marker='x' * 32768)
    print('Linux argv and environment matched NASM, C99 and both saved ZX entry paths')

    units = files(work, [START, CALLEE])
    for order in (units, units[::-1]):
        source.write_bytes(lower(api, order))
        verify(compile_image(source), ['one', 'two'], 20)
    # Linux enters _start even if the program also exports an ordinary main.
    source.write_bytes(lower(api, files(work, [START, CALLEE, 'global main\nmain: mov eax, 91\nret\n'])))
    verify(compile_image(source), [], 18)
    for body in ['ret', 'pop rax\npush qword 1\nret', 'call x\nret\nx: ret']:
        source.write_bytes(lower(api, files(work, ['global _start\n_start:\n' + body + '\n'])))
        verify(compile_image(source), [], -signal.SIGABRT)
    lower(api, files(work, ['_start: ret\n']), b'global main or _start')
    lower(api, files(work, ['global _start\nsection .data\n_start: db 0\n']), b'entry')
    print('Both orders, mixed entries, indirect calls and invalid process returns checked')


if __name__ == '__main__':
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    with tempfile.TemporaryDirectory(prefix='nasm-entry-') as folder:
        main(Path(folder))
