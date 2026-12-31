#ifndef ZIRAN_ASM_API
#define ZIRAN_ASM_API
#endif
#include "../arm32.inc"

int main(void) {
  static char buf[1048576];
  char error[256], *program = NULL;
  size_t len = fread(buf, 1, sizeof buf, stdin);
  if (len == sizeof buf || ferror(stdin)) {
    return 2;
  }
  if (!ziran_asm_lower_arm(buf, len, &program, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    return 1;
  }
  puts(program);
  free(program);
  return 0;
}
