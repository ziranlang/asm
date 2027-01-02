/* Keep both source fields explicit. A destructive copy into the destination
 * would corrupt aliased inputs such as vdivps ymm3,ymm4,ymm3. */
static int flow_ymm_memory(Assembler *a, Operand m, unsigned reg, int store) {
  if (!flow_packed_memory(a, m, reg, store, 0)) {
    return 0;
  }
  ZiranAsmStep64 *step = a->portable->steps + a->portable->used - 1;
  step->op = ZIRAN_ASM_YMM;
  step->width = 32;
  return 1;
}

static int flow_ymm(Assembler *a, const char *op, Operand *v, int n) {
  enum { TWO, THREE, CONTROL };

  static const struct {
    const char *name;
    unsigned kind, form;
  } ops[] = {
      {"vmovups", ZIRAN_XMM_COPY, TWO},        {"vmovdqu", ZIRAN_XMM_COPY, TWO},
      {"vcvtdq2ps", ZIRAN_XMM_INT_PS, TWO},    {"vcvttps2dq", ZIRAN_XMM_TRUNC_PS, TWO},
      {"vaddps", ZIRAN_XMM_ADD_PS, THREE},     {"vsubps", ZIRAN_XMM_SUB_PS, THREE},
      {"vmulps", ZIRAN_XMM_MUL_PS, THREE},     {"vdivps", ZIRAN_XMM_DIV_PS, THREE},
      {"vminps", ZIRAN_XMM_MIN_PS, THREE},     {"vmaxps", ZIRAN_XMM_MAX_PS, THREE},
      {"vandps", ZIRAN_XMM_AND, THREE},        {"vpand", ZIRAN_XMM_AND, THREE},
      {"vorps", ZIRAN_XMM_OR, THREE},          {"vpor", ZIRAN_XMM_OR, THREE},
      {"vxorps", ZIRAN_XMM_XOR, THREE},        {"vpxor", ZIRAN_XMM_XOR, THREE},
      {"vpaddd", ZIRAN_XMM_PADDD, THREE},      {"vpsubd", ZIRAN_XMM_PSUBD, THREE},
      {"vpslld", ZIRAN_XMM_PSLLD, CONTROL},    {"vpsrld", ZIRAN_XMM_PSRLD, CONTROL},
      {"vroundps", ZIRAN_YMM_ROUND, CONTROL},  {"vfmadd213ps", ZIRAN_YMM_FMA213, THREE},
      {"vfmadd231ps", ZIRAN_YMM_FMA231, THREE}};

  for (size_t j = 0; j < sizeof ops / sizeof *ops; j++) {
    if (strcmp(op, ops[j].name)) {
      continue;
    }
    unsigned kind = ops[j].kind, form = ops[j].form, imm = 0;
    if (n != (form == TWO ? 2 : 3)) {
      break;
    }
    for (int i = 0; i < n; i++) {
      Operand x = v[i];
      if (x.mask || x.zero || x.broadcast || x.rounding ||
          (x.kind == XMM && (x.width != 256 || (unsigned)x.reg >= 16)) ||
          (x.kind == MEM && x.width && x.width != 256)) {
        return as_fail(a, "unsupported YMM form");
      }
    }
    if (kind == ZIRAN_XMM_COPY && v[0].kind == MEM && v[1].kind == XMM) {
      return flow_ymm_memory(a, v[0], v[1].reg, 1);
    }
    if (v[0].kind != XMM || (form == THREE && v[1].kind != XMM)) {
      break;
    }
    if (form == CONTROL) {
      if (v[2].kind != IMM || v[2].symbol) {
        break;
      }
      imm = v[2].value & 255;
      if (kind == ZIRAN_YMM_ROUND && (imm & 7) > 1) {
        break;
      }
    }
    Operand last = v[form == THREE ? 2 : 1];
    if (last.kind == MEM) {
      if (kind == ZIRAN_XMM_COPY) {
        return flow_ymm_memory(a, last, v[0].reg, 0);
      }
      if (!flow_ymm_memory(a, last, 16, 0)) {
        return 0;
      }
      last.reg = 16;
    } else if (last.kind != XMM) {
      break;
    }
    unsigned first = form == THREE ? v[1].reg : last.reg;
    return flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_YMM,
                                         .width = 32,
                                         .reg = v[0].reg,
                                         .condition = kind,
                                         .operand = first | ((unsigned)last.reg << 8) |
                                                    (imm << 16)});
  }
  return as_fail(a, "unsupported IR YMM operation");
}
