/* Feed the same emitted C99 to a host compiler and the ZX compiler. */
#include "../ziran_asm.h"
#include <stdio.h>
#include <stdlib.h>

int main(void) {
  char source[65536], error[512], *program = NULL;
  size_t len = fread(source, 1, sizeof source, stdin);
  if (len == sizeof source || ferror(stdin)) {
    return 2;
  }
  if (!ziran_asm_lower_x86_64(source, len, 0, &program, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    return 1;
  }
  puts(program);
  free(program);
  return 0;
}
