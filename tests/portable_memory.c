/* Run the current module directly, independent of the SDK host build. */
#include "../ziran_asm.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
  char source[8192], error[512], *program = NULL;
  size_t len = fread(source, 1, sizeof source, stdin);
  if (len == sizeof source || ferror(stdin)) {
    return 2;
  }
  if (!ziran_asm_lower_x86_64(source, len, argc == 2 && argv[1][0] == 'i', &program,
                              error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    return 1;
  }
  puts(program);
  free(program);
  return 0;
}
