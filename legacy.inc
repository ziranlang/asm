/* Instructions from pre-long-mode processors, plus alternate group-1 bytes.
 * Operand order is Intel throughout. */
static int x86_legacy(X86Output *o, const char *op, Operand d, Operand s) {
  if (o->mode == 64) return 0;
  Operand none = {0};
  if (d.kind == NONE && s.kind == NONE) {
    static const struct { const char *op; int byte, width; } fixed[] = {
      {"daa", 0x27, 0}, {"das", 0x2f, 0}, {"aaa", 0x37, 0}, {"aas", 0x3f, 0},
      {"salc", 0xd6, 0}, {"pusha", 0x60, 0}, {"popa", 0x61, 0},
      {"pushaw", 0x60, 16}, {"popaw", 0x61, 16}, {"pushal", 0x60, 32},
      {"popal", 0x61, 32}, {"pushad", 0x60, 32}, {"popad", 0x61, 32},
    };
    for (size_t i = 0; i < sizeof fixed / sizeof *fixed; ++i) {
      if (!strcmp(op, fixed[i].op)) {
        return x86_opcode(o, 0, fixed[i].width, fixed[i].byte, none, none);
      }
    }
  }
  if (s.kind == NONE && (!strcmp(op, "aam") || !strcmp(op, "aad"))) {
    if (d.kind == NONE) d = (Operand){.kind = IMM, .value = 10};
    return d.kind == IMM && x86_opcode(o, 0, 0, op[2] == 'm' ? 0xd4 : 0xd5, none, none) &&
           x86_immediate(o, d, 1, 8);
  }
  if (!strcmp(op, "jmpe") && s.kind == NONE) {
    int w = d.width ? d.width : o->mode;
    if (w != 16 && w != 32) return 0;
    /* The Itanium transition instruction carries a literal displacement. */
    if (d.kind == IMM) {
      return !d.symbol && x86_opcode(o, 0, w, 0x0fb8, none, none) &&
             x86_immediate(o, d, w / 8, w);
    }
    return x86_rm(d, w) && x86_group(o, w, 0x0f00, 6, d);
  }
  if (s.kind == IMM && x86_rm(d, 8)) {
    static const char *const names[] = {"add.82", "or.82", "adc.82", "sbb.82",
                                        "and.82", "sub.82", "xor.82", "cmp.82"};
    for (int i = 0; i < 8; ++i) {
      if (!strcmp(op, names[i])) {
        return x86_group(o, 8, 0x82, i, d) && x86_immediate(o, s, 1, 8);
      }
    }
  }
  int load = !strcmp(op, "xbts") || (!strcmp(op, "umov") && s.kind == MEM);
  Operand r = load ? d : s, rm = load ? s : d;
  int w = r.width;
  if (r.kind != REG || !x86_rm(rm, w)) return 0;
  if (!strcmp(op, "umov")) {
    return x86_modrm(o, 0, w, 0x0f10 + 2 * load + (w != 8), r, rm);
  }
  if (!strcmp(op, "cmpxchg486")) {
    return x86_modrm(o, 0, w, 0x0fa6 + (w != 8), r, rm);
  }
  return w != 8 && (load || !strcmp(op, "ibts")) &&
         x86_modrm(o, 0, w, load ? 0x0fa6 : 0x0fa7, r, rm);
}
