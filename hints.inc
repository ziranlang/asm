/* Explicit selectors preserve the opcode when several hints share operands.
 * Usual NOP r/m and UD0 reg,r/m use the unary and system encoders. */
#ifndef ZIRAN_ASM_HINTS_INC
#define ZIRAN_ASM_HINTS_INC

static int x86_hint(X86Output *o, const char *op, Operand d, Operand s) {
  if (s.kind != NONE) {
    static const struct {
      const char *name;
      unsigned opcode;
    } reserved[] = {
        {"reservednop_0f0d", 0x0f0d}, {"reservednop_0f18", 0x0f18},
        {"reservednop_0f19", 0x0f19}, {"reservednop_0f1a", 0x0f1a},
        {"reservednop_0f1b", 0x0f1b}, {"reservednop_0f1c", 0x0f1c},
        {"reservednop_0f1d", 0x0f1d}, {"reservednop_0f1e", 0x0f1e},
        {"reservednop_0f1f", 0x0f1f},
    };

    if (*op != 'r' || s.kind != REG || s.width == 8 || !x86_rm(d, s.width)) {
      return 0;
    }
    if (!strcmp(op, "reservednop_0f1c.f3")) {
      return x86_modrm(o, 0xf3, s.width, 0x0f1c, s, d);
    }
    for (size_t i = 0; i < sizeof reserved / sizeof *reserved; ++i) {
      if (!strcmp(op, reserved[i].name)) {
        return x86_modrm(o, 0, s.width, reserved[i].opcode, s, d);
      }
    }
    return 0;
  }
  if (d.kind != NONE) {
    const size_t n = sizeof "prefetchreserved" - 1;
    return x86_mem(d, 8) && !strncmp(op, "prefetchreserved", n) && op[n] >= '3' &&
           op[n] <= '7' && !op[n + 1] && x86_group(o, 0, 0x0f0d, op[n] - '0', d);
  }
  if (!strcmp(op, "ud0")) {
    return x86_opcode(o, 0, 0, 0x0fff, d, s);
  }
  if (!strcmp(op, "nopw") || !strcmp(op, "nopd") || !strcmp(op, "nopq")) {
    int width = op[3] == 'w' ? 16 : op[3] == 'd' ? 32 : 64;
    return x86_opcode(o, 0, width, 0x90, d, s);
  }

  /* Each fence has seven alternate ModR/M bytes after its canonical one. */
  static const struct {
    const char *prefix, *digits;
    unsigned first;
  } fences[] = {{"lfence_e", "9abcdef", 0x0faee9},
                {"mfence_f", "1234567", 0x0faef1},
                {"sfence_f", "9abcdef", 0x0faef9}};

  for (size_t i = 0; i < sizeof fences / sizeof *fences; ++i) {
    if (!strncmp(op, fences[i].prefix, 8) && op[8] && !op[9]) {
      const char *digit = strchr(fences[i].digits, op[8]);
      return digit &&
             x86_opcode(o, 0, 0, fences[i].first + (digit - fences[i].digits), d, s);
    }
  }
  return 0;
}
#endif
