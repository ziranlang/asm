"""Exercise Voyager's HTTP client connection on an isolated IPv4 loopback port."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import socket
import tempfile

from nasm_voyager_linux import build_api, lower
from portable import COMPILER, READER, ROOT, RUNNER
from portable_memory import check

REQUEST = b'GET /local HTTP/1.0\r\nHost: 127.0.0.1\r\n\r\n'
RESPONSE = b'HTTP/1.0 200 OK\r\nContent-Length: 5\r\n\r\nZX\x00\xff!'


def serve(listener):
    conn, _ = listener.accept()
    with conn:
        conn.settimeout(5)
        data = b''
        while len(data) < len(REQUEST):
            part = conn.recv(1024)
            assert part, data
            data += part
        assert data == REQUEST, data
        conn.sendall(RESPONSE)


def client(root, port, refused, timeout):
    http = (root / 'src/net/http.asm').read_text()
    start = http.index('http_connect_tcp:\n')
    end = http.index('\n; ----', start)
    return f'''bits 64
%include "syscall.inc"
extern sys_socket, sys_connect, sys_setsockopt, sys_fcntl, sys_poll, sys_close
extern sys_write_all, sys_read_full
global main
section .data
g_timeout_ms: dd {timeout}
section .rodata
request: db {','.join(map(str, REQUEST))}
section .bss
response: resb {len(RESPONSE)}
section .text
{http[start:end]}
main:
    push rbx
    mov edi, 0x0100007f
    mov esi, {refused}
    call http_connect_tcp
    cmp eax, -1
    jne .fail
    mov edi, 0x0100007f
    mov esi, {port}
    call http_connect_tcp
    test eax, eax
    js .fail
    mov ebx, eax
    mov edi, ebx
    mov esi, F_GETFL
    xor edx, edx
    call sys_fcntl
    cmp eax, 2
    jne .fail
    mov edi, ebx
    lea rsi, [rel request]
    mov edx, {len(REQUEST)}
    call sys_write_all
    cmp eax, {len(REQUEST)}
    jne .fail
    mov edi, ebx
    lea rsi, [rel response]
    mov edx, {len(RESPONSE)}
    call sys_read_full
    cmp eax, {len(RESPONSE)}
    jne .fail
    mov edi, ebx
    call sys_close
    test eax, eax
    jnz .fail
    mov edi, 1
    lea rsi, [rel response]
    mov edx, {len(RESPONSE)}
    call sys_write_all
    xor eax, eax
    pop rbx
    ret
.fail:
    mov eax, 1
    pop rbx
    ret
'''.encode()


# Guest-only checks. No malformed endpoint reaches a host connection.
INVALID = b'''bits 64
global main
section .rodata
peer: db 10,0,0,80,127,0,0,1,0,0,0,0,0,0,0,0
section .text
main:
    mov edi, 2
    mov esi, 1
    mov edx, 17
    mov eax, 41
    syscall
    cmp rax, -93
    jne .fail
    mov edx, 6
    mov eax, 41
    syscall
    test rax, rax
    js .fail
    mov edi, eax
    lea rsi, [rel peer]
    mov edx, 15
    mov eax, 42
    syscall
    cmp rax, -22
    jne .fail
    mov edx, 16
    mov eax, 42
    syscall
    cmp rax, -97
    jne .fail
    inc rsi
    mov eax, 42
    syscall
    cmp rax, -14
    jne .fail
    mov esi, 6
    mov edx, 1
    mov r10, -1
    mov r8d, 4
    mov eax, 54
    syscall
    cmp rax, -14
    jne .fail
    lea r10, [rel peer]
    mov eax, 54
    syscall
    test rax, rax
    jnz .fail
    mov esi, 4
    mov edx, 1024
    mov eax, 72
    syscall
    cmp rax, -22
    jne .fail
    mov edx, 2050
    mov eax, 72
    syscall
    test rax, rax
    jnz .fail
    mov esi, 3
    mov eax, 72
    syscall
    cmp eax, 2050
    jne .fail
    mov eax, 3
    syscall
    ret
.fail:
    mov eax, 1
    ret
'''


def targets(api, root, tmp, sources, with_zx):
    c, host, image = tmp / 'case.c', tmp / 'case', tmp / 'case.zx'
    error = lower(api, root, sources, c)
    assert not error, error
    check('cc', '-std=c99', '-D_GNU_SOURCE', '-O0', c, '-lm', '-o', host)
    yield (host,)
    if with_zx:
        check(COMPILER, 'build', c, '--target', 'zx', '-o', image)
        check(READER, image)
        yield (RUNNER, image)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('voyager', nargs='?', type=Path, default=ROOT.parents[1] / 'kryon/voyager')
    parser.add_argument('--host-only', action='store_true')
    args = parser.parse_args()
    root = args.voyager.resolve()
    with tempfile.TemporaryDirectory() as folder, socket.socket() as listener, socket.socket() as refused:
        tmp = Path(folder)
        api = build_api(tmp)
        listener.bind(('127.0.0.1', 0))
        listener.listen(1)
        listener.settimeout(5)
        refused.bind(('127.0.0.1', 0))  # Reserve a port without listening.
        for cmd in targets(api, root, tmp, {'invalid.asm': INVALID}, not args.host_only):
            assert not check(*cmd)
            print(cmd[0].name, 'rejected invalid protocol, endpoints, span and flags')
        sys = root / 'src/sys.asm'
        obj, entry, ref = tmp / 'sys.o', tmp / 'main.asm', tmp / 'native'
        include = '-I' + str(root / 'include') + '/'
        check('nasm', '-felf64', include, sys, '-o', obj)
        for timeout in (0, 3000):
            src = client(root, listener.getsockname()[1], refused.getsockname()[1], timeout)
            entry.write_bytes(src)
            check('nasm', '-felf64', include, entry, '-o', tmp / 'main.o')
            check('cc', '-no-pie', '-Wl,-z,noexecstack', obj, tmp / 'main.o', '-o', ref)
            sources = {'main.asm': src, 'src/sys.asm': sys.read_bytes()}
            for cmd in [(ref,), *targets(api, root, tmp, sources, not args.host_only)]:
                with ThreadPoolExecutor(1) as pool:
                    future = pool.submit(serve, listener)
                    assert check(*cmd) == RESPONSE, cmd
                    future.result()
                print(cmd[0].name, 'refusal and HTTP passed, timeout', timeout)


if __name__ == '__main__':
    main()
