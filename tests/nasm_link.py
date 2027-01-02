"""Compare linked NASM objects with the same files lowered to one ZX program.

Run python3 tests/nasm_link.py [path/to/kryon/voyager] from the asm module.
"""
import ctypes as C
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

MODULE = Path(__file__).resolve().parents[1]
SDK = MODULE.parents[1]
READ = C.CFUNCTYPE(C.c_void_p, C.c_void_p, C.c_char_p, C.c_char_p,
                   C.POINTER(C.c_char_p), C.POINTER(C.c_size_t))


class Includes(C.Structure):
    _fields_ = [('context', C.c_void_p), ('path', C.c_char_p), ('read', READ)]


class Source(C.Structure):
    _fields_ = [('source', C.c_char_p), ('length', C.c_size_t), ('includes', C.POINTER(Includes))]


def run(*args, direct=False, **kwargs):
    return subprocess.run(args, capture_output=True, timeout=45,
                          env=dict(os.environ, ZIRAN_ROOT=str(SDK),
                                   ZIRAN_ASM_IR=str(int(direct))), **kwargs)


def check(*args, direct=False):
    result = run(*args, direct=direct)
    assert not result.returncode, (args, result.stderr[:1000])


def lower(api, paths, reject=None):
    buffers = []

    @READ
    def read(_, parent, name, resolved, size):
        path = Path(os.fsdecode(parent)).parent / os.fsdecode(name)
        if not path.is_file():
            return None
        data = C.create_string_buffer(path.read_bytes())
        key = os.fsencode(path)
        buffers.extend([data, key])
        resolved[0] = key
        size[0] = len(data) - 1
        return C.addressof(data)

    inputs = (Source * len(paths))()
    for i, path in enumerate(paths):
        raw = path.read_bytes()
        inputs[i] = Source(raw, len(raw), C.pointer(Includes(None, os.fsencode(path), read)))
    program = C.c_void_p()
    error = C.create_string_buffer(512)
    ok = api(inputs, len(inputs), C.byref(program), error, len(error))
    if reject is not None:
        assert not ok and not program.value and reject in error.value, (reject, error.value)
        return
    assert ok and program.value and not error.value, error.value
    try:
        return C.string_at(program)
    finally:
        C.CDLL(None).free(program)


def files(work, texts):
    paths = []
    for i, text in enumerate(texts):
        folder = work / f'unit-{i}'
        folder.mkdir(exist_ok=True)
        path = folder / 'input.asm'
        path.write_text(text)
        paths.append(path)
    return paths


def compare(api, work, name, texts, expected, stdin=b''):
    paths = files(work, texts)
    objects = []
    for path in paths:
        obj = path.with_suffix('.o')
        check('nasm', '-felf64', '-I' + str(path.parent) + '/', path, '-o', obj)
        objects.append(obj)
    ref = work / 'reference'
    check('cc', '-no-pie', '-Wl,-z,noexecstack', *objects, '-o', ref)
    native = run(ref, input=stdin)
    assert (native.returncode, native.stderr) == (expected, b''), (name, native)
    for order in (paths, paths[::-1]):
        source = work / 'program.c'
        image = work / 'program.zx'
        source.write_bytes(lower(api, order))
        for direct, inputs in ((False, [source]), (True, order)):
            image.unlink(missing_ok=True)
            check(SDK / 'build/ziran-compile', 'build', *inputs, '--target', 'zx',
                  '-o', image, direct=direct)
            check(SDK / 'spec/zx-spec/build/zx01-check', image)
            actual = run(SDK / 'build/ziran-run', image, input=stdin)
            assert (actual.returncode, actual.stdout, actual.stderr) == (
                native.returncode, native.stdout, b''), (name, direct, actual)
    print(name, 'matched NASM in both orders:', native.returncode)


def voyager(api, work, src):
    # Pull complete routines from the checkout at test time. No instruction
    # rewriting: retain the caller's private labels and its real external call.
    def routine(file, label):
        text = (src / file).read_text()
        start = text.index('\n' + label + ':') + 1
        return re.split(r'(?m)^(?=[A-Za-z_]\w*:)', text[start:], maxsplit=2)[1]

    def defines(file, names):
        text = (src / file).read_text()
        return ''.join(re.search(r'(?m)^%define\s+' + name + r'\s+.*$', text)[0] + '\n'
                       for name in names)

    x509 = 'net/x509.asm'
    oid = defines(x509, ['TLV_TAG', 'TLV_VAL_PTR', 'TLV_VAL_LEN']) + '''
extern mem_cmp
section .rodata
payload: db 9, 8, 7
item: dq 6, payload, 3
section .text
global main
main:
    lea rdi, [rel item]
    lea rsi, [rel payload]
    mov edx, 3
    jmp oid_eq
''' + routine(x509, 'oid_eq')
    memory = 'section .text\nglobal mem_cmp\n' + routine('mem.asm', 'mem_cmp')
    compare(api, work, 'Voyager x509.asm + mem.asm', [oid, memory], 1)
    gpu = 'render/webgpu.asm'
    token = defines(gpu, ['CTX_TOK', 'CTX_TOK_PTR', 'CTX_TOK_LEN', 'T_IDENT']) + '''
extern str_eq
section .rodata
keyword: db 'let'
context: times CTX_TOK db 0
    dq T_IDENT, keyword, 3
section .text
global main
main:
    push rbx
    lea rbx, [rel context]
    lea rdi, [rel keyword]
    mov esi, 3
    call tok_is_kw
    pop rbx
    ret
''' + routine(gpu, 'tok_is_kw')
    util = 'section .text\nglobal str_eq\n' + routine('util.asm', 'str_eq')
    compare(api, work, 'Voyager webgpu.asm + util.asm', [token, util], 1)


def main(work):
    library = work / 'asm.so'
    check('cc', '-std=c99', '-pedantic', '-Wall', '-Wextra', '-Werror', '-shared', '-fPIC',
          MODULE / 'ziran_asm.c', MODULE / '../elf/ziran_elf.c', '-lm', '-o', library)
    api = C.CDLL(str(library)).ziran_asm_lower_nasm
    api.argtypes = [C.POINTER(Source), C.c_size_t, C.POINTER(C.c_void_p), C.c_char_p, C.c_size_t]
    api.restype = C.c_int
    for i, path in enumerate(files(work, ['', ''])):
        (path.parent / 'defs.inc').write_text(f'''%ifndef SEEN
%define SEEN
%define VALUE {17 + i}
%macro bump 0
    jmp %%ok
    xor eax, eax
%%ok:
    add eax, VALUE
%endmacro
%endif
''')
    caller = '''%include "defs.inc"
extern calc, shared, unused
section .data
local_value: dd 2
pointer: dq shared
section .text
main:
    call helper
    call calc
    mov rcx, [rel pointer]
    add eax, [rcx]
    ret
helper:
    mov eax, [rel local_value]
    bump
    jmp .done
.done: ret
global main
'''
    provider = '''%include "defs.inc"
global calc, shared
section .data
local_value: dd 3
shared: dd 2
section .text
calc: jmp helper
helper:
    add eax, [rel local_value]
    bump
    jmp .done
.done: ret
'''
    compare(api, work, 'macro, include, local labels and data pointers', [caller, provider], 42)
    # Identical outer headers must still resolve nested includes relative to
    # each source and evaluate macros against the current unit's definitions.
    for path in files(work, ['', '']):
        (path.parent / 'shared.inc').write_text('%include "defs.inc"\n%define DELTA LOCAL\n')
    compare(api, work, 'shared header with unit-specific includes and definitions', [
        '%define LOCAL 3\n%include "shared.inc"\nglobal main\nextern addend\n'
        'main: mov eax, DELTA\nbump\ncall addend\nret\n',
        '%define LOCAL 4\n%include "shared.inc"\nglobal addend\n'
        'addend: add eax, DELTA\nbump\nret\n'], 42)
    compare(api, work, 'mutual imports', [
        'global main, inc1\nextern other\nmain: call other\nret\ninc1: inc eax\nret\n',
        'extern inc1\nglobal other\nother: mov eax, 41\njmp inc1\n'], 42)
    # Grow both indexes and the symbol array between definition and use.
    # An intervening private label must never replace the exported spelling.
    compare(api, work, 'global index growth with a private namesake', [
        'global main\nextern part0, part96\nmain: xor eax,eax\ncall part0\ncall part96\nret\n',
        'part0: mov eax,1\nret\n',
        ''.join(f'global part{i}\npart{i}: add eax,21\nret\n' for i in range(97))], 42)
    # These two symbols occupy the same bucket in the declaration index.
    compare(api, work, 'colliding declaration names', [
        'global main\nextern item15, item60\nmain: call item15\ncall item60\nret\n',
        'global item60, item15\nitem15: mov eax, 40\nret\nitem60: add eax, 2\nret\n'], 42)
    entry = 'global main\nmain: ret\n'
    export = 'global helper\nhelper: ret\n'
    use = 'extern helper\nglobal main\nmain: call helper\nret\n'
    for units, reason in [
        ([], b'invalid NASM source list'), ([entry, entry], b'duplicate global'),
        ([use, 'helper: ret'], b'unresolved extern: helper'),
        ([entry, 'global missing'], b'undefined global: missing'),
        ([entry, 'extern x\nx: ret'], b'extern defined'),
        ([entry, 'global x\nextern x'], b'conflicting global'),
        ([export, use.replace('extern helper\n', '')], b'missing extern'),
        ([entry, 'extern abc,'], b'empty NASM declaration'),
        (['main: ret'], b'global main'), ([entry, 'fall: inc eax'], b'fall through'),
        ([use, 'section .data\nglobal helper\nhelper: dd 1'], b'branch target'),
        ([entry, '%include "missing.inc"'], b'missing.inc'),
        ([entry, 'global shared\nsection .bss\nshared: resq -1'], b'input.asm'),
    ]:
        lower(api, files(work, units), reason)
    print('NASM link diagnostics passed')
    if len(sys.argv) > 1:
        voyager(api, work, Path(sys.argv[1]).resolve() / 'src')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='nasm-link-') as tmp:
        main(Path(tmp))
