#include "arm32_soft_convert.inc"
#include "arm32_soft_arithmetic.inc"

/* Base PCS uses consecutive core words, least significant first. Emit only
 * the referenced routines, with the same return path as an indirect BLX. */
static int a32_soft_calls(a32_state *s) {
  for (int i = A32_SOFT_START; i < A32_EXTERNAL_COUNT; ++i) {
    if (!s->externals[i]) {
      continue;
    }
    const char *name = a32_external_names[i] + sizeof "__aeabi_" - 1;
    const char *conversion = strchr(name, '2');
    int wide = 0;
    A32_OUT("if(r15==%d){", 131072 + 4 * i);
    if (conversion) {
      wide = conversion[1] == 'd' || strchr(conversion, 'l');
      A32_OUT("x=r0|(r1<<32);");
      if (!a32_soft_convert(s, name)) {
        return 0;
      }
    } else {
      wide = *name == 'd' && !strstr(name, "cmp");
      if (!a32_soft_arithmetic(s, name)) {
        return 0;
      }
    }
    if (*name != 'c') {
      A32_OUT("r0=t&4294967295u;%s", wide ? "r1=t>>32;" : "");
    }
    A32_OUT("r15=r14;goto dispatch;}\n");
  }
  return 1;
}
