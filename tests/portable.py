"""Compare saved ZX execution with GNU x86-64 programs in an SDK checkout."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
COMPILER = ROOT / 'build/ziran-compile'
RUNNER = ROOT / 'build/ziran-run'
READER = ROOT / 'spec/zx-spec/build/zx01-check'
CASES = {
    'exchange_alias': ('push $83; mov %rsp,%rax; xchg (%rax),%rax; add $8,%rsp; ret'),
    'set_memory': ('push $0; xor %eax,%eax; sete (%rsp); pop %rax; ret'),
    'bit_forward': ('push $0; push $0; mov $69,%ecx; bts %rcx,(%rsp); pop %rdx; pop %rax; ret'),
    'bit_backward': ('push $0; push $127; mov $-59,%ecx; btr %ecx,8(%rsp); pop %rax; pop %rdx; ret'),
    'div_byte': 'mov $1001,%eax; mov $13,%ecx; div %cl; xor %ah,%al; ret',
    'div_word': ('mov $0x12345678,%eax; mov $2,%edx; mov $77,%ecx; div %cx; '
                 'xor %edx,%eax; mov %eax,%ecx; shr $16,%eax; xor %ecx,%eax; ret'),
    'div_alias': 'mov $17,%eax; mov $5,%edx; div %eax; xor %edx,%eax; ret',
    'div_wide': ('mov $-123,%rax; mov $-3,%rdx; mov $-2,%rcx; div %rcx; '
                 'xor %rdx,%rax; mov %rax,%rcx; shr $56,%rax; xor %ecx,%eax; ret'),
    'div_small': 'mov $-33,%rax; xor %edx,%edx; mov $125,%ecx; div %rcx; xor %edx,%eax; ret',
    'scalar_negative': ('mov $-53,%eax; cvtsi2sd %eax,%xmm1; mov $2,%edx; '
                        'cvtsi2sd %edx,%xmm0; divsd %xmm0,%xmm1; cvttsd2si %xmm1,%eax; and $255,%eax; ret'),
    'scalar_round': ('mov $7,%rax; cvtsi2ss %rax,%xmm1; mov $2,%edx; '
                     'cvtsi2ss %edx,%xmm0; divss %xmm0,%xmm1; cvtss2si %xmm1,%rax; ret'),
    'scalar_merge': ('push $55; push $0; movups (%rsp),%xmm0; mov $99,%ecx; '
                     'cvtsi2sd %ecx,%xmm0; movups %xmm0,(%rsp); pop %rcx; pop %rax; ret'),
    'scalar_unordered': ('pxor %xmm0,%xmm0; divsd %xmm0,%xmm0; ucomisd %xmm0,%xmm0; '
                         'setp %al; setc %cl; setz %dl; add %cl,%al; add %dl,%al; ret'),
    'scalar_invalid': ('pxor %xmm0,%xmm0; divss %xmm0,%xmm0; cvttss2si %xmm0,%rax; '
                       'shr $56,%rax; ret'),
    'scalar_limit': ('mov $2147483648,%rax; cvtsi2sd %rax,%xmm0; cvttsd2si %xmm0,%eax; '
                     'shr $24,%eax; ret'),
    'load': 'mov $45,%eax; mov $23,%edx; {load} subl %edx,%eax; rex.W nop; ret',
    'direct_console': ('mov $65,%edi; call putchar; mov $66,%edi; call putchar; '
                       'mov $10,%edi; call putchar; xor %eax,%eax; ret'),
    'shadow_console': ('mov $29,%eax; call putchar; ret; putchar: add $7,%eax; ret'),
    'nested_console': ('call outer; add $2,%eax; ret; outer: push %rbp; mov $67,%edi; '
                       'call putchar; pop %rbp; ret'),
    'tail_console': 'mov $88,%edi; jmp putchar',
    'calls': 'mov $5,%eax; call twice; call twice; ret; twice: add %eax,%eax; ret',
    'frame': ('push %rbp; mov %rsp,%rbp; movq $33,%rax; push %rax; pop %rcx; '
              'leal 1(%rcx,%rcx,2),%eax; leave; ret'),
    'sign': 'mov $-128,%eax; movsbl %al,%eax; sar $3,%eax; neg %eax; ret',
    'narrow': 'mov $0,%eax; mov $31,%ah; mov %ah,%al; ret',
    'carry': 'mov $255,%al; add $1,%al; setc %al; movzbl %al,%eax; ret',
    'adc_wrap': 'mov $42,%rax; stc; adc $-1,%rax; adc $0,%eax; ret',
    'sbb_wrap': 'mov $42,%rax; stc; sbb %rax,%rax; sbb $0,%eax; movzbl %al,%eax; ret',
    'adc_signed': ('mov $127,%al; stc; adc $0,%al; seto %dl; sets %cl; '
                   'and %dl,%cl; movzbl %cl,%eax; ret'),
    'sbb_signed': ('mov $-32768,%ax; clc; cmc; sbb $0,%ax; seto %al; movzbl %al,%eax; ret'),
    'adc_chain': ('mov $-1,%eax; mov $0,%edx; clc; adc $1,%eax; inc %edx; '
                  'adc %edx,%eax; ret'),
    'rotate_high': 'mov $1,%rax; stc; rcr $1,%rax; seto %dl; rcl $1,%rax; add %dl,%al; ret',
    'rotate_zero': 'mov $32,%ecx; mov $17,%eax; stc; rol %cl,%eax; adc $0,%eax; ret',
    'rotate_turn': 'mov $37,%eax; clc; rol $8,%al; adc $0,%eax; ret',
    'test_bit': 'mov $1,%rax; btc $64,%rax; setc %al; ret',
    'scan_zero': 'mov $0,%eax; bsr %eax,%ecx; setz %al; ret',
    'swap': 'mov $0x27000000,%eax; bswap %eax; ret',
    'simd': ('push $3; push $7; movdqu (%rsp),%xmm1; movdqa %xmm1,%xmm0; '
             'paddq %xmm1,%xmm0; pshufd $78,%xmm0,%xmm2; movdqu %xmm2,(%rsp); '
             'pop %rax; pop %rcx; sub %eax,%ecx; mov %ecx,%eax; ret'),
    'simd_float': ('push $0; push $1065353216; movups (%rsp),%xmm1; addps %xmm1,%xmm1; '
                   'cvtps2dq %xmm1,%xmm0; movups %xmm0,(%rsp); pop %rax; pop %rcx; ret'),
    'loop': 'mov $2,%ecx; mov $4,%eax; 1: shll $1,%eax; dec %ecx; jnz 1b; ret',
    'overflow': 'mov $2147483647,%eax; add $1,%eax; seto %al; movzbl %al,%eax; ret',
    'compare': 'mov $37,%ecx; mov $99,%eax; cmp %eax,%ecx; cmovl %ecx,%eax; ret',
    'below_equal': ('mov $255,%al; cmp $255,%al; setbe %dl; cmp $254,%al; seta %cl; '
                    'and %dl,%cl; movzbl %cl,%eax; ret'),
    'compare_flags': ('mov $128,%al; cmp $127,%al; jbe 1f; setl %al; movzbl %al,%eax; '
                      'ret; 1: xor %eax,%eax; ret'),
    'multiply': 'mov $2147483647,%eax; imul $2,%eax; seto %al; movzbl %al,%eax; ret',
    'skip_trap': 'xor %eax,%eax; jz 1f; ud2; 1: mov $41,%eax; ret',
    'intel': 'mov eax, 12; imul eax, eax, 6; ret',
    'console': ('push %rbp; mov %rsp,%rbp; mov $6,%edi; imul $15,%edi; call putchar; '
                'mov $88,%edi; call putchar; mov $10,%edi; call putchar; xor %eax,%eax; leave; ret'),
}
REJECT = ('syscall %rax', 'call missing', 'jmp item\n.data\nitem: .byte 1\n.text', 'call value\n.bss\nvalue: .zero 4\n.text', 'jmp *%rsi', 'ud2 %eax', '.code32',
          'jmp 3f', '.file unquoted', '.addrsig junk', '.cfi_startproc',
          '.size main,.Lmissing-main', '.section .rodata.cst4,"aM",@progbits,0',
          'vpaddd %zmm0,%zmm1,%zmm2{%k3}', '.byte 0x90')


def run(*args, **options):
    return subprocess.run(args, cwd=ROOT, timeout=30, capture_output=True,
                          env=dict(os.environ, ZIRAN_ROOT=str(ROOT)), **options)


def main():
    with tempfile.TemporaryDirectory(prefix='asm-zx-') as tmp:
        reference = Path(tmp) / 'reference'
        for name, body in CASES.items():
            intel = name == 'intel'
            src = Path(tmp) / (name + ('.asm' if intel else '.s'))
            image = src.with_suffix('.zx')
            source = '.text\n.globl main\nmain:\n' + body.replace('; ', '\n') + '\n'
            src.write_text(source)
            prefix = '.intel_syntax noprefix\n' if intel else ''
            run('cc', '-x', 'assembler', '-', '-Wl,-z,noexecstack', '-o', reference,
                input=(prefix + source).encode(), check=True)
            expected = run(reference)
            assert expected.returncode >= 0 and not expected.stderr, name
            run(COMPILER, 'build', src, '--target', 'zx', '-o', image, check=True)
            src.unlink()
            run(READER, image, check=True)
            actual = run(RUNNER, image)
            assert (actual.returncode, actual.stdout, actual.stderr) == (
                expected.returncode, expected.stdout, b''), (name, expected, actual)
        # Compile complete translation units including ordinary Clang metadata,
        # the frame pointer prologue, unwind directives and trailing size labels.
        for level in ('-O0', '-O2'):
            src = Path(tmp) / 'clang.s'
            image = src.with_suffix('.zx')
            run('clang-19', '-x', 'c', '-S', level, '-fno-stack-protector', '-', '-o', src,
                input=(b'__attribute__((noinline)) int twice(int x) {return x*2;} '
                       b'int main(void) {return twice(21);}'), check=True)
            run('clang-19', src, '-o', reference, check=True)
            assert run(reference).returncode == 42
            run(COMPILER, 'build', src, '--target', 'zx', '-o', image, check=True)
            src.unlink()
            run(READER, image, check=True)
            actual = run(RUNNER, image)
            assert (actual.returncode, actual.stdout, actual.stderr) == (42, b'', b''), actual
        # A compiler end label can describe a function size but cannot be executed.
        src = Path(tmp) / 'end.s'
        src.write_text('main:\njmp end\nret\nend:\n')
        image = src.with_suffix('.zx')
        rejected = run(COMPILER, 'build', src, '--target', 'zx', '-o', image)
        assert rejected.returncode > 0 and b'end of the text' in rejected.stderr, rejected
        assert not image.exists()
        # NASM comments and scoped labels must coexist with GNU Intel's
        # semicolon-separated instructions in other .asm files.
        for prologue, body, expected in [
            ('; heading\nBITS 64\nsection .text\nglobal main\nextern putchar',
             "main: mov eax, ';' ; comment\ncall helper\njmp .done\n.done: ret\n"
             'helper: jmp .done\n.done: inc eax\nret', 60),
            ('bits 64\nsection .rodata\nbyte_value: db 241\nsection .text',
             'main: movzx eax, byte [rel byte_value]\nret', 241),
            ('.text\n.globl main', 'main: mov eax, 5; add eax, 7; ret', 12),
        ]:
            src = Path(tmp) / 'dialect.asm'
            src.write_text(prologue + '\n' + body + '\n')
            image = src.with_suffix('.zx')
            run(COMPILER, 'build', src, '--target', 'zx', '-o', image, check=True)
            result = run(RUNNER, image)
            assert result.returncode == expected and not result.stderr, result
        for divisor in (0, 2):
            src = Path(tmp) / 'divide-error.s'
            src.write_text('.text\n.globl main\nmain:\nmov $2,%edx\nxor %eax,%eax\n'
                           f'mov ${divisor},%ecx\ndiv %ecx\nret\n')
            image = src.with_suffix('.zx')
            run(COMPILER, 'build', src, '--target', 'zx', '-o', image, check=True)
            fault = run(RUNNER, image)
            assert fault.returncode != 0, (divisor, fault)
        for body in REJECT:
            src = Path(tmp) / 'invalid.s'
            src.write_text('main:\n' + body + '\nret\n')
            image = src.with_suffix('.zx')
            result = run(COMPILER, 'build', src, '-o', image)
            assert result.returncode > 0 and b'invalid.s' in result.stderr, (body, result)
            assert not image.exists(), body
    print(f'{len(CASES)} GNU and 2 Clang x86-64 images matched, {len(REJECT) + 1} invalid cases rejected')


if __name__ == '__main__':
    main()
