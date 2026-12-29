#include "../ziran_asm.h"
#include <assert.h>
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
  assert(ok && len >= 64 + count && !memcmp(object + 64, expected, count));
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
