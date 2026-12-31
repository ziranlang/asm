"""Read temporary local HTML via Linux, generated C99 and verified saved ZX."""
import argparse
from pathlib import Path
import struct
import tempfile

from nasm_link import SDK, check, run
from nasm_voyager_linux import build_api, lower

HERE = Path(__file__).resolve().parent


def call(nr, arg, ptr, count, expected):
    def load(reg, value):
        if isinstance(value, str) and value.startswith('@'):
            return f'lea {reg}, [rel {value[1:]}]'
        return f'mov {reg}, {value}'
    lines = [f'mov eax, {nr}', load('rdi', arg), load('rsi', ptr), load('rdx', count),
             'syscall', f'cmp rax, {expected}', 'jne failed']
    return '\n'.join(lines) + '\n'


def fixture(root, path, restricted):
    source = (root / 'src/sys.asm').read_text()
    read_full = source[source.index('\nsys_read_full:'):source.index('\nsys_now_us:')]
    def name(p):
        return ','.join(map(str, bytes(p))) + ',0'
    text = f'''%include "syscall.inc"
global main
section .rodata
path: db {name(path)}
missing: db {name(path.with_suffix('.absent'))}
empty: db {name(path.with_suffix('.empty'))}
readonly: times 144 db 90
section .data
shortbuf: times 143 db 90
section .bss
info: resb 288
buf: resb 32768
section .text
main:
push r12
push r13
'''
    text += call(257, -100, '@missing', 0, -2) + call(4, '@missing', '@info', 0, -2)
    text += call(257, -100, '@path', 0, 3) + 'mov r12,rax\n'
    text += call(257, -100, '@path', 524288, 4) + 'mov r13,rax\n'
    if restricted:
        for flags in (1, 2, 64, 512, 1024):
            text += call(257, -100, '@path', flags, -13)
        text += call(257, -100, '@missing', 65, -13)
        text += call(257, 3, '@path', 0, -9) + call(257, -100, -1, 0, -14)
        text += call(257, -100, '@readonly+143', 0, -14)
        text += call(0, 'r12', '@readonly', 1, -14) + call(0, 'r12', '@shortbuf', 144, -14)
        text += call(0, 'r12', '@shortbuf', 4294967297, -14)
        text += call(5, 'r12', '@shortbuf', 0, -14) + call(4, '@path', '@readonly', 0, -14)
        text += call(8, 'r12', 9007199254740992, 0, -75)
        text += call(3, 66, 0, 0, -9) + call(8, 'r12', 0, 1, 0)
        text += call(1, 1, '@shortbuf', 143, 143)
    text += call(4, '@path', '@info', 0, 0) + call(5, 'r12', '@info+144', 0, 0)
    text += call(1, 1, '@info', 288, 288)
    text += call(8, 'r12', -1, 0, -22) + call(8, 'r12', 0, 23, -22)
    text += call(8, 'r12', 0, 2, '[rel info+48]') + call(0, 'r12', '@buf', 1, 0)
    text += '''mov rax,[rel info+48]
sub rax,3
mov r9,rax
'''
    text += call(8, 'r12', -3, 2, 'r9') + call(0, 'r12', '@buf', 8, 3)
    text += call(1, 1, '@buf', 3, 3) + call(8, 'r13', 0, 1, 0)
    text += call(8, 'r12', 0, 0, 0) + call(0, 'r12', 0, 0, 0)
    text += '''mov rdi,r12
lea rsi,[rel buf]
mov rdx,[rel info+192]
call sys_read_full
cmp rax,[rel info+48]
jne failed
'''
    text += call(1, 1, '@buf', '[rel info+48]', '[rel info+48]')
    text += call(3, 'r12', 0, 0, 0) + call(3, 'r12', 0, 0, -9)
    text += call(0, 'r12', '@buf', 1, -9) + call(5, 'r12', '@info', 0, -9)
    text += call(257, -100, '@empty', 0, 3) + call(8, 3, 0, 2, 0)
    text += call(0, 3, '@buf', 1, 0) + call(3, 3, 0, 0, 0) + call(3, 'r13', 0, 0, 0)
    return text + '''xor eax,eax
jmp done
failed: mov eax,1
done: pop r13
pop r12
ret
''' + read_full


def standalone(source, work):
    emit = work / 'emit'
    check('cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-pedantic', HERE / 'portable_files.c',
          HERE.parent.parent / 'elf/ziran_elf.c', '-lm', '-o', emit)
    helper = run(emit)
    assert not helper.returncode and helper.stdout
    code = source.read_text()
    start = 'static unsigned long long console_io('
    dispatch = 'r0=console_io(stack,(unsigned)r0,(unsigned)r7,r6,r2);'
    assert 'guest_files(' not in code and code.count(start) == 1 and dispatch in code
    code = code.replace(start, helper.stdout.decode() + start)
    source.write_text(code.replace(dispatch, 'if(r0==257||r0==3||r0==4||r0==5||r0==8||'
                                   '(r0==0&&(unsigned)r7>=3))r0=guest_files(stack,(unsigned)r0,'
                                   'r7,r6,r2,r10);else ' + dispatch))


def verify(command, path, data, restricted):
    # Leave fd 3 occupied by an inherited temporary file. The guest must
    # still receive 3 for its own first open and read from the right file.
    if restricted:
        with path.with_suffix('.empty').open('rb') as inherited:
            result = run(*command, pass_fds=(inherited.fileno(),))
    else:
        result = run(*command)
    assert not result.returncode and not result.stderr, (command[0], result.returncode,
                                                         len(result.stdout), result.stderr[:400])
    output = result.stdout
    if restricted:
        assert output[:143] == b'Z' * 143
        output = output[143:]
    assert output[:144] == output[144:288] and output[288:] == data[-3:] + data
    s = path.stat()
    fields = struct.unpack('<QQQIIIIQqqq6q3Q', output[:144])
    assert fields[:11] == (s.st_dev, s.st_ino, s.st_nlink, s.st_mode, s.st_uid, s.st_gid,
                           0, s.st_rdev, len(data), s.st_blksize, s.st_blocks), fields
    assert fields[-3:] == (0, 0, 0)
    for i, stamp in [(13, s.st_mtime_ns), (15, s.st_ctime_ns)]:
        assert 0 <= fields[i+1] < 10**9 and abs(fields[i]*10**9 + fields[i+1] - stamp) < 1000
    assert path.read_bytes() == data and not path.with_suffix('.absent').exists()
    print(command[0].name, len(data), 'bytes, stat, offsets, close and descriptor reuse passed')


def main(args, work):
    root = args.voyager.resolve()
    api = build_api(work)
    path = work / 'local λ.html'
    data = '<html>λ'.encode() + bytes(range(256))*70 + b'</html>'
    path.write_bytes(data)
    path.with_suffix('.empty').touch()
    asm, obj, ref = work / 'input.asm', work / 'input.o', work / 'reference'
    asm.write_text(fixture(root, path, False))
    check('nasm', '-felf64', '-I' + str(root / 'include') + '/', asm, '-o', obj)
    check('cc', '-no-pie', '-Wl,-z,noexecstack', obj, '-o', ref)
    verify([ref], path, data, False)
    source, native, image = work / 'files.c', work / 'native', work / 'files.zx'
    error = lower(api, root, {'input.asm': fixture(root, path, True).encode()}, source)
    assert not error, error
    if args.standalone:
        standalone(source, work)
    check('cc', '-std=c99', '-D_POSIX_C_SOURCE=200809L', '-O2', source, '-o', native)
    verify([native], path, data, True)
    compiler = SDK / 'build/ziran-compile'
    verify([compiler, 'run', source], path, data, True)
    check(compiler, 'build', source, '--target', 'zx', '-o', image)
    check(SDK / 'spec/zx-spec/build/zx01-check', image)
    verify([SDK / 'build/ziran-run', image], path, data, True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('voyager', type=Path, nargs='?', default=SDK.parents[1] / 'kryon/voyager')
    parser.add_argument('--standalone', action='store_true', help='Run before shared dispatch is wired')
    with tempfile.TemporaryDirectory(prefix='portable-files-') as folder:
        main(parser.parse_args(), Path(folder))
