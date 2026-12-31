"""Check the mapping emitter and Voyager's real allocator in C99 and saved ZX."""
import argparse
from pathlib import Path
import resource
import signal
import tempfile

from nasm_link import MODULE, SDK
from nasm_voyager_linux import build_api, lower
from portable_memory import COMPILER, READER, RUNNER, check, run

MAIN = '''global main
extern mem_alloc_pages, mem_free_pages, g_mem_mmap_count, g_mem_mmap_bytes
section .text
main:
    mov edi,4097
    call mem_alloc_pages
    test rax,rax
    jz failed
    test eax,4095
    jnz failed
    mov rdi,rax
    cmp qword [rdi+4093],0
    jne failed
    mov rdx,0x4847464544434241
    mov [rdi+4093],rdx
    lea rsi,[rdi+4093]
    push rdi
    mov edi,1
    mov eax,1
    mov edx,8
    syscall
    pop rdi
    cmp rax,8
    jne failed
    mov esi,4097
    call mem_free_pages
    test eax,eax
    jnz failed
    mov edi,8192
    call mem_alloc_pages
    test rax,rax
    jz failed
    cmp qword [rax+4093],0
    jne failed
    mov rdi,rax
    mov esi,8192
    call mem_free_pages
    test eax,eax
    jnz failed
    cmp qword [rel g_mem_mmap_count],2
    jne failed
    cmp qword [rel g_mem_mmap_bytes],16384
    jne failed
    mov eax,73
    ret
failed:
    mov eax,1
    ret
'''

CHECKS = '''
#define CHECK(x) if(!(x))return __LINE__
#define MAP(n,prot) guest_mmap(0,n,prot,34,~0ULL,0)
int main(void){
 MapAddr p=MAP(8193,3),q;
 CHECK(p==4294967296ULL);
 CHECK(map_span(p,12288,1)&&!map_span(p,12289,0));
 CHECK(!map_span(p,~0ULL,1)&&!map_span(~0ULL,2,0)&&!map_span(p,0,0));
 CHECK(!map_span(32767,1,0)&&!map_span(65536,1,0)&&!map_span(2147483648ULL,1,1));
 CHECK(map_access(p+4095,8,0,0)==0);
 map_access(p+4095,8,1,0xfedcba9876543210ULL);
 CHECK(map_access(p+4096,2,0,0)==0x5432);
 map_access(p+8192,1,1,77);
 CHECK(guest_munmap(p+1,4096)==0ULL-EINVAL);
 CHECK(guest_munmap(p,0)==0ULL-EINVAL);
 CHECK(guest_munmap(p,~0ULL)==0ULL-EINVAL);
 CHECK(guest_munmap(65536,1)==0ULL-EINVAL);
 CHECK(!guest_munmap(p+4096,1)&&!guest_munmap(p+4096,1));
 CHECK(!map_span(p+4095,2,0)&&!map_span(p,12288,1));
 CHECK(map_access(p+4095,1,0,0)==16&&map_access(p+8192,1,0,0)==77);
 q=MAP(1,1);CHECK(q==p+4096&&map_access(q,8,0,0)==0);
 CHECK(map_span(p,12288,0)&&!map_span(p+4088,16,1));
 CHECK(!guest_munmap(p,12288));
 CHECK(MAP(0,3)==0ULL-EINVAL&&MAP(~0ULL,3)==0ULL-ENOMEM);
 CHECK(MAP(1,7)==0ULL-EINVAL&&MAP(1,4)==0ULL-EINVAL);
 CHECK(guest_mmap(p,4096,3,50,~0ULL,0)==0ULL-EINVAL);
 CHECK(guest_mmap(0,4096,3,34,~0ULL,1)==0ULL-EINVAL);
 CHECK(guest_mmap(0,4096,3,2,0,0)==0ULL-EINVAL);
 CHECK(MAP(4096,0)==p&&!map_span(p,1,0)&&!map_span(p,1,1));
 CHECK(guest_mmap(p,4096,3,34,~0ULL,0)==p+4096);
 CHECK(!guest_munmap(p,8192));
 CHECK(MAP(1,2)==p&&map_span(p,1,1)&&!map_span(p,1,0));
 CHECK(!guest_munmap(p,1));
 CHECK(!map_span(8589934591ULL,2,1)&&!map_span(4294967295ULL,2,0));
 CHECK(guest_munmap(8589930496ULL,4097)==0ULL-EINVAL);
 CHECK(MAP(4194305,3)==p);
 map_access(p+4194303,2,1,0x1234);
 CHECK(map_access(p+4194303,2,0,0)==0x1234);
 CHECK(!guest_munmap(p,4194305));return 73;}
'''
FAULTS = {
    'unmapped': 'guest_munmap(p,1);map_access(p,1,0,0);',
    'readonly': 'map_access(p+4096,1,1,42);',
    'overrun': 'map_access(p+8191,2,0,0);',
    'vector': 'map_access(p+4088,16,1,42);',
    'none': 'map_access(guest_mmap(0,1,0,34,0,0),1,0,0);',
    'wrap': 'map_access(~0ULL,8,0,0);',
}


def verify(work, name, code, expected=73, output=b''):
    source, host, image = work / 'test.c', work / 'host', work / 'test.zx'
    source.write_text(code)
    check('cc', '-std=c99', '-pedantic-errors', source, '-lm', '-o', host)
    check(COMPILER, 'build', source, '--target', 'zx', '-o', image)
    check(READER, image)
    for cmd in ((host,), (RUNNER, image)):
        result = run(*cmd)
        assert (result.returncode, result.stdout) == (expected, output), (name, result)
    print(name, expected)


def voyager(work, root, helper, standalone):
    sys = (root / 'src/sys.asm').read_text()
    wrappers = ('%include "syscall.inc"\nsection .bss\ng_sys_syscall_count: resq 1\n'
                'section .text\nglobal sys_mmap, sys_munmap\n' +
                sys[sys.index('\nsys_mmap:'):sys.index('\nsys_mprotect:')] +
                sys[sys.index('\nsys_munmap:'):sys.index('\nsys_poll:')])
    source = work / 'voyager.c'
    error = lower(build_api(work), root, {'main.asm': MAIN.encode(),
                  'src/mem.asm': (root / 'src/mem.asm').read_bytes(),
                  'sys.asm': wrappers.encode()}, source)
    assert not error, error
    code = source.read_text()
    # Before integration, wire only the temporary generated test program.
    if standalone:
        assert 'guest_mmap(' not in code, 'Mapping dispatch already wired, omit --standalone'
        memory = 'abort();return 0;}\n'
        span = 'return 0;}\nstatic unsigned long long console_io('
        call = 'r0=console_io(stack,'
        assert code.count(memory) == code.count(span) == 1 and code.count(call) == 3
        code = helper + code.replace(memory, 'return map_access(p,span,store,val);}\n', 1)
        code = code.replace(span, span.replace('return 0;', 'return map_span(p,n,store);'))
        code = code.replace(call, 'r0=r0==9?guest_mmap(r7,r6,r2,r10,r8,r9):'
                            'r0==11?guest_munmap(r7,r6):console_io(stack,')
    verify(work, 'Voyager allocator', code, output=b'ABCDEFGH')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('voyager', type=Path, nargs='?', default=SDK.parents[1] / 'kryon/voyager')
    parser.add_argument('--standalone', action='store_true',
                        help='connect emitter to generated C before shared dispatch lands')
    args = parser.parse_args()
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    with tempfile.TemporaryDirectory(prefix='asm-mapping-') as folder:
        tmp = Path(folder)
        emit = tmp / 'emit'
        check('cc', '-std=c99', '-pedantic', '-Wall', '-Wextra', '-Werror',
              MODULE / 'tests/portable_mapping.c', MODULE / '../elf/ziran_elf.c', '-lm', '-o', emit)
        helper = check(emit).decode()
        verify(tmp, 'page checks', helper + CHECKS)
        for name, fault in FAULTS.items():
            verify(tmp, name, helper + 'int main(void){MapAddr p=guest_mmap(0,1,3,34,0,0);'
                   'guest_mmap(0,1,1,34,0,0);' + fault + 'return 0;}', -signal.SIGABRT)
        voyager(tmp, args.voyager.resolve(), helper, args.standalone)
