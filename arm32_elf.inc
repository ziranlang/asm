/* EHABI annotations describe the native frame. They have no executable
 * effect on ordinary calls. ZX has neither native unwind PCs nor a handler
 * stack, so never treat a personality routine or LSDA as ordinary data. */
static int a32_unwind_frames(a32_state *s) {
  int start = -1, cant = 0, personality = 0;
  for (s->index = 0; s->index < s->count; s->index++) {
    a32_line *l = s->lines + s->index;
    const char *op = l->op;
    if (start >= 0 && l->file != s->lines[start].file) {
      return 0;
    }
    if (op && a32_in(".personality .handlerdata .unwind_raw", op)) {
      return 0;
    }
    if (!op || !a32_in(".fnstart .fnend .cantunwind .save .vsave .pad .setfp .movsp "
                       ".personalityindex",
                       op)) {
      continue;
    }
    if (!strcmp(op, ".fnstart")) {
      if (start >= 0 || l->count || !s->sections[l->section].code) {
        return 0;
      }
      start = s->index;
      cant = personality = 0;
      l->op = NULL;
      continue;
    }
    if (start < 0 || l->section != s->lines[start].section) {
      return 0;
    }
    unsigned n;
    if (!strcmp(op, ".fnend")) {
      if (l->count) {
        return 0;
      }
      start = -1;
    } else if (!strcmp(op, ".cantunwind")) {
      if (l->count || cant || personality) {
        return 0;
      }
      cant = 1;
    } else if (!strcmp(op, ".personalityindex")) {
      if (cant || personality || l->count != 1 || !a32_number(l->arg[0], &n) || n > 2) {
        return 0;
      }
      personality = 1;
    } else if (!strcmp(op, ".pad")) {
      if (l->count != 1 || !a32_number(l->arg[0], &n) || (n & 3)) {
        return 0;
      }
    } else if (a32_in(".movsp .setfp", op)) {
      int regs = !strcmp(op, ".setfp") ? 2 : 1;
      if (l->count < regs || l->count > regs + 1 ||
          (l->count > regs && (!a32_number(l->arg[regs], &n) || (n & 3)))) {
        return 0;
      }
      for (int j = 0; j < regs; j++) {
        int r = a32_reg(l->arg[j]);
        if (r < 0 || r == 15 || (!j && r == 13)) {
          return 0;
        }
      }
    } else if (!strcmp(op, ".save")) {
      if (!l->count) {
        return 0;
      }
      for (int j = 0; j < l->count; j++) {
        char *last = strchr(l->arg[j], '-');
        if (last) {
          *last++ = 0;
        }
        int r = a32_reg(l->arg[j]);
        if (r < 0 || (last && a32_reg(last) < r)) {
          return 0;
        }
      }
    }
    /* .vsave register lists were checked before tokenization. */
    l->op = NULL;
  }
  if (start >= 0) {
    s->index = start;
    return 0;
  }
  return 1;
}

/* Data distances are exact within one input section. Across sections the
 * linker controls ordering and padding, and code labels are dispatch IDs.
 * Handle Clang's function-address-point pattern separately in a32_vtable_entry. */
static int a32_data_relative(a32_state *s, const char *expr, int width, unsigned place,
                             unsigned *value) {
  char symbol[256], base[256];
  const char *p = expr;
  int grouped = *p == '(';
  p += grouped;
  size_t len = strcspn(p, "()+-");
  if (!len || len >= sizeof symbol) {
    return 0;
  }
  memcpy(symbol, p, len);
  symbol[len] = 0;
  p += len;
  int prel = !strncmp(p, "(prel31)", 8) || !strncmp(p, "(PREL31)", 8);
  if (!prel && *p != '-') {
    return 0;
  }
  if (prel) {
    if (width != 4) {
      return 0;
    }
    p += 8;
  }
  a32_line *entry = s->lines + s->index;
  int i = a32_lookup(s, symbol);
  if (i < 0 || entry->tls) {
    return 0;
  }
  a32_line *target = s->lines + i;
  a32_section *sec = s->sections + target->section;
  if (sec->code || target->tls || target->address >= 32768 || target->common_align ||
      (target->op && a32_in(".equ .equiv .set .thumb_set", target->op)) ||
      (prel && target->section != entry->section)) {
    return 0;
  }
  unsigned origin = place;
  if (*p == '-' && (!isdigit((unsigned char)p[1]) || !prel)) {
    p++;
    len = strcspn(p, "()+-");
    if (!len || len >= sizeof base) {
      return 0;
    }
    memcpy(base, p, len);
    base[len] = 0;
    p += len;
    if (!strcmp(base, ".")) {
      if (target->section != entry->section) {
        return 0;
      }
    } else {
      int j = a32_lookup(s, base);
      if (j < 0 || s->lines[j].section != target->section || s->lines[j].tls ||
          s->lines[j].common_align || s->lines[j].address >= 32768 ||
          (s->lines[j].op && a32_in(".equ .equiv .set .thumb_set", s->lines[j].op))) {
        return 0;
      }
      origin = s->lines[j].address;
    }
  } else if (!prel || grouped) {
    return 0;
  }
  if (grouped && *p++ != ')') {
    return 0;
  }
  long long add = 0;
  if (*p) {
    if ((*p != '-' && *p != '+') || !isdigit((unsigned char)p[1])) {
      return 0;
    }
    char *end;
    add = strtoll(p, &end, 0);
    if (*end || add < INT32_MIN || add > INT32_MAX) {
      return 0;
    }
  }
  long long delta = (long long)target->address + add - origin;
  unsigned bits = prel ? 31 : 8 * width;
  long long limit = 1LL << (bits - 1);
  if (delta < -limit || delta >= limit) {
    return 0;
  }
  *value = (unsigned)delta;
  if (prel) {
    /* REL stores a signed 31-bit addend in the word. Local symbols are
     * relocated against their section, folding the label offset into A.
     * The linker replaces bits 0..30 only, preserving bit 31 of that word. */
    long long implicit = add + place - origin;
    if (target->binding <= A32_LOCAL) {
      implicit += target->address - sec->base;
    }
    if (implicit < -limit || implicit >= limit) {
      return 0;
    }
    *value = (*value & 0x7fffffffu) | ((unsigned)implicit & 0x80000000u);
  }
  return 1;
}
