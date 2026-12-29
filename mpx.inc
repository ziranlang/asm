/* MPX uses the code mode for pointer width. The shared encoder emits any
 * address override before the mandatory prefix and validates BND register IDs. */
static int x86_mpx(X86Output *o, const char *op, Operand d, Operand s) {
  int bits = o->mode == 64 ? 64 : 32;
  int store = d.kind == MEM;
  Operand bnd = store ? s : d, rm = store ? d : s;
  if (bnd.kind != BNDREG || (rm.kind == MEM && o->address != bits)) {
    return 0;
  }
  if (!strcmp(op, "bndmov")) {
    return (rm.kind == BNDREG || x86_mem(rm, 2 * bits)) &&
           x86_modrm(o, 0x66, 0, store ? 0x0f1b : 0x0f1a, bnd, rm);
  }
  if (!strcmp(op, store ? "bndstx" : "bndldx")) {
    /* MIB uses the index as a separate pointer. Its scale is ignored. */
    return rm.kind == MEM && rm.base != 16 &&
           x86_modrm(o, 0, 0, store ? 0x0f1b : 0x0f1a, bnd, rm);
  }
  if (store || !x86_rm(s, bits)) {
    return 0;
  }
  if (!strcmp(op, "bndmk")) {
    return s.kind == MEM && s.base != 16 && x86_modrm(o, 0xf3, 0, 0x0f1b, d, s);
  }
  if (!strcmp(op, "bndcl")) {
    return x86_modrm(o, 0xf3, 0, 0x0f1a, d, s);
  }
  if (!strcmp(op, "bndcu") || !strcmp(op, "bndcn")) {
    return x86_modrm(o, 0xf2, 0, op[4] == 'u' ? 0x0f1a : 0x0f1b, d, s);
  }
  return 0;
}
