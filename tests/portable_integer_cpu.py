"""Compare live NASM CPU queries and PAUSE with independently read saved ZX."""
import os
from pathlib import Path
import tempfile

from nasm_voyager_linux import build_api, lower
from portable import COMPILER, READER, RUNNER, run
from portable_memory import check


def program(op, leaf, subleaf):
    # Pinning both processes below makes the initial APIC ID comparable.
    lines = ['bits 64', 'global main', 'extern putchar', 'section .text', 'main:',
             'push rbx', 'push r12', 'push r13', 'push r14', 'push r15',
             f'mov rax,{(1 << 63) | leaf}', f'mov rcx,{(1 << 63) | subleaf}',
             'mov rbx,-1', 'mov rdx,-2', 'stc', op, 'jnc failed',
             'mov r12,rax', 'mov r13,rbx', 'mov r14,rcx', 'mov r15,rdx']
    for reg in ('r12', 'r13', 'r14', 'r15'):
        for _ in range(8):
            lines.extend([f'mov rdi,{reg}', 'and edi,255', 'call putchar', f'shr {reg},8'])
    lines.extend(['xor eax,eax', 'jmp done_cpu', 'failed:', 'mov eax,1', 'done_cpu:',
                  'pop r15', 'pop r14', 'pop r13', 'pop r12', 'pop rbx', 'ret'])
    return ('\n'.join(lines) + '\n').encode()


def main():
    os.sched_setaffinity(0, {min(os.sched_getaffinity(0))})
    with tempfile.TemporaryDirectory(prefix='asm-cpu-') as folder:
        tmp = Path(folder)
        api = build_api(tmp)
        src, obj, native = tmp / 'cpu.asm', tmp / 'cpu.o', tmp / 'native'
        c, image = tmp / 'cpu.c', tmp / 'cpu.zx'
        cases = [('cpuid', 0, 0), ('cpuid', 1, 0), ('cpuid', 7, 0), ('cpuid', 7, 1),
                 ('cpuid', 0x80000000, 0), ('pause', 17, 21), ('xgetbv', 0, 1)]
        for op, leaf, subleaf in cases:
            src.write_bytes(program(op, leaf, subleaf))
            error = lower(api, tmp, {src.name: src.read_bytes()}, c)
            assert not error, error
            if op == 'pause':
                assert '__builtin_ia32_pause();' in c.read_text()
            check(COMPILER, 'build', c, '--target', 'zx', '-o', image)
            check(READER, image)
            actual = run(RUNNER, image)
            if op == 'xgetbv' and subleaf:
                assert actual.returncode != 0 and b'Invalid argument' in actual.stderr, actual
                continue
            check('nasm', '-felf64', src, '-o', obj)
            check('cc', '-no-pie', '-Wl,-z,noexecstack', obj, '-o', native)
            expected = check(native)
            assert len(expected) == 32 and actual.returncode == 0 and not actual.stderr, actual
            assert actual.stdout == expected, (op, leaf, subleaf, expected.hex(), actual.stdout.hex())
            if op == 'cpuid' and leaf == 1 and expected[19] & 8:
                cases.append(('xgetbv', 0, 0))
            print(op, leaf, subleaf, 'matched')


if __name__ == '__main__':
    main()
