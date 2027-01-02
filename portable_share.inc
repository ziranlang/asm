#include <limits.h>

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
  unsigned count, branch_bytes;
  GasBuffer rows, operands, text, patches;
  uint32_t *targets, *returns;
} SharedBody;

static int shared_word(GasBuffer *b, uint64_t value, unsigned width) {
  unsigned char bytes[8];
  as_put(bytes, value, width);
  return gas_append(b, (const char *)bytes, width);
}

static int shared_arm(SharedBody *s) {
  unsigned hash = 0;
  for (size_t i = 0; i < s->text.len; ++i) {
    hash = 31 * hash + (unsigned char)s->text.data[i];
  }
  unsigned width = (unsigned)s->operands.len;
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
  /* Reserve 255 as an escape for the full 16-bit ID. Common statements
   * get a single byte without a preliminary pass over the entire program. */
  if (arm->id < 255) {
    if (!shared_word(&s->rows, arm->id, 1)) {
      return 0;
    }
  } else if (!shared_word(&s->rows, 255, 1) || !shared_word(&s->rows, arm->id, 2)) {
    return 0;
  }
  return !width || gas_append(&s->rows, s->operands.data, width);
}

/* Choose widths while interning, so the arm knows each offset and needs
 * no runtime width tag. Preserve unsigned 64-bit arithmetic after loading. */
static int shared_immediate(SharedBody *s, uint64_t value, unsigned off, char *buf,
                            size_t capacity) {
  unsigned width = value <= UINT16_MAX ? 2 : value <= UINT32_MAX ? 4 : 8;
  snprintf(buf, capacity, "((unsigned long long)GET%u(rows,at+%u))", width * 8, off);
  return shared_word(&s->operands, value, width);
}

/* The lane helpers receive the same register-file indices as direct z[]
 * accesses. Keep their other arguments (element and vector widths) fixed. */
static size_t shared_vector_prefix(const char *p) {
  if (*p == 'z' && p[1] == '[') {
    return 2;
  }
  if (*p == 'w' && !strncmp(p, "write_lanes(", 12)) {
    return 12;
  }
  if (*p == 'r' && p[1] == 'e' && !strncmp(p, "read_lanes(", 11) && p[11] &&
      p[12] == ',') {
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
  unsigned branch = 0, destination = 0, continuation = 0, half = UINT_MAX;
  s->operands.len = s->text.len = 0;
  /* Copy runs of ordinary text once. Stop at every possible operand or
   * control-flow prefix, including the first byte of a lane helper. */
  static const unsigned char special[256] = {
      [0] = 1,   ['z'] = 1, ['w'] = 1, ['r'] = 1, ['g'] = 1, ['C'] = 1,
      ['M'] = 1, ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1,
      ['5'] = 1, ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1};
  while (*p) {
    unsigned off = (unsigned)s->operands.len;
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
      if (!shared_word(&s->operands, index, 1)) {
        return 0;
      }
      snprintf(buf, sizeof buf, "rows[at+%u]", off);
      p = end;
    } else if (*p == 'g' && !strncmp(p, "goto L", 6)) {
      unsigned id = (unsigned)strtoul(p + 6, &p, 10);
      if (destination || !id || id > a->nsym ||
          !shared_word(&s->operands, 0, s->branch_bytes)) {
        return 0;
      }
      branch = off;
      destination = id;
      snprintf(buf, sizeof buf, "pc=GET%u(rows,at+%u)", s->branch_bytes * 8, off);
    } else if (*p == 'C' && isdigit((unsigned char)p[1])) {
      unsigned id = (unsigned)strtoul(p + 1, &p, 10);
      if (!id || id > a->portable->calls || *p++ != ':') {
        return 0;
      }
      continuation = id;
      continue;
    } else if (*p == 'r' && isdigit((unsigned char)p[1])) {
      unsigned id = (unsigned)strtoul(p + 1, &p, 10);
      if (id >= 16) {
        return 0;
      }
      /* Register numbers are four bits. Pair them even when an immediate
       * lies between the two uses. Each arm knows which half to select. */
      if (half == UINT_MAX) {
        if (!shared_word(&s->operands, id, 1)) {
          return 0;
        }
        half = off;
        snprintf(buf, sizeof buf, "regs[rows[at+%u]&15]", off);
      } else {
        ((unsigned char *)s->operands.data)[half] |= (unsigned char)(id << 4);
        snprintf(buf, sizeof buf, "regs[rows[at+%u]>>4]", half);
        half = UINT_MAX;
      }
    } else if (*p == 'M' && p[1] == 'S' && isdigit((unsigned char)p[2])) {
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
      char *start = p++;
      while (!special[(unsigned char)*p]) {
        ++p;
      }
      if (!gas_append(&s->text, start, (size_t)(p - start))) {
        return 0;
      }
      continue;
    }
    if (!gas_append(&s->text, buf, strlen(buf))) {
      return 0;
    }
  }
  if (!shared_arm(s)) {
    return 0;
  }
  /* The tag length is known only after interning the completed arm. */
  if (continuation) {
    s->returns[continuation] = (uint32_t)s->rows.len;
  }
  if (destination) {
    uint32_t patch[2] = {(uint32_t)(s->rows.len - s->operands.len + branch),
                         destination};
    return gas_append(&s->patches, (const char *)patch, sizeof patch);
  }
  return 1;
}

static int shared_array(Assembler *a, const char *name, GasBuffer b) {
  return lower_emit(a, "static const unsigned char %s[%zu]=\n", name, b.len) &&
         lower_bytes(a, (const unsigned char *)b.data, b.len) && lower_emit(a, ";\n");
}

/* Each group has a full base followed by 64 unsigned deltas. A direct
 * lookup takes two reads regardless of the target's position. Choose the
 * width independently for each table, including sparse address spaces. */
static int shared_index(Assembler *a, const char *name, const uint32_t *values,
                        size_t count, const char **reader) {
  GasBuffer data = {0};
  int compact = count > 2, ok = 1;
  for (size_t i = 0; compact && i < count; ++i) {
    if (values[i] - values[i & ~(size_t)63] > UINT16_MAX) {
      compact = 0;
    }
  }
  *reader = compact ? "INDEX16" : "INDEX32";
  for (size_t i = 0; ok && i < count; ++i) {
    if (compact) {
      if (!(i & 63)) {
        ok = shared_word(&data, values[i], 4);
      }
      ok = ok && shared_word(&data, values[i] - values[i & ~(size_t)63], 2);
    } else {
      ok = shared_word(&data, values[i], 4);
    }
  }
  ok = ok && shared_array(a, name, data);
  free(data.data);
  return ok;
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
  uint32_t *values = calloc(n, sizeof *values);
  if (!values) {
    free(targets);
    return 0;
  }
  const char *keys, *offsets;
  for (size_t i = 0; i < n; ++i) {
    values[i] = targets[i].address;
  }
  int ok = lower_emit(a, "indirect:{\n") && shared_index(a, "keys", values, n, &keys);
  for (size_t i = 0; i < n; ++i) {
    values[i] = s->targets[targets[i].id];
  }
  ok = ok && shared_index(a, "offsets", values, n, &offsets) &&
       lower_emit(a,
                  "unsigned lo=0,hi=%zu,mid;while(lo<hi){mid=(lo+hi)/2;"
                  "if(%s(keys,mid)<x)lo=mid+1;else hi=mid;}"
                  "if(lo==%zu||%s(keys,lo)!=x)abort();"
                  "pc=%s(offsets,lo);goto resume;}\n",
                  n, keys, n, keys, offsets);
  free(values);
  free(targets);
  return ok;
}

static int shared_prelude(Assembler *a) {
  if (!lower_emit(a, "static unsigned GET16(const unsigned char *d,unsigned k){"
                     "return (unsigned)d[k]|((unsigned)d[k+1]<<8);}\n"
                     "static unsigned GET24(const unsigned char *d,unsigned k){"
                     "return d[k]|((unsigned)d[k+1]<<8)|((unsigned)d[k+2]<<16);}\n"
                     "static unsigned GET32(const unsigned char *d,unsigned k){"
                     "return d[k]|((unsigned)d[k+1]<<8)|((unsigned)d[k+2]<<16)|"
                     "((unsigned)d[k+3]<<24);}\n")) {
    return 0;
  }
  if (!lower_emit(a,
                  "static unsigned long long GET64(const unsigned char *d,unsigned k){"
                  "return (unsigned long long)GET32(d,k)|((unsigned long "
                  "long)GET32(d,k+4)<<32);}\n")) {
    return 0;
  }
  return lower_emit(a,
                    "static unsigned INDEX16(const unsigned char *d,unsigned i){"
                    "unsigned k=(i>>6)*132;return GET32(d,k)+GET16(d,k+4+2*(i&63));}\n"
                    "static unsigned INDEX32(const unsigned char *d,unsigned i){"
                    "return GET32(d,4*i);}\n");
}

static int shared_emit(Assembler *a, SharedBody *s, int process) {
  Portable *p = a->portable;
  const char *returns = NULL;
  if (!shared_array(a, "rows", s->rows) ||
      (p->stack &&
       !shared_index(a, "returns", s->returns, (size_t)p->calls + 1, &returns)) ||
      !lower_emit(
          a,
          "unsigned long long regs[16]={0};regs[4]=r4;"
          "unsigned at,tag,pc=%u;resume:for(;;){at=pc+1;tag=rows[pc];"
          "if(tag==255){tag=rows[at]|((unsigned)rows[at+1]<<8);at+=2;}switch(tag){\n",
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
                  "if(!x||x>%u)abort();pc=%s(returns,(unsigned)x);goto resume;}\n",
                  p->calls, returns)) {
    return 0;
  }
  return lower_emit(a, "return (int)regs[0];}\n");
}

/* Bound the packed stream before assigning offsets. Each fragment has at
 * most three tag bytes. All operands fit in their spelling except an MSn
 * symbol, which can expand from three characters to eight bytes. */
static unsigned shared_branch_width(GasBuffer fragments, unsigned calls) {
  /* A call placeholder expands to one fragment with at most two register
   * operands, a site immediate and a destination. Count indirect sites too. */
  uint64_t bound = fragments.len + 3ULL + 16ULL * calls;
  for (size_t i = 0; i < fragments.len && bound < (1u << 24); ++i) {
    if (fragments.data[i] == '\f') {
      bound += 3;
    }
    if (fragments.data[i] == 'M') {
      bound += 5;
    }
  }
  return bound < (1u << 24) ? 3 : 4;
}

/* Repeated complete fragments have identical rows once symbol layout is
 * fixed. Borrow the input spelling until the end of this pass. Copy only
 * short rows without label, branch-patch or continuation side effects. */
typedef struct {
  const char *fragment;
  unsigned char size;
  char bytes[15];
} SharedRow;

static int shared_repeat(Assembler *a, SharedBody *s, SharedRow *cache, char *text,
                         size_t length) {
  if (!length || *text == 'L') {
    return shared_fragment(a, s, text);
  }
  /* Sample both ends for the lookup, then check the entire spelling. */
  unsigned hash = (unsigned)length;
  for (size_t i = 0; i < length && i < 16; ++i) {
    hash = hash * 31 + (unsigned char)text[i];
    hash = hash * 31 + (unsigned char)text[length - 1 - i];
  }
  SharedRow *row = cache + ((hash ^ (hash >> 16)) & 4095);
  if (row->fragment && !strcmp(row->fragment, text)) {
    return gas_append(&s->rows, row->bytes, row->size);
  }
  size_t start = s->rows.len, patches = s->patches.len;
  if (!shared_fragment(a, s, text)) {
    return 0;
  }
  size_t bytes = s->rows.len - start;
  if (bytes && bytes <= sizeof row->bytes && patches == s->patches.len &&
      !memchr(text, 'C', length)) {
    row->fragment = text;
    row->size = (unsigned char)bytes;
    memcpy(row->bytes, s->rows.data + start, bytes);
  }
  return 1;
}

static int lower_shared(Assembler *a, GasBuffer *input, int process) {
  GasBuffer body = *input;
  *input = (GasBuffer){0};
  Portable *p = a->portable;
  SharedBody s = {0};
  s.branch_bytes = shared_branch_width(body, p->calls);
  s.buckets = calloc(4096, sizeof *s.buckets);

  s.targets = calloc(a->nsym + 1, sizeof *s.targets);
  s.returns = calloc((size_t)p->calls + 1, sizeof *s.returns);
  /* Consume the original fragments in place. A direct call owns exactly
   * one newline placeholder. Expand only that fragment, never a second
   * program-sized string. Relocations are ordered by source position. */
  SharedRow *cache = calloc(4096, sizeof *cache);
  int ok = cache && s.buckets && s.targets && s.returns;
  size_t rel = 0;
  for (char *b = body.data; ok && b && *b;) {
    char *next = strchr(b, '\f');
    if (next) {
      *next++ = 0;
    }
    while (rel < a->nrel && a->relocs[rel].type != ZX_CALL_TARGET) {
      ++rel;
    }
    if (rel < a->nrel && a->relocs[rel].offset == (size_t)(b - body.data)) {
      char call[CALL_FRAGMENT_SIZE];
      ok = b[0] == '\n' && !b[1] && lower_call(a, &a->relocs[rel++], call) &&
           shared_fragment(a, &s, call);
    } else {
      ok = shared_repeat(a, &s, cache, b, next ? (size_t)(next - b - 1) : strlen(b));
    }
    b = next;
  }
  for (; ok && rel < a->nrel; ++rel) {
    ok = a->relocs[rel].type != ZX_CALL_TARGET;
  }
  free(cache);
  free(body.data);
  if (ok) {
    /* Rows now own all operands and arms own their template text. */
    /* Resolve forward edges once. No symbol IDs or host layout survive in rows. */
    for (size_t i = 0; i < s.patches.len; i += 2 * sizeof(uint32_t)) {
      uint32_t patch[2];
      memcpy(patch, s.patches.data + i, sizeof patch);
      uint32_t offset = s.targets[patch[1]];
      if (s.branch_bytes == 3 && offset >= (1u << 24)) {
        ok = 0;
        break;
      }
      as_put((unsigned char *)s.rows.data + patch[0], offset, s.branch_bytes);
    }
    ok = ok && shared_emit(a, &s, process);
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
  free(s.returns);
  free(s.rows.data);
  free(s.operands.data);
  free(s.text.data);
  return ok || as_fail(a, "cannot share generated statements");
}
