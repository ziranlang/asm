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
  const char *bad[] = {"{load} addl $1,%eax",
                       "{load} mov %eax,(%rdx)",
                       "{load} jmp main",
                       "{load} test %edx,%eax",
                       "{load} xor %edx,%al",
                       "inw %dx,%eax",
                       "inb $256,%al",
                       "outl %eax,%cx",
                       "insb %dx,(%rsi)",
                       "outsl (%rdi),%dx",
                       "vpermil2pd $16,%xmm4,(%rax),%xmm6,%xmm2",
                       "vpermil2ps $1,%xmm4,(%rax),%xmm6,%xmm2{%k1}",
                       "vcvtusi2shq %eax,%xmm6,%xmm2",
                       ".Lone: ret\n.Lone: ret",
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
                       "mov %cs,%ds",
                       "movq %rax,%cr7",
                       "movq %tr4,%rax",
                       "push %ss",
                       ".intel_syntax noprefix\nmov rax,cr12",
                       "tilezero %tmm8",
                       ".code32\ntilezero %tmm1",
                       ".intel_syntax noprefix\nbndmov bnd0,bnd4",
                       "bndcl (%rax),%bnd1,%bnd2",
                       "fld %st(8)",
                       "fadd %st(2),%st(3)",
                       "kmovq %eax,%k1",
                       "kaddw %k3,%k2",
                       "knotb %k8,%k3",
                       "kandd %k3,%k2,%xmm1",
                       ".intel_syntax noprefix\nfld byte ptr [rcx]",
                       "vshufpd $1,%ymm3,%ymm2,%xmm1",
                       "vaddps %ymm32,%ymm4,%ymm2",
                       "vaddps %zmm3,%zmm6,%zmm2{%k0}",
                       "vaddps %zmm3,%zmm6,%zmm2{z}",
                       "vaddps %zmm3,%zmm6,%zmm2{%k2}{%k1}",
                       "vaddps %zmm3,%zmm6{%k3},%zmm2",
                       "vaddps %zmm3{1to16},%zmm6,%zmm2",
                       "vaddps (%rdi){1to8},%zmm6,%zmm2",
                       "vmovdqu32 %zmm19,128(%r8){%k4}{z}",
                       "vaddps %zmm3,%zmm6",
                       ".code32\nvaddps %zmm9,%zmm6,%zmm2",
                       ".intel_syntax noprefix\nvaddps zmm1,zmm2,zmm32",
                       ".intel_syntax noprefix\nvaddps zmm1,zmm2,[rax+zmm32]",
                       "movl (%rax,%zmm0,4),%eax",
                       "{mvex} vgatherdps (%zmm4),%zmm2{%k3}",
                       "{mvex} vgatherdps (%rax,%ymm4,4),%zmm2{%k3}",
                       "{mvex} movl (%rax),%eax",
                       "{evex} clevict0 (%rax)",
                       ".intel_syntax noprefix\nmov eax,[zmm0+rax]",
                       ".intel_syntax noprefix\n{mvex} vgatherdps zmm2{k3},[zmm4+zmm5]",
                       "vgatherdps %ymm1,(%rcx,%ymm1,4),%ymm2",
                       "vgatherdps %ymm2,(%rcx,%ymm1,4),%ymm2",
                       "vgatherdps %ymm3,(%rcx,%ymm2,4),%ymm2",
                       "vgatherdps %ymm3,(%rcx,%xmm1,4),%ymm2",
                       "vgatherdps %ymm3,(%rcx,%ymm17,4),%ymm2",
                       "vgatherdps (%rcx,%zmm1,4),%zmm2",
                       "vscatterdpd %zmm2,(%rcx,%zmm1,4){%k1}",
                       "vgatherpf0dps (%rcx,%ymm4,4){%k3}",
                       ".code32\nvgatherdps (%ecx,%zmm8,4),%zmm2{%k3}",
                       ".code16\nvgatherdps (%bx,%zmm1,4),%zmm2{%k3}",
                       ".intel_syntax noprefix\nvgatherdps ymm2,k0,[rcx+ymm4*4]",
                       ".intel_syntax noprefix\nvscatterdps [rcx+ymm4*4],k3,zmm2",
                       ".intel_syntax noprefix\nvaddps ymm2,ymm3,[rax+xmm1*4]",
                       ".code16 32",
                       ".code32\nmovq %rdi,%rax",
                       ".code16\nmovw %r8w,%ax",
                       ".code16\nmovb %dil,%dl",
                       ".code16\nmovl (%bx,%si,2),%eax",
                       ".code16\nmovw (%bx,%bp),%ax",
                       ".code32\nmovl (%rsp),%ecx",
                       ".code64\nmovw (%bx),%dx",
                       ".code16\nmovw (%sp),%ax",
                       ".code16\nmovw (%eax,%si),%cx",
                       ".code32\nmovaps %xmm8,%xmm1",
                       ".code32\npushq $1",
                       ".code32\ncdqe",
                       ".code32\ncall *%r8",
                       ".code16\njmp 1f\n.zero 32768\n1: ret",
                       ".code32\n.intel_syntax noprefix\nmov esi,[ebx+di]",
                       ".code16\nmovw 65536,%bx",
                       "popcntl %ecx,%rax",
                       ".intel_syntax noprefix\nvaddps ymm0,ymm2,xmmword ptr [rdi]",
                       ".size name,.-name"};
  for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
    reject(bad[i], strlen(bad[i]));
  }
  reject("nop\0ret", 7);
  reject(NULL, 0);
  /* Exercise local rel16 and rel32 branches, addressing overrides in both
   * directions, a BP zero displacement, and restoration of long mode. */
  const char modes[] = ".code16\n1: movw 3(%bp,%di),%cx\nmovw (%bp),%ax\n"
                       "movl (%ebx,%esi,4),%ecx\njnz 1b\ncall 2f\n.byte 0\n2: ret\n"
                       ".code32\n.intel_syntax noprefix\nmov ax,word ptr [di+bx+8]\n"
                       "mov ecx,dword ptr [ebp]\njmp 3f\n.byte 0\n3: ret\n"
                       ".code64\nmov r9,[r8+8]\nret\n";
  const unsigned char expected[] = {
      0x8b, 0x4b, 3, 0x8b, 0x46, 0,    0x67, 0x66, 0x8b, 0x0c, 0xb3, 0x0f, 0x85, 0xf1,
      0xff, 0xe8, 1, 0,    0,    0xc3, 0x67, 0x66, 0x8b, 0x41, 8,    0x8b, 0x4d, 0,
      0xe9, 1,    0, 0,    0,    0,    0xc3, 0x4d, 0x8b, 0x48, 8,    0xc3};
  unsigned char *mixed = NULL;
  size_t length = 0;
  char diagnostic[256];
  const char loads[] = "{load} addl %edx,%eax\n{load} subq %r9,%r10\nrex.W nop\n"
                       ".intel_syntax noprefix\n{load} mov ax,dx\n{load} cmp al,dl\n";
  const unsigned char load_bytes[] = {0x03, 0xc2, 0x4d, 0x2b, 0xd1, 0x48,
                                      0x90, 0x66, 0x8b, 0xc2, 0x3a, 0xc2};
  assert(ziran_asm_x86_64(loads, sizeof loads - 1, &mixed, &length, diagnostic,
                          sizeof diagnostic));
  assert(length >= 64 + sizeof load_bytes &&
         !memcmp(mixed + 64, load_bytes, sizeof load_bytes));
  free(mixed);
  const char extra[] = "inb $90,%al\noutw %ax,%dx\ninsb %dx,(%rdi)\nrep outsl\n"
                       "vpermil2ps $1,%xmm4,(%rax),%xmm6,%xmm2\n"
                       "{evex} vcvtpd2phy 0x20(%rax),%xmm2\n"
                       "{evex} vcvtusi2shq 8(%rax),%xmm6,%xmm2\n"
                       "{evex} vfpclassphz $0xA5,0x40(%rax),%k2{%k3}\n"
                       ".intel_syntax noprefix\nvpermil2ps xmm2,xmm6,[rax],xmm4,1\n";
  const char enc[] = "\xe4\x5a\x66\xef\x6c\xf3\x6f\xc4\xe3\x49\x48\x10\x41"
                     "\x62\xf5\xfd\x28\x5a\x50\x01\x62\xf5\xce\x08\x7b\x50\x01"
                     "\x62\xf3\x7c\x4b\x66\x50\x01\xa5\xc4\xe3\x49\x48\x10\x41";
  assert(ziran_asm_x86_64(extra, sizeof extra - 1, &mixed, &length, diagnostic,
                          sizeof diagnostic));
  assert(length >= 64 + sizeof enc - 1 && !memcmp(mixed + 64, enc, sizeof enc - 1));
  free(mixed);
  assert(ziran_asm_x86_64(modes, sizeof modes - 1, &mixed, &length, diagnostic,
                          sizeof diagnostic));
  assert(length >= 64 + sizeof expected &&
         !memcmp(mixed + 64, expected, sizeof expected));
  free(mixed);
  const char extensions[] = "tilezero %tmm1\nbndcl (%rax),%bnd1\nfxch.ddc8 %st(3)\n"
                            ".intel_syntax noprefix\ntilezero tmm1\nbndcl bnd1,[rax]\n"
                            "fxch.ddc8 st,st(3)\n";
  const unsigned char ext[] = {0xc4, 0xe2, 0x7b, 0x49, 0xc8, 0xf3, 0xf, 0x1a, 8, 0xdd, 0xcb};
  assert(ziran_asm_x86_64(extensions, sizeof extensions - 1, &mixed, &length,
                          diagnostic, sizeof diagnostic));
  assert(length >= 64 + 2 * sizeof ext && !memcmp(mixed + 64, ext, sizeof ext) &&
         !memcmp(mixed + 64 + sizeof ext, ext, sizeof ext));
  free(mixed);
  /* Mask and floating-point encodings are checked without executing them. */
  const char fp[] = "fldl (%rdi)\nfadd %st(3),%st\nfstpt (%rsi)\n"
                    "kandw %k3,%k6,%k2\nkshiftrd $5,%k3,%k2\n.intel_syntax noprefix\n"
                    "fld qword ptr [rdi]\nfadd st,st(3)\nfstp tbyte ptr [rsi]\n"
                    "kandw k2,k6,k3\nkshiftrd k2,k3,5\n";
  const unsigned char fp_bytes[] = {0xdd, 7,    0xd8, 0xc3, 0xdb, 0x3e, 0xc5, 0xcc,
                                    0x41, 0xd3, 0xc4, 0xe3, 0x79, 0x31, 0xd3, 5};
  assert(ziran_asm_x86_64(fp, sizeof fp - 1, &mixed, &length, diagnostic,
                          sizeof diagnostic));
  assert(length >= 64 + 2 * sizeof fp_bytes &&
         !memcmp(mixed + 64, fp_bytes, sizeof fp_bytes) &&
         !memcmp(mixed + 64 + sizeof fp_bytes, fp_bytes, sizeof fp_bytes));
  free(mixed);
  /* Compare both dialects, including high registers, a compressed SIB
   * displacement, memory and mask destinations and forced EVEX encoding. */
  const char wide[] =
      "vaddps 508(%r13,%r11,4){1to16},%zmm26,%zmm31{%k1}{z}\n"
      "vmovdqu32 %zmm19,128(%r8){%k4}\nvpcmpgtb %zmm3,%zmm6,%k2{%k3}\n"
      "{evex} vaddps %ymm3,%ymm6,%ymm2\n.intel_syntax noprefix\n"
      "vaddps zmm31{k1}{z},zmm26,dword ptr [r13+r11*4+508]{1to16}\n"
      "vmovdqu32 zmmword ptr [r8+128]{k4},zmm19\nvpcmpgtb k2{k3},zmm6,zmm3\n"
      "{evex} vaddps ymm2,ymm6,ymm3\n";
  const unsigned char wide_bytes[] = {0x62, 0x01, 0x2c, 0xd1, 0x58, 0x7c, 0x9d,
                                      0x7f, 0x62, 0xc1, 0x7e, 0x4c, 0x7f, 0x58,
                                      0x02, 0x62, 0xf1, 0x4d, 0x4b, 0x64, 0xd3,
                                      0x62, 0xf1, 0x4c, 0x28, 0x58, 0xd3};
  assert(ziran_asm_x86_64(wide, sizeof wide - 1, &mixed, &length, diagnostic,
                          sizeof diagnostic));
  assert(length >= 64 + 2 * sizeof wide_bytes &&
         !memcmp(mixed + 64, wide_bytes, sizeof wide_bytes) &&
         !memcmp(mixed + 64 + sizeof wide_bytes, wide_bytes, sizeof wide_bytes));
  free(mixed);
  /* AVX2 uses a vector mask, AVX-512 a nonzero opmask. The physical
   * data width, index width and scale need not be the same. */
  const char gathers[] =
      "vgatherdps %ymm6,1(%rcx,%ymm4,4),%ymm2\n"
      "vpgatherdq 8(%rcx,%ymm4,4),%zmm2{%k3}\n"
      "vscatterpf1qpd 8(%rcx,%zmm4,4){%k3}\n"
      ".intel_syntax noprefix\nvgatherdps ymm2,[rcx+ymm4*4+1],ymm6\n"
      "vpgatherdq zmm2{k3},[rcx+4*ymm4+8]\n"
      "vscatterpf1qpd [rcx+zmm4*4+8],k3\n";
  const unsigned char vsib[] = {0xc4, 0xe2, 0x4d, 0x92, 0x54, 0xa1, 1,
                                0x62, 0xf2, 0xfd, 0x4b, 0x90, 0x54, 0xa1, 1,
                                0x62, 0xf2, 0xfd, 0x4b, 0xc7, 0x74, 0xa1, 1};
  assert(ziran_asm_x86_64(gathers, sizeof gathers - 1, &mixed, &length, diagnostic,
                          sizeof diagnostic));
  assert(length >= 64 + 2 * sizeof vsib && !memcmp(mixed + 64, vsib, sizeof vsib) &&
         !memcmp(mixed + 64 + sizeof vsib, vsib, sizeof vsib));
  free(mixed);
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
