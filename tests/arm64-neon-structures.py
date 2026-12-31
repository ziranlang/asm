"""Compare mnemonic-qualified NEON transfers with QEMU, saved ZX and native exports."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from portable import COMPILER, READER, ROOT, RUNNER, run

sys.path.insert(0, str(ROOT / 'tests/asm-roundtrip'))
import verify

# A byte index on stdin selects a register byte, stored byte or pointer delta.
# Test deinterleaving and interleaving separately so inverse errors cannot cancel.
DATA = bytes(range(64))
SOURCE = '''
.equ LastLane, 7
.equ Step, 12
.text
.global main
main:
    stp x20,x30,[sp,#-272]!
    bl getchar
    add x20,sp,#16
    adr x1,pixels
    mov x2,x1
    LD4.16B {V30-V1},[X2],#64
    st1.16b {v30-v1},[x20]
    sub x2,x2,x1
    strb w2,[x20,#224]

    add x2,x1,#1
    ld3r.4s {v6,v7,v8},[x2],#Step
    add x3,x20,#64
    st1.16b {v6-v8},[x3],#48
    sub x4,x2,x1
    strb w4,[x20,#225]

    mov x4,#17
    ld2.h {v31,v0}[LastLane],[x2],x4
    st1.16b {v31,v0},[x3],#32
    sub x2,x2,x1
    strb w2,[x20,#226]
    st4.b {v30-v1}[15],[x3],xzr
    sub x4,x3,x20
    strb w4,[x20,#227]

    mov x2,x1
    ld1.16b {v2-v5},[x2],XZR
    st3.4h {v2-v4},[x3],#24
    st2.d {v4,v5}[1],[x3],#16
    sub x2,x2,x1
    strb w2,[x20,#228]
    sub x3,x3,x20
    strb w3,[x20,#229]

    add x2,x1,#9
    ld1r.1d {v5},[x2],#8
    str q5,[x20,#192]
    ld1.b {v5}[15],[x2],#1
    str q5,[x20,#208]
    sub x2,x2,x1
    strb w2,[x20,#230]
    ldrb w0,[x20,x0]
    ldp x20,x30,[sp],#272
    ret
.section .rodata
.p2align 4
pixels:
.byte ''' + ','.join(map(str, DATA)) + '\n'

BAD = ('ld1.16b {v0.16b},[x0]', 'ld2.8h {v0,v1.8h},[x0]', 'ld2 {v0,v1},[x0]',
       'ld1r.b {v0},[x0]', 'st3.8h {v0-v2}[7],[x0]', 'ld4.1d {v0-v3},[x0]',
       'st2.s {v0,v1}[4],[x0]', 'ld3.h {v0-v2}[8],[x0]', 'ld2r.2d {v0,v1},[x0],#32',
       'ld4.16b {v0-v2},[x0]', 'ld1.4s {v0},[x0],w1', 'st2.d {v0,v1}[2],[x0]',
       'ld2r.8b {v0-v1},[x0]!', 'ld3.4s {v0-v2},[x0,#4]', 'ld1.32b {v0},[x0]')


def expected():
    lanes = [DATA[i::4] for i in range(4)]
    result = bytearray(b''.join(lanes))
    for i in (1, 5, 9):
        result.extend(DATA[i:i+4] * 4)
    lanes[1] = lanes[1][:14] + DATA[13:15]
    lanes[2] = lanes[2][:14] + DATA[15:17]
    result.extend(lanes[1] + lanes[2])
    result.extend(lane[-1] for lane in lanes)
    for i in range(0, 8, 2):
        for start in (0, 16, 32):
            result.extend(DATA[start+i:start+i+2])
    result.extend(DATA[40:48] + DATA[56:64])
    # Skip the four unused bytes before the aligned STR Q5.
    output = dict(enumerate(result))
    short = DATA[9:17] + bytes(8)
    output.update(enumerate(short + short[:15] + DATA[17:18], 192))
    output.update(enumerate([64, 13, 30, 148, 64, 188, 18], 224))
    return {bytes([i]): value for i, value in output.items()}


def check(work):
    src = work / 'structures.aarch64.s'
    image, obj = work / 'saved.zx', work / 'native.o'
    for op in BAD:
        src.write_text('.text\nmain:\n' + op + '\nret\n')
        native = run(verify.CLANG, '--target=aarch64-linux-gnu', '-c', src, '-o', obj)
        zx = run(COMPILER, 'build', src, '--target', 'zx', '-o', image)
        if (native.returncode != 1 or b':3:' not in native.stderr or zx.returncode <= 0
                or b'AArch64 line 3:' not in zx.stderr or image.exists()):
            raise RuntimeError((op, native.stderr, zx.stderr))
    print(f'{len(BAD)} invalid forms rejected by Clang and ZX', flush=True)
    src.write_text(SOURCE)
    verify.assemble('aarch64', src, obj)
    status = verify.execute('aarch64', obj, expected())
    verify.run(COMPILER, 'build', src, '--target', 'zx', '-o', image)
    src.unlink()
    verify.run(READER, image)
    for data, value in status.items():
        verify.run(RUNNER, image, data=data, expected=value)
    print(f'{len(status)} QEMU and saved ZX comparisons passed', flush=True)
    runtimes = {arch: verify.runtime_objects(arch, work) for arch in verify.TARGETS}
    verify.verify_exports(image, src.name, status, runtimes)
    print(f'{len(status)*len(verify.EXPORTS)} linked executions passed on {", ".join(verify.EXPORTS)}')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm64-neon-structures-') as tmp:
        check(Path(tmp))
