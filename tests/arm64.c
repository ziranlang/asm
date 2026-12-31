/* Exercise the standalone front end without SDK routing. */
#define ZIRAN_ASM_API
#include "../arm64.inc"
int main(void) {
  char source[65536], error[256], *program = NULL;
  size_t n = fread(source, 1, sizeof source, stdin);
  if (!ziran_asm_lower_aarch64(source, n, &program, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    return 1;
  }
  puts(program);
  free(program);
  return 0;
}
