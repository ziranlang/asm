#include "../ziran_asm.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void reject(const char *source, size_t size) {
  char error[128];
  size_t n = 1;
  unsigned char *obj = (unsigned char *)source;
  assert(!ziran_asm_x86_64(source, size, &obj, &n, error, sizeof error));
  assert(!obj && !n && error[0]);
}

int main(int argc, char **argv) {
  assert(argc == 2);
  const char *bad[] = {".Lone: ret\n.Lone: ret",
                       "jmp 3f",
                       "call .Lgone",
                       ".byte 1,",
                       ".popsection",
                       ".org -1",
                       ".zero 67108865",
                       ".cfi_endproc",
                       ".cfi_startproc",
                       ".seh_endproc",
                       "movl %rax, %ebx",
                       "nop %rax",
                       "lea (%rax,%rsp,4), %rax",
                       ".intel_syntax noprefix\nmov rax,[rbx+rcx*3]",
                       ".double 1.0bad",
                       "vshufpd $1,%ymm3,%ymm2,%xmm1",
                       "vaddps %ymm16,%ymm4,%ymm2",
                       "popcntl %ecx,%rax",
                       ".intel_syntax noprefix\nvaddps ymm0,ymm2,xmmword ptr [rdi]",
                       ".size name,.-name"};
  for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
    reject(bad[i], strlen(bad[i]));
  }
  reject("nop\0ret", 7);
  reject(NULL, 0);
  const char src[] =
      ".section .rodata\n.Lbase: .long 39\n.org .Lbase+8\n.double 0.5\n"
      ".text\n.globl answer\n.type answer,@function\nanswer:\n.cfi_startproc\n"
      "push %rbx\n.cfi_adjust_cfa_offset 8\n.cfi_offset %rbx,-16\n"
      "mov .Lbase(%rip),%ebx\nmov $2,%ecx\n1: incl %ebx\ndec %ecx\njnz 1b\n"
      "jmp 1f\nmov $-1,%ebx\n1: call increment@PLT\nadd %ebx,%eax\n"
      "pop %rbx\n.cfi_restore %rbx\n.cfi_adjust_cfa_offset "
      "-8\nret\n.cfi_endproc\n.size answer,.-answer\n"
      ".intel_syntax noprefix\n.p2align 4\n.globl scaled\nscaled:\n"
      "mov eax,dword ptr [rdi+4*rsi+-4]\nret\n"
      ".pushsection .data\n.globl ptr_to_answer\nptr_to_answer: .quad "
      "answer\n.popsection\n";
  unsigned char *obj = NULL;
  size_t n = 0;
  char error[256];
  if (!ziran_asm_x86_64(src, sizeof src - 1, &obj, &n, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    return 1;
  }
  assert(n > 64 && !memcmp(obj, "\177ELF\2\1", 6) && obj[16] == 1 && obj[18] == 62);
  FILE *out = fopen(argv[1], "wb");
  assert(out && fwrite(obj, 1, n, out) == n && !fclose(out));
  free(obj);
  return 0;
}
