/* Each input has a fresh preprocessor, dot-label scope and data sections.
 * Keep one set of numeric symbol IDs: emitted C branches and memory fixups
 * already refer to these IDs, including calls to later translation units. */
typedef struct NasmDeclaration {
  struct NasmDeclaration *next;
  int exported, defined, bind;
  char name[];
} NasmDeclaration;

static NasmDeclaration *nasm_declaration(NasmDeclaration *list, const char *name) {
  for (; list; list = list->next) {
    if (!strcmp(list->name, name)) {
      return list;
    }
  }
  return NULL;
}

/* A global declaration may appear after a definition or reference. Collect
 * declarations first, leaving the remaining expanded lines in source order. */
static int nasm_declarations(Assembler *a, char *lines, NasmDeclaration **list) {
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
        return as_fail(a, "empty NASM declaration");
      }
      while (*args) {
        char *name = nasm_argument(&args);
        int bind = name && !exported ? nasm_import_binding(name) : 1;
        if (!bind || !name || !as_ident(name)) {
          return as_fail(a, "invalid NASM declaration");
        }
        NasmDeclaration *d = nasm_declaration(*list, name);
        if (d) {
          if (d->exported != exported) {
            return as_fail(a, "conflicting global and extern declarations");
          }
          if (d->bind != bind) {
            return as_fail(a, "conflicting NASM extern bindings");
          }
          continue;
        }
        size_t size = sizeof *d + strlen(name) + 1;
        if (size > ASM_LIMIT - used || !(d = malloc(size))) {
          return as_fail(a, "NASM declaration limit exceeded");
        }
        used += size;
        d->next = *list;
        d->exported = exported;
        d->defined = 0;
        d->bind = bind;
        strcpy(d->name, name);
        *list = d;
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
  return 1;
}

static int nasm_unit(Assembler *a, char *lines, size_t length, NasmDeclaration *list,
                     const char **hidden, char *detail, size_t capacity) {
  size_t previous = a->nsym;
  for (size_t i = 0; i < previous; ++i) {
    ziran_elf_symbol *sym = &a->symbols[i];
    NasmDeclaration *d = sym->bind ? nasm_declaration(list, sym->name) : NULL;
    if (!d) {
      /* ':' cannot be a source identifier. Hide the spelling, never the ID. */
      hidden[i] = sym->name;
      sym->name = ":";
    } else if (sym->section) {
      if (d->exported) {
        snprintf(detail, capacity, "duplicate global: %s", d->name);
        return 0;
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
  size_t before = a->portable->code.len;
  NasmLiteralCursor cursor = {0};
  unsigned number = 0;
  for (char *p = lines; p < lines + length;) {
    char *next = p + strlen(p) + 1;
    ++number;
    char original[128];
    snprintf(original, sizeof original, "%.124s", p);
    if (!nasm_literal_statement(a, &cursor, a->portable->base, p,
                                next < lines + length ? next : NULL)) {
      snprintf(detail, capacity, "expanded line %u: %s: %s", number,
               a->reason ? a->reason : "invalid statement", original);
      return 0;
    }
    p = next;
  }
  if (a->portable->code.len != before && !a->portable->terminal) {
    return as_fail(a, "ZX assembly may fall through a source boundary");
  }
  for (size_t i = 0; i < a->nsym; ++i) {
    if (i < previous && hidden[i]) {
      continue;
    }
    ziran_elf_symbol *sym = &a->symbols[i];
    NasmDeclaration *d = nasm_declaration(list, sym->name);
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
      if (d->exported && !strcmp(sym->name, "main")) {
        a->portable->entry = (unsigned)i + 1;
      }
    }
  }
  for (NasmDeclaration *d = list; d; d = d->next) {
    if (d->exported && !d->defined) {
      snprintf(detail, capacity, "undefined global: %s", d->name);
      return 0;
    }
  }
  return 1;
}

static int nasm_link_source(Assembler *a, const ZiranNasmSource *source, size_t *budget,
                            char *detail, size_t capacity) {
  char *lines = NULL;
  if (source->length > *budget ||
      !nasm_expand_input(source->source, source->length, source->includes, &lines,
                         detail, capacity)) {
    return 0;
  }
  size_t length = strlen(lines);
  NasmDeclaration *list = NULL;
  size_t previous = a->nsym;
  const char **hidden = previous ? calloc(previous, sizeof *hidden) : NULL;
  /* Sections in different object files have independent offsets and
   * alignment, including $-$$. Only the executable section is shared. */
  const char *sections[ASM_SECTIONS];
  unsigned count = a->count;
  for (unsigned i = 1; i < count; ++i) {
    sections[i] = a->sections[i].name;
    a->sections[i].name = ":";
  }
  int ok = length <= *budget && (!previous || hidden) &&
           nasm_declarations(a, lines, &list) &&
           nasm_unit(a, lines, length, list, hidden, detail, capacity);
  if (ok) {
    *budget -= length > source->length ? length : source->length;
  }
  for (unsigned i = 1; i < count; ++i) {
    a->sections[i].name = sections[i];
  }
  if (hidden) {
    for (size_t i = 0; i < previous; ++i) {
      if (hidden[i]) {
        a->symbols[i].name = hidden[i];
      }
    }
  }
  free(hidden);
  while (list) {
    NasmDeclaration *next = list->next;
    free(list);
    list = next;
  }
  free(lines);
  return ok;
}

ZIRAN_ASM_API int ziran_asm_lower_nasm(const ZiranNasmSource *sources, size_t count,
                                       char **program, char *error, size_t capacity) {
  if (program) {
    *program = NULL;
  }
  if (error && capacity) {
    *error = 0;
  }
  if (!program || !sources || !count || count > ASM_LIMIT / sizeof *sources) {
    if (error && capacity) {
      snprintf(error, capacity, "invalid NASM source list");
    }
    return 0;
  }
  Assembler a = {0};
  Portable portable = {0};
  a.nasm = 1;
  a.portable = &portable;
  a.section = as_section(&a, ".text", 6, 16);
  size_t budget = ASM_LIMIT;
  int ok = a.section != 0;
  for (size_t i = 0; ok && i < count; ++i) {
    char detail[320] = {0};
    ok = nasm_link_source(&a, &sources[i], &budget, detail, sizeof detail);
    if (!ok && error && capacity) {
      const char *path = sources[i].includes ? sources[i].includes->path : NULL;
      snprintf(error, capacity, "source %zu (%s): %s", i + 1, path ? path : "memory",
               *detail    ? detail
               : a.reason ? a.reason
                          : "source limit exceeded");
    }
  }
  for (size_t i = 0; ok && i < a.nsym; ++i) {
    const ziran_elf_symbol *sym = &a.symbols[i];
    if (!sym->section && sym->bind != 2 && !lower_console(sym->name)) {
      if (error && capacity) {
        snprintf(error, capacity, "unresolved extern: %s", sym->name);
      }
      ok = 0;
    }
  }
  if (ok && !portable.entry) {
    ok = as_fail(&a, "NASM link requires global main");
  }
  if (ok) {
    ok = nasm_data_finish(&a) && nasm_literal_finish(&a, portable.base) &&
         as_finish(&a) && lower_finish(&a, program);
  }
  if (!ok) {
    if (error && capacity && !*error) {
      snprintf(error, capacity, "%s", a.reason ? a.reason : "NASM link failed");
    }
    free(portable.code.data);
  }
  for (unsigned i = 0; i < a.count; ++i) {
    free((void *)a.sections[i].name);
    free((void *)a.sections[i].data);
  }
  for (size_t i = 0; i < a.nsym; ++i) {
    free((void *)a.symbols[i].name);
  }
  free(a.symbols);
  free(a.relocs);
  return ok;
}
