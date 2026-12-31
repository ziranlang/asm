/* Standalone production emitter, before shared dispatch is wired. */
#include "../ziran_asm.c"
#include "../portable_files.inc"

int main(void) {
  Assembler a = {0};
  Portable portable = {0};
  a.portable = &portable;
  int ok = lower_files_prelude(&a) && fputs(portable.code.data, stdout) >= 0;
  free(portable.code.data);
  return !ok;
}
