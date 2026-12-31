/* Exercise the standalone front end without SDK routing. */
#ifdef A64_TEST_MODULE
#include "../ziran_asm.h"
#include <stdio.h>
#include <stdlib.h>
#else
#define ZIRAN_ASM_API
#include "../arm64.inc"
#endif
int main(void) {
  /* Read one past the frontend's 4 MiB limit so an oversized input cannot
   * silently succeed as a valid prefix missing its trailing definitions. */
  static char source[4194304 + 1];
  char error[256], *program = NULL;
  size_t n = fread(source, 1, sizeof source, stdin);
  if (ferror(stdin)) {
    perror("reading AArch64 input");
    return 1;
  }
  if (!ziran_asm_lower_aarch64(source, n, &program, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    return 1;
  }
  puts(program);
  free(program);
  return 0;
}
