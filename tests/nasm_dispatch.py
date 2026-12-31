"""Exercise linked NASM calls, aliased code addresses and bad destinations."""
from pathlib import Path
import resource
import signal
import tempfile

from nasm_link import SDK, check, compare, files, lower, run
from nasm_voyager_linux import build_api


def targets(count):
    # Put the aliases in the reverse order in the data table, so symbol
    # numbers and instruction addresses have different orderings.
    pointers = ','.join(f'alias_{i}' for i in reversed(range(count)))
    handler = ''.join(f'handler_{i}:\nalias_{i}: add eax, {i + 1}\nret\n'
                      for i in range(count))
    imports = ''.join(f'extern alias_{i},handler_{i}\n' for i in range(count))
    exports = ''.join(f'global alias_{i},handler_{i}\n' for i in range(count))
    # Every target must work, including the first, middle and last entries.
    # Compare each intermediate result so a permutation cannot go unnoticed.
    calls = ''.join(f'''    mov r11,[rel ptrs+{8*i}]
    call r11
    cmp eax,{count-i}
    jne fail
    call handler_{count-i-1}
    cmp eax,{2*(count-i)}
    jne fail
    xor eax,eax
''' for i in range(count))
    caller = imports + f'''global main
section .rodata
ptrs: dq {pointers}
section .text
main:
    sub rsp,8
    xor eax,eax
{calls}    mov eax,43
    add rsp,8
    ret
fail:
    xor eax,eax
    add rsp,8
    ret
'''
    return [caller, exports + 'section .text\n' + handler]


def main(work):
    api = build_api(work)
    compare(api, work, 'aliased indirect targets and return sites', targets(257), 43)
    # All low bits describe a valid target. Truncating the dispatch word
    # would incorrectly allow the jump or return to succeed.
    for body in ['lea rax,[rel dest]\nbts rax,32\njmp rax\ndest: ret',
                 'call callee\nret\ncallee: bts qword [rsp],32\nret',
                 'mov rsp,3\ncall callee\nret\ncallee: ret',
                 'mov rsp,0x100000008\ncall callee\nret\ncallee: ret']:
        text = 'global main\nsection .text\nmain:\n' + body + '\n'
        src = work / 'trap.c'
        src.write_bytes(lower(api, files(work, [text])))
        image = work / 'trap.zx'
        check(SDK / 'build/ziran-compile', 'build', src, '--target', 'zx', '-o', image)
        check(SDK / 'spec/zx-spec/build/zx01-check', image)
        src.unlink()
        result = run(SDK / 'build/ziran-run', image)
        assert result.returncode == -signal.SIGABRT and not result.stdout, (body, result)
    print('High-bit jumps, forged returns and both invalid call stacks trapped')


if __name__ == '__main__':
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    with tempfile.TemporaryDirectory(prefix='nasm-dispatch-') as temp:
        main(Path(temp))
