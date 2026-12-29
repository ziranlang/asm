#ifndef ZIRAN_ASM_SPECIAL_INC
#define ZIRAN_ASM_SPECIAL_INC

/* Segment stack operations use the stack operand size, independent of the
 * 16-bit selector. Long mode defaults to 64 without a REX.W prefix. */
static int x86_segment_stack(X86Output *o, const char *op, int id) {
  int pop = !strncmp(op, "pop", 3);
  if (!pop && strncmp(op, "push", 4)) {
    return 0;
  }
  const char *suffix = op + (pop ? 3 : 4);
  int bits = !*suffix ? o->mode : !strcmp(suffix, "w") ? 16
                                  : !strcmp(suffix, "l") ? 32
                                  : !strcmp(suffix, "q") ? 64 : 0;
  if (bits != 16 && bits != (o->mode == 64 ? 64 : 32)) {
    return 0;
  }
  /* The original 8086 POP CS is an encoder-only word form in iced. */
  if ((o->mode == 64 && id < 4) || (id == 1 && pop && bits != 16)) {
    return 0;
  }
  unsigned opcode = id < 4 ? 0x06 + 8 * id : 0x0fa0 + 8 * (id - 4);
  return x86_opcode(o, 0, bits == 64 ? 0 : bits, opcode + pop, (Operand){0},
                    (Operand){0});
}

static int x86_special(X86Output *o, const char *op, Operand d, Operand s) {
  if (d.kind == SEG && s.kind == NONE) {
    return x86_segment_stack(o, op, d.reg);
  }
  int load = d.kind != REG && d.kind != MEM;
  Operand special = load ? d : s, rm = load ? s : d;
  if (special.kind == SEG && o->mode != 64 && x86_mem(rm, 80) &&
      !strcmp(op, load ? "rsdc" : "svdc")) {
    return x86_modrm(o, 0, 0, load ? 0x0f79 : 0x0f78, special, rm);
  }
  int bits = rm.kind == MEM ? 16 : rm.width;
  /* 8C/8E always transfer a word in memory. The operand-size prefix
   * still distinguishes the instruction forms even for a memory operand. */
  if (special.kind == SEG && x86_mem(rm, 16) && (!load || special.reg != 1)) {
    int selector = !strcmp(op, "mov.o16") ? 16 : !strcmp(op, "mov.o32") ? 32
                   : !strcmp(op, "mov.o64") ? 64 : 0;
    if (selector) return x86_modrm(o, 0, selector, load ? 0x8e : 0x8c, special, rm);
  }
  if (strcmp(op, "mov") && !(bits == 16 && !strcmp(op, "movw")) &&
      !(bits == 32 && !strcmp(op, "movl")) && !(bits == 64 && !strcmp(op, "movq"))) {
    return 0;
  }
  if (special.kind == SEG) {
    if ((load && special.reg == 1) ||
        !(x86_mem(rm, 16) || (rm.kind == REG && bits != 8))) {
      return 0;
    }
    /* Only a word GPR destination needs an override in 32/64-bit code.
     * A 32-bit write already zero-extends the result in long mode. */
    int width = load || rm.kind == MEM || bits == 64 ? 0 : bits;
    return x86_modrm(o, 0, width, load ? 0x8e : 0x8c, special, rm);
  }
  if (rm.kind != REG || bits != (o->mode == 64 ? 64 : 32) || special.width != bits) {
    return 0;
  }
  int id = special.reg, opcode;
  switch (special.kind) {
  case CTRLREG:
    if (id != 0 && id != 2 && id != 3 && id != 4 && !(id == 8 && o->mode == 64)) {
      return 0;
    }
    opcode = 0x0f20;
    break;
  case DBGREG:
    if (id < 0 || id > 7) {
      return 0;
    }
    opcode = 0x0f21;
    break;
  case TESTREG:
    if (o->mode == 64 || id < 3 || id > 7) {
      return 0;
    }
    opcode = 0x0f24;
    break;
  default:
    return 0;
  }
  /* These transfers have an implicit GPR width, even in 16-bit code. */
  return x86_modrm(o, 0, 0, opcode + 2 * load, special, rm);
}
#endif
