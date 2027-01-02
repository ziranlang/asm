/* The two source readers retain ownership of syntax, labels and binding. This
 * adapter only accepts operations whose entire effect fits the register IR. */
static int arm_ir_directive(const char *op) {
  return a32_in(
      ".text .global .globl .type .size .arch .cpu .syntax .arm .thumb .thumb_func",
      op);
}

static unsigned arm_ir_predicate(unsigned cc) {
  static const unsigned char predicates[] = {
      0, 1, 9, 6, 11, 12, 13, 14, 8, 7, 5, 2, 4, 3, ZIRAN_ARM_ALWAYS};
  return predicates[cc];
}

static int arm_ir_select(ZiranArmStep *r, const char *op, char **v, int n) {
  int set = !strncmp(op, "cset", 4), alias = set || op[1] != 's';
  if (n != (set ? 2 : alias ? 3 : 4)) {
    return 0;
  }
  int cc = a32_condition(v[n - 1]);
  if (!strcmp(v[n - 1], "nv")) {
    cc = 14;
  }
  if (cc < 0 || (alias && cc == 14)) {
    return 0;
  }
  r->width = a64_word_reg(v[0]) ? 32 : 64;
  for (int i = 0; i < n - 1; i++) {
    if (!a64_gpr(v[i], r->width)) {
      return 0;
    }
  }
  r->dst = a64_reg(v[0]);
  if (r->dst == 30) {
    return 0;
  }
  r->op = ZIRAN_ASM_CMOV;
  r->left = set ? 32 : a64_reg(v[1]);
  r->operand = alias ? r->left : a64_reg(v[2]);
  r->predicate = arm_ir_predicate(cc ^ alias);
  if (set) {
    r->transform = op[4] ? ZIRAN_ARM_INV : ZIRAN_ARM_INC;
  } else if (strstr(op, "inc")) {
    r->transform = ZIRAN_ARM_INC;
  } else if (strstr(op, "inv")) {
    r->transform = ZIRAN_ARM_INV;
  } else if (strstr(op, "neg")) {
    r->transform = ZIRAN_ARM_NEG;
  }
  return 1;
}

/* ARM32 permits an implicit left operand and reads the low byte of a
 * register count. AArch64 V aliases require a register, with matching width. */
static int arm_ir_shift(ZiranArmStep *r, const char *op, char **v, int n, int wide) {
  if (n != 3 && (wide || n != 2)) {
    return 0;
  }
  r->op = !strncmp(op, "ror", 3)   ? ZIRAN_ASM_ROR
          : !strncmp(op, "asr", 3) ? ZIRAN_ASM_SAR
          : !strncmp(op, "lsr", 3) ? ZIRAN_ASM_SHR
                                   : ZIRAN_ASM_SHL;
  r->width = wide && !a64_word_reg(v[0]) ? 64 : 32;
  for (int i = 0; i < n; ++i) {
    int reg = wide ? a64_reg(v[i]) : a32_reg(v[i]);
    if (reg < 0) {
      if (i != n - 1 || op[3] || *v[i] == '=') {
        return 0;
      }
      r->immediate = 1;
      if (wide) {
        return a64_num(v[i], &r->operand) && r->operand < r->width;
      }
      unsigned amount;
      if (!a32_number(v[i], &amount) || amount > 32 ||
          (amount == 32 && r->op != ZIRAN_ASM_SHR && r->op != ZIRAN_ASM_SAR)) {
        return 0;
      }
      r->operand = amount;
    } else if (wide ? !a64_gpr(v[i], r->width) || (!i && reg == 30) : reg >= 13) {
      return 0;
    } else if (i == n - 1) {
      r->operand = reg;
    } else {
      r->left = reg;
      if (!i) {
        r->dst = reg;
      }
    }
  }
  return 1;
}

/* AArch64 keeps the modifier and count in one token. ARM32 splits them
 * and can use a third register, including the destination, for the count. */
static int arm_ir_modifier(ZiranArmStep *r, char **v, int n, int wide) {
  const char *name = v[n];
  int arithmetic =
      r->op == ZIRAN_ASM_ADD || r->op == ZIRAN_ASM_SUB || r->op == ZIRAN_ASM_CMP;
  if (r->op == ZIRAN_ASM_IMUL ||
      (wide && r->op == ZIRAN_ASM_MOV && !(r->flags & ZIRAN_ARM_INVERT_RIGHT)) ||
      (!wide && strlen(name) != 3)) {
    return 0;
  }
  if (!strncmp(name, "lsl", 3) || (!wide && !strcmp(name, "asl"))) {
    r->transform = ZIRAN_ASM_SHL;
  } else if (!strncmp(name, "lsr", 3)) {
    r->transform = ZIRAN_ASM_SHR;
  } else if (!strncmp(name, "asr", 3)) {
    r->transform = ZIRAN_ASM_SAR;
  } else if (!strncmp(name, "ror", 3) && (!wide || !arithmetic)) {
    r->transform = ZIRAN_ASM_ROR;
  } else {
    return 0;
  }
  if (wide) {
    uint64_t amount;
    if (!a64_num(name + 3, &amount) || amount >= r->width) {
      return 0;
    }
    if (r->immediate) {
      if (!arithmetic || r->transform != ZIRAN_ASM_SHL || (amount && amount != 12) ||
          r->operand > 4095) {
        return 0;
      }
      r->operand <<= amount;
      r->transform = 0;
    } else {
      r->operand |= amount << 32;
    }
  } else {
    if (r->immediate) {
      return 0;
    }
    int reg = a32_reg(v[n + 1]);
    unsigned amount;
    if (reg >= 0 && reg < 13) {
      amount = ZIRAN_ARM_COUNT_REG + reg;
    } else if (reg >= 0 || *v[n + 1] == '=' || !a32_number(v[n + 1], &amount) ||
               amount > 32 ||
               (amount == 32 && r->transform != ZIRAN_ASM_SHR &&
                r->transform != ZIRAN_ASM_SAR)) {
      return 0;
    }
    r->operand |= (uint64_t)amount << 32;
  }
  return 1;
}

/* Byte, halfword and word extensions read Wm even for a 64-bit result. */
static int arm_ir_extend(ZiranArmStep *r, const char *name, const char *source) {
  if ((*name != 's' && *name != 'u') || strncmp(name + 1, "xt", 2) || !name[3]) {
    return 0;
  }
  const char *sizes = "bhwx";
  const char *size = strchr(sizes, name[3]);
  uint64_t amount = 0;
  int standalone = r->op == ZIRAN_ASM_MOV;
  if (!size || (name[4] && (standalone || !a64_num(name + 4, &amount) || amount > 4))) {
    return 0;
  }
  if (standalone) {
    if (name[3] == 'x' || (name[3] == 'w' && r->width != 64) ||
        (!a64_gpr(source, 32) && !a64_gpr(source, r->width))) {
      return 0;
    }
  } else if ((r->op != ZIRAN_ASM_ADD && r->op != ZIRAN_ASM_SUB &&
              r->op != ZIRAN_ASM_CMP) ||
             !a64_gpr(source, name[3] == 'x' ? r->width : 32)) {
    return 0;
  }
  r->transform = (*name == 's' ? ZIRAN_ARM_SXTB : ZIRAN_ARM_UXTB) + (size - sizes);
  r->operand = (amount << 32) | (unsigned)a64_reg(source);
  return 1;
}

/* Normalize literal construction and register slices to the same operation.
 * The old destination is an explicit input for every preserving insert. */
static int arm_ir_field(ZiranArmStep *r, const char *op, char **v, int n, int wide) {
  if (n < 2) {
    return 0;
  }
  int d = wide ? a64_reg(v[0]) : a32_reg(v[0]);
  if (d < 0 || (wide ? d == 30 || d == 31 : d >= 13)) {
    return 0;
  }
  r->dst = d;
  r->width = wide && !a64_word_reg(v[0]) ? 64 : 32;
  ArmField field;
  if (*op == 'm') {
    uint64_t shift = !strcmp(op, "movt") ? 16 : 0;
    if ((n != 2 && !(wide && n == 3)) || !a64_num(v[1], &r->operand) ||
        r->operand > UINT16_MAX ||
        (n == 3 && (strncmp(v[2], "lsl#", 4) || !a64_num(v[2] + 3, &shift) ||
                    shift % 16 || shift >= r->width))) {
      return 0;
    }
    r->immediate = 1;
    if (op[3] != 'k' && op[3] != 't') {
      r->op = ZIRAN_ASM_MOV;
      r->operand <<= shift;
      if (op[3] == 'n') {
        r->operand = ~r->operand;
        if (r->width == 32) {
          r->operand &= UINT32_MAX;
        }
      }
      return 1;
    }
    field = (ArmField){0, shift, 16};
  } else {
    int clear = !strcmp(op, "bfc");
    uint64_t x, y;
    if (n != 4 - clear || !a64_num(v[n - 2], &x) || !a64_num(v[n - 1], &y) ||
        !arm_field_layout(op, r->width, x, y, &field)) {
      return 0;
    }
    if (clear) {
      r->immediate = 1;
    } else {
      int reg = wide ? a64_reg(v[1]) : a32_reg(v[1]);
      if (reg < 0 || (wide ? !a64_gpr(v[1], r->width) : reg >= 13)) {
        return 0;
      }
      r->operand = reg;
    }
  }
  r->op = *op == 'b' || *op == 'm' ? ZIRAN_ASM_OR : ZIRAN_ASM_MOV;
  r->left = d;
  r->transform = *op == 's' ? ZIRAN_ARM_FIELD_S : ZIRAN_ARM_FIELD_U;
  r->operand |= (uint64_t)field.src << 32 | (uint64_t)field.dst << 40 |
                (uint64_t)field.bits << 48;
  return 1;
}

static int arm_ir_product(ZiranArmStep *r, const char *op, char **v, int n, int wide) {
  int high = wide ? a32_in("umulh smulh", op) : !strncmp(op, "smm", 3);
  int words = !wide && !strcmp(op, "umaal");
  int half =
      !wide && r->transform >= ZIRAN_ARM_MUL_BB && r->transform <= ZIRAN_ARM_MUL_WT;
  int dual = !wide && r->transform >= ZIRAN_ARM_DUAL_ADD &&
             r->transform <= ZIRAN_ARM_DUAL_SUB_X;
  int distance = r->transform == ZIRAN_ARM_SAD8;
  int widen = half || dual ? op[4] == 'l' : !distance && !high && (*op == 's' || *op == 'u');
  int pair = !wide && widen;
  int acc = wide   ? a32_in("madd msub smaddl umaddl smsubl umsubl", op)
            : distance ? !strcmp(op, "usada8")
            : half || dual ? op[2] == 'l'
            : high ? op[3] != 'u'
                   : words || !pair || op[3] == 'a';
  if (n != 3 + (pair || acc)) {
    return 0;
  }
  unsigned width = wide && !a64_word_reg(v[0]) ? 64 : 32;
  if (wide && (high || widen) && width != 64) {
    return 0;
  }
  unsigned regs[4] = {0};
  for (int i = 0; i < n; ++i) {
    int reg = wide ? a64_reg(v[i]) : a32_reg(v[i]);
    unsigned required = widen && (i == 1 || i == 2) ? 32 : width;
    if (reg < 0 || (wide ? !a64_gpr(v[i], required) || (!i && reg == 30) : reg >= 13)) {
      return 0;
    }
    regs[i] = reg;
  }
  if (pair && regs[0] == regs[1]) {
    return 0;
  }
  int sub = wide ? strstr(op, "sub") || strstr(op, "neg")
                 : !strcmp(op, "mls") || (high && op[4] == 's');
  r->op = ZIRAN_ASM_IMUL;
  r->width = width;
  r->flags = (widen ? ZIRAN_ARM_MUL_LONG : 0) | (high ? ZIRAN_ARM_MUL_HIGH : 0) |
             (*op == 's' ? ZIRAN_ARM_MUL_SIGNED : 0) | (acc ? ZIRAN_ARM_MUL_ACC : 0) |
             (sub ? ZIRAN_ARM_MUL_SUB : 0);
  r->dst = regs[0];
  if (words) {
    r->transform = ZIRAN_ARM_ADD_WORDS;
  } else if (!wide && high && op[strlen(op) - 1] == 'r') {
    r->transform = ZIRAN_ARM_ROUND_HIGH;
  }
  r->left = regs[1 + pair];
  r->operand = regs[2 + pair] | ((uint64_t)regs[pair ? 1 : 3] << 32);
  return 1;
}

/* Unshifted logical operands preserve carry except for rotated bytes.
 * Keep the encoded rotation distinct even when the result fits a byte. */
static int arm_ir_nz(ZiranArmStep *r, const char *op, char **v, int n, int thumb,
                     unsigned version) {
  if (a32_in("mlas umulls smulls umlals smlals", op)) {
    if (!arm_ir_product(r, op, v, n, 0)) {
      return 0;
    }
    r->flags |= ZIRAN_ARM_SET_FLAGS;
    return 1;
  }
  int test = a32_in("tst teq", op), mov = a32_in("movs mvns", op);
  int mul = !strcmp(op, "muls");
  int normal = test || mov ? 2 : 3;
  int rrx = !mul && version >= 37 && n == normal + 1 && !strcmp(v[normal], "rrx");
  int shift = !mul && version >= 37 && n == normal + 2;
  int rotate = !mul && !rrx && n == normal + 1;
  int operands = n - rotate - rrx - 2 * shift;
  if (operands != 2 && (test || mov || operands != 3)) {
    return 0;
  }
  int dst = test ? 32 : a32_reg(v[0]);
  int left = mov ? 0 : a32_reg(v[operands - 2]);
  int right = a32_reg(v[operands - 1]);
  if ((!test && (dst < 0 || dst >= 13)) || left < 0 || left >= 13 || right >= 13) {
    return 0;
  }
  r->op = mov                       ? ZIRAN_ASM_MOV
          : mul                     ? ZIRAN_ASM_IMUL
          : a32_in("eors teq", op)  ? ZIRAN_ASM_XOR
          : a32_in("orrs orns", op) ? ZIRAN_ASM_OR
                                    : ZIRAN_ASM_AND;
  r->width = 32;
  r->flags =
      ZIRAN_ARM_SET_FLAGS | (a32_in("mvns bics orns", op) ? ZIRAN_ARM_INVERT_RIGHT : 0);
  r->dst = dst;
  r->left = left;
  if (right >= 0) {
    r->operand = right;
    if (rrx) {
      r->transform = ZIRAN_ARM_RRX;
    }
    return !rotate && (!shift || arm_ir_modifier(r, v, operands, 0));
  }
  unsigned value;
  if (rrx || shift || mul || *v[operands - 1] == '=' ||
      !a32_number(v[operands - 1], &value)) {
    return 0;
  }
  int carry = a32_rotated(value, thumb);
  if (rotate &&
      (thumb || !strcmp(op, "orns") || !a32_rotate_byte(&value, v[operands], &carry))) {
    return 0;
  }
  r->operand = value;
  r->immediate = carry ? ZIRAN_ARM_ROTATED_IMMEDIATE : 1;
  return 1;
}

static int arm_ir_extend32(ZiranArmStep *r, const char *op, char **v, int n) {
  int add = op[3] == 'a', count = 2 + add;
  unsigned rot = 0;
  if (n != count &&
      (n != count + 2 || strcmp(v[count], "ror") || *v[count + 1] == '=' ||
       !a32_number(v[count + 1], &rot) || rot > 24 || (rot & 7))) {
    return 0;
  }
  int dst = a32_reg(v[0]), left = add ? a32_reg(v[1]) : 0, src = a32_reg(v[count - 1]);
  if (dst < 0 || dst >= 13 || left < 0 || left >= 13 || src < 0 || src >= 13) {
    return 0;
  }
  r->op = add ? ZIRAN_ASM_ADD : ZIRAN_ASM_MOV;
  r->width = 32;
  r->dst = dst;
  r->left = left;
  r->operand = ((uint64_t)rot << 32) | (unsigned)src;
  r->transform =
      (*op == 's' ? ZIRAN_ARM_SXTB : ZIRAN_ARM_UXTB) + (op[count + 1] == 'h');
  return 1;
}

static int arm_ir_minmax(ZiranArmStep *r, const char *op, char **v, int n) {
  if (n != 3) {
    return 0;
  }
  int sign = *op == 's';
  r->width = a64_word_reg(v[0]) ? 32 : 64;
  if (!a64_gpr(v[0], r->width) || a64_reg(v[0]) == 30 || !a64_gpr(v[1], r->width)) {
    return 0;
  }
  r->op = ZIRAN_ASM_CMOV;
  r->dst = a64_reg(v[0]);
  r->left = a64_reg(v[1]);
  r->transform = (sign ? ZIRAN_ARM_SMIN : ZIRAN_ARM_UMIN) + (op[2] == 'a');
  if (a64_gpr(v[2], r->width)) {
    r->operand = a64_reg(v[2]);
  } else {
    if (!a64_num(v[2], &r->operand) || r->operand + (sign ? 128 : 0) > 255) {
      return 0;
    }
    r->immediate = 1;
  }
  return 1;
}

static int arm_ir_ccmp(ZiranArmStep *r, const char *op, char **v, int n) {
  if (n != 4) {
    return 0;
  }
  uint64_t nzcv;
  int cc = !strcmp(v[3], "nv") ? 14 : a32_condition(v[3]);
  r->width = a64_word_reg(v[0]) ? 32 : 64;
  if (cc < 0 || !a64_gpr(v[0], r->width) || !a64_num(v[2], &nzcv) || nzcv > 15) {
    return 0;
  }
  if (a64_gpr(v[1], r->width)) {
    r->operand = a64_reg(v[1]);
  } else {
    if (!a64_num(v[1], &r->operand) || r->operand > 31) {
      return 0;
    }
    r->immediate = 1;
  }
  r->operand |= nzcv << 32;
  r->op = op[3] == 'n' ? ZIRAN_ASM_ADD : ZIRAN_ASM_CMP;
  r->predicate = arm_ir_predicate(cc);
  r->left = a64_reg(v[0]);
  r->dst = 32;
  r->flags = ZIRAN_ARM_SET_FLAGS | ZIRAN_ARM_CONDITIONAL_COMPARE;
  return 1;
}

static int arm_ir_step(ZiranArmStep *r, const char *op, char **v, int n, int wide,
                       unsigned version, int thumb) {
  if ((!wide && !strcmp(op, "bx") && n == 1 && a32_reg(v[0]) == 14) ||
      (wide && !strcmp(op, "ret") &&
       (!n || (n == 1 && a64_reg(v[0]) == 30 && !a64_word_reg(v[0]))))) {
    r->op = ZIRAN_ASM_RETURN;
    return 1;
  }
  r->predicate = ZIRAN_ARM_ALWAYS;
  if (wide && version >= 29 && n == 2 && a32_in("sxtb sxth sxtw uxtb uxth uxtw", op)) {
    int dst = a64_reg(v[0]);
    if (dst < 0 || dst == 30 || dst == 31) {
      return 0;
    }
    r->op = ZIRAN_ASM_MOV;
    r->dst = dst;
    r->width = a64_word_reg(v[0]) ? 32 : 64;
    return arm_ir_extend(r, op, v[1]);
  }
  if (wide && version >= 40 && a32_in("ccmp ccmn", op)) {
    return arm_ir_ccmp(r, op, v, n);
  }
  if (wide && version >= 39 && a32_in("smin smax umin umax", op)) {
    return arm_ir_minmax(r, op, v, n);
  }
  if (wide && a32_in("cset csetm csel csinc csinv csneg cinc cinv cneg", op)) {
    return arm_ir_select(r, op, v, n);
  }
  if (a32_in("cbz cbnz", op) || (wide && a32_in("tbz tbnz", op))) {
    int bit = *op == 't';
    if (n != 2 + bit) {
      return 0;
    }
    int reg = wide ? a64_reg(v[0]) : a32_reg(v[0]);
    if (reg < 0 || (wide ? reg == 31 : reg >= 13)) {
      return 0;
    }
    r->op = ZIRAN_ASM_JUMP;
    r->left = reg;
    r->width = wide && !a64_word_reg(v[0]) ? 64 : 32;
    r->predicate = op[2] == 'n';
    if (bit) {
      uint64_t index;
      if (!a64_num(v[1], &index) || index >= r->width) {
        return 0;
      }
      r->immediate = index + 1;
    }
    return 1;
  }
  if (*op == 'b' && n == 1) {
    const char *cc = op + 1;
    if (wide && !strncmp(op, "bc.", 3)) {
      cc = op + 3;
    } else if (wide && *cc == '.') {
      cc++;
    }
    if (op[1]) {
      int code = wide && !strcmp(cc, "nv") ? 14 : a32_condition(cc);
      if (code < 0) {
        return 0;
      }
      r->predicate = arm_ir_predicate(code);
    }
    r->op = ZIRAN_ASM_JUMP;
    return 1;
  }
  char base[8];
  size_t len = strlen(op);
  if (!wide && len >= 5 && len <= 9 &&
      !a32_in("umlal smlal umulls smulls umlals smlals smmls umaal", op)) {
    int cc = a32_condition(op + len - 2);
    if (cc >= 0) {
      memcpy(base, op, len - 2);
      base[len - 2] = 0;
      op = base;
      r->predicate = arm_ir_predicate(cc);
    }
  }

  if (!wide && version >= 48 && a32_in(A32_SATURATE, op)) {
    if (n != 3 && n != 5) {
      return 0;
    }
    int d = a32_reg(v[0]), y = a32_reg(v[2]);
    if (d < 0 || d >= 13 || y < 0 || y >= 13) {
      return 0;
    }
    r->dst = d;
    r->operand = y;
    r->width = 32;
    if (*op == 'q') {
      int x = a32_reg(v[1]);
      if (n != 3 || x < 0 || x >= 13) {
        return 0;
      }
      r->left = x;
      r->op = strstr(op, "sub") ? ZIRAN_ASM_SUB : ZIRAN_ASM_ADD;
      r->transform = op[1] == 'd' ? ZIRAN_ARM_QDOUBLE : ZIRAN_ARM_QSAT;
    } else {
      unsigned bits, shift, lanes = op[4] ? 2 : 1, sign = *op == 's';
      if (!a32_sat_fields(v, n, thumb, lanes, sign, &bits, &shift)) {
        return 0;
      }
      r->op = ZIRAN_ASM_MOV;
      r->transform = (lanes == 2 ? ZIRAN_ARM_SSAT16 : ZIRAN_ARM_SSAT) + !sign;
      r->operand |= ((uint64_t)bits << 32) | ((uint64_t)shift << 40) |
                    ((uint64_t)(n == 5 && !strcmp(v[3], "asr")) << 48);
    }
    return 1;
  }
  if (!wide && version >= 46 && a32_in(A32_PARALLEL, op)) {
    if (n != 3) {
      return 0;
    }
    int d = a32_reg(v[0]), x = a32_reg(v[1]), y = a32_reg(v[2]);
    if (d < 0 || d >= 13 || x < 0 || x >= 13 || y < 0 || y >= 13) {
      return 0;
    }
    r->op = ZIRAN_ASM_OR;
    r->width = 32;
    r->dst = d;
    r->left = x;
    r->operand = y;
    r->transform = ZIRAN_ARM_SEL;
    if (strcmp(op, "sel")) {
      a32_lanes f = a32_lane_form(op);
      r->transform = ZIRAN_ARM_LANES | (f.sign ? ZIRAN_ARM_LANE_SIGNED : 0) |
                     (f.half ? ZIRAN_ARM_LANE_HALF : 0) | (f.sat ? ZIRAN_ARM_LANE_SAT : 0) |
                     (f.width == 16 ? ZIRAN_ARM_LANE_16 : 0) |
                     (f.sub ? ZIRAN_ARM_LANE_SUB : 0) | (f.cross ? ZIRAN_ARM_LANE_CROSS : 0);
    }
    return 1;
  }
  if (!wide && version >= 41 && a32_in("pkhbt pkhtb", op)) {
    int top = op[3] == 't';
    unsigned shift;
    if (!a32_pack_shift(v, n, top, &shift)) {
      return 0;
    }
    int dst = a32_reg(v[0]), left = a32_reg(v[1]), src = a32_reg(v[2]);
    if (dst < 0 || dst >= 13 || left < 0 || left >= 13 || src < 0 || src >= 13) {
      return 0;
    }
    r->op = ZIRAN_ASM_OR;
    r->width = 32;
    r->dst = dst;
    r->left = left;
    r->operand = ((uint64_t)shift << 32) | (unsigned)src;
    r->transform = top ? ZIRAN_ARM_PKHTB : ZIRAN_ARM_PKHBT;
    return 1;
  }
  if (!wide && version >= 41 && a32_in("uxtb16 sxtb16 uxtab16 sxtab16", op)) {
    if (!arm_ir_extend32(r, op, v, n)) {
      return 0;
    }
    r->transform = *op == 's' ? ZIRAN_ARM_SXTB16 : ZIRAN_ARM_UXTB16;
    return 1;
  }
  if (!wide && version >= 39 &&
      a32_in("uxtb uxth sxtb sxth uxtab uxtah sxtab sxtah", op)) {
    return arm_ir_extend32(r, op, v, n);
  }
  if (!wide && version >= 37 && a32_in("rrx rrxs", op)) {
    if (n != 2) {
      return 0;
    }
    int dst = a32_reg(v[0]), src = a32_reg(v[1]);
    if (dst < 0 || dst >= 13 || src < 0 || src >= 13) {
      return 0;
    }
    r->op = ZIRAN_ASM_MOV;
    r->width = 32;
    r->dst = dst;
    r->operand = src;
    r->transform = ZIRAN_ARM_RRX;
    r->flags = op[3] ? ZIRAN_ARM_SET_FLAGS : 0;
    return 1;
  }
  if (!wide && version >= 37 && a32_in("lsls asls lsrs asrs rors", op)) {
    char shift[4] = {op[0], op[1], op[2], 0};
    if (!arm_ir_shift(r, shift, v, n, 0)) {
      return 0;
    }
    /* Use the same operand and carry semantics as MOVS with a modifier. */
    uint64_t count = r->operand + (r->immediate ? 0 : ZIRAN_ARM_COUNT_REG);
    r->transform = r->op;
    r->op = ZIRAN_ASM_MOV;
    r->operand = (count << 32) | r->left;
    r->immediate = 0;
    r->flags = ZIRAN_ARM_SET_FLAGS;
    return 1;
  }

  if (!wide && version >= 36 &&
      a32_in("muls mlas umulls smulls umlals smlals tst teq movs mvns ands eors orrs "
             "bics orns",
             op)) {
    return arm_ir_nz(r, op, v, n, thumb, version);
  }

  if (!wide && version >= 44 && a32_in("mrs msr", op)) {
    if (n != 2) {
      return 0;
    }
    int read = !strcmp(op, "mrs"), reg = a32_reg(v[!read]);
    unsigned fields = read ? 0 : a32_status_fields(v[0]);
    if (reg < 0 || reg >= 13 || (read ? !a32_in("apsr APSR", v[1]) : !fields)) {
      return 0;
    }
    r->op = ZIRAN_ASM_MOV;
    r->width = 32;
    r->dst = read ? reg : 32;
    r->operand = read ? 32 : reg;
    r->transform = ZIRAN_ARM_MRS + fields;
    return 1;
  }
  if (!wide && version >= 47 && a32_in(A32_DUAL_MULTIPLY " usad8 usada8", op)) {
    r->transform = *op == 'u' ? ZIRAN_ARM_SAD8
                              : (op[3] == 's' ? ZIRAN_ARM_DUAL_SUB : ZIRAN_ARM_DUAL_ADD) +
                                    (strchr(op, 'x') != NULL);
    return arm_ir_product(r, op, v, n, 0);
  }
  if (!wide && version >= 44 && a32_in(A32_HALF_MULTIPLY, op)) {
    const char *lanes = op + 4 + (op[4] == 'l');
    r->transform = (lanes[0] == 'w'   ? ZIRAN_ARM_MUL_WB
                    : lanes[0] == 't' ? ZIRAN_ARM_MUL_TB
                                      : ZIRAN_ARM_MUL_BB) +
                   (lanes[1] == 't');
    return arm_ir_product(r, op, v, n, 0);
  }
  if (!wide && version >= 43 && a32_in(A32_HIGH_MULTIPLY, op)) {
    return arm_ir_product(r, op, v, n, 0);
  }
  if (version >= 35 && (wide ? a32_in("madd msub mneg smull umull smaddl umaddl smsubl "
                                      "umsubl smnegl umnegl smulh umulh",
                                      op)
                             : a32_in("mla mls umull smull umlal smlal", op))) {
    return arm_ir_product(r, op, v, n, wide);
  }

  if (version >= 34 && (a32_in("clz rbit rev rev16", op) ||
                        (wide ? a32_in("cls ctz cnt abs rev32 rev64 extr", op)
                              : !strcmp(op, "revsh")))) {
    int extract = !strcmp(op, "extr");
    if (n != (extract ? 4 : 2)) {
      return 0;
    }
    r->width = wide && !a64_word_reg(v[0]) ? 64 : 32;
    int dst = wide ? a64_reg(v[0]) : a32_reg(v[0]);
    int src = wide ? a64_reg(v[1]) : a32_reg(v[1]);
    if (dst < 0 || src < 0 ||
        (wide ? dst == 30 || !a64_gpr(v[0], r->width) || !a64_gpr(v[1], r->width)
              : dst >= 13 || src >= 13)) {
      return 0;
    }
    r->dst = dst;
    if (extract) {
      uint64_t amount;
      if (!a64_gpr(v[2], r->width) || !a64_num(v[3], &amount) || amount >= r->width) {
        return 0;
      }
      r->op = ZIRAN_ASM_OR;
      r->left = src;
      r->operand = (amount << 32) | (unsigned)a64_reg(v[2]);
      r->transform = ZIRAN_ARM_EXTR;
      return 1;
    }
    if (r->width == 32 && a32_in("rev32 rev64", op)) {
      return 0;
    }
    r->op = ZIRAN_ASM_MOV;
    r->operand = src;
    r->transform = !strcmp(op, "clz")                       ? ZIRAN_ARM_CLZ
                   : !strcmp(op, "cls")                     ? ZIRAN_ARM_CLS
                   : !strcmp(op, "ctz")                     ? ZIRAN_ARM_CTZ
                   : !strcmp(op, "cnt")                     ? ZIRAN_ARM_CNT
                   : !strcmp(op, "abs")                     ? ZIRAN_ARM_ABS
                   : !strcmp(op, "rbit")                    ? ZIRAN_ARM_RBIT
                   : !strcmp(op, "revsh")                   ? ZIRAN_ARM_REVSH
                   : !strcmp(op, "rev16")                   ? ZIRAN_ARM_REV16
                   : !strcmp(op, "rev32") || r->width == 32 ? ZIRAN_ARM_REV32
                                                            : ZIRAN_ARM_REV64;
    return 1;
  }

  if (version >= 33 &&
      (a32_in("bfc bfi ubfx sbfx", op) ||
       (wide ? a32_in("bfm ubfm sbfm bfxil ubfiz sbfiz movz movn movk", op)
             : a32_in("movw movt", op)))) {
    return arm_ir_field(r, op, v, n, wide);
  }

  if (version >= 32 && a32_in("sdiv udiv", op)) {
    if (n != 3) {
      return 0;
    }
    r->width = wide && !a64_word_reg(v[0]) ? 64 : 32;
    int regs[3];
    for (int i = 0; i < 3; i++) {
      int reg = wide ? a64_reg(v[i]) : a32_reg(v[i]);
      if (reg < 0 || (wide ? reg == 31 || (!i && reg == 30) ||
                                 a64_word_reg(v[i]) != (r->width == 32)
                           : reg >= 13)) {
        return 0;
      }
      regs[i] = reg;
    }
    r->op = ZIRAN_ASM_DIV;
    r->flags = *op == 's' ? ZIRAN_ARM_SIGNED_DIV : 0;
    r->dst = regs[0];
    r->left = regs[1];
    r->operand = regs[2];
    return 1;
  }

  if (a32_in("lsl lsr asr ror", op) ||
      (wide ? a32_in("lslv lsrv asrv rorv", op) : !strcmp(op, "asl"))) {
    return arm_ir_shift(r, op, v, n, wide);
  }

  static const struct {
    const char *name;
    unsigned op;
  } ops[] = {{"mov", ZIRAN_ASM_MOV}, {"add", ZIRAN_ASM_ADD},  {"sub", ZIRAN_ASM_SUB},
             {"cmp", ZIRAN_ASM_CMP}, {"mul", ZIRAN_ASM_IMUL}, {"and", ZIRAN_ASM_AND},
             {"orr", ZIRAN_ASM_OR},  {"eor", ZIRAN_ASM_XOR},  {NULL, 0}};

  int invert =
      version >= 31 && (a32_in("bic orn mvn", op) || (wide && a32_in("bics eon", op)));
  int cmn = !strcmp(op, "cmn");
  int test = wide && version >= 30 && !strcmp(op, "tst");
  int logical = test || (wide && version >= 30 && !strcmp(op, "ands"));
  r->flags = logical || cmn || a32_in("cmp adds subs", op);
  const char *original = op;
  int carry =
      version >= 38 && (a32_in("adc adcs sbc sbcs", op) ||
                        (wide ? a32_in("ngc ngcs", op) : a32_in("rsc rscs", op)));
  int reverse = version >= 38 && !wide && a32_in("rsc rscs rsb rsbs", op);
  int negate =
      version >= 38 && (a32_in("neg negs", op) || (wide && a32_in("ngc ngcs", op)));
  if (carry || reverse || negate) {
    r->flags = (carry ? ZIRAN_ARM_CARRY_IN : 0) | (reverse ? ZIRAN_ARM_REVERSE : 0) |
               (op[3] ? ZIRAN_ARM_SET_FLAGS : 0);
    op = *op == 'a' ? "add" : "sub";
  } else if (invert) {
    r->flags = ZIRAN_ARM_INVERT_RIGHT | (!strcmp(op, "bics") ? ZIRAN_ARM_SET_FLAGS : 0);
    op = *op == 'm' ? "mov" : *op == 'o' ? "orr" : *op == 'e' ? "eor" : "and";
  } else if (cmn || !strcmp(op, "adds")) {
    op = "add";
  } else if (!strcmp(op, "subs")) {
    op = "sub";
  } else if (logical) {
    op = "and";
  }
  unsigned k = 0;
  while (ops[k].name && strcmp(op, ops[k].name)) {
    k++;
  }
  if (!ops[k].name) {
    return 0;
  }
  r->op = ops[k].op;
  int mov = r->op == ZIRAN_ASM_MOV, cmp = test || cmn || r->op == ZIRAN_ASM_CMP;
  if (cmp) {
    r->dst = 32;
  }
  int implicit = !wide && (carry || reverse) && n == 2;
  int operands = mov || cmp || negate || implicit ? 2 : 3;
  if (wide && carry && n != operands) {
    return 0;
  }
  int modified = n != operands;
  int rrx = !wide && version >= 37 && n == operands + 1 && !strcmp(v[operands], "rrx");
  int rotate = !wide && !thumb && version >= 38 && !rrx && n == operands + 1 &&
               !negate && r->op != ZIRAN_ASM_IMUL && strcmp(original, "orn");
  if (modified && !rrx && !rotate && (version < 28 || n != operands + (wide ? 1 : 2))) {
    return 0;
  }
  n = operands;
  r->width = wide && !a64_word_reg(v[0]) ? 64 : 32;
  for (int i = 0; i < n; i++) {
    if (wide && modified && version >= 29 && i == n - 1 && !mov && !negate &&
        (!strncmp(v[n], "sxt", 3) || !strncmp(v[n], "uxt", 3))) {
      return arm_ir_extend(r, v[n], v[i]);
    }
    int reg = wide ? a64_reg(v[i]) : a32_reg(v[i]);
    if (reg < 0) {
      if ((wide && (invert || carry || negate)) || i != n - 1 ||
          r->op == ZIRAN_ASM_IMUL || *v[i] == '=') {
        return 0;
      }
      r->immediate = 1;
      if (wide) {
        if (!a64_num(v[i], &r->operand)) {
          return 0;
        }
        continue;
      }
      unsigned imm;
      if (!a32_number(v[i], &imm)) {
        return 0;
      }
      r->operand = imm;
    } else {
      /* The implicit return requires an unmodified link register. */
      if ((wide && (reg == 31 || a64_word_reg(v[i]) != (r->width == 32))) ||
          (!wide && reg >= 13) || (!i && !cmp && reg == 30)) {
        return 0;
      }
      if (i == n - 1) {
        r->operand = reg;
      } else if (i || cmp) {
        r->left = reg;
      } else {
        r->dst = reg;
      }
    }
  }
  if (rotate) {
    /* Only logical S forms use shifter carry. Those are handled above. */
    unsigned value = (unsigned)r->operand;
    int ignored;
    if (!r->immediate || !a32_rotate_byte(&value, v[n], &ignored)) {
      return 0;
    }
    r->operand = value;
    return 1;
  }
  if (negate || implicit) {
    r->left = negate ? 32 : r->dst;
  }
  if (rrx) {
    r->transform = ZIRAN_ARM_RRX;
    return !r->immediate && r->op != ZIRAN_ASM_IMUL;
  }
  return !modified || arm_ir_modifier(r, v, n, wide);
}

static int arm_ir32(const char *source, size_t length, const ZiranAsmUnit *unit,
                    ZiranArmEmit emit, char *error, size_t capacity) {
  a32_state s = {0};
  char *text = NULL;
  ZiranArmStep *rows = NULL;
  unsigned count = 0, line = 0;
  int ok = 0;
  if (!a32_read(&s, source, length, &text)) {
    goto done;
  }
  rows = calloc((size_t)s.count + 1, sizeof *rows);
  if (!rows) {
    goto done;
  }
  for (s.index = 0; s.index < s.count; ++s.index) {
    a32_line *l = s.lines + s.index;
    line = l->line;
    l->rank = count;
    if (!l->op) {
      continue;
    }
    if (*l->op == '.') {
      if (!arm_ir_directive(l->op)) {
        goto done;
      }
      continue;
    }
    if (unit->version >= 46 && !strncmp(l->op, "it", 2)) {
      if (l->close || l->write || !a32_it_block(&s, l, l->op)) {
        goto done;
      }
      continue;
    }
    ZiranArmStep *r = rows + count++;
    r->line = line;
    if (l->close || l->write ||
        !arm_ir_step(r, l->op, l->arg, l->count, 0, unit->version, l->thumb)) {
      goto done;
    }
    if (s.left && (r->op == ZIRAN_ASM_RETURN ||
                   (r->op == ZIRAN_ASM_JUMP && r->width) ||
                   arm_ir_predicate(s.it[--s.left]) != r->predicate)) {
      goto done;
    }
    if (r->op == ZIRAN_ASM_JUMP) {
      int dest = a32_lookup(&s, l->arg[l->count - 1]);
      if (dest < 0) {
        goto done;
      }
      r->operand = dest;
    }
  }
  if (!count || s.left) {
    goto done;
  }
  for (unsigned i = 0; i < count; i++) {
    if (rows[i].op == ZIRAN_ASM_JUMP) {
      rows[i].operand = s.lines[rows[i].operand].rank;
    }
  }
  /* ARM32 permits falling off the last instruction. */
  rows[count++] = (ZiranArmStep){.op = ZIRAN_ASM_RETURN, .line = line};
  ok = emit(unit->context, rows, count, s.entry ? s.lines[s.entry - 1].rank : 0, 32);
done:
  if (!ok && error && capacity) {
    snprintf(error, capacity, "ARM32 line %u: invalid or unsupported direct assembly",
             line);
  }
  free(rows);
  a32_dispose(&s, text);
  return ok;
}

typedef struct {
  ZiranArmStep *rows;
  unsigned version;
} ArmIr64;

static int arm_ir64_line(a64_unit *u, void *context, char *op, char **v, int n) {
  if (*op == '.') {
    return arm_ir_directive(op);
  }
  unsigned index = (u->pc - a64_text_base) / 4;
  if (!u->pass) {
    return index < 16384;
  }
  ArmIr64 *stream = context;
  ZiranArmStep *r = stream->rows + index;
  r->line = u->physical;
  if (!arm_ir_step(r, op, v, n, 1, stream->version, 0)) {
    return 0;
  }
  if (r->op == ZIRAN_ASM_JUMP) {
    a64_label *label = a64_lookup(u, v[n - 1]);
    if (!label || label->pc >= u->text_end) {
      return 0;
    }
    r->operand = (label->pc - a64_text_base) / 4;
  }
  return 1;
}

static int arm_ir64(const char *source, size_t length, const ZiranAsmUnit *unit,
                    ZiranArmEmit emit, char *error, size_t capacity) {
  a64_unit u = {0};
  char *text = NULL;
  ZiranArmStep *rows = NULL;
  int ok = 0;
  if (!source || !length || length > 4194304 || memchr(source, 0, length)) {
    goto done;
  }
  text = malloc(2 * (length + 1));
  u.labels = calloc(length / 2 + 1, sizeof *u.labels);
  if (!text || !u.labels || !a64_scan(&u, source, length, text, arm_ir64_line, NULL)) {
    goto done;
  }
  unsigned count = (u.pc - a64_text_base) / 4;
  if (!count) {
    goto done;
  }
  a64_label *entry = a64_lookup(&u, "main");
  if (!entry) {
    entry = a64_lookup(&u, "_start");
  }
  if (entry && entry->pc >= u.pc) {
    goto done;
  }
  u.text_end = u.pc;
  u.pass = 1;
  rows = calloc(count, sizeof *rows);
  if (!rows || !a64_scan(&u, source, length, text, arm_ir64_line,
                         &(ArmIr64){rows, unit->version})) {
    goto done;
  }
  if (rows[count - 1].op != ZIRAN_ASM_RETURN &&
      !(rows[count - 1].op == ZIRAN_ASM_JUMP &&
        rows[count - 1].predicate == ZIRAN_ARM_ALWAYS)) {
    goto done;
  }
  ok =
      emit(unit->context, rows, count, entry ? (entry->pc - a64_text_base) / 4 : 0, 64);
done:
  if (!ok && error && capacity) {
    snprintf(error, capacity, "AArch64 line %u: invalid or unsupported direct assembly",
             u.physical);
  }
  free(rows);
  free(u.labels);
  free(text);
  return ok;
}

ZIRAN_ASM_API int ziran_asm_direct_file(const char *source, size_t length, int intel,
                                        const ZiranAsmIncludes *includes,
                                        const ZiranAsmUnit *unit, ZiranArmEmit arm,
                                        char *error, size_t capacity) {
  AsmArchitecture arch = as_architecture(includes);
  if (!arm || arch == ASM_X86) {
    return ziran_asm_unit_file(source, length, intel, includes, unit, error, capacity);
  }
  if (!unit || unit->version > ZIRAN_ASM_UNIT_VERSION) {
    return 0;
  }
  if (error && capacity) {
    *error = 0;
  }
  return (arch == ASM_ARM ? arm_ir32 : arm_ir64)(source, length, unit, arm, error,
                                                 capacity);
}
