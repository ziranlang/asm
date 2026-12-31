/* Use the real assembler output buffer, including lower_emit's size limit. */
#include "../ziran_asm.c"
#include "../portable_mapping.inc"

int main(void) {
  Portable p = {0};
  Assembler a = {.portable = &p};
  int ok = lower_mapping_prelude(&a) &&
           fwrite(p.code.data, 1, p.code.len, stdout) == p.code.len;
  free(p.code.data);
  return !ok;
}
