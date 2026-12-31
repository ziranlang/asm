#include "../ziran_asm.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(const char *src, const char *expected, size_t count) {
  unsigned char *object;
  size_t len;
  char error[256];
  int ok = ziran_asm_x86_64(src, strlen(src), &object, &len, error, sizeof error);
  if (!expected) {
    assert(!ok && !len && !object && *error);
    return;
  }
  if (!ok || len < 64 + count || memcmp(object + 64, expected, count)) {
    fprintf(stderr, "%s: %s\n", src, ok ? "unexpected encoding" : error);
    abort();
  }
  free(object);
}

#define MATCH(src, bytes) check(src, bytes, sizeof(bytes) - 1)
#define INVALID(src) check(src, NULL, 0)
int main(void) {
  MATCH("jmp 129", "\xeb\x7f");
  MATCH("jmp 130", "\xe9\x7d\0\0\0");
  MATCH("jmp -126", "\xeb\x80");
  MATCH("jmp -127", "\xe9\x7c\xff\xff\xff");
  MATCH("1: nop\nloop 1b", "\x90\xe2\xfd");
  MATCH("loopel 1f\n.byte 0\n1: ret", "\x67\xe1\x01\0\xc3");
  MATCH(".intel_syntax noprefix\njne short done\nnop\ndone: ret", "\x75\x01\x90\xc3");
  MATCH(".code16\naddr32 loopne 0", "\x67\xe0\xfd");
  MATCH(".code32\ndata16 addr16 loop 0", "\x66\x67\xe2\xfc");
  MATCH(".code16\ndata32 ja 0x12345678", "\x66\x0f\x87\x71\x56\x34\x12");
  MATCH(".code32\ncall 0xffffffff", "\xe8\xfa\xff\xff\xff");
  MATCH("xbegin 0", "\x66\xc7\xf8\xfb\xff");
  MATCH("xbegin 0x10000", "\xc7\xf8\xfa\xff\0\0");
  MATCH("jrcxz 2", "\xe3\0");
  MATCH("jecxz 3", "\x67\xe3\0");
  MATCH("enterw $0xa55a,$0xa6", "\x66\xc8\x5a\xa5\xa6");
  MATCH(".intel_syntax noprefix\nenter 0xa55a,0xa6", "\xc8\x5a\xa5\xa6");
  MATCH(".code16\nlcalll $0xbc9a,$0x78563412", "\x66\x9a\x12\x34\x56\x78\x9a\xbc");
  MATCH(".code32\n.intel_syntax noprefix\ndata16 jmp far 0x3412,0x7856", "\x66\xea\x12\x34\x56\x78");
  MATCH("rex.w lcall *(%rax)", "\x48\xff\x18");
  MATCH(".intel_syntax noprefix\njmp far fword ptr [rax]", "\xff\x28");
  MATCH(".intel_syntax noprefix\ndata16 push 0xa55a\ndata16 leave\ndata16 ret 8", "\x66\x68\x5a\xa5\x66\xc9\x66\xc2\x08\0");
  MATCH(".intel_syntax noprefix\ndata64 ret far 8", "\x48\xca\x08\0");
  MATCH("lretw\niretl\niretq", "\x66\xcb\xcf\x48\xcf");
  MATCH(".code32\n.intel_syntax noprefix\ndata16 pop cs", "\x66\x0f");
  MATCH("movq %cr8,%r9\nmovq %r15,%dr7", "\x45\x0f\x20\xc1\x41\x0f\x23\xff");
  MATCH("sal.altb $0x5a,(%rax)\ntest.altw $0x5aa5,(%rax)", "\xc0\x30\x5a\x66\xf7\x08\xa5\x5a");
  MATCH("mov.o64 %ds,(%rax)\nmov.o16 (%rax),%ds", "\x48\x8c\x18\x66\x8e\x18");
  MATCH("nopw\nlfence_e9\nreservednop_0f1a %bx,(%rax)", "\x66\x90\x0f\xae\xe9\x66\x0f\x1a\x18");
  MATCH(".code16\nxchgl %eax,%eax", "\x66\x90");
  MATCH("xchgl %eax,%eax", "\x87\xc0");
  MATCH("vprefetchnta.knc (%rax)\n{mvex} vprefetchnta (%rax)", "\xc5\xf8\x18\0\x62\xf1\x78\x08\x18\0");
  MATCH("movabsq 0x1234567887654321,%rax", "\x48\xa1\x21\x43\x65\x87\x78\x56\x34\x12");
  MATCH("jkzd 5,%k3", "\xc4\xe0\x60\x74\0");
  MATCH(".intel_syntax noprefix\njknzd k4,0x107", "\xc5\xd8\x85\0\x01\0\0");
  MATCH(".intel_syntax noprefix\n1: jknzd k7,short 1b", "\xc4\xe0\x40\x75\xfb");
  MATCH(".code16\njmpe 0x1234\njmpel *(%bx)", "\x0f\xb8\x34\x12\x66\x0f\0\x37");
  MATCH(".code32\nsvdc %cs,(%eax)\nrsdc (%eax),%cs", "\x0f\x78\x08\x0f\x79\x08");
  MATCH(".code32\naaa\naam\naad $9\ninc %ebx\npushaw", "\x37\xd4\x0a\xd5\x09\x43\x66\x60");
  MATCH(".code16\nxlatb (%bx)\naddr32 rep xsha1", "\xd7\x67\xf3\x0f\xa6\xc8");
  MATCH(".code32\naddr16 movb 0x3412,%al", "\x67\xa0\x12\x34");
  MATCH(".code32\nadd.82b $0x5a,(%eax)\numovw %bx,(%eax)", "\x82\0\x5a\x66\x0f\x11\x18");
  MATCH(".code32\nxbtsw (%eax),%bx\ncmpxchg486b %bl,(%eax)", "\x66\x0f\xa6\x18\x0f\xa6\x18");
  MATCH("orw $0xffa5,(%rax)\naadd %ebx,(%rax)", "\x66\x83\x08\xa5\x0f\x38\xfc\x18");
  MATCH("addr32 monitor\naddr32 rep montmul", "\x67\x0f\x01\xc8\x67\xf3\x0f\xa6\xc0");
  MATCH("addr32 rep movsb\naddr32 rep stosq", "\x67\xf3\xa4\x67\xf3\x48\xab");
  MATCH("addr32 repz cmpsb\naddr32 repnz scasb", "\x67\xf3\xa6\x67\xf2\xae");
  MATCH("reservednop_0f1c.f3 %eax,(%rax,%rcx,2)", "\xf3\x0f\x1c\x04\x48");
  INVALID(".code32\njkzd 1,%k1");
  INVALID(".intel_syntax noprefix\njkzd k1,short 133");
  INVALID("addr16 monitor");
  INVALID("addr32 nop");
  INVALID("xlatb (%rax)");
  INVALID("aaa");
  INVALID(".code32\nadd.82b $256,(%eax)");
  INVALID("lcall $2,$1");
  INVALID("enterq $8,$256");
  INVALID(".code32\niretq");
  INVALID(".intel_syntax noprefix\ncall far qword ptr [rax]");
  INVALID(".intel_syntax noprefix\nret far 0x10000");
  INVALID("jcxz 4");
  INVALID(".code32\njrcxz 0");
  INVALID(".code16\nloopq 0");
  INVALID(".code16\njmp 0x10000");
  INVALID("jmp 0x80000005");
  INVALID("loop 130");
  INVALID("loop 1f\n.zero 128\n1: ret");
  INVALID(".intel_syntax noprefix\njmp short 130");
  INVALID(".intel_syntax noprefix\ncall short 1");
  INVALID("data16 data16 jmp 0");
  INVALID("data16 addr32 jmp 0");
  return 0;
}
