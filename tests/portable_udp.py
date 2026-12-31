"""Compare Voyager DNS over loopback using NASM, generated C99 and saved ZX."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import socket
import tempfile

from nasm_voyager_linux import build_api
from portable import ROOT, run
from portable_files import call
from portable_memory import check
from portable_tcp import targets

MAIN = b'''bits 64
global main
extern dns_resolve, sys_write_all
section .rodata
name: db "local.test",0
section .bss
ip: resd 1
section .text
main:
    sub rsp, 8
    lea rdi, [rel name]
    mov esi, 10
    lea rdx, [rel ip]
    call dns_resolve
    test rax, rax
    jnz .error
    mov edi, 1
    lea rsi, [rel ip]
    mov edx, 4
    call sys_write_all
    xor eax, eax
    add rsp, 8
    ret
.error:
    neg eax
    add rsp, 8
    ret
'''

# A UDP socket with no queued packet must report EAGAIN, then EBADF after close.
ERRORS = b'''bits 64
global main
section .text
main:
    mov edi, 2
    mov esi, 2050
    mov edx, 17
    mov eax, 41
    syscall
    test eax, eax
    js .fail
    mov edi, eax
    lea rsi, [rsp-16]
    mov edx, 16
    xor r10d, r10d
    xor r8d, r8d
    xor r9d, r9d
    mov eax, 45
    syscall
    cmp rax, -11
    jne .fail
    mov eax, 3
    syscall
    mov eax, 45
    syscall
    cmp rax, -9
    jne .fail
    xor eax, eax
    ret
.fail:
    mov eax, 1
    ret
'''


def restricted():
    # Invalid buffers and endpoints must fail before any datagram is sent or read.
    text = """bits 64
global main
section .rodata
peer: db 2,0,0,53,127,0,0,1,0,0,0,0,0,0,0,0
section .text
main:
    xor r10d, r10d
    lea r8, [rel peer]
    mov r9d, 16
"""
    text += call(41, 2, 2, 6, -93)
    text += call(41, 2, 2050, 0, 3)
    text += call(44, 3, -1, 1, -14)
    text += call(44, 3, '@peer', 65508, -90)
    text += 'inc r8\n'
    text += call(44, 3, '@peer', 1, -14)
    text += 'xor r8d, r8d\nxor r9d, r9d\n'
    text += call(45, 3, '@peer', 1, -14)
    text += 'mov r10d, 1\n'
    text += call(45, 3, -1, 1, -38)
    text += call(3, 3, 0, 0, 0)
    return (text + 'xor eax,eax\nret\nfailed: mov eax,1\nret\n').encode()


def serve(sock, mode):
    for attempt in range(2 if mode == 'retry' else 1):
        packet, client = sock.recvfrom(512)
        assert client[0] == '127.0.0.1'
        assert packet[2:] == (b'\x01\x00\x00\x01' + bytes(6) +
                              b'\x05local\x04test\0\0\x01\0\x01'), packet
        txid = packet[:2]
        if mode == 'retry' and not attempt:
            txid = bytes([txid[0] ^ 1, txid[1]])
        if mode == 'nxdomain':
            reply = txid + b'\x81\x83' + packet[4:]
        else:
            reply = (txid + b'\x81\x80\0\x01\0\x01' + bytes(4) + packet[12:] +
                     b'\xc0\x0c\0\x01\0\x01\0\0\0\x1e\0\x04\x7f\0\0\xff')
            if mode == 'truncated':
                reply = reply[:-1]
        sock.sendto(reply, client)


def programs(api, root, tmp, sources):
    objects = []
    for name, data in sources.items():
        path = root / name
        if name in ('main.asm', 'fixture.asm'):
            path = tmp / name
            path.write_bytes(data)
        obj = tmp / (path.stem + '.o')
        check('nasm', '-felf64', '-I' + str(root / 'include') + '/', path, '-o', obj)
        objects.append(obj)
    native = tmp / 'native'
    check('cc', '-no-pie', '-Wl,-z,noexecstack', *objects, '-o', native)
    yield (native,)
    yield from targets(api, root, tmp, sources, True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('voyager', nargs='?', type=Path, default=ROOT.parents[1] / 'kryon/voyager')
    root = parser.parse_args().voyager.resolve()
    with tempfile.TemporaryDirectory() as folder, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        tmp = Path(folder)
        api = build_api(tmp)
        sock.bind(('127.0.0.2', 0))
        sock.settimeout(5)
        for cmd in programs(api, root, tmp, {'main.asm': ERRORS}):
            assert check(*cmd) == b''
        print('nonblocking and closed socket errors passed')
        for cmd in targets(api, root, tmp, {'restricted.asm': restricted()}, True):
            assert check(*cmd) == b''
        print('invalid spans, flags, protocol and datagram size rejected')
        # Exercise the real configuration parser. The built-in default must
        # also stay on loopback, on a different address from the fixture.
        config = tmp / 'resolv.conf'
        config.write_text('# local fixture\nnameserver 127.0.0.2\n')
        dns = (root / 'src/net/dns.asm').read_text()
        assert dns.count('"/etc/resolv.conf"') == dns.count('0x01010101') == 1
        dns = dns.replace('"/etc/resolv.conf"', f'"{config}"').replace('0x01010101', '0x0100007f')
        assert dns.count('mov word [rbx + 2], 0x3500') == 1
        dns = dns.replace('mov word [rbx + 2], 0x3500',
                          f'mov word [rbx + 2], {socket.htons(sock.getsockname()[1])}')
        sources = {'main.asm': MAIN, 'fixture.asm': dns.encode()}
        for path in ('src/sys.asm', 'src/util.asm', 'src/mem.asm'):
            sources[path] = (root / path).read_bytes()
        for cmd in programs(api, root, tmp, sources):
            for mode in ('answer', 'retry', 'nxdomain', 'truncated'):
                with ThreadPoolExecutor(1) as pool:
                    future = pool.submit(serve, sock, mode)
                    result = run(*cmd)
                    expected = (0, b'\x7f\0\0\xff') if mode in ('answer', 'retry') else (1, b'')
                    assert (result.returncode, result.stdout) == expected, (cmd, mode, result)
                    future.result()
                print(cmd[0].name, mode, 'passed')


if __name__ == '__main__':
    main()
