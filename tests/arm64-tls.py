"""Freestanding static TLS with a real PT_TLS template in the QEMU reference."""
from pathlib import Path
import runpy
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
fx = units['fx']
compile_unit = units['compile_unit']
DEFINITIONS = b'''
_Thread_local long total = 17;
_Thread_local int ticks;
_Thread_local long pad[520] = {1, 2, 3};
_Thread_local long tail = -23;
long readback(void) { return total ^ ticks ^ pad[2] ^ tail; }
'''
UPDATE = b'''
extern _Thread_local long total, pad[], tail;
extern _Thread_local int ticks;
long update(long x) {
    ticks++;
    pad[2] += x;
    tail -= x;
    return (total += x) + ticks + tail + pad[2];
}
'''
# The Linux syscall fixture has no libc startup. Read AT_PHDR and AT_PHNUM
# from auxv and copy the linked static TLS image into aligned zero-filled BSS.
STARTUP = b'''
    ldr x0,[sp]
    add x0,sp,x0,lsl #3
    add x0,x0,#16
1:  ldr x1,[x0],#8
    cbnz x1,1b
    mov x3,#0
    mov x4,#0
2:  ldp x1,x2,[x0],#16
    cmp x1,#3
    csel x3,x2,x3,eq
    cmp x1,#5
    csel x4,x2,x4,eq
    cbnz x1,2b
3:  cbz x4,9f
    ldr w1,[x3]
    cmp w1,#7
    b.eq 4f
    sub x4,x4,#1
    add x3,x3,#56
    b 3b
4:  ldr x1,[x3,#16]
    ldr x2,[x3,#32]
    ldr x4,[x3,#40]
    ldr x5,[x3,#48]
    cmp x4,#8192
    b.hi 9f
    cmp x5,#64
    b.hi 9f
    adrp x6,tls_block
    add x6,x6,:lo12:tls_block
    msr tpidr_el0,x6
    mov x7,#16
    cmp x5,x7
    csel x5,x5,x7,hi
    add x6,x6,x5
5:  cbz x2,6f
    ldrb w7,[x1],#1
    strb w7,[x6],#1
    sub x2,x2,#1
    b 5b
9:  brk #0
.bss
.balign 64
tls_block: .zero 8256
.text
6:
'''


def workload(model):
    probes = ['bl readback; fmov d0,x0']
    for value in (1, -9, 0, 32767, -32768, 91):
        probes.append(f'mov x0,#{value}; bl update; fmov d0,x0')
        probes.append('bl readback; fmov d0,x0')
    probes += ['mrs x3,tpidr_el0; mov x4,#47; msr tpidr_el0,x4; mrs x5,tpidr_el0; '
               'msr tpidr_el0,x3; fmov d0,x5', 'bl readback; fmov d0,x0']
    main, _ = fx['observations'](probes, '\n.text\n', '')
    code = compile_unit(UPDATE, '-ftls-model=' + model)
    token = b':tprel_hi12:' if model == 'local-exec' else b':gottprel_lo12:'
    if token not in code or b'TPIDR_EL0' not in code:
        raise RuntimeError('missing compiler TLS operations')
    return [main, code, compile_unit(DEFINITIONS, '-ftls-model=local-exec')], probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-tls-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        for body in ('mrs w0,tpidr_el0', 'msr tpidr_el0,sp', 'add x0,x0,:tprel_hi12:missing',
                     'adrp x3,:gottprel:main', 'add x1,x2,:tprel_lo12_nc:main',
                     '.section .tbss,"awT",@nobits\n.word 1', '.data\n.zero 28672\n.section .tdata,"awT",@progbits\n.byte 1',
                     'adrp x0,field\n.section .tdata,"awT",@progbits\nfield: .quad 3'):
            units['reloc']['reject'](lower, body)
        for model in ('local-exec', 'initial-exec'):
            units['verify'](tmp, lower, *workload(model), startup=STARTUP)
