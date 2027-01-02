/* Factor repeated, complete generated statements before the C frontend
 * allocates tokens and expression trees. Each unique template becomes one
 * ordinary switch arm. Its parameters and continuations live in immutable
 * byte arrays. No host addresses, machine code or new ZX operations. */
typedef struct SharedArm {
  struct SharedArm *next;
  unsigned id, width;
  char text[];
} SharedArm;

typedef struct {
  SharedArm **buckets;
  unsigned count;
  GasBuffer rows, text, returns, patches;
  uint32_t *targets;
} SharedBody;

static int shared_word(GasBuffer *b, uint64_t value, unsigned width) {
  unsigned char bytes[8];
  as_put(bytes, value, width);
  return gas_append(b, (const char *)bytes, width);
}

static int shared_arm(SharedBody *s, size_t start) {
  unsigned hash = 0;
  for (size_t i = 0; i < s->text.len; ++i) {
    hash = 31 * hash + (unsigned char)s->text.data[i];
  }
  unsigned width = (unsigned)(s->rows.len - start - 2);
  SharedArm **head = s->buckets + (hash & 4095), *arm = *head;
  while (arm && (arm->width != width || strcmp(arm->text, s->text.data))) {
    arm = arm->next;
  }
  if (!arm) {
    if (s->count > UINT16_MAX || !(arm = malloc(sizeof *arm + s->text.len + 1))) {
      return 0;
    }
    arm->id = s->count++;
    arm->width = width;
    memcpy(arm->text, s->text.data, s->text.len + 1);
    arm->next = *head;
    *head = arm;
  }
  as_put((unsigned char *)s->rows.data + start, arm->id, 2);
  return 1;
}

/* Choose widths while interning, so the arm knows each offset and needs
 * no runtime width tag. Preserve unsigned 64-bit arithmetic after loading. */
static int shared_immediate(SharedBody *s, uint64_t value, unsigned off, char *buf,
                            size_t capacity) {
  unsigned width = value <= UINT16_MAX ? 2 : value <= UINT32_MAX ? 4 : 8;
  snprintf(buf, capacity, "((unsigned long long)GET%u(rows,at+%u))", width * 8, off);
  return shared_word(&s->rows, value, width);
}

/* The lane helpers receive the same register-file indices as direct z[]
 * accesses. Keep their other arguments (element and vector widths) fixed. */
static size_t shared_vector_prefix(const char *p) {
  if (!strncmp(p, "z[", 2)) {
    return 2;
  }
  if (!strncmp(p, "write_lanes(", 12)) {
    return 12;
  }
  if (!strncmp(p, "read_lanes(", 11) && p[11] && p[12] == ',') {
    return 13;
  }
  return 0;
}

/* Only inspect compiler-owned spellings, never user text. Registers and
 * literals become parameters. Keep the type of each expression unchanged. */
static int shared_fragment(Assembler *a, SharedBody *s, char *p) {
  if (*p == 'L') {
    unsigned id = (unsigned)strtoul(p + 1, &p, 10);
    if (!id || id > a->nsym || *p++ != ':') {
      return 0;
    }
    s->targets[id] = (uint32_t)s->rows.len;
    if (*p == ';') {
      return 1;
    }
  }
  if (!*p) {
    return 1;
  }
  size_t start = s->rows.len;
  if (!shared_word(&s->rows, 0, 2)) {
    return 0;
  }
  s->text.len = 0;
  while (*p) {
    unsigned off = (unsigned)(s->rows.len - start - 2);
    char buf[96];
    size_t prefix = shared_vector_prefix(p);
    if (prefix && isdigit((unsigned char)p[prefix])) {
      char *end;
      unsigned long index = strtoul(p + prefix, &end, 10);
      if (!gas_append(&s->text, p, prefix)) {
        return 0;
      }
      p += prefix;
      /* Leave the eight MMX slots above 255 as constants. */
      if (index > UINT8_MAX) {
        continue;
      }
      if (!shared_word(&s->rows, index, 1)) {
        return 0;
      }
      snprintf(buf, sizeof buf, "rows[at+%u]", off);
      p = end;
    } else if (!strncmp(p, "goto L", 6)) {
      unsigned id = (unsigned)strtoul(p + 6, &p, 10);
      uint32_t patch[2] = {(uint32_t)s->rows.len, id};
      if (!id || id > a->nsym ||
          !gas_append(&s->patches, (const char *)patch, sizeof patch) ||
          !shared_word(&s->rows, 0, 4)) {
        return 0;
      }
      snprintf(buf, sizeof buf, "pc=GET32(rows,at+%u)", off);
    } else if (*p == 'C' && isdigit((unsigned char)p[1])) {
      unsigned id = (unsigned)strtoul(p + 1, &p, 10);
      if (!id || id > a->portable->calls || *p++ != ':') {
        return 0;
      }
      as_put((unsigned char *)s->returns.data + 4 * id, s->rows.len, 4);
      continue;
    } else if (*p == 'r' && isdigit((unsigned char)p[1])) {
      unsigned id = (unsigned)strtoul(p + 1, &p, 10);
      if (id >= 16 || !shared_word(&s->rows, id, 1)) {
        return 0;
      }
      snprintf(buf, sizeof buf, "regs[rows[at+%u]]", off);
    } else if (!strncmp(p, "MS", 2) && isdigit((unsigned char)p[2])) {
      unsigned id = (unsigned)strtoul(p + 2, &p, 10);
      uint64_t value;
      if (!id || id > a->nsym || !lower_symbol_address(a, a->symbols[id - 1], &value) ||
          !shared_immediate(s, value, off, buf, sizeof buf)) {
        return 0;
      }
    } else if (isdigit((unsigned char)*p)) {
      char *end;
      unsigned long long value = strtoull(p, &end, 0);
      if (strncmp(end, "ULL", 3) || value <= 1) {
        if (!gas_append(&s->text, p, end - p)) {
          return 0;
        }
        p = end;
        continue;
      }
      if (!shared_immediate(s, value, off, buf, sizeof buf)) {
        return 0;
      }
      p = end + 3;
    } else {
      if (!gas_append(&s->text, p++, 1)) {
        return 0;
      }
      continue;
    }
    if (!gas_append(&s->text, buf, strlen(buf))) {
      return 0;
    }
  }
  return shared_arm(s, start);
}

static int shared_array(Assembler *a, const char *name, GasBuffer b) {
  return lower_emit(a, "static const unsigned char %s[%zu]=\n", name, b.len) &&
         lower_bytes(a, (const unsigned char *)b.data, b.len) && lower_emit(a, ";\n");
}

typedef struct {
  unsigned address, id;
} SharedTarget;

static int shared_compare(const void *left, const void *right) {
  const SharedTarget *x = left, *y = right;
  if (x->address == y->address) {
    return (x->id > y->id) - (x->id < y->id);
  }
  return (x->address > y->address) - (x->address < y->address);
}

static int shared_indirect(Assembler *a, const SharedBody *s) {
  SharedTarget *targets = calloc(a->nsym, sizeof *targets);
  if (!targets) {
    return 0;
  }
  size_t n = 0;
  for (size_t i = 0; i < a->nsym; ++i) {
    ziran_elf_symbol sym = a->symbols[i];
    if (sym.section == 1 && sym.value < a->portable->text_end) {
      targets[n++] =
          (SharedTarget){(unsigned)lower_text_address(sym.value), (unsigned)i + 1};
    }
  }
  qsort(targets, n, sizeof *targets, shared_compare);
  GasBuffer pairs = {0};
  int ok = 1;
  for (size_t i = 0; ok && i < n; ++i) {
    ok = shared_word(&pairs, targets[i].address, 4) &&
         shared_word(&pairs, s->targets[targets[i].id], 4);
  }
  free(targets);
  ok = ok && lower_emit(a, "indirect:{\n") && shared_array(a, "pairs", pairs) &&
       lower_emit(a,
                  "unsigned lo=0,hi=%zu,mid;while(lo<hi){mid=(lo+hi)/2;"
                  "if(GET32(pairs,8*mid)<x)lo=mid+1;else hi=mid;}"
                  "if(lo==%zu||GET32(pairs,8*lo)!=x)abort();"
                  "pc=GET32(pairs,8*lo+4);goto resume;}\n",
                  n, n);
  free(pairs.data);
  return ok;
}

static int shared_prelude(Assembler *a) {
  return lower_emit(
      a, "static unsigned GET16(const unsigned char *d,unsigned k){"
         "return (unsigned)d[k]|((unsigned)d[k+1]<<8);}\n"
         "static unsigned GET32(const unsigned char *d,unsigned k){"
         "return GET16(d,k)|(GET16(d,k+2)<<16);}\n"
         "static unsigned long long GET64(const unsigned char *d,unsigned k){"
         "return (unsigned long long)GET32(d,k)|((unsigned long "
         "long)GET32(d,k+4)<<32);}\n");
}

static int shared_emit(Assembler *a, SharedBody *s, int process) {
  Portable *p = a->portable;
  if (!shared_array(a, "rows", s->rows) ||
      (p->stack && !shared_array(a, "returns", s->returns)) ||
      !lower_emit(a,
                  "unsigned long long regs[16]={0};regs[4]=r4;"
                  "unsigned "
                  "at,pc=%u;resume:for(;;){at=pc+2;switch(rows[pc]|((unsigned)rows[pc+"
                  "1]<<8)){\n",
                  s->targets[p->entry])) {
    return 0;
  }
  for (unsigned i = 0; i < 4096; ++i) {
    for (SharedArm *arm = s->buckets[i]; arm; arm = arm->next) {
      if (!lower_emit(a, "case %u:{pc=at+%u;", arm->id, arm->width) ||
          !gas_append(&p->code, arm->text, strlen(arm->text)) ||
          !lower_emit(a, "}break;\n")) {
        return 0;
      }
    }
  }
  if (!lower_emit(a, "default:abort();}}\n") ||
      (p->indirect && !shared_indirect(a, s)) || !lower_emit(a, "done:r4=regs[4];\n") ||
      (process && !lower_start_return(a))) {
    return 0;
  }
  if (p->stack &&
      !lower_emit(a,
                  "if(r4!=32768){x=guest_pop(stack,r4);regs[4]=r4+8;"
                  "if(!x||x>%u)abort();pc=GET32(returns,4*x);goto resume;}\n",
                  p->calls)) {
    return 0;
  }
  return lower_emit(a, "return (int)regs[0];}\n");
}

static int lower_shared(Assembler *a, GasBuffer body, int process) {
  Portable *p = a->portable;
  GasBuffer prelude = p->code;
  p->code = (GasBuffer){0};
  int ok = lower_body(a, body);
  GasBuffer fragments = p->code;
  p->code = prelude;
  SharedBody s = {0};
  s.buckets = calloc(4096, sizeof *s.buckets);

  s.returns.len = 4 * ((size_t)p->calls + 1);
  s.targets = calloc(a->nsym + 1, sizeof *s.targets);
  s.returns.data = calloc(1, s.returns.len);
  ok = ok && s.buckets && s.targets && s.returns.data;
  for (char *b = fragments.data; ok && b && *b;) {
    char *next = strchr(b, '\f');
    if (next) {
      *next++ = 0;
    }
    ok = shared_fragment(a, &s, b);
    b = next;
  }
  free(fragments.data);
  if (ok) {
    /* Resolve forward edges once. No symbol IDs or host layout survive in rows. */
    for (size_t i = 0; i < s.patches.len; i += 2 * sizeof(uint32_t)) {
      uint32_t patch[2];
      memcpy(patch, s.patches.data + i, sizeof patch);
      as_put((unsigned char *)s.rows.data + patch[0], s.targets[patch[1]], 4);
    }
    ok = shared_emit(a, &s, process);
  }
  if (s.buckets) {
    for (unsigned i = 0; i < 4096; ++i) {
      while (s.buckets[i]) {
        SharedArm *arm = s.buckets[i];
        s.buckets[i] = arm->next;
        free(arm);
      }
    }
  }
  free(s.buckets);
  free(s.targets);
  free(s.patches.data);
  free(s.returns.data);
  free(s.rows.data);
  free(s.text.data);
  return ok || as_fail(a, "cannot share generated statements");
}
