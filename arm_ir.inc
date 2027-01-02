/* The two source readers retain ownership of syntax, labels and binding. This
 * adapter only accepts operations whose entire effect fits the register IR. */
static int arm_ir_directive(const char *op) {
  return a32_in(
      ".text .global .globl .type .size .arch .cpu .syntax .arm .thumb .thumb_func",
      op);
}

static int arm_ir_step(ZiranArmStep *r, const char *op, char **v, int n, int wide) {
  if ((!wide && !strcmp(op, "bx") && n == 1 && a32_reg(v[0]) == 14) ||
      (wide && !strcmp(op, "ret") &&
       (!n || (n == 1 && a64_reg(v[0]) == 30 && !a64_word_reg(v[0]))))) {
    r->op = ZIRAN_ASM_RETURN;
    return 1;
  }
  if (*op == 'b' && n == 1) {
    const char *cc = op + 1;
    if (wide && *cc == '.') {
      cc++;
    }
    static const char *const names[] = {"eq", "ne", "lt", "le", "gt", "ge",
                                        "lo", "ls", "hi", "hs", ""};
    if (!strcmp(cc, "cc")) {
      cc = "lo";
    }
    if (!strcmp(cc, "cs")) {
      cc = "hs";
    }
    for (unsigned i = 0; i <= 10; i++) {
      if (!strcmp(cc, names[i])) {
        r->op = ZIRAN_ASM_JUMP;
        r->predicate = i;
        return 1;
      }
    }
    return 0;
  }

  static const struct {
    const char *name;
    unsigned op;
  } ops[] = {{"mov", ZIRAN_ASM_MOV}, {"add", ZIRAN_ASM_ADD},  {"sub", ZIRAN_ASM_SUB},
             {"cmp", ZIRAN_ASM_CMP}, {"mul", ZIRAN_ASM_IMUL}, {"and", ZIRAN_ASM_AND},
             {"orr", ZIRAN_ASM_OR},  {"eor", ZIRAN_ASM_XOR},  {NULL, 0}};

  int cmn = !strcmp(op, "cmn");
  r->flags = cmn || a32_in("cmp adds subs", op);
  if (cmn || !strcmp(op, "adds")) {
    op = "add";
  } else if (!strcmp(op, "subs")) {
    op = "sub";
  }
  unsigned k = 0;
  while (ops[k].name && strcmp(op, ops[k].name)) {
    k++;
  }
  if (!ops[k].name) {
    return 0;
  }
  r->op = ops[k].op;
  int mov = r->op == ZIRAN_ASM_MOV, cmp = cmn || r->op == ZIRAN_ASM_CMP;
  if (cmp) {
    r->dst = 32;
  }
  if (n != (mov || cmp ? 2 : 3)) {
    return 0;
  }
  r->width = wide && !a64_word_reg(v[0]) ? 64 : 32;
  for (int i = 0; i < n; i++) {
    int reg = wide ? a64_reg(v[i]) : a32_reg(v[i]);
    if (reg < 0) {
      if (i != n - 1 || r->op == ZIRAN_ASM_IMUL || *v[i] == '=') {
        return 0;
      }
      r->immediate = 1;
      if (wide) {
        return a64_num(v[i], &r->operand);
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
  return 1;
}

static int arm_ir32(const char *source, size_t length, void *context, ZiranArmEmit emit,
                    char *error, size_t capacity) {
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
    ZiranArmStep *r = rows + count++;
    r->line = line;
    if (l->close || l->write || !arm_ir_step(r, l->op, l->arg, l->count, 0)) {
      goto done;
    }
    if (r->op == ZIRAN_ASM_JUMP) {
      int dest = a32_lookup(&s, l->arg[0]);
      if (dest < 0) {
        goto done;
      }
      r->operand = dest;
    }
  }
  if (!count) {
    goto done;
  }
  for (unsigned i = 0; i < count; i++) {
    if (rows[i].op == ZIRAN_ASM_JUMP) {
      rows[i].operand = s.lines[rows[i].operand].rank;
    }
  }
  /* ARM32 permits falling off the last instruction. */
  rows[count++] = (ZiranArmStep){.op = ZIRAN_ASM_RETURN, .line = line};
  ok = emit(context, rows, count, s.entry ? s.lines[s.entry - 1].rank : 0, 32);
done:
  if (!ok && error && capacity) {
    snprintf(error, capacity, "ARM32 line %u: invalid or unsupported direct assembly",
             line);
  }
  free(rows);
  a32_dispose(&s, text);
  return ok;
}

static int arm_ir64_line(a64_unit *u, void *context, char *op, char **v, int n) {
  if (*op == '.') {
    return arm_ir_directive(op);
  }
  unsigned index = (u->pc - a64_text_base) / 4;
  if (!u->pass) {
    return index < 16384;
  }
  ZiranArmStep *r = (ZiranArmStep *)context + index;
  r->line = u->physical;
  if (!arm_ir_step(r, op, v, n, 1)) {
    return 0;
  }
  if (r->op == ZIRAN_ASM_JUMP) {
    a64_label *label = a64_lookup(u, v[0]);
    if (!label || label->pc >= u->text_end) {
      return 0;
    }
    r->operand = (label->pc - a64_text_base) / 4;
  }
  return 1;
}

static int arm_ir64(const char *source, size_t length, void *context, ZiranArmEmit emit,
                    char *error, size_t capacity) {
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
  if (!rows || !a64_scan(&u, source, length, text, arm_ir64_line, rows)) {
    goto done;
  }
  if (rows[count - 1].op != ZIRAN_ASM_RETURN &&
      !(rows[count - 1].op == ZIRAN_ASM_JUMP && rows[count - 1].predicate == 10)) {
    goto done;
  }
  ok = emit(context, rows, count, entry ? (entry->pc - a64_text_base) / 4 : 0, 64);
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
  if (!unit) {
    return 0;
  }
  if (error && capacity) {
    *error = 0;
  }
  return (arch == ASM_ARM ? arm_ir32 : arm_ir64)(source, length, unit->context, arm,
                                                 error, capacity);
}
