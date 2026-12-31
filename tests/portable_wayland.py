"""Voyager Wayland raw I/O against a private Unix peer and headless Weston."""
import array
from contextlib import contextmanager
import mmap
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time

from nasm_link import SDK, check
from nasm_voyager_linux import build_api, lower
from portable_files import call
from voyager_syscalls import ROOT


def driver(path, checked, weston):
    code = f'''%include "syscall.inc"
extern wl_send_raw, wl_recv_more, ipc_create_memfd
global main
section .rodata
addr: dw 1
    db "{path}",0
name: db "pixel-pool",0
regular: db "ordinary",0
create_pool: dd 4,0x100000,11,4096
sync_request: dd 1,0xC0000,2
commit: dd 7,0x80006
section .bss
wl: resb 96
buf: resb 4096
section .text
main:
    push rbx
    push r12
    push r13
    mov ebx,1
'''
    code += call(41, 1, 1, 0, 3) + call(42, 3, '@addr', len(bytes(path))+3, 0)
    code += '''mov dword [rel wl],3
    lea rax,[rel buf]
    mov [rel wl+64],rax
'''

    def send(label, size, fd, expected=0):
        return f'''mov edi,3
    lea rsi,[rel {label}]
    mov edx,{size}
    mov ecx,{fd}
    call wl_send_raw
    cmp rax,{expected}
    jne failed
'''

    if weston:
        code += send('sync_request', 12, -1)
        code += '''mov ebx,2
.more:
    lea rdi,[rel wl]
    call wl_recv_more
    test rax,rax
    jle failed
    cmp dword [rel wl+76],12
    jb .more
    cmp dword [rel buf],2
    jne failed
    cmp dword [rel buf+4],0xC0000
    jne failed
'''
    else:
        if checked:
            code += call(257, -100, '@regular', 0, 4)
            for fd in (0, 3, 4, 63):
                code += send('create_pool', 16, fd, -1)
            code += call(3, 4, 0, 0, 0) + call(47, 3, -1, 64, -14)
        code += '''mov ebx,3
    lea rdi,[rel name]
    mov esi,4096
    call ipc_create_memfd
    cmp rax,4
    jne failed
    mov eax,9
    xor edi,edi
    mov esi,4096
    mov edx,3
    mov r10d,1
    mov r8d,4
    xor r9d,r9d
    syscall
    cmp rax,-4096
    jae failed
    mov r12,rax
    mov dword [r12],0xff0055aa
'''
        code += send('create_pool', 16, 4) + call(3, 4, 0, 0, 0)
        if checked:
            code += send('create_pool', 16, 4, -1)
        code += '''mov ebx,4
    lea rdi,[rel wl]
    call wl_recv_more
    cmp rax,1
    jne failed
    cmp byte [rel buf],65
    jne failed
    cmp dword [r12+4],0x12345678
    jne failed
    mov dword [r12+4092],0x77665544
'''
        code += call(11, 'r12', 4096, 0, 0) + send('commit', 8, -1)
        code += call(319, '@name', 0, 0, 4) + call(3, 4, 0, 0, 0)
    code += call(3, 3, 0, 0, 0)
    return code + 'xor ebx,ebx\nfailed: mov eax,ebx\npop r13\npop r12\npop rbx\nret\n'


def programs(work, path, weston):
    # Export the two existing internal routines from the unmodified translation unit.
    wayland = (ROOT / 'src/render/wayland.asm').read_bytes() + b'\nglobal wl_send_raw, wl_recv_more\n'
    units = ['src/sys.asm', 'src/sys/ipc.asm', 'src/mem.asm', 'src/util.asm']
    files = {'driver.asm': driver(path, False, weston).encode(), 'wayland.asm': wayland}
    objects = []
    for name in [*files, *units]:
        obj = work / (Path(name).stem + '.o')
        path_in = ROOT/name
        if name in files:
            path_in = work/name
            if name == 'wayland.asm':
                path_in.write_text(f'%include "{ROOT}/src/render/wayland.asm"\nglobal wl_send_raw, wl_recv_more\n')
            else:
                path_in.write_bytes(files[name])
        check('nasm', '-felf64', '-I'+str(ROOT/'include')+'/', '-o', obj, path_in)
        objects.append(obj)
    ref, source, native, image = [work / n for n in ('ref', 'client.c', 'native', 'client.zx')]
    check('cc', '-no-pie', '-Wl,-z,noexecstack', *objects, '-o', ref)
    files['driver.asm'] = driver(path, True, weston).encode()
    files.update({name: (ROOT/name).read_bytes() for name in units})
    error = lower(build_api(work), ROOT, files, source)
    assert not error, error
    check('cc', '-std=c99', '-pedantic-errors', source, '-lm', '-o', native)
    check(SDK/'build/ziran-compile', 'build', source, '--target', 'zx', '-o', image)
    check(SDK/'spec/zx-spec/build/zx01-check', image)
    return [[ref], [native], [SDK/'build/ziran-run', image]]


def exchange(conn):
    conn.settimeout(5)
    data, control, flags, _ = conn.recvmsg(16, socket.CMSG_SPACE(4))
    assert len(control) == 1 and control[0][:2] == (socket.SOL_SOCKET, socket.SCM_RIGHTS)
    fds = array.array('i', control[0][2])
    try:
        assert not flags and len(fds) == 1
        assert data == bytes.fromhex('04000000 00001000 0b000000 00100000')
        assert os.fstat(fds[0]).st_size == 4096
        with mmap.mmap(fds[0], 4096) as pixels:
            assert pixels[:4] == bytes.fromhex('aa5500ff')
            pixels[4:8] = bytes.fromhex('78563412')
            # Like wl_keyboard.keymap, Voyager only closes this incoming right.
            keymap = os.memfd_create('keymap')
            try:
                conn.sendmsg([b'A'], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array('i', [keymap]))])
            finally:
                os.close(keymap)
            assert conn.recv(8, socket.MSG_WAITALL) == bytes.fromhex('07000000 06000800')
            assert pixels[-4:] == bytes.fromhex('44556677')
            assert conn.recv(1) == b''
    finally:
        for fd in fds:
            os.close(fd)


@contextmanager
def compositor(work, env):
    path = work/'wayland-private'
    cmd = ['weston', '--backend=headless', '--renderer=pixman', '--shell=kiosk-shell.so',
           '--width=96', '--height=96', '--no-config', '--socket='+path.name, '--log='+str(work/'weston.log')]
    with subprocess.Popen(cmd, cwd=work, env=env) as server:
        try:
            for _ in range(100):
                if path.is_socket():
                    break
                assert server.poll() is None, (work/'weston.log').read_text()[-600:]
                time.sleep(.05)
            assert path.is_socket()
            yield path
        finally:
            server.terminate()
            server.wait(timeout=5)


def main(work):
    env = dict(os.environ, HOME=str(work), XDG_RUNTIME_DIR=str(work), HARMONY_DESKTOP_RECOVERY='0', ZIRAN_ROOT=str(SDK))
    for key in ('DISPLAY', 'WAYLAND_DISPLAY', 'WAYLAND_SOCKET', 'XAUTHORITY', 'DBUS_SESSION_BUS_ADDRESS'):
        env.pop(key, None)
    (work/'ordinary').write_bytes(b'private')
    with socket.socket(socket.AF_UNIX) as listener:
        path = work/'peer'
        listener.bind(str(path))
        listener.listen()
        listener.settimeout(5)
        for cmd in programs(work, path, False):
            with subprocess.Popen(cmd, cwd=work, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as child:
                try:
                    with listener.accept()[0] as conn:
                        exchange(conn)
                    out, err = child.communicate(timeout=5)
                    assert (child.returncode, out, err) == (0, b'', b''), (cmd[0], child.returncode, err[:400])
                finally:
                    if child.poll() is None:
                        child.kill()
            print(cmd[0].name, 'SCM_RIGHTS, shared pixels and descriptor lifetime passed', flush=True)
    with compositor(work, env) as path:
        for cmd in programs(work, path, True):
            result = subprocess.run(cmd, cwd=work, env=env, timeout=10, capture_output=True)
            assert not result.returncode and not result.stderr, (cmd[0], result.returncode, result.stderr[:400])
            print(cmd[0].name, 'headless Weston wl_display.sync passed', flush=True)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='wayland-') as folder:
        main(Path(folder))
