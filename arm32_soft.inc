#include "arm32_soft_convert.inc"

/* Base PCS uses consecutive core words, least significant first. Emit only
 * the referenced routines, with the same return path as an indirect BLX. */
static int a32_soft_calls(a32_state *s) {
  for (int i = A32_SOFT_START; i < A32_EXTERNAL_COUNT; ++i) {
    if (!s->externals[i]) {
      continue;
    }
    const char *name = a32_external_names[i] + sizeof "__aeabi_" - 1;
    const char *result = strchr(name, '2') + 1;
    int wide = *result == 'd' || strchr(result, 'l');
    A32_OUT("if(r15==%d){x=r0|(r1<<32);", 131072 + 4 * i);
    if (!a32_soft_convert(s, name)) {
      return 0;
    }
    A32_OUT("r0=t&4294967295u;%sr15=r14;goto dispatch;}\n", wide ? "r1=t>>32;" : "");
  }
  return 1;
}
