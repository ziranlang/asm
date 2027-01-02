static int flow_packed_memory(Assembler *a, Operand m, int reg, int store,
                              int aligned) {
  Operand temp = {.kind = REG, .reg = ZIRAN_ASM_TEMP, .width = 64};
  if (!flow_memory(a, "mov", store ? m : temp, store ? temp : m)) {
    return 0;
  }
  ZiranAsmStep64 *step = a->portable->steps + a->portable->used - 1;
  step->op = ZIRAN_ASM_XMM;
  step->condition = store ? ZIRAN_XMM_STORE : ZIRAN_XMM_LOAD;
  if (aligned && a->portable->flow->unit->version >= 16) {
    step->condition |= ZIRAN_XMM_ALIGNED;
  }
  step->width = 128;
  step->reg = reg;
  return 1;
}

/* Legacy scalar SSE reads the low lane and preserves the destination's
 * other lanes, except memory loads and MOVD/MOVQ which zero the rest.
 * Normalize memory through TEMP to retain the ordinary relocation and
 * bounds checks, including a faulting source whose result is unused. */
static int flow_xmm(Assembler *a, const char *op, Operand d, Operand s, int shuffle) {
  static const struct {
    const char *name;
    unsigned kind, bits;
  } ops[] = {{"pshufd", ZIRAN_XMM_SHUFFLE, 128},
             {"shufps", ZIRAN_XMM_SHUF_PS, 128},
             {"addps", ZIRAN_XMM_ADD_PS, 128},
             {"subps", ZIRAN_XMM_SUB_PS, 128},
             {"mulps", ZIRAN_XMM_MUL_PS, 128},
             {"divps", ZIRAN_XMM_DIV_PS, 128},
             {"minps", ZIRAN_XMM_MIN_PS, 128},
             {"maxps", ZIRAN_XMM_MAX_PS, 128},
             {"cmpltps", ZIRAN_XMM_LT_PS, 128},
             {"andnps", ZIRAN_XMM_AND_NOT, 128},
             {"cvtdq2ps", ZIRAN_XMM_INT_PS, 128},
             {"cvttps2dq", ZIRAN_XMM_TRUNC_PS, 128},
             {"cvtps2dq", ZIRAN_XMM_ROUND_PS, 128},
             {"packssdw", ZIRAN_XMM_PACK_I16, 128},
             {"punpcklbw", ZIRAN_XMM_UNPACK_8, 128},
             {"punpcklwd", ZIRAN_XMM_UNPACK_16, 128},
             {"punpckldq", ZIRAN_XMM_UNPACK_32, 128},
             {"punpcklqdq", ZIRAN_XMM_UNPACK_64, 128},
             {"movmskps", ZIRAN_XMM_MASK_PS, 128},
             {"paddw", ZIRAN_XMM_PADDW, 128},
             {"psubw", ZIRAN_XMM_PSUBW, 128},
             {"paddd", ZIRAN_XMM_PADDD, 128},
             {"psubd", ZIRAN_XMM_PSUBD, 128},
             {"paddsw", ZIRAN_XMM_PADDSW, 128},
             {"pmullw", ZIRAN_XMM_PMULLW, 128},
             {"pmulhuw", ZIRAN_XMM_PMULHUW, 128},
             {"packuswb", ZIRAN_XMM_PACKUSWB, 128},
             {"pshufb", ZIRAN_XMM_PSHUFB, 128},
             {"pshuflw", ZIRAN_XMM_PSHUFLW, 128},
             {"pshufhw", ZIRAN_XMM_PSHUFHW, 128},
             {"psrlw", ZIRAN_XMM_PSRLW, 128},
             {"psraw", ZIRAN_XMM_PSRAW, 128},
             {"pslld", ZIRAN_XMM_PSLLD, 128},
             {"psrld", ZIRAN_XMM_PSRLD, 128},
             {"psllq", ZIRAN_XMM_PSLLQ, 128},
             {"psrlq", ZIRAN_XMM_PSRLQ, 128},
             {"pslldq", ZIRAN_XMM_PSLLDQ, 128},
             {"psrldq", ZIRAN_XMM_PSRLDQ, 128},
             {"pcmpeqb", ZIRAN_XMM_EQ_BYTE, 128},
             {"pmovmskb", ZIRAN_XMM_BYTE_MASK, 128},
             {"movsd", ZIRAN_XMM_MERGE, 64},
             {"movss", ZIRAN_XMM_MERGE, 32},
             {"movd", ZIRAN_XMM_INSERT, 32},
             {"movq", ZIRAN_XMM_INSERT, 64},
             {"movaps", ZIRAN_XMM_COPY, 128},
             {"movups", ZIRAN_XMM_COPY, 128},
             {"movapd", ZIRAN_XMM_COPY, 128},
             {"movupd", ZIRAN_XMM_COPY, 128},
             {"movdqa", ZIRAN_XMM_COPY, 128},
             {"movdqu", ZIRAN_XMM_COPY, 128},
             {"pxor", ZIRAN_XMM_XOR, 128},
             {"xorpd", ZIRAN_XMM_XOR, 128},
             {"xorps", ZIRAN_XMM_XOR, 128},
             {"pand", ZIRAN_XMM_AND, 128},
             {"andpd", ZIRAN_XMM_AND, 128},
             {"andps", ZIRAN_XMM_AND, 128},
             {"por", ZIRAN_XMM_OR, 128},
             {"orpd", ZIRAN_XMM_OR, 128},
             {"orps", ZIRAN_XMM_OR, 128},
             {"cvtsi2sd", ZIRAN_XMM_FROM_INT, 64},
             {"cvtsi2ss", ZIRAN_XMM_FROM_INT, 32},
             {"cvtsd2si", ZIRAN_XMM_ROUND_INT, 64},
             {"cvtss2si", ZIRAN_XMM_ROUND_INT, 32},
             {"cvttsd2si", ZIRAN_XMM_TRUNC, 64},
             {"cvttss2si", ZIRAN_XMM_TRUNC, 32},
             {"cvtsd2ss", ZIRAN_XMM_CONVERT, 32},
             {"cvtss2sd", ZIRAN_XMM_CONVERT, 64},
             {"ucomisd", ZIRAN_XMM_COMPARE, 64},
             {"ucomiss", ZIRAN_XMM_COMPARE, 32},
             {"comisd", ZIRAN_XMM_COMPARE, 64},
             {"comiss", ZIRAN_XMM_COMPARE, 32},
             {"addsd", ZIRAN_XMM_ADD, 64},
             {"addss", ZIRAN_XMM_ADD, 32},
             {"subsd", ZIRAN_XMM_SUB, 64},
             {"subss", ZIRAN_XMM_SUB, 32},
             {"mulsd", ZIRAN_XMM_MUL, 64},
             {"mulss", ZIRAN_XMM_MUL, 32},
             {"divsd", ZIRAN_XMM_DIV, 64},
             {"divss", ZIRAN_XMM_DIV, 32},
             {"minsd", ZIRAN_XMM_MIN, 64},
             {"minss", ZIRAN_XMM_MIN, 32},
             {"maxsd", ZIRAN_XMM_MAX, 64},
             {"maxss", ZIRAN_XMM_MAX, 32},
             {"sqrtsd", ZIRAN_XMM_SQRT, 64},
             {"sqrtss", ZIRAN_XMM_SQRT, 32}};

  unsigned kind = 0, bits = 0;
  for (size_t i = 0; i < sizeof ops / sizeof *ops; i++) {
    if (*op == *ops[i].name && !strcmp(op, ops[i].name)) {
      kind = ops[i].kind;
      bits = ops[i].bits;
      break;
    }
  }
  /* Extended operations arrive with an explicit selector and control. */
  if (!bits && shuffle >= 0 && a->portable->flow->unit->version >= 25 &&
      !strcmp(op, "extended")) {
    kind = ZIRAN_XMM_EXTENDED;
    bits = 128;
  }
  if (!bits || (d.kind == XMM && (d.width != 128 || (unsigned)d.reg >= 16)) ||
      (s.kind == XMM && (s.width != 128 || (unsigned)s.reg >= 16)) || d.mask ||
      s.mask || d.zero || s.zero || d.broadcast || s.broadcast || d.rounding ||
      s.rounding) {
    return as_fail(a, "unsupported IR vector form");
  }
  if (bits == 128) {
    if ((kind >= ZIRAN_XMM_SHUF_PS && a->portable->flow->unit->version < 20) ||
        (kind >= ZIRAN_XMM_PADDW && a->portable->flow->unit->version < 21)) {
      return as_fail(a, "unsupported packed SSE operation");
    }
    int mask = kind == ZIRAN_XMM_BYTE_MASK || kind == ZIRAN_XMM_MASK_PS;
    int permute = kind == ZIRAN_XMM_SHUFFLE || kind == ZIRAN_XMM_SHUF_PS ||
                  kind >= ZIRAN_XMM_PSHUFLW;
    if (kind >= ZIRAN_XMM_PSRLW && kind <= ZIRAN_XMM_PSRLDQ && s.kind == IMM &&
        !s.symbol) {
      shuffle = s.value & 255;
      s = d;
    }
    int aligned =
        !strcmp(op, "movdqa") || !strcmp(op, "movaps") || !strcmp(op, "movapd");
    int extended = a->portable->flow->unit->version >= 15;
    if (!extended && (kind >= ZIRAN_XMM_LOAD || d.kind != XMM || s.kind != XMM)) {
      return as_fail(a, "unsupported packed IR form");
    }
    if (mask && d.kind == REG && (unsigned)d.reg < 16 && s.kind == XMM) {
      return flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_XMM,
                                           .reg = d.reg,
                                           .operand = s.reg,
                                           .width = 128,
                                           .condition = kind});
    }
    if (kind == ZIRAN_XMM_COPY && d.kind == MEM && s.kind == XMM) {
      return flow_packed_memory(a, d, s.reg, 1, aligned);
    }
    if (d.kind != XMM || (s.kind != XMM && s.kind != MEM) || mask ||
        (permute && shuffle < 0)) {
      return as_fail(a, "unsupported packed IR operands");
    }
    if (s.kind == MEM) {
      if (kind == ZIRAN_XMM_COPY) {
        return flow_packed_memory(a, s, d.reg, 0, aligned);
      }
      if (!flow_packed_memory(a, s, 16, 0, 1)) {
        return 0;
      }
      s.reg = 16;
    }
    unsigned src = s.reg;
    if (permute) {
      src |= (unsigned)shuffle << 8;
    }
    return flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_XMM,
                                         .reg = d.reg,
                                         .operand = src,
                                         .width = 128,
                                         .condition = kind});
  }
  if (kind == ZIRAN_XMM_MERGE && s.kind == MEM) {
    kind = ZIRAN_XMM_INSERT;
  }
  if ((kind == ZIRAN_XMM_MERGE || kind == ZIRAN_XMM_INSERT) && d.kind != XMM) {
    kind = ZIRAN_XMM_EXTRACT;
  }
  int store = d.kind == MEM;
  if (store && kind != ZIRAN_XMM_EXTRACT) {
    return as_fail(a, "unsupported IR scalar store");
  }
  unsigned input = kind == ZIRAN_XMM_CONVERT    ? 96 - bits
                   : kind == ZIRAN_XMM_FROM_INT ? (unsigned)s.width
                                                : bits;
  if (kind == ZIRAN_XMM_ROUND_INT && a->portable->flow->unit->version < 16) {
    return as_fail(a, "unsupported IR rounded conversion");
  }
  int to_int = kind == ZIRAN_XMM_TRUNC || kind == ZIRAN_XMM_ROUND_INT;
  unsigned integer = to_int ? (unsigned)d.width : input;
  if (bits != 128 && (integer != 32 && integer != 64)) {
    return as_fail(a, "unsupported IR scalar width");
  }
  Operand temp = {.kind = REG, .reg = ZIRAN_ASM_TEMP, .width = input};
  if (s.kind == MEM) {
    if (!flow_memory(a, "mov", temp, s)) {
      return 0;
    }
    s = temp;
  }
  Operand target = store ? temp : d;
  if ((target.kind == REG) != (kind == ZIRAN_XMM_EXTRACT || to_int) ||
      (target.kind != REG && target.kind != XMM) || (s.kind != REG && s.kind != XMM)) {
    return as_fail(a, "unsupported IR scalar operands");
  }
  unsigned variant =
      kind | (s.kind == REG ? ZIRAN_XMM_GPR : 0) |
      ((to_int || kind == ZIRAN_XMM_FROM_INT) && integer == 64 ? ZIRAN_XMM_INT64 : 0);
  if (!flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_XMM,
                                     .reg = target.reg,
                                     .operand = s.reg,
                                     .width = bits,
                                     .condition = variant})) {
    return 0;
  }
  return !store || flow_memory(a, "mov", d, temp);
}
