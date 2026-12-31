"""Compare every PSHUFB result byte with native NASM, C99 and a saved ZX image."""
from pathlib import Path
import signal
import tempfile

from portable_memory import MODULE, check, run, COMPILER, READER, RUNNER

HEADER = 'bits 64\nsection .text\nglobal main\nmain:\n'
BAD = ('pshufb xmm0,qword [rsp]', 'pshufb xmm0,mm1', 'pshufb [rsp],xmm0',
       'vpshufb ymm0,[rsp],ymm1', 'vpshufb xmm0,ymm1,[rsp]', 'pshufb xmm0,1')


def program(width, mode):
    reg = {8: 'mm', 16: 'xmm', 32: 'ymm', 64: 'zmm'}[width]
    move = {8: 'movq', 16: 'movdqu', 32: 'vmovdqu', 64: 'vmovdqu64'}[width]
    lane = min(width, 16)
    data = bytes(17 + i for i in range(width))
    mask = bytes([0x80, 0x7f, 0x10, 0xff, 1, 6, 0x42, 3] + list(range(8, 16)))
    mask = (mask * 4)[:width]
    if mode == 'reverse':
        mask = bytes(reversed(range(16)))
    if mode == 'alias':
        mask = data
    expected = bytes(0 if k & 128 else data[i // lane * lane + k % lane]
                     for i, k in enumerate(mask))
    lines = [HEADER, f'{move} {reg}0,[rel data0]']
    if mode == 'alias':
        source = reg + '0'
    elif mode == 'register':
        lines.append(f'{move} {reg}1,[rel control]')
        source = reg + '1'
    else:
        source = '[rel control]'
    op = 'pshufb ' + reg + '0,' if width <= 16 else f'vpshufb {reg}0,{reg}0,'
    lines += ['stc', op + source, 'jnc fail', f'{move} [rsp-{width}],{reg}0']
    if width == 8:
        lines.append('emms')
    for i in range(0, width, 8):
        word = int.from_bytes(expected[i:i + 8], 'little')
        lines += [f'mov rax,{word:#x}', f'cmp [rsp-{width-i}],rax', 'jne fail']
    lines += ['mov eax,73', 'ret', 'fail:', 'mov eax,1', 'ret', 'section .rodata',
              'align 16', 'data0: db ' + ','.join(map(str, data))]
    if mode == 'unaligned':
        lines.append('db 0')
    lines.append('control: db ' + ','.join(map(str, mask)))
    return ('\n'.join(lines) + '\n').encode()


def test(lower, work):
    asm, obj, native, src, host, image = (work / name for name in
        ('input.asm', 'input.o', 'native', 'main.c', 'host', 'main.zx'))
    cases = [(16, 'reverse')]
    flags = Path('/proc/cpuinfo').read_text().split('\n\n', 1)[0].split()
    for width, feature in ((8, 'ssse3'), (16, 'ssse3'), (32, 'avx2'), (64, 'avx512bw')):
        if feature in flags:
            cases.extend((width, mode) for mode in ('register', 'alias', 'memory', 'unaligned'))
    for width, mode in cases:
        asm.write_bytes(program(width, mode))
        check('nasm', '-Werror', '-felf64', asm, '-o', obj)
        check('cc', '-no-pie', '-Wl,-z,noexecstack', obj, '-o', native)
        src.write_bytes(check(lower, 'intel', input=asm.read_bytes()))
        check('cc', '-std=c99', '-pedantic-errors', src, '-o', host)
        check(COMPILER, 'build', src, '--target', 'zx', '-o', image)
        check(READER, image)
        results = [run(native).returncode, run(host).returncode, run(RUNNER, image).returncode]
        fault = width == 16 and mode == 'unaligned'
        expected = [-signal.SIGSEGV, -signal.SIGABRT, -signal.SIGABRT] if fault else [73] * 3
        assert results == expected, (width, mode, results)
    for op in BAD:
        result = run(lower, 'intel', input=(HEADER + op + '\nret\n').encode())
        assert result.returncode == 1 and not result.stdout, (op, result)
    print(f'{len(cases)} shuffle cases matched, {len(BAD)} invalid forms rejected')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as folder:
        work = Path(folder)
        lower = work / 'lower'
        check('cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-pedantic',
              MODULE / 'tests/portable_memory.c', MODULE / 'ziran_asm.c',
              MODULE / '../elf/ziran_elf.c', '-lm', '-o', lower)
        test(lower, work)
