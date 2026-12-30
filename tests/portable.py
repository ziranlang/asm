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
    'load': 'mov $45,%eax; mov $23,%edx; {load} subl %edx,%eax; rex.W nop; ret',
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
    'intel': 'mov eax, 12; imul eax, eax, 6; ret',
    'console': ('push %rbp; mov %rsp,%rbp; mov $6,%edi; imul $15,%edi; call putchar; '
                'mov $88,%edi; call putchar; mov $10,%edi; call putchar; xor %eax,%eax; leave; ret'),
}
REJECT = ('syscall', 'call missing', 'mov 4(%rax),%eax', 'jmp *%rsi', 'ud2', '.code32',
          'jmp 3f', 'movdqa 1(%rsp),%xmm1', 'vmovups (%rax),%ymm1',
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
        for body in REJECT:
            src = Path(tmp) / 'invalid.s'
            src.write_text('main:\n' + body + '\nret\n')
            image = src.with_suffix('.zx')
            result = run(COMPILER, 'build', src, '-o', image)
            assert result.returncode > 0 and b'invalid.s' in result.stderr, (body, result)
            assert not image.exists(), body
    print(f'{len(CASES)} saved images match GNU x86-64, {len(REJECT)} unsupported cases rejected')


if __name__ == '__main__':
    main()
