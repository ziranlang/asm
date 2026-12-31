/* NASM storage directives use the same section buffers, symbols and fixups as
 * the ELF writer. Include after as_statement so code keeps its usual parser. */
static int nasm_width(const char *p, int *reserve) {
  *reserve = tolower((unsigned char)*p) == 'r';
  static const char *const ops[] = {"db",   "dw",   "dd",   "dq",   "resb", "resw",
                                    "resd", "resq", "rest", "reso", "resy", "resz"};
  static const int widths[] = {1, 2, 4, 8, 1, 2, 4, 8, 10, 16, 32, 64};
  for (size_t i = 0; i < sizeof ops / sizeof *ops; ++i) {
    if (nasm_keyword(p, ops[i])) {
      return widths[i];
    }
  }
  return 0;
}

static const ziran_elf_symbol *nasm_known(Assembler *a, const char *name, size_t n) {
  size_t prefix =
      n && name[0] == '.' && name[1] != '.' && a->scope ? strlen(a->scope) : 0;
  for (size_t i = a->nsym; i; --i) {
    const ziran_elf_symbol *sym = &a->symbols[i - 1];
    if (sym->section && (!prefix || !strncmp(sym->name, a->scope, prefix)) &&
        gas_equal(name, n, sym->name + prefix)) {
      return sym;
    }
  }
  return NULL;
}

/* Single and double quotes preserve backslashes. Only backticks escape. */
static int nasm_string_byte(const char **text, char quote) {
  const char *p = *text;
  if (quote != '`' || *p != '\\') {
    ++*text;
    return (unsigned char)*p;
  }
  if (p[1] == 'x' && isxdigit((unsigned char)p[2])) {
    /* NASM hexadecimal escapes consume at most two digits. */
    char hex[3] = {p[2], isxdigit((unsigned char)p[3]) ? p[3] : 0, 0};
    *text += hex[1] ? 4 : 3;
    return (int)strtoul(hex, NULL, 16);
  }
  return gas_byte(text);
}

/* Fold absolute names and differences only. A lone address still needs an
 * ELF relocation, even if its section-relative offset is already known. */
static int nasm_constants(Assembler *a, GasBuffer *out, const char *p, int scalar) {
  const char *start = p;
  while (*p) {
    if (strchr("'\"`", *p)) {
      const char *end = nasm_quote(p);
      if (!end) {
        return 0;
      }
      if (scalar) {
        /* Pack character operands in little-endian order before the shared
         * operand splitter interprets quotes, commas or backslashes. */
        uint64_t value = 0;
        unsigned shift = 0;
        const char *q = p + 1;
        while (q < end - 1) {
          int c = nasm_string_byte(&q, *p);
          if (c < 0 || shift >= 64) {
            return as_fail(a, "invalid NASM character constant");
          }
          value |= (uint64_t)(unsigned char)c << shift;
          shift += 8;
        }
        char digits[32];
        int n = snprintf(digits, sizeof digits, "0x%llx", (unsigned long long)value);
        if (!gas_append(out, start, p - start) || !gas_append(out, digits, (size_t)n)) {
          return 0;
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
      if (!gas_append(out, start, p - start) || !nasm_append_number(out, p, end)) {
        return as_fail(a, "invalid NASM integer constant");
      }
      start = end;
      p = end;
      continue;
    }
    const ziran_elf_symbol *sym = nasm_known(a, p, (size_t)(end - p));
    int64_t value;
    if (sym && sym->section == 0xfff1) {
      value = (int64_t)sym->value;
    } else {
      const char *minus = gas_space(end);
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
  return gas_append(out, start, p - start);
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
    if (!to->section || to->section != from->section || to->section > a->count) {
      return as_fail(a, "NASM difference requires labels in the same section");
    }
    unsigned char *data = (unsigned char *)a->sections[r.section - 1].data;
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
    const char *p = item + 1;
    size_t start = as_here(a);
    while (*p != *item) {
      int c = nasm_string_byte(&p, *item);
      if (c < 0 || !as_int(a, (unsigned)c, 1)) {
        return 0;
      }
    }
    return as_emit(a, NULL, (start - as_here(a)) & (size_t)(width - 1), 0);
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
  ziran_elf_section *section = &a->sections[a->section - 1];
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
  ziran_elf_section *section = &a->sections[a->section - 1];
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

static int nasm_data_statement(Assembler *a, char *line) {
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
  int code = (a->sections[a->section - 1].flags & 4) != 0;
  int reserve;
  if (nasm_keyword(args, "equ")) {
    *end = 0;
    GasBuffer expr = {0};
    int64_t value;
    int ok =
        nasm_constants(a, &expr, gas_space(args + 3), 1) && asm_eval(expr.data, &value);
    free(expr.data);
    if (!ok) {
      return as_fail(a, "invalid NASM equ expression");
    }
    unsigned id = as_label(a, line, 0);
    if (!id || a->symbols[id - 1].section) {
      return as_fail(a, "duplicate or invalid NASM equ");
    }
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
  int storage = nasm_width(line, &reserve) || nasm_keyword(line, "times");
  int ok = nasm_constants(a, &expanded, line, !storage);
  if (ok) {
    char *op = expanded.data;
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
        ziran_elf_section *section = &a->sections[a->section - 1];
        if (section->align < (uint64_t)align) {
          section->align = (uint64_t)align;
        }
        int fill = section->type == 8 || nasm_keyword(op, "alignb") ? 0 : 0x90;
        ok = as_emit(a, NULL, -as_here(a) & (size_t)(align - 1), fill);
      }
    } else if (code) {
      ok = as_statement(a, op);
    } else {
      ok = as_fail(a, "unsupported NASM data declaration");
    }
  }
  free(expanded.data);
  return ok;
}
