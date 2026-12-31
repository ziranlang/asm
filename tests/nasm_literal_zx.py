"""Exercise Voyager's literal data through saved ZX images and both NASM APIs.

Run python3 -B tests/nasm_literal_zx.py [path/to/kryon/voyager].
Only the test handlers execute. The extracted JIT bytes are read as data.
"""
import ctypes as C
from pathlib import Path
import re
import signal
import sys
import tempfile

from nasm_link import SDK, check, compare, files, lower, run
from nasm_voyager_linux import build_api


def dispatch(js):
    source = (js / 'wasm.asm').read_text()
    table = source[source.index('\n.wasm_op_table:'):]
    # Assign a distinct byte to each handler. Check each dispatch against its
    # expected byte so even a permutation of two opcodes fails the test.
    ids, expected = {}, []
    for count, label in re.findall(r'(?:times\s+(\d+)\s+)?dd\s+(\.op_\w+)\s*-\s*\.wasm_op_table', table):
        expected.extend([ids.setdefault(label, len(ids))] * int(count or 1))
    assert len(expected) == 256 and 1 < len(ids) <= 256
    handlers = ''.join(f'{label}: mov eax, {i}\njmp .check\n' for label, i in ids.items())
    return '''global main
main:
    xor edx, edx
.next:
    mov eax, edx
    lea rcx, [rel .wasm_op_table]
    movsxd rax, dword [rcx + rax * 4]
    add rax, rcx
    jmp rax
.check:
    lea rcx, [rel expected]
    cmp al, byte [rcx + rdx]
    jne .bad
    inc edx
    cmp edx, 256
    jb .next
    mov eax, 42
    ret
.bad:
    mov eax, 1
    ret
''' + handlers + 'align 4\n' + table + '\nsection .rodata\nexpected: db ' + ','.join(map(str, expected)) + '\n'


def byte_units(js):
    jit = (js / 'wasm_jit.asm').read_text()
    strings = (js / 'es_std.asm').read_text()
    return ['''global main
extern read_keys
main:
    call read_keys
    cmp eax, 9
    jne .bad
    lea rsi, [rel .setcc_tbl]
    movzx eax, byte [rsi + rax]
    ret
.bad:
    xor eax, eax
    ret
''' + jit[jit.index('\n.setcc_tbl:'):jit.index('\n.op_f32_eq:')], '''global read_keys
read_keys:
    lea rdx, [rel s_pv_key_es]
    movzx eax, byte [rdx + 2]
    lea rdx, [rel s_dunder_err_es]
    movzx ecx, byte [rdx + 2]
    sub eax, ecx
    sub eax, 8
    ret
''' + strings[strings.index('\ns_pv_key_es:'):strings.index('\nes_exec_hobj_ext:')]]


def single(work, source, reject=None):
    api = C.CDLL(str(work / 'asm.so')).ziran_asm_lower_x86_64
    api.argtypes = [C.c_char_p, C.c_size_t, C.c_int, C.POINTER(C.c_void_p), C.c_char_p, C.c_size_t]
    raw = source.encode()
    program, error = C.c_void_p(), C.create_string_buffer(512)
    ok = api(raw, len(raw), 1, C.byref(program), error, len(error))
    if reject:
        assert not ok and not program.value and reject in error.value, error.value
        return
    assert ok and program.value and not error.value, error.value
    try:
        (work / 'single.c').write_bytes(C.string_at(program))
    finally:
        C.CDLL(None).free(program)
    image = work / 'single.zx'
    check(SDK / 'build/ziran-compile', 'build', work / 'single.c', '--target', 'zx', '-o', image)
    check(SDK / 'spec/zx-spec/build/zx01-check', image)
    return run(SDK / 'build/ziran-run', image)


def main(work, js):
    api = build_api(work)
    table = dispatch(js)
    compare(api, work, 'Voyager Wasm dispatch', [table], 42)
    result = single(work, table)
    assert (result.returncode, result.stdout, result.stderr) == (42, b'', b''), result
    # '__v'[2] - '__err'[2] - 8 selects the last byte of the JIT table.
    compare(api, work, 'Voyager strings and JIT data', byte_units(js), 0x93)
    prefix = 'global main\nmain:\nlea rax, [rel .pool]\n'
    for code, reason in [('jmp .pool\n.pool: db 1', b'branch into'),
                         ('.pool: db 1', b'unsafe NASM literal'),
                         ('ret\n.pool: db 256', b'invalid or ambiguous'),
                         ('ret\nalign 4\n.pool: dd .pool - .pool', b'invalid or ambiguous')]:
        text = prefix + code + '\n'
        lower(api, files(work, [text]), reason)
        single(work, text, reason)
    print('Both NASM APIs rejected direct branches, fallthrough and malformed data')
    # Run only the verified ZX image for invalid guest operations.
    for body in ['jmp rax', 'mov byte [rax], 1\nret', 'movzx eax, byte [rax + 1]\nret']:
        result = single(work, prefix + body + '\n.pool: db 0\n')
        assert result.returncode == -signal.SIGABRT and not result.stdout, result
    print('ZX trapped indirect literal dispatch, write and out-of-bounds read')


if __name__ == '__main__':
    root = Path(sys.argv[1]) if len(sys.argv) > 1 else SDK.parents[1] / 'kryon/voyager'
    with tempfile.TemporaryDirectory(prefix='nasm-literal-zx-') as folder:
        main(Path(folder), root / 'src/js')
