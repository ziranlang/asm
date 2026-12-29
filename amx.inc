/* AMX uses VEX.128.0F38.W0. Operands have already passed x86_valid. */
static int x86_amx(X86Output *o, const char *op, Operand d, Operand s, Operand t) {
  if (o->mode != 64) {
    return 0;
  }
  Operand none = {0};
  if (s.kind == NONE && t.kind == NONE) {
    if (!strcmp(op, "tilerelease")) {
      return d.kind == NONE && x86_simd(o, 1, 0, 0x3849, 0, 128, 0, none, none);
    }
    if (!strcmp(op, "tilezero")) {
      return d.kind == TMM && x86_simd(o, 1, 0xf2, 0x3849, 0, 128, 0, d, none);
    }
    if (!strcmp(op, "ldtilecfg") || !strcmp(op, "sttilecfg")) {
      return x86_mem(d, 512) &&
             x86_simd(o, 1, *op == 's' ? 0x66 : 0, 0x3849, 0, 128, 0, none, d);
    }
    return 0;
  }
  if (t.kind == NONE) {
    int store = !strcmp(op, "tilestored");
    int t1 = !strcmp(op, "tileloaddt1");
    Operand tile = store ? s : d, mem = store ? d : s;
    if ((!store && !t1 && strcmp(op, "tileloadd")) || tile.kind != TMM ||
        !x86_mem(mem, 0) || mem.base == 16) {
      return 0;
    }
    /* sibmem always needs a SIB byte, even with no stride register. */
    if (mem.index < 0) {
      mem.index = 4;
    }
    int prefix = store ? 0xf3 : t1 ? 0x66 : 0xf2;
    return x86_simd(o, 1, prefix, 0x384b, 0, 128, 0, tile, mem);
  }
  if (d.kind != TMM || s.kind != TMM || t.kind != TMM || d.reg == s.reg ||
      d.reg == t.reg || s.reg == t.reg) {
    return 0;
  }

  static const struct {
    const char *name;
    int prefix, code;
  } products[] = {
      {"tdpbf16ps", 0xf3, 0x385c}, {"tdpfp16ps", 0xf2, 0x385c},
      {"tdpbuud", 0, 0x385e},      {"tdpbusd", 0x66, 0x385e},
      {"tdpbsud", 0xf3, 0x385e},   {"tdpbssd", 0xf2, 0x385e},
      {"tcmmrlfp16ps", 0, 0x386c}, {"tcmmimfp16ps", 0x66, 0x386c},
  };

  for (size_t i = 0; i < sizeof(products) / sizeof(products[0]); ++i) {
    if (!strcmp(op, products[i].name)) {
      /* The last source occupies VEX.vvvv, the first source ModR/M.r/m. */
      return x86_simd(o, 1, products[i].prefix, products[i].code, 0, 128, t.reg, d, s);
    }
  }
  return 0;
}
