"""Mixed GCC/Clang switch tables and computed gotos in named ELF sections."""
import os
from pathlib import Path
import runpy
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
fx = units['fx']
FLAGS = ('-ffunction-sections', '-fdata-sections')
# Each entry is relative to its own field, not to the start of the array.
ROUTE = b'''.file "route.s"
.section "dispatch_code","ax",@progbits
.section dispatch_offsets,"a",@progbits
.section dispatch_code
.global route
route:
    adrp x8,offsets
    add x8,x8,:lo12:offsets
    add x8,x8,x2,lsl #2
    ldrsw x9,[x8]
    add x9,x8,x9
    br x9
.section dispatch_offsets,"a",@progbits
.p2align 2
offsets: .word gcc_jump-., clang_jump-.
'''
CLIENT = b'''
extern long route(int,long,long);
__attribute__((section("client_code"))) long run(int i,long x,unsigned k) {
    static const int offsets[] = {&&left-&&base, &&base-&&base, &&right-&&base};
    goto *(&&base + offsets[k]);
left: return route(i,x+3,0);
base: return route(i,x*5,1);
right: return route(i,x^37,0);
}
'''


def switch(name, bias):
    return (f'__attribute__((section("switch_code"))) long {name}(int i,long x) {{switch(i){{' +
            ''.join(f'case {i}:return (x*{3+i*6})^{i*17+bias};' for i in range(16)) +
            f'default:return -{7+bias};}}}}').encode()


def suite(tmp, lower):
    gcc = os.environ.get('AARCH64_GCC', 'aarch64-linux-gnu-gcc')
    args = ['-quiet'] if Path(gcc).name == 'cc1' else ['-S', '-x', 'c']
    g = fx['checked'](gcc, *args, '-O2', '-ffreestanding', '-fPIC', *FLAGS, '-', '-o', '-',
                      data=switch('gcc_jump', 5))
    c = units['compile_unit'](switch('clang_jump', 0), *FLAGS)
    client = units['compile_unit'](CLIENT, *FLAGS)
    for asm, token, count in ((g, b' - .Lrtx', 16), (c, b')>>2', 16), (client, b'-.Ltmp', 3)):
        if asm.count(token) != count or b'\tbr\t' not in asm:
            raise RuntimeError(f'missing indirect jump table {token!r}')
    invalid = (
        '.section code,"ax"\nother: ret\n.data\n.byte (other-main)/4',
        '.section code,"ax"\nother: ret\n.data\n.byte (other-main)>>2',
        '.section code,"ax"\n.section code,"a"',
        '.section code,"ax"\n.file "next"\n.section code\nret',
        '.section .tdata,"axT"\nret',
        '.section readonly,"a"\nret',
        '.section code,"ax"\n.word main-.',
        '.global main\n.file "next"\n.text\nother: ret\n.data\n.byte (other-main)/4',
        '.section code,"ax"\nL: ret\n.data\n.byte (L-unknown)/4',
    )
    for body in invalid:
        units['reloc']['reject'](lower, body)
    print(f'{len(invalid)} invalid section and jump-table forms rejected')
    probes = [f'mov w0,#{i}; mov x1,#{i*7-43}; mov w2,#{k}; bl run; cmp x0,#0; fmov d0,x0'
              for i in range(-1, 17) for k in range(3)]
    main, _ = fx['observations'](probes, '\n.text\n', '')
    for objects in ([client, ROUTE, g, c], [c, g, ROUTE, client]):
        units['verify'](tmp, lower, [main, *objects], probes)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-linked-switch-') as folder:
        tmp = Path(folder)
        suite(tmp, fx['lower_driver'](tmp))
