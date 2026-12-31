ARM_SUBSECTION_LOOKUP(a32_fragment_before, a32_section)

static int a32_fragment(a32_state *s, unsigned *count, arm_section_frame *frame,
                        unsigned root, const char *arg) {
  unsigned number = 0;
  if (arg && ((!isdigit((unsigned char)*arg) && *arg != '+') ||
              !a32_number(arg, &number) || number > INT32_MAX)) {
    return 0;
  }
  unsigned id = a32_fragment_before(s->sections, root, number);
  if (s->sections[id].number != number) {
    unsigned child = (*count)++;
    s->sections[child] =
        (a32_section){.root = root, .number = number, .next = s->sections[id].next};
    s->sections[id].next = child;
    id = child;
  }
  frame->previous = frame->current;
  frame->current = id;
  return 1;
}

/* Stable section order for layout and execution. Source indices remain
 * unchanged for numeric local references, bindings and diagnostics. */
static int a32_select_section(a32_state *s, unsigned first, unsigned *count,
                              arm_section_frame *frame, char *name, char *flags,
                              const char *type, const char *number) {
  if (*name == '"') {
    size_t len = strlen(name);
    if (len < 3 || name[len - 1] != '"') {
      return 0;
    }
    name[len - 1] = 0;
    name++;
  }
  /* Native EHABI records require machine code addresses and linker sorting. */
  if (!strncmp(name, ".ARM.exidx", 10) || !strncmp(name, ".ARM.extab", 10) ||
      (type && !strcmp(type, "%arm_exidx"))) {
    return 0;
  }
  int code = !strncmp(name, ".text", 5) && (!name[5] || name[5] == '.');
  int tls = A32_DATA;
  if (!strncmp(name, ".tdata", 6) && (!name[6] || name[6] == '.')) {
    tls = A32_TDATA;
  } else if (!strncmp(name, ".tbss", 5) && (!name[5] || name[5] == '.')) {
    tls = A32_TBSS;
  }
  if (flags) {
    code = strchr(flags, 'x') != NULL;
    /* Clang can put thread-local objects in arbitrarily named sections. */
    if (strchr(flags, 'T')) {
      if (!type || !a32_in("%progbits %nobits", type)) {
        return 0;
      }
      int kind = !strcmp(type, "%nobits") ? A32_TBSS : A32_TDATA;
      if (tls && tls != kind) {
        return 0;
      }
      tls = kind;
    }
  }
  if (tls && code) {
    return 0;
  }
  unsigned id = first;
  while (id < *count &&
         (s->sections[id].number || strcmp(s->sections[id].name, name))) {
    id++;
  }
  a32_section *sec = s->sections + id;
  if (id == *count) {
    *sec =
        (a32_section){.root = id, .name = name, .code = code, .tls = tls, .align = 1};
    (*count)++;
  } else if (flags && (sec->code != code || sec->tls != tls)) {
    return 0;
  }
  return a32_fragment(s, count, frame, id, number);
}

static int a32_sections(a32_state *s) {
  unsigned first = 0, count = 0;
  arm_section_frame frame = {0};
  /* A push can introduce both a new root and its first numbered fragment. */
  s->sections = calloc(2 * s->count + 1, sizeof *s->sections);
  s->order = malloc(s->count * sizeof *s->order);
  if (!s->sections || !s->order) {
    return 0;
  }
  for (s->index = 0; s->index < s->count; s->index++) {
    a32_line *l = s->lines + s->index;
    const char *op = l->op ? l->op : "";
    if (!s->index || l->file != l[-1].file) {
      first = count;
      if (s->stack.depth ||
          !a32_select_section(s, first, &count, &frame, ".text", NULL, NULL, NULL)) {
        return 0;
      }
      frame.previous = UINT32_MAX;
    }
    /* A label preceding a switch still belongs to the old section. */
    l->fragment = frame.current;
    l->section = s->sections[frame.current].root;
    a32_section *sec = s->sections + l->section;
    s->sections[l->fragment].limit++;
    if (!strcmp(op, ".subsection")) {
      if (l->count != 1 || !a32_fragment(s, &count, &frame, l->section, l->arg[0])) {
        return 0;
      }
      l->op = NULL;
    } else if (a32_in(".previous .popsection", op)) {
      if (arm_section_restore(&s->stack, op, l->count, &frame)) {
        return 0;
      }
      l->op = NULL;
    } else if (a32_in(".text .data .rodata .bss .tdata .tbss .section .pushsection",
                      op)) {
      int flags = 1;
      frame.line = s->index;
      if (!strcmp(op, ".pushsection") &&
          arm_section_push(&s->stack, frame, l->arg, l->count, &flags)) {
        return 0;
      }
      int named = a32_in(".section .pushsection", op);
      const char *number = flags == 2           ? l->arg[1]
                           : !named && l->count ? l->arg[0]
                                                : NULL;
      if ((named && !l->count) || (!named && l->count > 1) ||
          !a32_select_section(s, first, &count, &frame, named ? l->arg[0] : l->op,
                              l->count > flags ? l->arg[flags] : NULL,
                              l->count > flags + 1 ? l->arg[flags + 1] : NULL,
                              number)) {
        return 0;
      }
      l->op = NULL;
    }
    if (sec->tls && *op && *op != '.') {
      return 0;
    }
    if (a32_in(".align .p2align .balign", op)) {
      unsigned align;
      if (!l->count || !a32_number(l->arg[0], &align) || align > 32768) {
        return 0;
      }
      if (strcmp(op, ".balign")) {
        if (align > 15) {
          return 0;
        }
        align = 1u << align;
      }
      if (!align || (align & (align - 1))) {
        return 0;
      }
      if (align > sec->align) {
        sec->align = align;
      }
    }
    if (sec->tls && s->tls_align < sec->align) {
      s->tls_align = sec->align < 8 ? 8 : sec->align;
    }
    l->tls = a32_in(".comm .lcomm .set .equ .equiv .thumb_set", op) ? 0 : sec->tls;
  }
  if (s->stack.depth) {
    s->index = s->stack.frames[s->stack.depth - 1].line;
    return 0;
  }
  int end = 0;
  for (unsigned i = 0; i < count; i++) {
    if (!s->sections[i].number) {
      unsigned j = i;
      do {
        end += s->sections[j].limit;
        s->sections[j].limit = end;
        j = s->sections[j].next;
      } while (j);
    }
  }
  for (int i = s->count - 1; i >= 0; i--) {
    a32_line *l = s->lines + i;
    l->rank = --s->sections[l->fragment].limit;
    s->order[l->rank] = i;
  }
  return 1;
}
