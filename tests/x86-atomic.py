"""Single-thread Voyager memory and flag regressions, not an atomicity test.

Run python3 -B tests/x86-atomic.py in an SDK checkout. Every failure counts.
Use --case lock-xadd-32-indexed to run one reproducer, add --source to print it.
"""
import argparse
from collections import Counter
from pathlib import Path
import tempfile

from portable import COMPILER, READER, RUNNER, run
from portable_memory import check


# Keep even the unaligned operand within one cache line. The 16-byte snapshot
# checks both sides of each partial write, including cross-word qword stores.
def program(instruction, offset, size, before, after, setup, checks):
    def snapshot(value):
        data = bytearray(range(0x40, 0x50))
        data[offset:offset + size] = value.to_bytes(size, 'little')
        return data

    data = snapshot(before)
    result = snapshot(after)
    lines = ['bits 64', 'section .text', 'global main', 'main:', 'push r12',
             'lea r12,[rel block_data]', *setup, instruction, *checks]
    for i in (0, 8):
        word = int.from_bytes(result[i:i + 8], 'little')
        lines.extend([f'mov r10,0x{word:x}', f'cmp [r12+{i}],r10', 'jne bad'])
    lines.extend(['mov eax,73', 'pop r12', 'ret', 'bad:', 'mov eax,91', 'pop r12',
                  'ret', 'section .data align=64', 'block_data:',
                  'db ' + ','.join(map(str, data[:offset])), 'counter:',
                  'db ' + ','.join(map(str, data[offset:]))])
    return '\n'.join(lines) + '\n'


def cases():
    # src/net/http.asm exchanges the spin word via rdi and takes the previous
    # PF_NEXT_IDX in eax. src/sys/threads.asm and src/mem.asm use RIP-relative
    # counters. Also cover the related compare/exchange hit and miss paths.
    yield 'http-spin', program('xchg [rdi],eax', 8, 4, 0, 1,
                               ['lea rdi,[rel counter]', 'mov eax,1', 'stc'],
                               ['jnc bad', 'test eax,eax', 'jnz bad'])
    yield 'pool-busy', program('xchg [rel counter],r8d', 7, 4, 3, 0,
                               ['xor r8d,r8d'], ['cmp r8d,3', 'jne bad'])
    for bits, width, reg, src in [(8, 'byte', 'al', 'cl'), (16, 'word', 'ax', 'cx'),
                                  (32, 'dword', 'eax', 'ecx'), (64, 'qword', 'rax', 'rcx')]:
        mask = (1 << bits) - 1
        for layout, offset, addr in [('rel', 8, '[rel counter]'), ('indexed', 7, '[r12+7]')]:
            suffix = f'{bits}-{layout}'
            mem = f'{width} {addr}'
            # Narrow exchanges preserve high bits, dword writes clear them.
            initial = 0x1234567800000001 if bits < 64 else 1
            returned = mask | (initial & ~mask if bits < 32 else 0)
            load = f'mov rax,0x{initial:x}'
            old = [f'mov r11,0x{returned:x}', 'cmp rax,r11', 'jne bad']
            yield 'xchg-' + suffix, program(f'xchg {addr},{reg}', offset, bits // 8, mask, 1,
                                             [load, 'clc'], ['jc bad', *old])
            for prefix in ('', 'lock '):
                tag = prefix.replace(' ', '-')
                yield tag + 'inc-' + suffix, program(prefix + 'inc ' + mem, offset, bits // 8,
                                                      mask, 0, ['clc'], ['jc bad', 'jnz bad'])
                # Explicit width for IPC counters, inferred width for indexed jobs.
                dst = mem if layout == 'rel' else addr
                yield tag + 'xadd-' + suffix, program(f'{prefix}xadd {dst},{reg}', offset,
                                                       bits // 8, mask, 0, [load, 'clc'],
                                                       ['jnc bad', 'jnz bad', *old])
                for hit in (True, False):
                    name = tag + ('cmpxchg-hit-' if hit else 'cmpxchg-miss-') + suffix
                    flags = ['jnz bad', 'jc bad'] if hit else ['jz bad', 'jnc bad']
                    yield name, program(f'{prefix}cmpxchg {addr},{src}', offset, bits // 8,
                                        19, 42 if hit else 19,
                                        [f'mov eax,{19 if hit else 3}', 'mov ecx,42'],
                                        [*flags, 'cmp rax,19', 'jne bad', 'cmp rcx,42', 'jne bad'])
    for prefix in ('', 'lock '):
        tag = prefix.replace(' ', '-')
        yield tag + 'active', program(prefix + 'dec dword [rel counter]', 8, 4, 1, 0,
                                      ['stc'], ['jnc bad', 'jnz bad'])
        yield tag + 'bytes', program(prefix + 'add qword [rel counter],rdi', 8, 8,
                                     (1 << 64) - 2, 3, ['mov edi,5', 'clc'],
                                     ['jnc bad', 'jz bad', 'cmp rdi,5', 'jne bad'])
        yield tag + 'overflow', program(prefix + 'xadd [rel counter],eax', 8, 4,
                                        0x7fffffff, 0x80000000, ['mov eax,1', 'stc'],
                                        ['jno bad', 'jc bad', 'cmp eax,0x7fffffff', 'jne bad'])


def compare(folder, source):
    asm, obj = folder / 'test.asm', folder / 'test.o'
    native, image = folder / 'native', folder / 'test.zx'
    asm.write_text(source)
    check('nasm', '-Werror', '-felf64', asm, '-o', obj)
    check('cc', '-no-pie', '-Wl,-z,noexecstack', obj, '-o', native)
    expected = run(native)
    if (expected.returncode, expected.stdout, expected.stderr) != (73, b'', b''):
        raise RuntimeError(f'invalid native oracle: {expected}')
    built = run(COMPILER, 'build', asm, '--target', 'zx', '-o', image)
    if built.returncode:
        if built.returncode < 0 or image.exists() or b'test.asm:' not in built.stderr:
            raise RuntimeError(f'unexpected compiler failure: {built}')
        return built.stderr.decode(errors='replace').strip().replace(str(folder) + '/', '')
    asm.unlink()
    check(READER, image)
    actual = run(RUNNER, image)
    if (actual.returncode, actual.stdout, actual.stderr) != (expected.returncode,
                                                            expected.stdout, expected.stderr):
        return f'native 73, saved ZX {actual.returncode} {actual.stdout[:100]!r} {actual.stderr[:200]!r}'
    return None


def main():
    tests = dict(cases())
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--case', choices=tests)
    parser.add_argument('--source', action='store_true')
    args = parser.parse_args()
    if args.source:
        if not args.case:
            parser.error('--source requires --case')
        print(tests[args.case], end='')
        return
    selected = [args.case] if args.case else tests
    failures = Counter()
    for name in selected:
        with tempfile.TemporaryDirectory(prefix='x86-atomic-') as tmp:
            error = compare(Path(tmp), tests[name])
        if error:
            reason = error.partition('expanded line ')[2].partition(': ')[2].partition(': ')[0]
            failures[reason or 'result mismatch'] += 1
            print(name, error, flush=True)
    count = sum(failures.values())
    print(f'{len(selected) - count}/{len(selected)} saved ZX matches, {count} failures')
    for reason, number in failures.items():
        print(number, reason)
    if failures:
        raise SystemExit(1)


if __name__ == '__main__':
    main()
