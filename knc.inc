#ifndef ZIRAN_ASM_KNC_INC
#define ZIRAN_ASM_KNC_INC

/* Knights Corner scalar VEX instructions. The .knc selector distinguishes
 * the register counts from legacy encodings and eviction from MVEX. */
static int knc_sized(X86Output *o, const char *op, const char *name, int width) {
  size_t n = strlen(name);
  return !strcmp(op, name) || (!o->intel && !strncmp(op, name, n) &&
                               op[n] == (width == 64 ? 'q' : 'l') && !op[n + 1]);
}

static int x86_knc(X86Output *o, const char *op, Operand d, Operand s, Operand t) {
  if (o->mode != 64 || t.kind != NONE || d.evex || d.mask || d.zero || d.broadcast ||
      s.evex || s.mask || s.zero || s.broadcast) {
    return 0;
  }
  if (x86_mem(d, 8) && s.kind == NONE) {
    static const char *const prefetch[] = {
        "vprefetchnta",  "vprefetch0",  "vprefetch1",  "vprefetch2",
        "vprefetchenta", "vprefetche0", "vprefetche1", "vprefetche2"};
    for (int digit = 0; digit < 8; ++digit) {
      size_t len = strlen(prefetch[digit]);
      if (!strncmp(op, prefetch[digit], len) && (!op[len] || !strcmp(op + len, ".knc"))) {
        return x86_simd(o, 1, 0, 0x18, 0, 128, 0, (Operand){.reg = digit}, d);
      }
    }
    if (!strcmp(op, "clevict0.knc") || !strcmp(op, "clevict1.knc")) {
      return x86_simd(o, 1, op[7] == '0' ? 0xf2 : 0xf3, 0xae, 0, 128, 0,
                      (Operand){.reg = 7}, d);
    }
    return 0;
  }
  if (d.kind != REG || (d.width != 32 && d.width != 64)) {
    return 0;
  }
  int wide = d.width == 64;
  if (s.kind == NONE) {
    int delay = knc_sized(o, op, "delay", d.width);
    return (delay || knc_sized(o, op, "spflt", d.width)) &&
           x86_simd(o, 1, delay ? 0xf3 : 0xf2, 0xae, wide, 128, 0, (Operand){.reg = 6},
                    d);
  }
  if (!x86_rm(s, d.width)) {
    return 0;
  }
  /* Only the undocumented map 0F38 forms accept a memory source. */
  static const struct {
    const char *name;
    int prefix, code;
  } forms[] = {{"popcnt.knc", 0xf3, 0xb8},    {"tzcnt.knc", 0xf3, 0xbc},
               {"lzcnt.knc", 0xf3, 0xbd},     {"undoc.f3.f0", 0xf3, 0x38f0},
               {"undoc.f2.f0", 0xf2, 0x38f0}, {"undoc.f2.f1", 0xf2, 0x38f1}};
  if (s.kind == REG && knc_sized(o, op, "tzcnti", d.width)) {
    return x86_simd(o, 1, 0xf2, 0xbc, wide, 128, 0, d, s);
  }
  for (size_t i = 0; i < sizeof forms / sizeof *forms; ++i) {
    if (!strcmp(op, forms[i].name)) {
      return (s.kind == REG || forms[i].code > 255) &&
             x86_simd(o, 1, forms[i].prefix, forms[i].code, wide, 128, 0, d, s);
    }
  }
  return 0;
}

#endif
