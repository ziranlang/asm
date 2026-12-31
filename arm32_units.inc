/* As in the AArch64 reader, each unnumbered .file starts a new input
 * object. Numbered .file directives describe source locations within it. */
enum { A32_PRIVATE, A32_LOCAL, A32_WEAK, A32_COMMON, A32_GLOBAL };

static const a32_binding *a32_find_binding(const a32_state *s, const char *name,
                                           int file) {
  for (int i = 0; i < s->nbindings; i++) {
    const a32_binding *b = s->bindings + i;
    if (b->file == file && !strcmp(b->name, name)) {
      return b;
    }
  }
  return NULL;
}

static int a32_binding_kind(const a32_state *s, const char *name, int file) {
  const a32_binding *b = a32_find_binding(s, name, file);
  return b ? b->kind : A32_PRIVATE;
}

/* A .weakref gives only the alias a weak reference. The target can still
 * be referenced strongly, and other units cannot see this alias. */
static const char *a32_reference(const a32_state *s, const char *name) {
  const a32_binding *b = a32_find_binding(s, name, s->lines[s->index].file);
  return b && b->weak_target ? b->weak_target : name;
}

static int a32_lookup(a32_state *s, const char *p) {
  p = a32_reference(s, p);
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
  /* An explicit local reference cannot import another object's export. */
  return hit >= 0 && a32_binding_kind(s, p, file) == A32_LOCAL ? -1 : hit;
}

/* Declarations can follow definitions. Collect them first, then choose
 * definitions in link order, keeping the first of equal weak exports. */
static int a32_declare(a32_state *s, const char *name, int file, int kind) {
  for (int i = 0; i < s->nbindings; i++) {
    a32_binding *b = s->bindings + i;
    if (b->file == file && !strcmp(b->name, name)) {
      if (b->weak_target || (kind == A32_LOCAL) != (b->kind == A32_LOCAL)) {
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
  s->bindings[s->nbindings++] = (a32_binding){name, NULL, file, kind};
  return 1;
}

static int a32_bind_units(a32_state *s) {
  int file = 0;
  unsigned pcs = 3;
  for (s->index = 0; s->index < s->count; s->index++) {
    a32_line *l = s->lines + s->index;
    const char *op = l->op ? l->op : "";
    if (!strcmp(op, ".file") && l->count && *l->arg[0] == '"') {
      file++;
    }
    l->file = file;
    /* Match LLD's Tag_ABI_VFP_args merging. Missing attributes and value
     * 3 impose no constraint. Softfp can use VFP instructions while still
     * passing floats in core registers, so never infer PCS from the FPU. */
    if (!strcmp(op, ".eabi_attribute") && l->count) {
      unsigned tag, value;
      if (!strcmp(l->arg[0], "Tag_ABI_VFP_args") ||
          (a32_number(l->arg[0], &tag) && tag == 28)) {
        if (l->count != 2 || !isdigit((unsigned char)*l->arg[1]) ||
            !a32_number(l->arg[1], &value) || value > 3) {
          return 0;
        }
        if (value != 3) {
          if (pcs != 3 && pcs != value) {
            return 0;
          }
          pcs = value;
        }
      }
    }
    if (a32_in(".comm .lcomm .set .equ .equiv .thumb_set", op)) {
      if (l->label || !l->count || isdigit((unsigned char)*l->arg[0])) {
        return 0;
      }
      l->label = l->arg[0];
    }
    if (!strcmp(op, ".weakref")) {
      if (l->count != 2 || l->label || a32_find_binding(s, l->arg[0], file)) {
        return 0;
      }
      for (int j = 0; j < 2; j++) {
        const char *name = l->arg[j];
        if (!*name || isdigit((unsigned char)*name)) {
          return 0;
        }
        for (; *name; name++) {
          if (!isalnum((unsigned char)*name) && !strchr("_.$", *name)) {
            return 0;
          }
        }
      }
      if (!a32_declare(s, l->arg[0], file, A32_WEAK)) {
        return 0;
      }
      s->bindings[s->nbindings - 1].weak_target = l->arg[1];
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
  /* Collapse forward alias chains before any relocation lookup. */
  for (int i = 0; i < s->nbindings; i++) {
    a32_binding *b = s->bindings + i;
    for (int depth = 0; b->weak_target; depth++) {
      const a32_binding *to = a32_find_binding(s, b->weak_target, b->file);
      if (!to || !to->weak_target) {
        break;
      }
      if (to == b || depth >= 32) {
        return 0;
      }
      b->weak_target = to->weak_target;
    }
  }
  for (s->index = 0; s->index < s->count; s->index++) {
    a32_line *l = s->lines + s->index;
    if (!l->label || !l->label[strspn(l->label, "0123456789")]) {
      continue;
    }
    const a32_binding *binding = a32_find_binding(s, l->label, l->file);
    if (binding && binding->weak_target) {
      return 0;
    }
    l->binding = binding ? binding->kind : A32_PRIVATE;
    if (l->op && a32_in(".comm .lcomm", l->op)) {
      int local = !strcmp(l->op, ".lcomm");
      if (l->binding == A32_WEAK || (local && l->binding == A32_GLOBAL) ||
          l->count < 2 || l->count > 3 || !a32_number(l->arg[1], &l->common_size) ||
          l->common_size > 32768) {
        return 0;
      }
      l->common_align = 1;
      if (l->count == 3 &&
          (!a32_number(l->arg[2], &l->common_align) || !l->common_align ||
           l->common_align > 32768 || (l->common_align & (l->common_align - 1)))) {
        return 0;
      }
      l->binding = local || l->binding == A32_LOCAL ? A32_LOCAL : A32_COMMON;
    }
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

/* Allocate one block per winning common symbol, combining size and alignment
 * independently. A strong definition owns storage instead, even if it occurs
 * later. Local commons never participate in another object's allocation. */
static int a32_place_commons(a32_state *s, unsigned *pos) {
  for (s->index = 0; s->index < s->count; s->index++) {
    a32_line *l = s->lines + s->index;
    if (!l->common_align) {
      continue;
    }
    unsigned size = l->common_size, align = l->common_align;
    if (l->binding == A32_COMMON) {
      if (a32_lookup(s, l->label) != s->index) {
        continue;
      }
      for (int j = s->index + 1; j < s->count; j++) {
        a32_line *other = s->lines + j;
        if (other->binding != A32_COMMON || strcmp(other->label, l->label)) {
          continue;
        }
        if (other->common_size > size) {
          size = other->common_size;
        }
        if (other->common_align > align) {
          align = other->common_align;
        }
      }
    }
    l->address = (*pos + align - 1) & ~(align - 1);
    *pos = l->address + size;
    if (*pos > 32768) {
      return 0;
    }
  }
  return 1;
}
