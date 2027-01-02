/* Include after nasm_data.inc. Only the portable NASM path uses this adapter.
 * The guest sees the original text offsets, but only the literal bytes live in
 * readable sections. No C label or indirect branch destination names a pool.
 * Each input has a cursor. Section metadata keeps the guest addresses. */
typedef struct {
  unsigned section, symbol;
  int relative;
} NasmLiteralCursor;

static int nasm_literal_bytes(Assembler *a, char *args) {
  if (!*args || args[strlen(args) - 1] == ',') {
    return 0;
  }
  while (*args) {
    char *item = nasm_argument(&args);
    if (!item || !*item) {
      return 0;
    }
    if (strchr("'\"`", *item)) {
      if (nasm_quote(item) != item + strlen(item) || !nasm_element(a, item, 1)) {
        return 0;
      }
    } else {
      uint64_t byte;
      if (nasm_number(item, strlen(item), &byte) != NASM_NUMBER_OK || byte > 255 ||
          !as_int(a, byte, 1)) {
        return 0;
      }
    }
  }
  return 1;
}

/* Accept only differences to already defined code in the current local scope.
 * The target's offset and the table's origin are in the same text coordinate
 * system. Never use a host pointer or the symbol's index as a displacement. */
static int nasm_literal_delta(Assembler *a, const NasmLiteralCursor *pool,
                              uint64_t origin, const char *line) {
  uint64_t count = 1;
  if (nasm_keyword(line, "times")) {
    const char *number = gas_space(line + 5), *end = nasm_token(number);
    if (nasm_number(number, end - number, &count) != NASM_NUMBER_OK || !count ||
        count > (ASM_LIMIT - a->total) / 8 || *end != ' ') {
      return 0;
    }
    line = gas_space(end);
  }
  if (!nasm_keyword(line, "dd")) {
    return 0;
  }
  const char *name = gas_space(line + 2), *end = nasm_token(name);
  const char *minus = gas_space(end);
  if (name[0] != '.' || name[1] == '.' || *minus != '-') {
    return 0;
  }
  const char *rhs = gas_space(minus + 1);
  const ziran_elf_symbol *target = nasm_known(a, name, end - name);
  if (*rhs != '.' || rhs[1] == '.' || *nasm_token(rhs) ||
      nasm_known(a, rhs, strlen(rhs)) != &a->symbols[pool->symbol - 1] || !target ||
      target->section != 1 || target->value >= origin ||
      target->value >= a->portable->text_end || origin - target->value > INT32_MAX) {
    return 0;
  }
  for (uint64_t i = 0; i < count; ++i) {
    if (!as_int(a, target->value - origin, 4)) {
      return 0;
    }
  }
  return 1;
}

static int nasm_literal_begin(Assembler *a, NasmLiteralCursor *pool, char *label,
                              int relative) {
  if (!as_ident(label) || !a->portable->terminal || !a->portable->text_end ||
      (*label == '.' && (!a->scope || label[1] == '.')) ||
      (relative && (*label != '.' || (as_here(a) & 3)))) {
    return as_fail(a, "unsafe NASM literal pool boundary");
  }
  /* A preceding alias or label on alignment padding would let a direct
   * branch bypass the terminal instruction and fall through into the pool. */
  for (size_t i = 0; i < a->nsym; ++i) {
    if (a->symbols[i].section == 1 && a->symbols[i].value >= a->portable->text_end) {
      return as_fail(a, "executable label before NASM literal pool");
    }
  }
  char name[48];
  snprintf(name, sizeof name, ".nasm.literal.%u", a->sections.count);
  unsigned previous = a->sections.count;
  unsigned section = as_section(a, name, 2, relative ? 4 : 1);
  if (section <= previous) {
    return as_fail(a, "cannot allocate NASM literal pool");
  }
  a->sections.info[section].base = lower_text_address(as_here(a));
  a->section = section;
  unsigned id = as_label(a, label, 1);
  a->section = 1;
  if (!id) {
    return 0;
  }
  a->symbols[id - 1].type = 1;
  *pool = (NasmLiteralCursor){section, id, relative};
  return 1;
}

/* next is the following expanded statement or NULL. The expander separates
 * labels even when the source puts the initializer on the same line. */
static int nasm_literal_statement(Assembler *a, NasmLiteralCursor *pool, char *line,
                                  const char *next) {
  if (!a->portable || !a->nasm || a->section != 1) {
    return nasm_data_statement(a, line);
  }
  char *end = (char *)nasm_token(line);
  int label = end != line && *end == ':' && !end[1];
  if (label && next &&
      (nasm_keyword(next, "db") || nasm_keyword(next, "dd") ||
       nasm_keyword(next, "times"))) {
    *end = 0;
    return nasm_literal_begin(a, pool, line, !nasm_keyword(next, "db"));
  }
  /* The expander has already isolated this text label. It cannot be a
   * declaration or an EQU, and no instruction follows it on this line. */
  if (label) {
    *pool = (NasmLiteralCursor){0};
    *end = 0;
    unsigned id = as_label(a, line, 1);
    return id && lower_label(a, id);
  }
  if (!pool->section || nasm_keyword(line, "section") ||
      nasm_keyword(line, "segment")) {
    *pool = (NasmLiteralCursor){0};
    return nasm_data_statement(a, line);
  }
  uint64_t origin = a->sections.info[pool->section].base - lower_text_address(0);
  a->section = pool->section;
  size_t before = as_here(a);
  int ok = pool->relative ? nasm_literal_delta(a, pool, origin, line)
                          : nasm_keyword(line, "db") &&
                                nasm_literal_bytes(a, (char *)gas_space(line + 2));
  size_t size = as_here(a) - before;
  a->section = 1;
  if (!ok || !size) {
    return as_fail(a, "invalid or ambiguous NASM literal table");
  }
  /* Reserve exactly the same extent in the encoder's offset space. The
   * placeholder is never mapped as data or dispatched as an instruction. */
  return as_emit(a, NULL, size, 0);
}

/* Check before lower_finish. In lower_memory_layout use each nonzero base
 * directly instead of assigning that section an ordinary static address. */
static int nasm_literal_finish(Assembler *a) {
  for (size_t i = 0; i < a->nrel; ++i) {
    const ziran_elf_reloc *r = &a->relocs[i];
    unsigned section = a->symbols[r->symbol - 1].section;
    if (section <= a->sections.count && a->sections.info[section].base) {
      if (r->type == ZX_BRANCH_TARGET || r->type == ZX_CALL_TARGET) {
        return as_fail(a, "branch into NASM literal pool");
      }
      if (!r->type) {
        a->sections.info[section].referenced = 1;
      }
    }
  }
  for (unsigned i = 1; i <= a->sections.count; ++i) {
    if (a->sections.info[i].base &&
        (!a->sections.info[i].referenced || !a->sections.items[i - 1].size)) {
      return as_fail(a, "unreferenced or empty NASM literal pool");
    }
  }
  return 1;
}
