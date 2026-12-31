/* LOCK is valid only on a writable memory destination. Keep the accepted
 * subset common to the encoder and the checked memory lowering. */
static int as_lockable(const char *op, Operand *v, int n) {
  if (n == 2 && !strcmp(op, "xchg")) {
    return v[0].kind == MEM || v[1].kind == MEM;
  }
  if (v[0].kind != MEM) {
    return 0;
  }
  if (n == 1) {
    return !strcmp(op, "inc") || !strcmp(op, "dec") || !strcmp(op, "neg") ||
           !strcmp(op, "not");
  }
  return n == 2 &&
         (!strcmp(op, "add") || !strcmp(op, "sub") || !strcmp(op, "adc") ||
          !strcmp(op, "sbb") || !strcmp(op, "and") || !strcmp(op, "or") ||
          !strcmp(op, "xor") || !strcmp(op, "xadd") || !strcmp(op, "cmpxchg"));
}

static int lower_exchange(Assembler *a, const char *op, Operand d, Operand s) {
  if (s.kind == MEM) {
    Operand tmp = d;
    d = s;
    s = tmp;
  }
  if (!d.width) {
    d.width = s.width;
  }
  if (!strcmp(op, "cmpxchg")) {
    Operand acc = {.kind = REG, .width = d.width, .reg = 0};
    /* Compare ACC - DEST. Even on failure x86 performs a write cycle to
     * memory. Resolve it before replacing an address held in ACC. */
    if (!lower_read(a, "x", acc, d.width) || !lower_read(a, "y", d, d.width) ||
        !lower_arithmetic(a, "cmp", d, 2) || !lower_emit(a, "if(zf){") ||
        !lower_read(a, "t", s, d.width) || !lower_write(a, d, "t") ||
        !lower_emit(a, "}else{")) {
      return 0;
    }
    return (d.kind != MEM || lower_write(a, d, "y")) && lower_write(a, acc, "y") &&
           lower_emit(a, "}\n");
  }
  if (!lower_read(a, "x", d, d.width) || !lower_read(a, "y", s, d.width)) {
    return 0;
  }
  if (!strcmp(op, "xadd")) {
    /* ADD leaves the old destination in x. If both operands name the same
     * register, only the final sum survives. */
    return lower_arithmetic(a, "add", d, 2) &&
           ((d.kind == REG && d.reg == s.reg) || lower_write(a, s, "x"));
  }
  return lower_write(a, d, "y") && lower_write(a, s, "x");
}
