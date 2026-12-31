"""Check independent NASM object sections, relocations and literal pool growth."""
from pathlib import Path
import tempfile

from nasm_link import compare, files, lower
from nasm_voyager_linux import build_api


def fixture(n):
    # The repeat pass checks that the private BSS slots retain distinct state.
    # Each .data pointer also refers to the local, identically spelled .rodata.
    calls = ''.join(f'call step_{i}\n' for i in range(n))
    imports = ''.join(f'extern step_{i}\n' for i in range(n))
    caller = (imports + 'section .text\nglobal main\nmain:\nsub rsp,8\nxor eax,eax\n'
              + calls + calls + 'add rsp,8\nret\n')
    providers = [f'''section .data align=16
ptr: dq constant
section .rodata
constant: dd {i + 1}
section .bss align=32
slot: resd 1
section .text
global step_{i}
step_{i}:
    mov rcx,[rel ptr]
    mov edx,[rcx]
    add dword [rel slot],edx
    add eax,[rel slot]
    movzx edx,byte [rel .literal]
    add eax,edx
    ret
.literal: db {i + 2}
''' for i in range(n)]
    return [caller, *providers], sum(3 * (i + 1) + 2 * (i + 2) for i in range(n)) & 255


def main(work):
    api = build_api(work)
    units, expected = fixture(64)
    compare(api, work, '257 linked sections', units, expected)
    bad = units[:-1] + [units[-1].replace('movzx edx,byte [rel .literal]', 'jmp .literal')]
    lower(api, files(work, bad), b'branch into NASM literal pool')
    lower(api, files(work, units + ['section .text\nmain: ret\nglobal main\n']), b'duplicate global')
    print('Late literal branch and duplicate global rejected')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='nasm-sections-') as tmp:
        main(Path(tmp))
