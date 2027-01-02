/* Keep labels symbolic until the existing assembler has checked fixups.
 * Strip label records before publishing handles to the compiler. */
enum { FLOW_LABEL = 255 };

static int flow_step(Assembler *a, ZiranAsmStep step) {
  Portable *p = a->portable;
  if (p->used == p->capacity) {
    size_t capacity = p->capacity ? p->capacity * 2 : 64;
    if (capacity > ASM_LIMIT / sizeof step) {
      return as_fail(a, "IR input too large");
    }
    ZiranAsmStep *steps = realloc(p->steps, capacity * sizeof step);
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
    return flow_step(a, (ZiranAsmStep){.op = ZIRAN_ASM_RETURN});
  }
  int width = n == 2 ? v[0].width : 0;
  unsigned limit = width == 8 ? 20 : 16;
  if (n != 2 || v[0].kind != REG || (unsigned)v[0].reg >= limit ||
      (width != 32 && (p->flow->version < 2 || (width != 8 && width != 16))) ||
      v[1].symbol ||
      (v[1].kind != IMM &&
       (v[1].kind != REG || v[1].width != width || (unsigned)v[1].reg >= limit))) {
    return as_fail(a, "unsupported IR operands");
  }
  static const char *const names[] = {"mov", "add", "sub", "cmp",
                                      "and", "or",  "xor", "test"};
  for (unsigned i = 0; i < sizeof names / sizeof *names; i++) {
    if (!strcmp(op, names[i])) {
      ZiranAsmStep step = {.op = i, .reg = v[0].reg, .immediate = v[1].kind == IMM};
      if (p->flow->version >= 2) {
        step.condition = width;
      }
      step.operand = step.immediate ? (uint32_t)v[1].value : (uint32_t)v[1].reg;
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
    ZiranAsmStep step = p->steps[i];
    if (step.op == FLOW_LABEL) {
      labels[step.operand] = count + 1;
    } else {
      p->steps[count++] = step;
    }
  }
  for (uint32_t i = 0; i < count; i++) {
    ZiranAsmStep *step = p->steps + i;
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
  return count && p->flow->emit(p->flow->context, p->steps, count);
}
