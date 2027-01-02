/* Each input has a fresh preprocessor, dot-label scope and data sections.
 * Keep one set of numeric symbol IDs: emitted C branches and memory fixups
 * already refer to these IDs, including calls to later translation units. */
typedef struct NasmDeclaration {
  struct NasmDeclaration *next, *collision;
  unsigned id;
  unsigned char exported, defined, bind;
  char name[];
} NasmDeclaration;

/* Keep declaration traversal order for diagnostics, but index spellings
 * for repeated lookups against symbols from earlier translation units. */
typedef struct {
  NasmDeclaration *head, *buckets[256];
  int dotted;
} NasmDeclarations;

static NasmDeclaration **nasm_declaration_slot(NasmDeclarations *list,
                                               const char *name) {
  uint32_t hash = 2166136261u;
  for (const unsigned char *p = (const unsigned char *)name; *p; ++p) {
    hash = (hash ^ *p) * 16777619u;
  }
  NasmDeclaration **slot = &list->buckets[hash & 255];
  while (*slot && strcmp((*slot)->name, name)) {
    slot = &(*slot)->collision;
  }
  return slot;
}

/* A global declaration may appear after a definition or reference. Collect
 * declarations first, leaving the remaining expanded lines in source order. */
static const char *nasm_declarations(char *lines, NasmDeclarations *list) {
  size_t used = 0;
  for (char *line = lines; *line;) {
    char *next = strchr(line, '\n');
    if (next) {
      *next = 0;
    }
    int exported = nasm_keyword(line, "global");
    if (exported || nasm_keyword(line, "extern")) {
      char *args = (char *)gas_space(line + 6);
      if (!*args || args[strlen(args) - 1] == ',') {
        return "empty NASM declaration";
      }
      while (*args) {
        char *name = nasm_argument(&args);
        int bind = name && !exported ? nasm_import_binding(name) : 1;
        if (!bind || !name || !as_ident(name)) {
          return "invalid NASM declaration";
        }
        if (strchr(name, '.')) {
          list->dotted = 1;
        }
        NasmDeclaration **slot = nasm_declaration_slot(list, name);
        NasmDeclaration *d = *slot;
        if (d) {
          if (d->exported != exported) {
            return "conflicting global and extern declarations";
          }
          if (d->bind != bind) {
            return "conflicting NASM extern bindings";
          }
          continue;
        }
        size_t size = sizeof *d + strlen(name) + 1;
        if (size > ASM_LIMIT - used || !(d = malloc(size))) {
          return "NASM declaration limit exceeded";
        }
        used += size;
        d->next = list->head;
        d->collision = NULL;
        d->exported = exported;
        d->defined = 0;
        d->bind = bind;
        strcpy(d->name, name);
        *slot = list->head = d;
      }
      /* nasm_argument splits in place. Preserve the line boundary for the
       * statement pass and keep line numbers accurate for diagnostics. */
      memset(line, ' ', (size_t)(args - line));
    }
    if (!next) {
      break;
    }
    line = next + 1;
  }
  return NULL;
}

/* Bypass directive parsing only for a bare symbolic transfer. Registers,
 * numeric targets and names with possible EQU bindings need normal parsing. */
static int nasm_link_statement(Assembler *a, char *line, size_t length) {
  int call = length > 5 && !memcmp(line, "call ", 5);
  if ((*line == 'j' || call) && a->measure_text && a->section == 1 && a->intel &&
      a->mode == 64) {
    char *end = call ? line + 4 : (char *)nasm_token(line);
    char *name = end + 1;
    int reserve;
    Operand reg;
    if (*end == ' ' && (call || *name == '.') && as_ident(name) &&
        !nasm_maybe_equ(a, line, end - line) &&
        !nasm_maybe_equ(a, name, length - (name - line)) &&
        (!call || (!nasm_numeric_token(name) && !as_register(name, &reg) &&
                   !nasm_width(name, &reserve) && !nasm_keyword(name, "times") &&
                   !nasm_keyword(name, "equ") && strcmp(name, "far")))) {
      *end = 0;
      int cc = call ? -1 : !strcmp(line, "jmp") ? 16 : x86_condition(line + 1);
      if (call || cc >= 0) {
        /* Unprefixed symbolic transfers in long mode use rel32. Only Jcc
         * has a two-byte opcode. No native instruction bytes are retained. */
        unsigned id =
            as_intern(a, name, length - (name - line), *name == '.' && name[1] != '.');
        if (!id) {
          return as_fail(a, "invalid operand");
        }
        size_t opcode = call || cc == 16 ? 1 : 2;
        if (!branch_fix(a, id, RX_PLT32, as_here(a) + opcode, 0, 4) ||
            !as_emit(a, NULL, opcode + 4, 0) || !lower_flow_branch(a, id, call, cc)) {
          return 0;
        }
        a->portable->text_end = as_here(a);
        return 1;
      }
      *end = ' ';
    }
  }
  Portable *p = a->portable;
  if (p->patterns && a->section == 1 && a->intel && a->mode == 64 && p->entry) {
    if (length >= 14 && line[length - 1] == ']' &&
        (!memcmp(line, "lea ", 4) || !memcmp(line, "mov ", 4))) {
      int result = nasm_relative_load(a, line, length, 0);
      if (result >= 0) {
        return result;
      }
    }
    if (!length || length > sizeof p->patterns->text) {
      return nasm_data_statement(a, line);
    }
    NasmPattern *slot = nasm_pattern(p, line, length);
    if (slot->scope == p->pattern_scope && slot->length == length &&
        !memcmp(line, slot->text, length)) {
      return nasm_replay(a, slot);
    }
    return nasm_parse_statement(a, line, slot);
  }
  return nasm_data_statement(a, line);
}

static int nasm_unit(Assembler *a, char *lines, size_t length, NasmDeclarations *list,
                     AsmNames *globals, char *detail, size_t capacity) {
  /* Only declared external symbols enter this unit's name index. Previously
   * assigned IDs remain valid in every relocation and instruction. */
  ++a->portable->pattern_scope;
  size_t previous = a->nsym;
  as_names_clear(&a->names);
  memset(a->equ_lengths, 0, sizeof a->equ_lengths);
  for (NasmDeclaration *d = list->head; d; d = d->next) {
    d->id = as_names_find(globals, a->symbols, NULL, 0, d->name, strlen(d->name));
    if (!d->id) {
      continue;
    }
    ziran_elf_symbol *sym = &a->symbols[d->id - 1];
    if (!as_names_add(&a->names, a->symbols, d->id)) {
      return as_fail(a, "cannot index NASM import");
    }
    if (sym->section) {
      if (d->exported) {
        snprintf(detail, capacity, "duplicate global: %s", d->name);
        return 0;
      }
      if (sym->section == 0xfff1) {
        a->equ_lengths[*d->name & 31] |= UINT64_C(1) << (strlen(d->name) & 63);
      }
      d->defined = 1;
    }
  }
  a->section = 1;
  a->scope = NULL;
  a->intel = 1;
  a->mode = 64;
  memset(a->numbers, 0, sizeof a->numbers);
  size_t first_reloc = a->nrel;
  size_t before = a->portable->code.len, steps = a->portable->used;
  NasmLiteralCursor cursor = {0};
  unsigned number = 0;
  for (char *p = lines; p < lines + length;) {
    char *next = p + strlen(p) + 1;
    a->portable->line = ++number;
    /* The statement parser mutates its input. Retain only the diagnostic
     * prefix and defer formatting until a statement actually fails. */
    char original[125];
    size_t prefix = (size_t)(next - p - 1);
    if (prefix >= sizeof original) {
      prefix = sizeof original - 1;
    }
    memcpy(original, p, prefix);
    original[prefix] = 0;
    /* The expander splits labels onto their own lines. Outside a literal
     * pool only a final colon can start one. Reuse the known line boundary
     * instead of scanning the mnemonic twice for every instruction. */
    int literal = cursor.section || (next > p + 1 && next[-2] == ':');
    int ok = literal ? nasm_literal_statement(a, &cursor, p,
                                              next < lines + length ? next : NULL)
                     : nasm_link_statement(a, p, (size_t)(next - p - 1));
    if (!ok) {
      snprintf(detail, capacity, "expanded line %u: %s: %s", number,
               a->reason ? a->reason : "invalid statement", original);
      return 0;
    }
    p = next;
  }
  if ((a->portable->code.len != before || a->portable->used != steps) &&
      !a->portable->terminal) {
    return as_fail(a, "ZX assembly may fall through a source boundary");
  }
  /* Revisit only imported IDs and new symbols. Use IDs throughout since
   * parsing the unit may have moved the symbol array. */
  NasmDeclaration *pending = list->head;
  size_t next_symbol = previous;
  while (pending || next_symbol < a->nsym) {
    size_t i;
    NasmDeclaration *d;
    if (pending) {
      d = pending;
      pending = pending->next;
      if (!d->id) {
        continue;
      }
      i = d->id - 1;
    } else {
      i = next_symbol++;
      /* A qualified local can only match a declaration containing a dot.
       * Avoid hashing the full scope again for every private label. */
      const char *name = a->symbols[i].name;
      d = !list->dotted && strchr(name, '.') ? NULL : *nasm_declaration_slot(list, name);
    }
    ziran_elf_symbol *sym = &a->symbols[i];
    if (!d && !sym->section) {
      snprintf(detail, capacity, "undefined local symbol (missing extern): %s",
               sym->name);
      return 0;
    }
    if (d) {
      if (!d->exported && !d->defined && sym->section) {
        snprintf(detail, capacity, "extern defined in this source: %s", sym->name);
        return 0;
      }
      /* A provider or a referenced strong import wins regardless of order.
       * An unused strong declaration in another unit adds no ELF reference. */
      if (sym->section) {
        sym->bind = 1;
      } else if (i >= previous) {
        sym->bind = d->bind;
      } else if (sym->bind == 2 && d->bind == 1) {
        for (size_t j = first_reloc; j < a->nrel; ++j) {
          if (a->relocs[j].symbol == i + 1) {
            sym->bind = 1;
            break;
          }
        }
      }
      d->defined = sym->section != 0;
    }
    if (i >= previous && sym->bind &&
        !as_names_add(globals, a->symbols, (unsigned)i + 1)) {
      return as_fail(a, "cannot index NASM global");
    }
  }
  for (NasmDeclaration *d = list->head; d; d = d->next) {
    if (d->exported && !d->defined) {
      snprintf(detail, capacity, "undefined global: %s", d->name);
      return 0;
    }
  }
  return 1;
}

/* The caller expands a bounded group of inputs while the consumer owns
 * all symbol, section and instruction state for the preceding group. */
enum { NASM_BATCH_FILES = 8, NASM_BATCH_TARGET = 128 * 1024 };

typedef struct {
  const ZiranNasmSource *sources;
  Assembler *assembler;
  ZiranNasmRead read;
  NasmHeaders *headers;
  AsmNames *globals;
  size_t first, end, limit, budget, failed;
  char *lines[NASM_BATCH_FILES];
  size_t lengths[NASM_BATCH_FILES];
  NasmDeclarations *declarations[NASM_BATCH_FILES];
  char detail[320];
} NasmBatch;

static void nasm_prepare(void *context) {
  NasmBatch *batch = context;
  size_t initial = batch->budget;
  batch->end = batch->first;
  while (batch->end < batch->limit && batch->end - batch->first < NASM_BATCH_FILES &&
         initial - batch->budget < NASM_BATCH_TARGET) {
    size_t j = batch->end - batch->first;
    const ZiranNasmSource *source = batch->sources + batch->end;
    char **lines = &batch->lines[j];
    if (source->length > batch->budget ||
        !nasm_expand_headers(batch->headers, source->source, source->length,
                             source->includes, batch->read, lines, batch->detail,
                             sizeof batch->detail)) {
      batch->failed = batch->end + 1;
      return;
    }
    size_t length = strlen(*lines);
    batch->lengths[j] = length;
    if (length > batch->budget) {
      batch->failed = batch->end + 1;
      return;
    }
    /* Only spellings and binding attributes are needed here. Resolve IDs
     * on the ordered consumer after all preceding definitions are known. */
    NasmDeclarations *list = calloc(1, sizeof *list);
    batch->declarations[j] = list;
    const char *error = list ? nasm_declarations(*lines, list)
                             : "cannot allocate NASM declaration index";
    if (error) {
      snprintf(batch->detail, sizeof batch->detail, "%s", error);
      batch->failed = batch->end + 1;
      return;
    }
    batch->budget -= length > source->length ? length : source->length;
    ++batch->end;
  }
}

static void nasm_consume(void *context) {
  NasmBatch *batch = context;
  Assembler *a = batch->assembler;
  for (size_t i = batch->first; i < batch->end; i++) {
    size_t j = i - batch->first;
    /* A statement error here precedes any preparation failure at end. */
    char detail[320] = {0};
    /* Data offsets are private to the unit. Only text is shared. */
    a->sections.first_private = a->sections.count;
    int ok = nasm_unit(a, batch->lines[j], batch->lengths[j], batch->declarations[j],
                       batch->globals, detail, sizeof detail);
    if (!ok) {
      batch->failed = i + 1;
      memcpy(batch->detail, detail, sizeof detail);
      return;
    }
  }
}

static void nasm_release_batch(NasmBatch *batch) {
  for (unsigned j = 0; j < NASM_BATCH_FILES; j++) {
    /* Also release a partially indexed unit or an unconsumed lookahead. */
    NasmDeclarations *list = batch->declarations[j];
    if (list) {
      while (list->head) {
        NasmDeclaration *next = list->head->next;
        free(list->head);
        list->head = next;
      }
      free(list);
    }
    free(batch->lines[j]);
  }
}

static int nasm_link(const ZiranNasmSource *sources, size_t count, char **program,
                     const ZiranAsmUnit *unit, ZiranAsmEdit edit, ZiranAsmPair pair,
                     void *host, ZiranNasmRead read, char *error, size_t capacity) {
  if (program) {
    *program = NULL;
  }
  if (error && capacity) {
    *error = 0;
  }
  if ((!program && !unit) ||
      (unit && ((!unit->version || unit->version > 41) || (!unit->emit && !edit))) ||
      !sources || !count || count > ASM_LIMIT / sizeof *sources) {
    if (error && capacity) {
      snprintf(error, capacity, "invalid NASM source list");
    }
    return 0;
  }
  Assembler a = {0};
  Portable portable = {0};
  a.nasm = 1;
  a.measure_text = unit != NULL;
  a.portable = &portable;
  a.section = as_section(&a, ".text", 6, 16);
  int ok = a.section != 0;
  ZiranAsmFlow64 wide = {.version = 3};
  AsmSink sink = {.wide = &wide, .unit = unit, .edit = edit, .linked = 1};
  if (ok && unit) {
    portable.flow = &sink;
    /* Start large links with a contiguous step buffer before the worker
     * allocates private labels and relocations. Use source bytes as a hint
     * only. Data and macro expansion can change the actual count widely. */
    size_t bytes = 0;
    const size_t limit = ASM_LIMIT / 8;
    for (size_t i = 0; i < count && bytes < limit; ++i) {
      bytes += sources[i].length < limit - bytes ? sources[i].length : limit - bytes;
    }
    if (bytes >= 256 * 1024) {
      size_t reserve = 64;
      while (reserve * sizeof *portable.steps < bytes) {
        reserve *= 2;
      }
      portable.steps = malloc(reserve * sizeof *portable.steps);
      if (portable.steps) {
        portable.capacity = reserve;
      }
    }
    /* Resolve the entry after all late declarations and private labels. */
    ok = flow_step(&a, (ZiranAsmStep64){.op = ZIRAN_ASM_JUMP, .condition = 16});
  }
  if (ok && unit && unit->version >= 19 && count > 1) {
    portable.patterns = calloc(NASM_PATTERNS, sizeof *portable.patterns);
  }
  NasmHeaders headers = {0};
  AsmNames globals = {0};
  NasmBatch slots[2];
  NasmBatch *current = slots, *next = slots + 1;
  if (ok) {
    *current = (NasmBatch){.sources = sources,
                           .read = read,
                           .headers = &headers,
                           .assembler = &a,
                           .globals = &globals,
                           .limit = pair ? count : 1,
                           .budget = ASM_LIMIT};
    nasm_prepare(current);
  }
  while (ok) {
    int more = !current->failed && current->end < count;
    if (more) {
      *next = (NasmBatch){.sources = sources,
                          .read = read,
                          .headers = &headers,
                          .assembler = &a,
                          .globals = &globals,
                          .first = current->end,
                          .limit = pair ? count : current->end + 1,
                          .budget = current->budget};
    }
    if (more && pair) {
      pair(host, nasm_consume, current, nasm_prepare, next);
    } else {
      nasm_consume(current);
    }
    nasm_release_batch(current);
    if (current->failed) {
      ok = 0;
      if (more && pair) {
        nasm_release_batch(next);
      }
      if (error && capacity) {
        const ZiranAsmIncludes *inc = sources[current->failed - 1].includes;
        snprintf(error, capacity, "source %zu (%s): %s", current->failed,
                 inc && inc->path ? inc->path : "memory",
                 *current->detail ? current->detail
                 : a.reason       ? a.reason
                                  : "source limit exceeded");
      }
    } else if (!more) {
      break;
    } else {
      if (!pair) {
        nasm_prepare(next);
      }
      NasmBatch *previous = current;
      current = next;
      next = previous;
    }
  }
  free(portable.patterns);
  portable.patterns = NULL;
  free(globals.slots);
  for (size_t i = 0; i < headers.count; i++) {
    free(headers.entries[i].lines);
  }
  for (size_t i = 0; ok && i < a.nsym; ++i) {
    const ziran_elf_symbol *sym = &a.symbols[i];
    if (unit && sym->section == 1 && sym->bind) {
      if (!strcmp(sym->name, "_start")) {
        if (unit->version < 27 || sym->bind != 1) {
          ok = as_fail(&a, "process entry requires the assembly process ABI");
          break;
        }
        portable.steps[0].reg = ZIRAN_ASM_PROCESS_ENTRY;
        portable.steps[0].operand = i + 1;
      } else if (!portable.steps[0].reg && !strcmp(sym->name, "main")) {
        portable.steps[0].operand = i + 1;
      }
    }
    if (!sym->section && sym->bind != 2 && !lower_console(sym->name)) {
      if (error && capacity) {
        snprintf(error, capacity, "unresolved extern: %s", sym->name);
      }
      ok = 0;
    }
  }
  if (ok && unit && (!portable.steps[0].operand || portable.code.len)) {
    ok = as_fail(
        &a, "direct NASM link requires a global main or _start and IR instructions");
  }
  if (ok) {
    ok = nasm_data_finish(&a) && nasm_literal_finish(&a) && as_finish(&a) &&
         (unit ? flow_finish(&a) : lower_finish(&a, program, 1));
  }
  if (!ok) {
    if (error && capacity && !*error) {
      snprintf(error, capacity, "%s", a.reason ? a.reason : "NASM link failed");
    }
    free(portable.code.data);
  }
  as_dispose_tables(&a);
  free(portable.steps);
  return ok;
}

ZIRAN_ASM_API int ziran_asm_lower_nasm(const ZiranNasmSource *sources, size_t count,
                                       char **program, char *error, size_t capacity) {
  return nasm_link(sources, count, program, NULL, NULL, NULL, NULL, NULL, error,
                   capacity);
}

ZIRAN_ASM_API int ziran_asm_unit_nasm(const ZiranNasmSource *sources, size_t count,
                                      const ZiranAsmUnit *unit, char *error,
                                      size_t capacity) {
  return nasm_link(sources, count, NULL, unit, NULL, NULL, NULL, NULL, error, capacity);
}

ZIRAN_ASM_API int ziran_asm_edit_nasm(const ZiranNasmSource *sources, size_t count,
                                      unsigned version, void *context,
                                      ZiranAsmEdit emit, char *error, size_t capacity) {
  ZiranAsmUnit unit = {version, context, NULL};
  return nasm_link(sources, count, NULL, &unit, emit, NULL, NULL, NULL, error,
                   capacity);
}

ZIRAN_ASM_API int ziran_asm_pipeline_nasm(const ZiranNasmSource *sources, size_t count,
                                          unsigned version, void *context,
                                          ZiranAsmEdit emit, ZiranAsmPair pair,
                                          void *host, char *error, size_t capacity) {
  ZiranAsmUnit unit = {version, context, NULL};
  return nasm_link(sources, count, NULL, &unit, emit, pair, host, NULL, error,
                   capacity);
}

ZIRAN_ASM_API int ziran_asm_stream_nasm(const ZiranNasmSource *sources, size_t count,
                                        unsigned version, void *context,
                                        ZiranAsmEdit emit, ZiranAsmPair pair,
                                        void *host, ZiranNasmRead read, char *error,
                                        size_t capacity) {
  ZiranAsmUnit unit = {version, context, NULL};
  return nasm_link(sources, count, NULL, &unit, emit, pair, host, read, error,
                   capacity);
}
