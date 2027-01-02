/* Keep labels symbolic until the existing assembler has checked fixups.
 * Strip label records before publishing handles to the compiler. */
enum { FLOW_LABEL = 255 };

static int flow_step(Assembler *a, ZiranAsmStep64 step) {
  Portable *p = a->portable;
  if (p->used == p->capacity) {
    size_t capacity = p->capacity ? p->capacity * 2 : 64;
    if (capacity > ASM_LIMIT / sizeof step) {
      return as_fail(a, "IR input too large");
    }
    ZiranAsmStep64 *steps = realloc(p->steps, capacity * sizeof step);
    if (!steps) {
      return as_fail(a, "cannot allocate IR steps");
    }
    p->steps = steps;
    p->capacity = capacity;
  }
  step.line = p->line;
  p->steps[p->used++] = step;
  return 1;
}

static int flow_instruction(Assembler *a, const char *op, Operand *v, int n) {
  Portable *p = a->portable;
  if (!p->entry || p->terminal) {
    return as_fail(a, "instruction outside IR block");
  }
  if (!n && (!strcmp(op, "ret") || !strcmp(op, "retq"))) {
    p->terminal = 1;
    return flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_RETURN});
  }
  int width = n == 2 ? v[0].width : 0;
  unsigned limit = width == 8 ? 20 : 16;
  int narrow = p->flow->wide || p->flow->flow->version >= 2;
  int valid = width == 32 || (width == 64 && p->flow->wide) ||
              (narrow && (width == 8 || width == 16));
  if (n != 2 || v[0].kind != REG || (unsigned)v[0].reg >= limit || !valid ||
      v[1].symbol ||
      (v[1].kind != IMM &&
       (v[1].kind != REG || v[1].width != width || (unsigned)v[1].reg >= limit))) {
    return as_fail(a, "unsupported IR operands");
  }
  static const char *const names[] = {"mov", "add", "sub", "cmp",
                                      "and", "or",  "xor", "test"};
  if (!strcmp(op, "movabs")) {
    op = "mov";
  }
  for (unsigned i = 0; i < sizeof names / sizeof *names; i++) {
    if (!strcmp(op, names[i])) {
      ZiranAsmStep64 step = {.op = i, .reg = v[0].reg, .width = width};
      if (v[1].kind == IMM) {
        step.reg |= ZIRAN_ASM_IMMEDIATE;
        step.operand = (uint64_t)v[1].value;
      } else {
        step.operand = (unsigned)v[1].reg;
      }
      return flow_step(a, step);
    }
  }
  return as_fail(a, "unsupported IR instruction");
}

static int flow_finish(Assembler *a) {
  Portable *p = a->portable;
  uint32_t *labels = calloc(a->nsym + 1, sizeof *labels);
  if (!labels) {
    return as_fail(a, "cannot allocate IR labels");
  }
  uint32_t count = 0;
  for (size_t i = 0; i < p->used; i++) {
    ZiranAsmStep64 step = p->steps[i];
    if (step.op == FLOW_LABEL) {
      labels[step.operand] = count + 1;
    } else {
      p->steps[count++] = step;
    }
  }
  for (uint32_t i = 0; i < count; i++) {
    ZiranAsmStep64 *step = p->steps + i;
    if (step->op == ZIRAN_ASM_JUMP) {
      uint32_t target = labels[step->operand];
      if (!target || target > count) {
        free(labels);
        return as_fail(a, "undefined IR branch target");
      }
      step->operand = target - 1;
    }
  }
  free(labels);
  if (!count) {
    return 0;
  }
  if (p->flow->wide) {
    return p->flow->wide->emit(p->flow->wide->context, p->steps, count);
  }
  /* Compact in place for the original callback ABI after label resolution.
   * Read each complete source record before writing the shorter one. */
  const ZiranAsmFlow *legacy = p->flow->flow;
  for (uint32_t i = 0; i < count; i++) {
    ZiranAsmStep64 step = p->steps[i];
    ZiranAsmStep old = {
        .op = step.op,
        .line = step.line,
        .operand = (uint32_t)step.operand,
        .immediate = !!(step.reg & ZIRAN_ASM_IMMEDIATE),
        .reg = step.reg & 31,
        .condition = step.width && legacy->version >= 2 ? step.width : step.condition};
    memcpy((unsigned char *)p->steps + i * sizeof old, &old, sizeof old);
  }
  return legacy->emit(legacy->context, (const ZiranAsmStep *)(void *)p->steps, count);
}
