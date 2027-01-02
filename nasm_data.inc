/* NASM storage directives use the same section buffers, symbols and fixups as
 * the ELF writer. Include after as_statement so code keeps its usual parser. */
static int nasm_width(const char *p, int *reserve) {
  int first = tolower((unsigned char)*p);
  *reserve = first == 'r';
  if (*reserve) {
    if (tolower((unsigned char)p[1]) != 'e' || tolower((unsigned char)p[2]) != 's') {
      return 0;
    }
    p += 3;
  } else if (first == 'd') {
    ++p;
  } else {
    return 0;
  }
  if (!*p || (p[1] && p[1] != ' ')) {
    return 0;
  }
  switch (tolower((unsigned char)*p)) {
  case 'b':
    return 1;
  case 'w':
    return 2;
  case 'd':
    return 4;
  case 'q':
    return 8;
  case 't':
    return *reserve ? 10 : 0;
  case 'o':
    return *reserve ? 16 : 0;
  case 'y':
    return *reserve ? 32 : 0;
  case 'z':
    return *reserve ? 64 : 0;
  default:
    return 0;
  }
}

static const ziran_elf_symbol *nasm_known(Assembler *a, const char *name, size_t n) {
  size_t prefix =
      n && name[0] == '.' && name[1] != '.' && a->scope ? a->scope_length : 0;
  unsigned id = as_names_find(&a->names, a->symbols, a->scope, prefix, name, n);
  return id && a->symbols[id - 1].section ? &a->symbols[id - 1] : NULL;
}

static inline int nasm_maybe_equ(const Assembler *a, const char *p, size_t length) {
  const char *scope = *p == '.' && p[1] != '.' ? a->scope : NULL;
  if (scope) {
    length += a->scope_length;
  }
  unsigned first = (scope ? *scope : *p) & 31;
  return (a->equ_lengths[first] >> (length & 63)) & 1;
}

/* Fold absolute names and differences only. A lone address still needs an
 * ELF relocation, even if its section-relative offset is already known. */
static int nasm_constants(Assembler *a, GasBuffer *out, const char *p, int scalar) {
  const char *start = p;
  while (*p) {
    if (nasm_is_quote(*p)) {
      const char *end = nasm_quote(p);
      if (!end) {
        return 0;
      }
      if (scalar) {
        if (!gas_append(out, start, p - start) || !nasm_append_character(out, p, end)) {
          return as_fail(a, "invalid NASM character constant");
        }
        start = end;
      }
      p = end;
      continue;
    }
    const char *end = nasm_token(p);
    if (p == end) {
      ++p;
      continue;
    }
    if (nasm_numeric_token(p)) {
      /* Keep floating initializers intact, including a signed exponent.
       * Hex digits such as the E in 0DEADh still belong to an integer. */
      if (!scalar && (memchr(p, '.', end - p) || memchr(p, 'e', end - p) ||
                      memchr(p, 'E', end - p))) {
        char *tail;
        strtod(p, &tail);
        if (tail >= end && !(*p == '0' && (p[1] == 'x' || p[1] == 'X'))) {
          p = tail;
          continue;
        }
      }
      /* A canonical decimal of at most 19 digits already fits uint64_t.
       * Keep leading zeros, suffixes and overflow on the NASM parser. */
      if (end - p <= 19 && (*p != '0' || end == p + 1)) {
        const char *digit = p;
        while (digit < end && *digit >= '0' && *digit <= '9') {
          ++digit;
        }
        if (digit == end) {
          p = end;
          continue;
        }
      }
      if (!gas_append(out, start, p - start) || !nasm_append_number(out, p, end)) {
        return as_fail(a, "invalid NASM integer constant");
      }
      start = end;
      p = end;
      continue;
    }
    /* Only an EQU can replace a lone identifier. Filter common register and
     * mnemonic misses by first byte and length, including the scope of a
     * local name. Differences always need the full symbol lookup. The filter
     * includes imported constants. Collisions only cost a probe. */
    const char *minus = gas_space(end);
    if (*minus != '-' && !nasm_maybe_equ(a, p, (size_t)(end - p))) {
      p = end;
      continue;
    }
    const ziran_elf_symbol *sym = nasm_known(a, p, (size_t)(end - p));
    int64_t value;
    if (sym && sym->section == 0xfff1) {
      value = (int64_t)sym->value;
    } else {
      if (*minus != '-' || (!sym && !gas_equal(p, end - p, "$"))) {
        p = end;
        continue;
      }
      const char *rhs = gas_space(minus + 1), *stop = nasm_token(rhs);
      unsigned section = sym ? sym->section : a->section;
      const ziran_elf_symbol *base = nasm_known(a, rhs, stop - rhs);
      if (base && base->section == section) {
        value = (int64_t)(sym ? sym->value : as_here(a)) - (int64_t)base->value;
      } else if (gas_equal(rhs, stop - rhs, "$$") && section == a->section) {
        value = (int64_t)(sym ? sym->value : as_here(a));
      } else {
        p = end;
        continue;
      }
      end = stop;
    }
    char digits[32];
    int n = snprintf(digits, sizeof digits, "%lld", (long long)value);
    if (!gas_append(out, start, p - start) || !gas_append(out, digits, (size_t)n)) {
      return 0;
    }
    start = end;
    p = end;
  }
  /* No substitutions means the caller can parse its mutable line in place. */
  return out->data ? gas_append(out, start, p - start) : (size_t)(p - start) < GAS_BYTES;
}

/* NASM accepts label differences before either label has been defined.
 * Retain both one-based symbol indices until the end of assembly. This
 * internal relocation is consumed before the ELF or ZX writer sees it. */
enum { NASM_DIFFERENCE = 0x10000 };

static int nasm_data_finish(Assembler *a) {
  size_t keep = 0;
  for (size_t i = 0; i < a->nrel; ++i) {
    ziran_elf_reloc r = a->relocs[i];
    if (!(r.type & NASM_DIFFERENCE)) {
      a->relocs[keep++] = r;
      continue;
    }
    const ziran_elf_symbol *to = &a->symbols[r.symbol - 1];
    const ziran_elf_symbol *from = &a->symbols[r.addend - 1];
    if (!to->section || to->section != from->section ||
        to->section > a->sections.count) {
      return as_fail(a, "NASM difference requires labels in the same section");
    }
    unsigned char *data = (unsigned char *)a->sections.items[r.section - 1].data;
    as_put(data + r.offset, to->value - from->value, (int)(r.type - NASM_DIFFERENCE));
  }
  a->nrel = keep;
  return 1;
}

static int nasm_element(Assembler *a, char *item, int width) {
  if (!*item) {
    return 0;
  }
  if (strchr("'\"`", *item) && nasm_quote(item) == item + strlen(item)) {
    GasBuffer bytes = {0};
    int ok = nasm_decode_string(&bytes, item, item + strlen(item)) &&
             as_emit(a, (const unsigned char *)bytes.data, bytes.len, 0) &&
             as_emit(a, NULL, -bytes.len & (size_t)(width - 1), 0);
    free(bytes.data);
    return ok;
  }
  if (strpbrk(item, "'\"`")) {
    int64_t value;
    return nasm_eval(item, &value) && as_int(a, (uint64_t)value, width);
  }
  if (width >= 4 && strpbrk(item, ".eE") && !strstr(item, "0x") &&
      !strstr(item, "0X")) {
    char *end;
    double value = strtod(item, &end);
    if (end != item && !*end) {
      unsigned char bytes[8];
      ziran_pack_float(bytes, value, width);
      return as_emit(a, bytes, (size_t)width, 0);
    }
  }
  const char *end = nasm_token(item), *minus = gas_space(end);
  if (*minus == '-' && end != item && !isdigit((unsigned char)*item)) {
    const char *base = gas_space(minus + 1);
    if (as_ident(base)) {
      item[end - item] = 0;
      unsigned to = as_label(a, item, 0);
      unsigned from = as_label(a, base, 0);
      return from && as_fix(a, to, NASM_DIFFERENCE + width, as_here(a), from) &&
             as_int(a, 0, width);
    }
  }
  return as_data(a, &item, 1, width);
}

static int nasm_storage(Assembler *a, char *line) {
  int64_t repeat = 1;
  if (nasm_keyword(line, "times")) {
    char *count = (char *)gas_space(line + 5);
    char *end = count;
    int reserve;
    while (*end && !nasm_width(end, &reserve)) {
      end = (char *)gas_space(nasm_token(end) == end ? end + 1 : nasm_token(end));
    }
    if (end == count || !*end || end[-1] != ' ') {
      return 0;
    }
    end[-1] = 0;
    if (!asm_eval(count, &repeat) || repeat < 0 || repeat > ASM_LIMIT) {
      return 0;
    }
    line = end;
  }
  int reserve;
  int width = nasm_width(line, &reserve);
  if (!width) {
    return 0;
  }
  char *args = (char *)gas_space(nasm_token(line));
  if (!*args) {
    return 0;
  }
  if (reserve) {
    int64_t count;
    if (!asm_eval(args, &count) || count < 0 || count > ASM_LIMIT / width ||
        count * width * repeat > ASM_LIMIT) {
      return as_fail(a, "invalid NASM reservation");
    }
    return as_emit(a, NULL, (size_t)(count * width * repeat), 0);
  }
  size_t start = as_here(a), first = a->nrel;
  if (args[strlen(args) - 1] == ',') {
    return 0;
  }
  while (*args) {
    char *item = nasm_argument(&args);
    if (!item || !nasm_element(a, item, width)) {
      return as_fail(a, "invalid NASM initializer");
    }
  }
  size_t bytes = as_here(a) - start, relocs = a->nrel - first;
  ziran_elf_section *section = &a->sections.items[a->section - 1];
  if (!repeat) {
    section->size = start;
    a->total -= bytes;
    a->nrel = first;
    return 1;
  }
  if (repeat == 1 || !bytes) {
    return 1;
  }
  if ((size_t)(repeat - 1) > (ASM_LIMIT - a->total) / bytes ||
      !as_emit(a, NULL, bytes * (size_t)(repeat - 1), 0)) {
    return as_fail(a, "NASM repetition exceeds size limit");
  }
  unsigned char *data = (unsigned char *)section->data + start;
  for (size_t i = 1; i < (size_t)repeat; ++i) {
    memcpy(data + i * bytes, data, bytes);
    for (size_t j = 0; j < relocs; ++j) {
      ziran_elf_reloc r = a->relocs[first + j];
      if (!as_fix(a, r.symbol, r.type, r.offset + i * bytes, r.addend)) {
        return 0;
      }
    }
  }
  return 1;
}

static int nasm_switch(Assembler *a, char *args) {
  char *attr = strchr(args, ' ');
  if (attr) {
    *attr++ = 0;
  }
  int note = !strcmp(args, ".note.GNU-stack");
  if (strcmp(args, ".text") && strcmp(args, ".data") && strcmp(args, ".rodata") &&
      strcmp(args, ".bss") && !note) {
    return as_fail(a, "unsupported NASM section");
  }
  int64_t align = note ? 1 : !strcmp(args, ".text") ? 16 : 4;
  if (attr && !(note && !strcmp(attr, "noalloc noexec nowrite progbits"))) {
    if (strncmp(attr, "align=", 6) || !nasm_eval(attr + 6, &align) || align < 1 ||
        align > ASM_LIMIT || (align & (align - 1))) {
      return as_fail(a, "invalid NASM section attributes");
    }
  }
  if (!as_select(a, &args, 1)) {
    return 0;
  }
  ziran_elf_section *section = &a->sections.items[a->section - 1];
  if (section->align < (uint64_t)align) {
    section->align = (uint64_t)align;
  }
  return 1;
}

/* ELF extern qualifiers belong to each name in a comma-separated list. */
static int nasm_import_binding(char *name) {
  char *suffix = strchr(name, ':');
  if (!suffix) {
    return 1;
  }
  if (strcmp(suffix, ":weak")) {
    return 0;
  }
  *suffix = 0;
  return 2;
}

/* Validate a complete row before writing anything. Mixed initializers,
 * expressions and large rows still need the general storage parser. */
static size_t nasm_byte_row(const char *p, unsigned char *bytes, size_t limit) {
  size_t n = 0;
  while (n < limit && *p >= '0' && *p <= '9') {
    const char *end = nasm_token(p);
    uint64_t value;
    if (nasm_number(p, (size_t)(end - p), &value) != NASM_NUMBER_OK || value > 255) {
      return 0;
    }
    bytes[n++] = (unsigned char)value;
    p = gas_space(end);
    if (!*p) {
      return n;
    }
    if (*p != ',') {
      return 0;
    }
    p = gas_space(p + 1);
  }
  return 0;
}

/* A linked unit often repeats the same register and stack operations. Keep
 * indices into its append-only step array, never pointers across growth.
 * Only fully expanded, constant-folded instructions can be compared here. */
enum { NASM_PATTERNS = 8192 };

typedef struct NasmPattern {
  uint32_t first;
  unsigned scope;
  unsigned char count, length, size, terminal;
  char text[32];
} NasmPattern;

static NasmPattern *nasm_pattern(Portable *p, const char *line, size_t length) {
  /* Most instructions fit in two words. Mix both ends without
   * assuming alignment or reading past the line. Compare all bytes
   * before replay, including the middle of a longer instruction. */
  uint32_t hash = (uint32_t)length;
  if (length >= 8) {
    uint64_t first, last;
    memcpy(&first, line, sizeof first);
    memcpy(&last, line + length - sizeof last, sizeof last);
    uint64_t mixed =
        first * UINT64_C(0x9e3779b185ebca87) + last * UINT64_C(0xc2b2ae3d27d4eb4f);
    hash ^= (uint32_t)(mixed >> 32);
  } else {
    for (size_t i = 0; i < length; ++i) {
      hash = hash * 33 + (unsigned char)line[i];
    }
  }
  return p->patterns + ((hash ^ (hash >> 16)) & (NASM_PATTERNS - 1));
}

static int nasm_replay(Assembler *a, const NasmPattern *slot) {
  Portable *p = a->portable;
  for (unsigned i = 0; i < slot->count; ++i) {
    if (!flow_step(a, p->steps[slot->first + i])) {
      return 0;
    }
  }
  p->terminal = slot->terminal;
  if (!as_emit(a, NULL, slot->size, 0)) {
    return 0;
  }
  p->text_end = as_here(a);
  return 1;
}

/* A register loaded from [rel name] needs the same symbol for the portable
 * address and native displacement. Only bypass folding for plain identifiers
 * with no possible EQU substitution, including the mnemonic and registers.
 * Return -1 without changing the input for other addressing forms. */
static int nasm_relative_load(Assembler *a, char *line, size_t length, int folded) {
  char *reg = line + 4, *comma = (char *)nasm_token(reg);
  if (*comma != ',') {
    return -1;
  }
  char *address = (char *)gas_space(comma + 1);
  if (strncmp(address, "[rel ", 5)) {
    return -1;
  }
  char *name = address + 5, *close = line + length - 1;
  if (!folded && (nasm_maybe_equ(a, line, 3) || nasm_maybe_equ(a, reg, comma - reg) ||
                  nasm_maybe_equ(a, "rel", 3) || nasm_maybe_equ(a, name, close - name))) {
    return -1;
  }
  Operand d = as_empty(), m = as_empty();
  *comma = *close = 0;
  AsmIdentifier key;
  int valid = as_register(reg, &d) && d.kind == REG && d.width >= 32 &&
              as_identifier(a, name, &key) && !nasm_numeric_token(name) &&
              as_address_reg(name, &m) == -1;
  if (!valid) {
    *comma = ',';
    *close = ']';
    return -1;
  }
  unsigned id = as_intern(a, name, key);
  *comma = ',';
  *close = ']';
  if (!id) {
    return as_fail(a, "invalid operand");
  }
  m.kind = MEM;
  m.address = 64;
  m.base = 16;
  m.symbol = a->symbols[id - 1].name;
  const char *op = *line == 'l' ? "lea" : "mov";
  /* MOV and LEA with RIP-relative disp32 each have one opcode and a
   * ModR/M byte. REX.W selects 64 bits and REX.R extends the destination. */
  size_t disp = 2 + (d.width == 64 || d.reg >= 8);
  a->portable->terminal = 0;
  /* flow_memory_bound records the symbol for layout and import binding.
   * Measured text has no native displacement to patch, and a bare rel32
   * reference within the bounded text section always fits. */
  if (!flow_memory_bound(a, op, d, m, id) ||
      (!a->measure_text && !as_fix(a, id, RX_PC32, as_here(a) + disp, -4)) ||
      !as_emit(a, NULL, disp + 4, 0)) {
    return 0;
  }
  a->portable->text_end = as_here(a);
  return 1;
}

/* Speculative parses must restore the line and never intern a symbol. */
static int nasm_address_register(char **text, Operand *v) {
  char *start = *text, *end = (char *)nasm_token(start);
  char saved = *end;
  *end = 0;
  int reg = as_address_reg(start, v);
  *end = saved;
  *text = (char *)gas_space(end);
  return reg >= 0 && reg < 16 && v->address == 64 ? reg : -1;
}

/* Recognize base + index * scale + displacement. Leave symbols, complex
 * expressions and address-size overrides to as_intel_mem. */
static int nasm_base_operand(char *text, Operand *v) {
  char *p = (char *)gas_space(text + 1);
  int reg = nasm_address_register(&p, v);
  if (reg < 0) {
    return 0;
  }
  v->kind = MEM;
  v->base = reg;
  if (*p == '+') {
    char *index = (char *)gas_space(p + 1);
    if (*index == 'r') {
      reg = nasm_address_register(&index, v);
      if (reg < 0) {
        return 0;
      }
      if (*index == '*') {
        const char *scale = gas_space(index + 1);
        if (*scale != '1' && *scale != '2' && *scale != '4' && *scale != '8') {
          return 0;
        }
        v->index = reg;
        v->scale = *scale - '0';
        index = (char *)gas_space(scale + 1);
      } else if (!as_intel_reg_term(v, reg)) {
        return 0;
      }
      p = index;
    }
  }
  if (*p == '+' || *p == '-') {
    int negative = *p == '-';
    p = (char *)gas_space(p + 1);
    if (*p < '0' || *p > '9' || (*p == '0' && isdigit((unsigned char)p[1]))) {
      return 0;
    }
    int64_t value = 0;
    do {
      value = value * 10 + (*p++ - '0');
      if (value > INT32_MAX) {
        return 0;
      }
    } while (*p >= '0' && *p <= '9');
    v->value = negative ? -value : value;
    p = (char *)gas_space(p);
  }
  return *p == ']' && !p[1];
}

/* Folded pairs require no relocations. Reuse the native encoders for exact
 * instruction sizing, register restrictions and immediate validity. */
static int nasm_operand_pair(Assembler *a, char *line) {
  char *end = (char *)nasm_token(line);
  if (*end != ' ') {
    return -1;
  }
  char *left = end + 1, *comma = strchr(left, ',');
  if (!comma) {
    return -1;
  }
  char *right = (char *)gas_space(comma + 1);
  *end = *comma = 0;
  int digit = x86_alu_digit(line);
  Operand v[2] = {as_empty(), as_empty()};
  /* Scalar SSE register and base-address pairs have no decorators or
   * address overrides. Keep symbolic addresses and other forms in the
   * full parser. MOVSD without an XMM operand is a string instruction. */
  int scalar_sse = end - line == 5 && line[3] == 's' &&
                   (line[4] == 's' || line[4] == 'd') &&
                   (!strncmp(line, "mov", 3) || !strncmp(line, "mul", 3) ||
                    !strncmp(line, "add", 3) || !strncmp(line, "sub", 3) ||
                    !strncmp(line, "div", 3) || !strncmp(line, "min", 3) ||
                    !strncmp(line, "max", 3));
  Kind kind = scalar_sse ? XMM : REG;
  int valid = digit >= 0 || scalar_sse || (*right == '[' && !strcmp(line, "lea")) ||
              !strcmp(line, "movzx") || !strcmp(line, "movsx") ||
              !strcmp(line, "movsxd") || x86_shift_digit(line) >= 0;
  if (valid && (*left == '[' || !as_register(left, v))) {
    char *address = as_intel_bracket(a, left, v);
    valid = address && nasm_base_operand(address, v);
  }
  if (valid && (v->kind == kind || v->kind == MEM)) {
    if (isdigit((unsigned char)*right) || *right == '-') {
      valid = !scalar_sse && asm_eval(right, &v[1].value);
      v[1].kind = IMM;
    } else if (*right != '[' && as_register(right, v + 1)) {
      valid = v[1].kind == kind;
    } else {
      char *address = as_intel_bracket(a, right, v + 1);
      valid = v->kind == kind && address && nasm_base_operand(address, v + 1);
    }
  } else {
    valid = 0;
  }
  if (!valid) {
    *end = ' ';
    *comma = ',';
    return -1;
  }
  unsigned char bytes[16];
  X86Output out = {bytes, 0, -1, -1, 64, 64, 1};
  if (scalar_sse ? !x86_vector(&out, line, v[0], v[1], as_empty(), as_empty())
                 : !x86_scalar(&out, line, v[0], v[1], as_empty(), digit)) {
    return as_fail(a, "unsupported instruction or operand combination");
  }
  if (!flow_instruction(a, line, v, 2) || !as_emit(a, NULL, out.n, 0)) {
    return 0;
  }
  a->portable->text_end = as_here(a);
  return 1;
}

static int nasm_code(Assembler *a, char *line, NasmPattern *candidate) {
  Portable *p = a->portable;
  if (!p || !p->patterns || a->section != 1 || a->mode != 64 || !a->intel ||
      !p->entry || *line == '.' || *line == 'j' || *line == 'J') {
    return as_statement(a, line);
  }
  size_t length = strlen(line);
  if (length >= 14 && line[length - 1] == ']' &&
      (!memcmp(line, "lea ", 4) || !memcmp(line, "mov ", 4))) {
    int result = nasm_relative_load(a, line, length, 1);
    if (result >= 0) {
      return result;
    }
  }
  if (!length || length > sizeof p->patterns->text) {
    return as_statement(a, line);
  }
  NasmPattern *slot = candidate ? candidate : nasm_pattern(p, line, length);
  /* Before folding, only reuse instructions already seen verbatim under
   * these EQU bindings. Dot labels and differences can depend on position. */
  unsigned scope = candidate && !memchr(line, '.', length) && !memchr(line, '-', length)
                       ? p->pattern_scope
                       : 0;
  if (slot->length == length && !memcmp(line, slot->text, length)) {
    slot->scope = scope;
    return nasm_replay(a, slot);
  }
  char original[32];
  memcpy(original, line, length);
  size_t start = as_here(a), first = p->used, relocations = a->nrel;
  int pair = nasm_operand_pair(a, line);
  if (!(pair < 0 ? as_statement(a, line) : pair)) {
    return 0;
  }
  size_t size = as_here(a) - start;
  if (!size || size > 15 || a->nrel != relocations || first == p->used ||
      p->used - first > 4) {
    return 1;
  }
  /* Never reuse fixups, label IDs, branch targets or inferred syscall
   * arguments. A return's only other effect is the terminal marker. */
  for (size_t i = first; i < p->used; ++i) {
    unsigned op = p->steps[i].op;
    if (op == ZIRAN_ASM_JUMP || op == ZIRAN_ASM_CALL || op >= ZIRAN_ASM_SYSCALL) {
      return 1;
    }
  }
  slot->scope = scope;
  slot->first = first;
  slot->count = p->used - first;
  slot->length = length;
  slot->size = size;
  slot->terminal = p->terminal;
  memcpy(slot->text, original, length);
  return 1;
}

static int nasm_parse_statement(Assembler *a, char *line, NasmPattern *candidate) {
  line = as_strip(line);
  if (!*line) {
    return 1;
  }
  char *end = (char *)nasm_token(line);
  char *args = (char *)gas_space(end);
  if (nasm_keyword(line, "section") || nasm_keyword(line, "segment")) {
    return nasm_switch(a, args);
  }
  if (nasm_keyword(line, "extern") && strchr(args, ':')) {
    if (args[strlen(args) - 1] == ',') {
      return as_fail(a, "empty NASM declaration");
    }
    while (*args) {
      char *name = nasm_argument(&args);
      int bind = name ? nasm_import_binding(name) : 0;
      unsigned id = bind ? as_symbol(a, name) : 0;
      if (!id) {
        return as_fail(a, "invalid NASM declaration");
      }
      a->symbols[id - 1].bind = bind;
    }
    return 1;
  }
  if (nasm_keyword(line, "global") || nasm_keyword(line, "extern") ||
      nasm_keyword(line, "bits")) {
    return as_statement(a, line);
  }
  int code = (a->sections.items[a->section - 1].flags & 4) != 0;
  int reserve;
  if (nasm_keyword(args, "equ")) {
    *end = 0;
    GasBuffer expr = {0};
    int64_t value;
    const char *expression = gas_space(args + 3);
    int ok = nasm_constants(a, &expr, expression, 1) &&
             asm_eval(expr.data ? expr.data : expression, &value);
    free(expr.data);
    if (!ok) {
      return as_fail(a, "invalid NASM equ expression");
    }
    unsigned id = as_label(a, line, 0);
    if (!id || a->symbols[id - 1].section) {
      return as_fail(a, "duplicate or invalid NASM equ");
    }
    const char *name = a->symbols[id - 1].name;
    if (a->portable) {
      ++a->portable->pattern_scope;
    }
    a->equ_lengths[*name & 31] |= UINT64_C(1) << (strlen(name) & 63);
    a->symbols[id - 1].section = 0xfff1;
    a->symbols[id - 1].value = (uint64_t)value;
    return 1;
  }
  if (*end == ':' || nasm_width(args, &reserve) || nasm_keyword(args, "times") ||
      (!code && !*end && !nasm_width(line, &reserve))) {
    if (code && *end == ':') {
      return as_statement(a, line);
    }
    if (*end == ':') {
      args = (char *)gas_space(end + 1);
    }
    *end = 0;
    unsigned id = as_label(a, line, 1);
    if (!id) {
      return 0;
    }
    a->symbols[id - 1].type = 1;
    line = args;
    if (!*line) {
      return 1;
    }
  }
  GasBuffer expanded = {0};
  int width = nasm_width(line, &reserve);
  if (!code && width == 1 && !reserve) {
    unsigned char bytes[256];
    size_t n = nasm_byte_row(gas_space(line + 2), bytes, sizeof bytes);
    if (n) {
      return as_emit(a, bytes, n, 0);
    }
  }
  int storage = width || nasm_keyword(line, "times");
  int ok = nasm_constants(a, &expanded, line, !storage);
  if (ok) {
    char *op = expanded.data ? expanded.data : line;
    if (storage) {
      ok = code && a->portable ? as_fail(a, "raw data in ZX text section")
                               : nasm_storage(a, op);
    } else if (nasm_keyword(op, "align") || nasm_keyword(op, "alignb")) {
      int64_t align;
      const char *amount = gas_space(nasm_token(op));
      if (!asm_eval(amount, &align) || align < 1 || align > ASM_LIMIT ||
          (align & (align - 1))) {
        ok = as_fail(a, "invalid NASM alignment");
      } else {
        ziran_elf_section *section = &a->sections.items[a->section - 1];
        if (section->align < (uint64_t)align) {
          section->align = (uint64_t)align;
        }
        int fill = section->type == 8 || nasm_keyword(op, "alignb") ? 0 : 0x90;
        ok = as_emit(a, NULL, -as_here(a) & (size_t)(align - 1), fill);
      }
    } else if (code) {
      ok = nasm_code(a, op, expanded.data ? NULL : candidate);
    } else {
      ok = as_fail(a, "unsupported NASM data declaration");
    }
  }
  free(expanded.data);
  return ok;
}

static int nasm_data_statement(Assembler *a, char *line) {
  return nasm_parse_statement(a, line, NULL);
}
