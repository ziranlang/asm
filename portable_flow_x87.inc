/* Encoding validation has already checked the ST operand combinations.
 * Retain memory descriptors so depth checks precede guest memory access. */
static int flow_x87(Assembler *a, const char *op, Operand *v, int n) {
  Operand d = v[0], s = v[1];
  if (d.kind == MEM || s.kind == MEM) {
    int load = !strcmp(op, "fld") || !strcmp(op, "flds") || !strcmp(op, "fldl");
    int pop = !strcmp(op, "fstp") || !strcmp(op, "fstps") || !strcmp(op, "fstpl");
    Operand m = d.kind == MEM ? d : s;
    if (!m.width && !a->intel) {
      m.width = op[strlen(op) - 1] == 'l' ? 64 : 32;
    }
    if ((!load && !pop) || (m.width != 32 && m.width != 64)) {
      return as_fail(a, "unsupported IR x87 memory operation");
    }
    Operand temp = {.kind = REG, .reg = ZIRAN_ASM_TEMP, .width = m.width};
    if (!flow_memory(a, "mov", load ? temp : m, load ? m : temp)) {
      return 0;
    }
    ZiranAsmStep64 *step = a->portable->steps + a->portable->used - 1;
    step->op = ZIRAN_ASM_X87;
    step->condition = load ? ZIRAN_FP_LOAD : ZIRAN_FP_STORE;
    return 1;
  }

  static const struct {
    const char *name;
    unsigned kind;
  } names[] = {{"emms", ZIRAN_FP_CLEAR},    {"fld1", ZIRAN_FP_ONE},
               {"fyl2x", ZIRAN_FP_LOG},     {"fpatan", ZIRAN_FP_ATAN},
               {"frndint", ZIRAN_FP_ROUND}, {"f2xm1", ZIRAN_FP_EXP},
               {"fscale", ZIRAN_FP_SCALE},  {"fsin", ZIRAN_FP_SIN},
               {"fcos", ZIRAN_FP_COS},      {"fsincos", ZIRAN_FP_SINCOS}};

  if (!n) {
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
      if (!strcmp(op, names[i].name)) {
        return flow_step(
            a, (ZiranAsmStep64){.op = ZIRAN_ASM_X87, .condition = names[i].kind});
      }
    }
  }
  if (n && d.kind == ST && (n == 1 || s.kind == ST)) {
    int i = n == 2 && !d.reg ? s.reg : d.reg;
    unsigned kind;
    if (!strcmp(op, "fld")) {
      kind = ZIRAN_FP_DUP;
    } else if (!strcmp(op, "fstp")) {
      kind = ZIRAN_FP_POP;
    } else if (!strcmp(op, "fxch")) {
      kind = ZIRAN_FP_SWAP;
    } else if (!strcmp(op, "faddp")) {
      kind = ZIRAN_FP_ADD_POP;
    } else if (!strcmp(op, "fsub") || !strcmp(op, "fsubr")) {
      int dst = n == 2 ? d.reg : 0, src = n == 2 ? s.reg : d.reg;
      int reverse = (!strcmp(op, "fsubr")) != (!a->intel && dst != 0);
      return flow_step(
          a, (ZiranAsmStep64){.op = ZIRAN_ASM_X87,
                              .condition = reverse ? ZIRAN_FP_RSUB : ZIRAN_FP_SUB,
                              .reg = dst,
                              .operand = src});
    } else {
      return as_fail(a, "unsupported IR x87 register operation");
    }
    return flow_step(
        a, (ZiranAsmStep64){.op = ZIRAN_ASM_X87, .condition = kind, .reg = i});
  }
  return as_fail(a, "unsupported IR x87 operation");
}
