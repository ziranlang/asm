"""Compare a native Linux _start with C99 and independently verified saved ZX."""
import os
from pathlib import Path
import resource
import signal
import subprocess
import tempfile

from nasm_link import SDK, check

HERE = Path(__file__).resolve().parent


def main(work):
    emit, source = work / 'emit', work / 'start.c'
    native, image, ref = work / 'start', work / 'start.zx', work / 'ref'
    flags = ['-std=c99', '-pedantic', '-O2', '-Wall', '-Wextra', '-Werror']
    check('cc', *flags, HERE / 'nasm_start.c', '-o', emit)
    source.write_bytes(subprocess.check_output([emit]) + (HERE / 'nasm_start_check.inc').read_bytes())
    check('cc', *flags, source, '-o', native)
    check('nasm', '-felf64', HERE / 'nasm_start.asm', '-o', work / 'start.o')
    check('ld', '-z', 'noexecstack', work / 'start.o', '-o', ref)
    check(SDK / 'build/ziran-compile', 'build', source, '--target', 'zx', '-o', image)
    check(SDK / 'spec/zx-spec/build/zx01-check', image)
    commands = [[ref], [native], [SDK / 'ziran', 'run', image, '--']]
    env = dict(os.environ, ZIRAN_ROOT=str(SDK))
    for args, value in [([], 'first'), (['', 'two words', 'λ😀', '--flag', ''], 'ñ=λ'),
                        (['a' * 4097, 'b'], '')]:
        env['NASM_START_MARKER'] = value
        expected = b''.join(s.encode() + b'\0' for s in [*args, 'NASM_START_MARKER=' + value])
        for command in commands:
            result = subprocess.run([*command, *args], env=env, capture_output=True, timeout=20)
            assert result.returncode == 0 and result.stdout == expected and not result.stderr, (
                command[0].name, len(args), result.returncode, len(result.stdout), len(result.stderr))
    print('Native ELF, C99 and saved ZX matched arguments and controlled environment marker')
    for args, extra in [(['a' * 32768], {}), ([''] * 4096, {}),
                        ([], {'NASM_START_MARKER': 'x' * 32768}), (['--bad-ret'], {})]:
        for command in commands[1:]:
            result = subprocess.run([*command, *args], env={**env, **extra},
                                    capture_output=True, timeout=20)
            assert result.returncode == -signal.SIGABRT and not result.stdout, (
                command[0].name, len(args), result.returncode)
    print('Native C and saved ZX trapped argument, vector and environment overflow and invalid return')


if __name__ == '__main__':
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    with tempfile.TemporaryDirectory(prefix='nasm-start-') as folder:
        main(Path(folder))
