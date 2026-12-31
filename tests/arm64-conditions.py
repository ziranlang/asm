"""Run with python3 -B tests/arm64-conditions.py in a built SDK checkout.

Each observation is the entire X0, including the high half after W0 writes,
followed by NZCV in one byte. Compare Python arithmetic, LLVM + QEMU and ZX.
"""
from pathlib import Path
import tempfile

from portable import COMPILER, READER, RUNNER, run

# Snapshot flags before the observation loop can change them. Every test sets
# its own inputs and flags. X19..X23 survive the AAPCS64 putchar call.
START = '''.arch armv8-a
.text
.global main
main:
    stp x19,x20,[sp,#-48]!
    stp x21,x22,[sp,#16]
    stp x23,x30,[sp,#32]
'''
END = '''
    ldp x23,x30,[sp,#32]
    ldp x21,x22,[sp,#16]
    ldp x19,x20,[sp],#48
    mov w0,#0
    ret
observe:
    mrs x20,nzcv
    mov x19,x0
    mov x21,x30
    mov w22,#8
1:
    and w0,w19,#255
    bl putchar
    lsr x19,x19,#8
    subs w22,w22,#1
    b.ne 1b
    lsr x0,x20,#28
    bl putchar
    ret x21
'''
# The Linux reference writes each byte directly. ZX resolves putchar itself.
LINUX = '''
.global _start
_start:
    bl main
    mov x8,#93
    svc #0
putchar:
    sub sp,sp,#16
    strb w0,[sp]
    mov x0,#1
    mov x1,sp
    mov x2,#1
    mov x8,#64
    svc #0
    ldrb w0,[sp]
    add sp,sp,#16
    ret
'''


def constant(reg, value):
    words = [(value >> bit) & 65535 for bit in range(0, 64, 16)]
    return [f'movz {reg},#{words[0]}'] + [
        f'movk {reg},#{word},lsl #{16*i}' for i, word in enumerate(words) if i and word]


def signed(value, bits):
    sign = 1 << (bits - 1)
    return (value & (sign - 1)) - (value & sign)


def arithmetic(bits, a, b, subtract, carry):
    modulus = 1 << bits
    # ARM subtraction consumes NOT C as the incoming borrow.
    if subtract:
        wide = a - b - (1 - carry)
        exact = signed(a, bits) - signed(b, bits) - (1 - carry)
        out = wide >= 0
    else:
        wide = a + b + carry
        exact = signed(a, bits) + signed(b, bits) + carry
        out = wide >= modulus
    result = wide % modulus
    overflow = exact != signed(result, bits)
    flags = (8 if result >= modulus // 2 else 0) | (4 if not result else 0) | (2*out) | overflow
    return result, flags


class Program:
    def __init__(self):
        self.lines = []
        self.samples = []

    def record(self, name, value, flags):
        self.samples.append((name, value.to_bytes(8, 'little') + bytes([flags])))

    def case(self, instruction, a, b, nzcv, value, flags):
        self.lines += constant('x2', a) + constant('x3', b)
        self.lines += ['mov x0,#-1', f'movz x4,#{nzcv << 12},lsl #16', 'msr nzcv,x4',
                       *instruction.split('; '), 'bl observe']
        self.record(f'{instruction} x2={a:#x} x3={b:#x} nzcv={nzcv:x}', value, flags)

    def verify(self, name, result):
        if result.returncode or result.stderr or len(result.stdout) != len(self.samples)*9:
            raise RuntimeError(f'{name}: exit {result.returncode}, {len(result.stdout)} bytes, '
                               f'expected {len(self.samples)*9}, {result.stderr[:500]!r}')
        for i, (description, expected) in enumerate(self.samples):
            actual = result.stdout[i*9:i*9+9]
            if actual != expected:
                raise RuntimeError(f'{name}: {description}: X0 (little endian) and NZCV '
                                   f'expected {expected.hex()}, got {actual.hex()}')

    def check(self, folder, name):
        src, image = folder / (name + '.aarch64.s'), folder / (name + '.zx')
        reference = folder / name
        source = START + '\n'.join(self.lines) + END
        src.write_text(source)
        checked('clang-19', '--target=aarch64-linux-gnu', '-nostdlib', '-static',
                '-fuse-ld=lld-19', '-x', 'assembler', '-', '-o', reference,
                input=(source + LINUX).encode())
        native = run('qemu-aarch64', reference)
        self.verify(name + '/qemu', native)
        checked(COMPILER, 'build', src, '--target', 'zx', '-o', image)
        src.unlink()
        checked(READER, image)
        actual = run(RUNNER, image)
        self.verify(name + '/zx', actual)
        if actual.stdout != native.stdout:
            raise RuntimeError(f'{name}: ZX output differs from QEMU')
        print(f'{name}: {len(self.samples)} X0 and NZCV pairs matched')


def checked(*args, **kwargs):
    result = run(*args, **kwargs)
    if result.returncode:
        raise RuntimeError(f'{args}: {result.stderr[:700]!r} {result.stdout[:200]!r}')


def carries(bits, subtract):
    program = Program()
    reg = 'w' if bits == 32 else 'x'
    top, mask = 1 << (bits-1), (1 << bits)-1
    op = 'sbc' if subtract else 'adc'
    for carry in (0, 1):
        initial = 13 | (carry << 1)
        for a, b in [(0, 0), (0, mask), (mask, 0), (mask, mask), (top-1, 0),
                     (top, 0), (top, top), (top-1, mask), (top, 1), (0, top)]:
            value, flags = arithmetic(bits, a, b, subtract, carry)
            program.case(f'{op}s {reg}0,{reg}2,{reg}3', a, b, initial, value, flags)
        # Non-S variants must preserve every flag even when the result wraps.
        value, _ = arithmetic(bits, mask, mask, subtract, carry)
        program.case(f'{op} {reg}0,{reg}2,{reg}3', mask, mask, initial, value, initial)
        if subtract:
            value, flags = arithmetic(bits, 0, top, True, carry)
            program.case(f'ngcs {reg}0,{reg}3', 0, top, initial, value, flags)
    return program


def extensions(bits):
    program = Program()
    reg = 'w' if bits == 32 else 'x'
    mask = (1 << bits)-1
    for width, suffix in [(8, 'b'), (16, 'h'), (32, 'w')]:
        for negative in (False, True):
            op = ('sxt' if negative else 'uxt') + suffix
            for low in [(1 << (width-1))-1, 1 << (width-1), (1 << width)-1]:
                raw = (0xdeadbeefcafebabe >> width << width) | low
                extended = signed(low, width) if negative else low
                if width < 32 or bits == 64:
                    # UXTB/UXTH have W destinations even when observing X0.
                    dst = reg if negative or width == 32 else 'w'
                    program.case(f'{op} {dst}0,w3', 0, raw, 11, extended & mask, 11)
                rhs = (extended << 4) & mask
                value, flags = arithmetic(bits, mask, rhs, False, 0)
                program.case(f'adds {reg}0,{reg}2,w3,{op} #4', mask, raw, 15, value, flags)
    return program


def condition_matrix():
    # Low bits record CSEL, upper bits record B.cond on the same live flags.
    conditions = 'eq ne cs cc hs lo mi pl vs vc hi ls ge lt gt le al nv'.split()
    program = Program()
    program.lines += ['mov x23,#0', 'flags:', 'lsl x4,x23,#28', 'msr nzcv,x4',
                      'mov x0,#0', 'mov x5,#1']
    for index, cc in enumerate(conditions):
        program.lines += [f'csel x4,x5,xzr,{cc}', f'orr x0,x0,x4,lsl #{index}',
                          f'b.{cc} 2f', 'b 3f', '2:', f'orr x0,x0,x5,lsl #{32+index}', '3:']
    program.lines += ['bl observe', 'add x23,x23,#1', 'cmp x23,#16', 'b.lo flags']
    for nzcv in range(16):
        n, z, c, v = (bool(nzcv & bit) for bit in (8, 4, 2, 1))
        tests = (z, not z, c, not c, c, not c, n, not n, v, not v,
                 c and not z, not c or z, n == v, n != v, n == v and not z,
                 n != v or z, True, True)
        mask = sum(1 << i for i, take in enumerate(tests) if take)
        program.record(f'CSEL and B.cond NZCV={nzcv:x} ({conditions})', mask | (mask << 32), nzcv)
    return program


def selects(bits):
    program = Program()
    reg = 'w' if bits == 32 else 'x'
    mask = (1 << bits)-1
    top = 1 << (bits-1)
    for take in (False, True):
        # GT requires !Z and N == V. The other flags must remain untouched.
        initial = 11 if take else 15
        for op, alternate in [('csinc', 0), ('csinv', 0), ('csneg', 1)]:
            program.case(f'{op} {reg}0,{reg}2,{reg}3,gt', top, mask, initial,
                         top if take else alternate, initial)
        for op, alternate in [('cinc', 0), ('cinv', 0), ('cneg', 1)]:
            program.case(f'{op} {reg}0,{reg}3,gt', 0, mask, initial,
                         alternate if take else mask, initial)
        for op, true_value in [('cset', 1), ('csetm', mask)]:
            program.case(f'{op} {reg}0,gt', 0, 0, initial, true_value if take else 0, initial)
    return program


def compares(bits):
    program = Program()
    reg = 'w' if bits == 32 else 'x'
    top = 1 << (bits-1)
    for op in ('ccmp', 'ccmn'):
        subtract = op == 'ccmp'
        a = top if subtract else top-1
        for operand, b in [(reg+'3', 1), ('#31', 31)]:
            for take in (False, True):
                # HI is false when Z is set even if C is also set.
                initial = 2 if take else 6
                _, flags = arithmetic(bits, a, b, subtract, int(subtract))
                flags = flags if take else 4
                instruction = f'{op} {reg}2,{operand},#4,hi; cset {reg}0,vs'
                program.case(instruction, a, b, initial, flags & 1, flags)
    return program


def width_aliases():
    program = Program()
    # Force nonzero high halves before W reads and poison the previous X0.
    a, b = 0x1122334480000001, 0xaabbccddffffffff
    for instruction, expected in [
        ('mov w0,w2', 0x80000001),
        ('mov w0,wzr', 0),
        ('mov x0,x2; movk w0,#0xffff,lsl #16', 0xffff0001),
        ('mvn w0,w3', 0),
        ('asr w0,w2,#31', 0xffffffff),
        ('lsr x0,x2,#32', 0x11223344),
        ('add x0,xzr,x2,lsl #32', 0x8000000100000000),
        ('sub x0,x2,w3,sxtw #4', a + 16),
        ('sub x0,x2,w3,uxtw #4', a - (0xffffffff << 4)),
        ('ngc w0,w3', 0),
    ]:
        program.case(instruction, a, b, 9, expected, 9)
    # Writing ZR must discard only the result. Subsequent ADC sees the carry.
    program.case('adds wzr,w3,#1; adc x0,xzr,xzr', a, b, 0, 1, 6)
    program.case('subs xzr,xzr,x2; sbc w0,wzr,wzr', a, b, 0, 0xffffffff, 8)
    return program


def chains():
    program = Program()
    for bits, reg in [(32, 'w'), (64, 'x')]:
        mask = (1 << bits)-1
        for a, b in [(mask, 1), (0, 1), (0, 0), (1, mask)]:
            # Alias the first destination with its source. The second operation
            # consumes carry or borrow immediately, with no flag snapshot between.
            for subtract in (False, True):
                first, second = ('subs', 'sbcs') if subtract else ('adds', 'adcs')
                low, flags = arithmetic(bits, a, b, subtract, int(subtract))
                result, final = arithmetic(bits, low, 0, subtract, (flags >> 1) & 1)
                program.case(f'{first} {reg}2,{reg}2,{reg}3; {second} {reg}0,{reg}2,{reg}zr',
                             a, b, 0, result, final)
    return program


def main():
    with tempfile.TemporaryDirectory(prefix='arm64-conditions-') as tmp:
        for bits in (32, 64):
            for subtract, op in [(False, 'adc'), (True, 'sbc')]:
                carries(bits, subtract).check(Path(tmp), f'{op}{bits}')
            extensions(bits).check(Path(tmp), f'extend{bits}')
            selects(bits).check(Path(tmp), f'select{bits}')
            compares(bits).check(Path(tmp), f'compare{bits}')
        width_aliases().check(Path(tmp), 'width-aliases')
        chains().check(Path(tmp), 'chains')
        condition_matrix().check(Path(tmp), 'conditions')


if __name__ == '__main__':
    main()
