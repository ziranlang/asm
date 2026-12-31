/* As in the AArch64 reader, each unnumbered .file starts a new input
 * object. Numbered .file directives describe source locations within it. */
enum { A32_PRIVATE, A32_LOCAL, A32_WEAK, A32_COMMON, A32_GLOBAL };

static int a32_lookup(a32_state *s, const char *p) {
  char *end;
  long num = strtol(p, &end, 10);
  int dir = isdigit((unsigned char)*p) && (*end == 'b' || *end == 'f') && !end[1]
                ? (*end == 'b' ? -1 : 1)
                : 0;
  int file = s->lines[s->index].file, hit = -1;
  for (int i = dir ? s->index + (dir > 0) : 0; i >= 0 && i < s->count;
       i += dir ? dir : 1) {
    a32_line *l = s->lines + i;
    if (dir && l->file != file) {
      break;
    }
    if (!l->label) {
      continue;
    }
    if (dir) {
      if (isdigit((unsigned char)*l->label) && strtol(l->label, &end, 10) == num &&
          !*end) {
        return i;
      }
    } else if (!strcmp(l->label, p)) {
      if (l->binding <= A32_LOCAL) {
        if (l->file == file) {
          return i;
        }
      } else if (hit < 0 || l->binding > s->lines[hit].binding) {
        hit = i;
      }
    }
  }
  return hit;
}

/* Declarations can follow definitions. Collect them first, then choose
 * definitions in link order, keeping the first of equal weak exports. */
static int a32_declare(a32_state *s, const char *name, int file, int kind) {
  for (int i = 0; i < s->nbindings; i++) {
    a32_binding *b = s->bindings + i;
    if (b->file == file && !strcmp(b->name, name)) {
      if ((kind == A32_LOCAL) != (b->kind == A32_LOCAL)) {
        return 0;
      }
      if (kind == A32_WEAK) {
        b->kind = kind;
      }
      return 1;
    }
  }
  if (s->nbindings == s->binding_cap) {
    int cap = s->binding_cap ? 2 * s->binding_cap : 16;
    a32_binding *bindings = realloc(s->bindings, cap * sizeof(*bindings));
    if (!bindings) {
      return 0;
    }
    s->bindings = bindings;
    s->binding_cap = cap;
  }
  s->bindings[s->nbindings++] = (a32_binding){name, file, kind};
  return 1;
}

static int a32_binding_kind(const a32_state *s, const char *name, int file) {
  for (int i = 0; i < s->nbindings; i++) {
    const a32_binding *b = s->bindings + i;
    if (b->file == file && !strcmp(b->name, name)) {
      return b->kind;
    }
  }
  return A32_PRIVATE;
}

static int a32_bind_units(a32_state *s) {
  int file = 0;
  for (s->index = 0; s->index < s->count; s->index++) {
    a32_line *l = s->lines + s->index;
    const char *op = l->op ? l->op : "";
    if (!strcmp(op, ".file") && l->count && *l->arg[0] == '"') {
      file++;
    }
    l->file = file;
    if (a32_in(".comm .lcomm .set .equ .equiv .thumb_set", op)) {
      if (l->label || !l->count) {
        return 0;
      }
      l->label = l->arg[0];
    }
    if (a32_in(".global .globl .weak .local", op)) {
      int kind = !strcmp(op, ".weak")    ? A32_WEAK
                 : !strcmp(op, ".local") ? A32_LOCAL
                                         : A32_GLOBAL;
      if (!l->count) {
        return 0;
      }
      for (int j = 0; j < l->count; j++) {
        if (!a32_declare(s, l->arg[j], file, kind)) {
          return 0;
        }
      }
    }
  }
  for (s->index = 0; s->index < s->count; s->index++) {
    a32_line *l = s->lines + s->index;
    if (!l->label || !l->label[strspn(l->label, "0123456789")]) {
      continue;
    }
    l->binding = a32_binding_kind(s, l->label, l->file);
    for (int j = 0; j < s->index; j++) {
      a32_line *other = s->lines + j;
      if (other->label && !strcmp(other->label, l->label) &&
          (other->file == l->file ||
           (other->binding == A32_GLOBAL && l->binding == A32_GLOBAL))) {
        return 0;
      }
    }
    if (a32_in("main _start", l->label)) {
      a32_line *prior = s->entry ? s->lines + s->entry - 1 : NULL;
      if (!prior || (!strcmp(l->label, "main") && strcmp(prior->label, "main")) ||
          (!strcmp(l->label, prior->label) && l->binding > prior->binding)) {
        s->entry = s->index + 1;
      }
    }
  }
  return 1;
}
