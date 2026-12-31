"""Exercise rejected Unix stream calls and descriptor isolation on a private socket."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import socket
import tempfile

from nasm_link import SDK, check, run
from nasm_voyager_linux import build_api, lower
from portable_files import call


def client(path, regular):
    n = len(bytes(path)) + 3
    text = f'''global main
section .rodata
file: db "{regular}",0
absent: dw 1
    db "{path}x",0
addr: dw 1
    db "{path}",0
request: db 65,0,255,66
section .data
pollset: dd 4,1,3,1,-1,65537,66,1
buf: dd 0x55555555
section .text
main:
'''
    # Keep the file open across all socket operations. A failing syscall must
    # neither alias that file nor consume bytes from the socket.
    checks = [
        (257, -100, '@file', 0, 3), (41, 1, 2, 0, -22), (41, 1, 1, 1, -93),
        (41, 1, 1, 0, 4), (42, 3, '@addr', n, -88), (42, 66, '@addr', n, -9),
        (42, 4, '@addr', 111, -22), (42, 4, -1, n, -14), (42, 4, '@absent', n+1, -2),
        (42, 4, '@addr', n, 0), (8, 4, 0, 0, -9), (1, 3, '@request', 4, -9),
        (7, '@pollset', 65, 0, -22), (7, '@pollset', 5, 0, -14),
        (7, '@addr', 1, 0, -14), (7, '@pollset', 1, 0, 0), (7, '@pollset', 4, 0, 2),
    ]
    text += ''.join(call(*args) for args in checks)
    for index, expected in enumerate([0, 1, 0, 32]):
        text += f'cmp word [rel pollset+{index*8+6}], {expected}\njne failed\n'
    text += ''.join(call(*args) for args in [
        (1, 4, '@request', 5, -14), (1, 4, '@request', 4, 4), (7, '@pollset', 1, 3000, 1),
        (0, 4, '@buf', 5, -14), (0, 4, '@request', 4, -14), (0, 4, '@buf', 4294967297, -14),
    ])
    text += 'cmp dword [rel buf],0x55555555\njne failed\n'
    text += ''.join(call(*args) for args in [
        (0, 4, '@buf', 4, 4), (1, 1, '@buf', 4, 4), (0, 4, '@buf', 1, 0),
        (3, 4, 0, 0, 0), (3, 4, 0, 0, -9), (0, 4, '@buf', 1, -9),
        (1, 4, '@buf', 1, -9), (0, 3, '@buf', 4, 4), (1, 1, '@buf', 4, 4),
        (41, 1, 1, 0, 4), (3, 4, 0, 0, 0), (3, 3, 0, 0, 0),
    ])
    return (text + 'xor eax,eax\nret\nfailed: mov eax,1\nret\n').encode()


def serve(listener):
    conn, _ = listener.accept()
    with conn:
        conn.settimeout(5)
        assert conn.recv(4, socket.MSG_WAITALL) == b'A\0\xffB'
        conn.sendall(b'X\0\xfeY')
        conn.shutdown(socket.SHUT_WR)
        assert conn.recv(1) == b''


def main(work):
    path, regular = work / 'stream', work / 'file'
    regular.write_bytes(b'FILE')
    source, native, image = work / 'stream.c', work / 'native', work / 'stream.zx'
    error = lower(build_api(work), work, {'test.asm': client(path, regular)}, source)
    assert not error, error
    check('cc', '-std=c99', '-D_POSIX_C_SOURCE=200809L', '-O2', source, '-o', native)
    check(SDK / 'build/ziran-compile', 'build', source, '--target', 'zx', '-o', image)
    check(SDK / 'spec/zx-spec/build/zx01-check', image)
    with socket.socket(socket.AF_UNIX) as listener, ThreadPoolExecutor(1) as pool:
        listener.bind(str(path))
        listener.listen(1)
        listener.settimeout(5)
        for args in [[native], [SDK / 'build/ziran-run', image]]:
            peer = pool.submit(serve, listener)
            result = run(*args)
            assert (result.returncode, result.stdout, result.stderr) == (0, b'X\0\xfeYFILE', b''), result
            peer.result()
            assert regular.read_bytes() == b'FILE'
            print(args[0].name, 'Unix stream errors, poll, EOF, reuse and file isolation passed')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='asm-stream-') as folder:
        main(Path(folder))
