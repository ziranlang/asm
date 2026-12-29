#include "../ziran_asm.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static unsigned read32(const unsigned char *p) {
  return p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16 | (unsigned)p[3] << 24;
}

static void reject(const char *source) {
  char error[128] = {0};
  unsigned char *data = (unsigned char *)source;
  size_t size = 123;
  assert(!ziran_asm_coff_x86_64(source, strlen(source), &data, &size, error, sizeof error));
  assert(!data && !size && *error);
}

#define PROC ".seh_proc f\nf:\n"
#define END ".seh_endprologue\nret\n.seh_endproc\n"
int main(void) {
  const char source[] = PROC "push %rbp\n.seh_pushreg %rbp\n" END
      ".seh_proc g\ng:\nsub $160,%rsp\n.seh_stackalloc 160\n"
      "mov %rbx,8(%rsp)\n.seh_savereg %rbx,8\n"
      "movdqa %xmm6,16(%rsp)\n.seh_savexmm %xmm6,16\n" END;
  const unsigned char expected[] = {1,1,1,0,1,0x50,0,0,
                                    1,18,6,0,18,0x68,1,0,12,0x34,1,0,7,1,20,0};
  char error[128];
  unsigned char *data;
  size_t size;
  assert(ziran_asm_coff_x86_64(source, strlen(source), &data, &size, error, sizeof error));
  assert(size > 140 && data[2] == 3 && !memcmp(data + 60, ".xdata", 6));
  unsigned pos = read32(data + 80);
  assert(read32(data + 76) == sizeof expected && pos <= size - sizeof expected);
  assert(!memcmp(data + pos, expected, sizeof expected));
  assert(!memcmp(data + 100, ".pdata", 6) && read32(data + 116) == 24 && data[132] == 6);
  free(data);
  assert(!ziran_asm_x86_64(source, strlen(source), &data, &size, error, sizeof error));
  reject(".seh_endproc");
  reject(".code32\n" PROC END);
  reject(".seh_proc wrong\nf:\n" END);
  reject(PROC ".seh_proc g\n" END);
  reject(PROC "ret\n.seh_endproc");
  reject(PROC ".seh_endprologue\nret");
  reject(PROC ".seh_endprologue\n.seh_pushreg %rbx\nret\n.seh_endproc");
  reject(PROC ".data\n.text\n" END);
  reject(PROC ".code16\n" END);
  reject(PROC ".seh_stackalloc 15\n" END);
  reject(PROC ".seh_savexmm %xmm6,8\n" END);
  reject(PROC ".seh_setframe %rbp,256\n" END);
  reject(PROC ".seh_pushreg %rax\n" END);
  reject(PROC ".space 256\n" END);
  return 0;
}
