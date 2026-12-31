"""Compare actual Voyager exports and positioned storage I/O in private directories."""
from pathlib import Path
import tempfile

from nasm_link import SDK, check, run
from nasm_voyager_linux import build_api, lower

ROOT = SDK.parents[1] / 'kryon/voyager'


def units():
    # Supply a painted 2x2 framebuffer directly at the screenshot encoder boundary.
    main = (ROOT / 'src/main.asm').read_text()
    shot = main[main.index('.shot_no_som:'):main.index('; print_stats_stdout()')]
    storage = (ROOT / 'src/sys/storage.asm').read_text()
    io = storage[storage.index('\nstorage_pread_all:'):storage.index('\nmkdir_p:')]
    canvas = (ROOT / 'src/render/canvas.asm').read_text()
    canvas_info = canvas[canvas.index('\n_canvas_slot:'):canvas.index('\ncanvas_find_by_node:')]
    canvas_info += canvas[canvas.index('\ncanvas_get_info:'):canvas.index('\ncanvas_reset_all:')]
    driver = '''%include "syscall.inc"
%include "abi.inc"
extern sys_openat, sys_write_all, sys_close, sys_pwrite64, sys_pread64, sys_ftruncate
extern audio_write_wav, png_encode, mem_free_pages, pdf_export_file
global main, canvas_get_info
section .rodata
wav: db "out.wav",0
png: db "out.png",0
pdf: db "out.pdf",0
state: db "state",0
pixels: dd 0xff2200,0x11ee33,0x1122cc,0x440088
section .bss
g_state: resb BS_SIZE
g_canvases: resb MAX_CANVASES * CANVAS_SIZE
buffer: resb 17000
section .text
main:
    push rbx
    mov ebx,1
    lea rdi,[rel wav]
    mov esi,10
    mov edx,8000
    call audio_write_wav
    test rax,rax
    jnz .done
    mov ebx,2
    lea rdi,[rel g_state]
    lea rsi,[rel pdf]
    call pdf_export_file
    test rax,rax
    jnz .done
    mov ebx,3
    lea rax,[rel pixels]
    mov [rel g_state + BS_FB + FB_PIXELS],rax
    mov dword [rel g_state + BS_FB + FB_WIDTH],2
    mov dword [rel g_state + BS_FB + FB_HEIGHT],2
    mov dword [rel g_state + BS_FB + FB_STRIDE],8
    lea rdi,[rel png]
    call screenshot
    test rax,rax
    jnz .done
    mov ebx,4
    mov edi,AT_FDCWD
    lea rsi,[rel state]
    mov edx,66
    mov ecx,0o600
    call sys_openat
    cmp rax,3
    jne .done
    mov edi,3
    mov esi,17008
    call sys_ftruncate
    test rax,rax
    jnz .done
    mov byte [rel buffer+16999],123
    mov edi,3
    lea rsi,[rel buffer]
    mov edx,17000
    mov ecx,7
    call storage_pwrite_all
    cmp rax,17000
    jne .done
    mov byte [rel buffer+16999],0
    mov edi,3
    lea rsi,[rel buffer]
    mov edx,17000
    mov ecx,7
    call storage_pread_all
    cmp rax,17000
    jne .done
    cmp byte [rel buffer+16999],123
    jne .done
    mov edi,3
    call sys_close
    mov ebx,eax
.done:
    mov eax,ebx
    pop rbx
    ret
screenshot:
    push rbx
    push r12
    sub rsp,32
    mov rbx,rdi
''' + shot + io + canvas_info
    paths = ('sys', 'mem', 'media/audio', 'render/pdf', 'render/png', 'net/inflate', 'dom/html', 'util')
    return {'driver.asm': driver.encode(), **{f'src/{p}.asm': (ROOT / f'src/{p}.asm').read_bytes() for p in paths}}


def verify(work, *command):
    folder = work / ('run-' + command[0].name)
    folder.mkdir()
    result = run(*command, cwd=folder)
    assert not result.returncode and not result.stderr, (command, result.returncode, result.stderr[:400])
    data = {p.name: p.read_bytes() for p in folder.iterdir()}
    assert data['out.wav'].startswith(b'RIFF') and data['out.wav'][8:12] == b'WAVE'
    assert data['out.png'].startswith(b'\x89PNG\r\n\x1a\n')
    assert data['out.pdf'].startswith(b'%PDF-1.4') and data['out.pdf'].rstrip().endswith(b'%%EOF')
    assert data['state'] == bytes(17006) + b'{\x00'
    print(command[0].name, {k: len(v) for k, v in data.items()}, flush=True)
    return data


def main(work):
    sources = units()
    objects = []
    for name, data in sources.items():
        path = ROOT / name
        if name == 'driver.asm':
            path = work / name
            path.write_bytes(data)
        obj = work / (path.stem + '.o')
        check('nasm', '-felf64', '-I' + str(ROOT / 'include') + '/', path, '-o', obj)
        objects.append(obj)
    ref = work / 'reference'
    check('cc', '-no-pie', '-Wl,-z,noexecstack', *objects, '-o', ref)
    expected = verify(work, ref)
    source, native, image = work / 'exports.c', work / 'native', work / 'exports.zx'
    error = lower(build_api(work), ROOT, sources, source)
    assert not error, error
    check('cc', '-std=c99', '-D_POSIX_C_SOURCE=200809L', '-O0', source, '-lm', '-o', native)
    assert verify(work, native) == expected
    check(SDK / 'build/ziran-compile', 'build', source, '--target', 'zx', '-o', image)
    check(SDK / 'spec/zx-spec/build/zx01-check', image)
    assert verify(work, SDK / 'build/ziran-run', image) == expected


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='portable-exports-') as folder:
        main(Path(folder))
