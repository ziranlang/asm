"""Verify legacy XMM operations against native AES-NI/PCLMUL, C99 and saved ZX."""
from pathlib import Path
import tempfile

from portable_memory import MODULE, check, run, COMPILER, READER, RUNNER

# Bytes are in memory order. The first row is the FIPS 197 AES-128 first
# round. Remaining answers were recorded with the matching x86 instructions.
BINARY = {
    'aesenc xmm0,{}': '89d810e8855ace682d1843d8cb128fe4',
    'aesenclast xmm0,{}': 'b5f99471dbcf93fe17d6cfa06c61a619',
    'aeskeygenassist xmm0,{},1': 'b579402d78402db5f66238bb6338bbf6',
    'pclmulqdq xmm0,{},0': '00606db0350ba9523d5c90cc0837542e',
    'pclmulqdq xmm0,{},1': '000b5334cf18ed2f3d37ae48f2241053',
    'pclmulqdq xmm0,{},16': '00a02db1354869513d9ed0cf0876942f',
    'pclmulqdq xmm0,{},17': '00cd1333cf592d2e3df3ee4df267d050',
    'pclmulqdq xmm0,{},255': '00cd1333cf592d2e3df3ee4df267d050',
}
ALIAS = {
    'aeskeygenassist xmm0,xmm0,0x36': '0953d05165d05109ba70e18c46e18cba',
    'aesenc xmm0,xmm0': '5f62442517a5dce2772e9b99dd6919ea',
    'aesenclast xmm0,xmm0': '6343c0bc493081744de017e17a1a3017',
    'pclmulqdq xmm0,xmm0,1': '000008190024083d001008090034082d',
}
BAD = ('aesenc xmm0,ymm1', 'aesenc xmm0,qword [rsp]', 'aesenclast [rsp],xmm0',
       'aeskeygenassist xmm0,xmm1', 'aeskeygenassist xmm0,xmm1,main',
       'pclmulqdq xmm0,xmm1,256', 'pclmulqdq xmm0,xmm1,ecx')
HEADER = 'bits 64\nsection .text\nglobal main\nmain:\n'


def program(op, answer):
    data = bytes.fromhex(answer)
    lo, hi = (int.from_bytes(data[i:i + 8], 'little') for i in (0, 8))
    return (HEADER + f'''    lea rdi,[rel inputs]
    movdqu xmm0,[rdi]
    movdqu xmm1,[rdi+16]
    stc
    {op}
    jnc fail
    movdqu [rsp-16],xmm0
    mov rax,{lo:#x}
    cmp [rsp-16],rax
    jne fail
    mov rax,{hi:#x}
    cmp [rsp-8],rax
    jne fail
    mov eax,73
    ret
fail:
    mov eax,1
    ret
section .rodata
align 16
inputs: dq 0x7060504030201000,0xf0e0d0c0b0a09080
        dq 0xfa72afd2fd74aad6,0xfe76abd6f178a6da
''').encode()


def test(lower, work):
    asm, obj, native, src, host, image = (work / name for name in
        ('input.asm', 'input.o', 'native', 'main.c', 'host', 'main.zx'))
    cases = {op.format(source): value for op, value in BINARY.items()
             for source in ('xmm1', '[rdi+16]')}
    cases.update(ALIAS)
    for op, answer in cases.items():
        asm.write_bytes(program(op, answer))
        check('nasm', '-Werror', '-felf64', asm, '-o', obj)
        check('cc', '-no-pie', '-Wl,-z,noexecstack', obj, '-o', native)
        src.write_bytes(check(lower, 'intel', input=asm.read_bytes()))
        check('cc', '-std=c99', '-pedantic-errors', src, '-o', host)
        check(COMPILER, 'build', src, '--target', 'zx', '-o', image)
        check(READER, image)
        for result in (run(native), run(host), run(RUNNER, image)):
            assert (result.returncode, result.stdout, result.stderr) == (73, b'', b''), (op, result)
    for op in BAD:
        result = run(lower, 'intel', input=(HEADER + op + '\nret\n').encode())
        assert result.returncode == 1 and not result.stdout, (op, result)
    print(f'{len(cases)} full XMM results matched native, C99 and ZX. {len(BAD)} invalid forms rejected.')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as folder:
        work = Path(folder)
        lower = work / 'lower'
        check('cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-pedantic',
              MODULE / 'tests/portable_memory.c', MODULE / 'ziran_asm.c',
              MODULE / '../elf/ziran_elf.c', '-lm', '-o', lower)
        test(lower, work)
