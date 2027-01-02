/* Inspect the borrowed unit before the assembler releases its storage. */
#include "../ziran_asm.h"

static int linked(void *context, const ZiranAsmStep64 *steps, size_t n,
                  const ZiranAsmSection *sections, size_t count) {
  size_t *stats = context;
  if (!n || !count || stats[0] || steps[0].op != ZIRAN_ASM_JUMP ||
      steps[0].reg != ZIRAN_ASM_PROCESS_ENTRY || steps[0].condition != 16 ||
      !steps[0].operand || steps[0].operand >= n) {
    return 0;
  }
  for (size_t i = 0; i < n; i++) {
    if ((steps[i].op == ZIRAN_ASM_JUMP || steps[i].op == ZIRAN_ASM_CALL) &&
        (uint32_t)steps[i].operand >= n) {
      return 0;
    }
  }
  for (size_t i = 0; i < count; i++) {
    uint64_t begin = sections[i].base, end = begin + sections[i].size;
    if (!begin || end > UINT32_MAX) {
      return 0;
    }
    for (size_t j = 0; j < i; j++) {
      uint64_t other = sections[j].base;
      if (sections[i].size && sections[j].size && other < end &&
          begin < other + sections[j].size) {
        return 0;
      }
    }
    stats[sections[i].bytes ? 2 : 3] += sections[i].size;
  }
  stats[0] = n;
  stats[1] = count;
  return 1;
}

int voyager_unit(const ZiranNasmSource *sources, size_t count, size_t stats[4],
                 char *error, size_t capacity) {
  ZiranAsmUnit unit = {27, stats, linked};
  return ziran_asm_unit_nasm(sources, count, &unit, error, capacity);
}
