/* GNU AArch64 to typed C. Like portable.inc, use direct C labels and numeric
 * operands only. The x86 parser cannot represent ARM register extensions,
 * writeback or directional labels in ARM operands. No host assembler needed. */
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "arm_sections.inc"

/* Keep code pointers disjoint from guest memory, including the initial SP. */
enum { a64_text_base = 81920 };

enum {
  a64_copy, a64_move, a64_fill, a64_compare, a64_bcmp, a64_search,
  a64_putchar, a64_getchar, a64_divti, a64_modti, a64_udivti, a64_umodti, a64_nimports
};

enum { a64_private, a64_local, a64_weak, a64_common, a64_global };

typedef struct {
  char *name;
  unsigned file, kind, got;
  char *target;
} a64_binding;

typedef struct {
  char *name;
  unsigned pc, line;
  int data;
  uint64_t constant;
  unsigned got;
  char *alias;
  unsigned file, binding, common_size, common_align;
  unsigned section, alignment, statement;
} a64_label;

typedef struct {
  const char *name;
  int kind;
  unsigned pos, align, base, pad;
  unsigned root, number, next, first_align, last_align;
} a64_named_section;

typedef struct {
  unsigned offset, boundary, limit, padding, next;
} a64_alignment;

ARM_SUBSECTION_LOOKUP(a64_fragment_before, a64_named_section)

typedef struct {
  char *out;
  size_t used, cap;
  a64_label *labels;
  a64_binding *bindings;
  a64_named_section *sections;
  unsigned nsections, section_cap, first_section, section, previous, next_pc;
  a64_alignment *alignments;
  unsigned nalignments, alignment_cap;
  arm_section_stack stack;
  unsigned nbindings, binding_cap, weakrefs;
  unsigned count, pc, line, entry, bytes, physical, got_end, text_end, file;
  unsigned cursor[3], tls_align[3], tp, data_end, got_base;
  a64_label imports[a64_nimports];
  a64_label *descriptor;
  unsigned desc_stage;
  int desc_reg;
  char token[64];
  const char *reason;
  int data, pass, failed, indirect, exclusive;
  unsigned char *targets, *initializers;
} a64_unit;

static void a64_emit(a64_unit *u, const char *fmt, ...) {
  if (u->failed) {
    return;
  }
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(NULL, 0, fmt, ap);
  va_end(ap);
  if (n < 0 || u->used + n >= 67108864) {
    u->failed = 1;
    return;
  }
  if (u->used + n >= u->cap) {
    size_t cap = (u->used + n + 1) * 2;
    char *p = realloc(u->out, cap);
    if (!p) {
      u->failed = 1;
      return;
    }
    u->cap = cap;
    u->out = p;
  }
  va_start(ap, fmt);
  if (vsnprintf(u->out + u->used, u->cap - u->used, fmt, ap) != n) {
    u->failed = 1;
  }
  va_end(ap);
  u->used += n;
}

static int a64_is(const char *s, const char *list) {
  size_t n = strlen(s);
  while (*list) {
    size_t k = strcspn(list, " ");
    if (k == n && !memcmp(s, list, k)) {
      return 1;
    }
    list += k;
    if (*list) {
      list++;
    }
  }
  return 0;
}

static int a64_num(const char *s, uint64_t *v) {
  if (*s == '#') {
    s++;
  }
  char *e;
  errno = 0;
  *v = strtoull(s, &e, 0);
  return e != s && !*e && !errno;
}

static int a64_word_reg(const char *s) {
  return *s == 'w' || *s == 'W';
}

static int a64_reg(const char *s) {
  /* Normalize locally so labels and immediate constants keep their spelling. */
  char name[4];
  size_t len = strlen(s);
  if (len >= sizeof name) {
    return -1;
  }
  for (size_t i = 0; i <= len; ++i) {
    name[i] = (char)tolower((unsigned char)s[i]);
  }
  s = name;
  if (a64_is(s, "sp wsp")) {
    return 31;
  }
  if (a64_is(s, "xzr wzr")) {
    return 32;
  }
  if (!strcmp(s, "fp")) {
    return 29;
  }
  if (!strcmp(s, "lr")) {
    return 30;
  }
  if ((*s != 'x' && *s != 'w') || !isdigit((unsigned char)s[1])) {
    return -1;
  }
  char *e;
  long n = strtol(s + 1, &e, 10);
  return !*e && n <= 30 ? (int)n : -1;
}

/* Scalar data-processing forms encode register 31 as ZR, not SP. */
static int a64_gpr(const char *s, unsigned width) {
  int r = a64_reg(s);
  return r >= 0 && r != 31 && width == (a64_word_reg(s) ? 32u : 64u);
}

static const char *a64_cc(const char *s) {
  static const char *const names[] = {"eq", "ne", "cs hs", "cc lo", "mi",
                                      "pl", "vs", "vc",    "hi",    "ls",
                                      "ge", "lt", "gt",    "le",    "al nv"};
  static const char *const expr[] = {
      "Z",       "!Z",      "C",      "!C",     "N",          "!N",        "V", "!V",
      "(C&&!Z)", "(!C||Z)", "(N==V)", "(N!=V)", "(!Z&&N==V)", "(Z||N!=V)", "1"};
  for (int i = 0; i < 15; i++) {
    if (a64_is(s, names[i])) {
      return expr[i];
    }
  }
  return NULL;
}

/* Binding directives may follow a definition. Collect them independently
 * and apply them after all compiler units have been read. */
static int a64_bind(a64_unit *u, char *name, unsigned kind, char *target) {
  for (unsigned i = 0; i < u->nbindings; i++) {
    a64_binding *b = u->bindings + i;
    if (b->file == u->file && !strcmp(b->name, name)) {
      if (target || b->target) {
        return 0;
      }
      if ((kind == a64_local) != (b->kind == a64_local)) {
        return 0;
      }
      if (kind == a64_weak) {
        b->kind = kind;
      }
      return 1;
    }
  }
  if (u->nbindings == u->binding_cap) {
    unsigned cap = u->binding_cap ? 2 * u->binding_cap : 16;
    a64_binding *bindings = realloc(u->bindings, cap * sizeof(*bindings));
    if (!bindings) {
      return 0;
    }
    u->bindings = bindings;
    u->binding_cap = cap;
  }
  u->bindings[u->nbindings++] = (a64_binding){name, u->file, kind, 0, target};
  u->weakrefs += target != NULL;
  return 1;
}

/* .weakref redirects only uses of the alias in this object. A direct
 * reference to the target still requires its own binding or definition. */
static a64_binding *a64_redirect(a64_unit *u, unsigned file, const char *name) {
  for (unsigned i = 0; u->weakrefs && i < u->nbindings; i++) {
    a64_binding *b = &u->bindings[i];
    if (b->target && b->file == file && !strcmp(b->name, name)) {
      return b;
    }
  }
  return NULL;
}

/* Repeated references to one missing target share a zero GOT slot. */
static a64_binding *a64_weak_ref(a64_unit *u, const char *name) {
  a64_binding *alias = a64_redirect(u, u->file, name);
  const char *target = alias ? alias->target : name;
  a64_binding *first = NULL;
  int declared = alias != NULL;
  for (unsigned i = 0; i < u->nbindings; i++) {
    a64_binding *b = u->bindings + i;
    if (b->kind == a64_weak && !strcmp(b->target ? b->target : b->name, target)) {
      if (!first) {
        first = b;
      }
      if (!b->target && b->file == u->file) {
        declared = 1;
      }
    }
  }
  return declared ? first : NULL;
}

static int a64_link(a64_unit *u) {
  for (unsigned i = 0; u->weakrefs && i < u->nbindings; i++) {
    a64_binding *b = &u->bindings[i];
    if (b->target) {
      a64_binding *next;
      unsigned links = 0;
      while ((next = a64_redirect(u, b->file, b->target)) != NULL) {
        if (next == b || ++links >= u->weakrefs) {
          snprintf(u->token, sizeof u->token, ".weakref cycle at %.40s", b->name);
          return 0;
        }
        b->target = next->target;
      }
    }
  }
  for (unsigned i = 0; i < u->count; i++) {
    a64_label *l = u->labels + i;
    for (unsigned j = 0; j < u->nbindings; j++) {
      a64_binding *b = u->bindings + j;
      if (b->file == l->file && !strcmp(b->name, l->name)) {
        if (b->target) {
          snprintf(u->token, sizeof u->token, ".weakref redefines %.40s", l->name);
          return 0;
        }
        if (l->common_align && (b->kind == a64_weak ||
                                (l->binding == a64_local && b->kind != a64_local))) {
          return 0;
        }
        if (!l->common_align || b->kind == a64_local) {
          l->binding = b->kind;
        }
        break;
      }
    }
    if (l->binding != a64_global) {
      continue;
    }
    for (unsigned j = 0; j < i; j++) {
      if (u->labels[j].binding == a64_global && !strcmp(u->labels[j].name, l->name)) {
        u->physical = l->line;
        snprintf(u->token, sizeof u->token, "duplicate global %.45s", l->name);
        return 0;
      }
    }
  }
  return 1;
}

static a64_label *a64_lookup(a64_unit *u, const char *s) {
  a64_binding *alias = u->pass ? a64_redirect(u, u->file, s) : NULL;
  if (alias) {
    s = alias->target;
  }
  size_t n = strspn(s, "0123456789");
  int dir = n && s[n] && !s[n + 1] ? s[n] : 0;
  a64_label *hit = NULL;
  for (unsigned i = 0; i < u->count; i++) {
    a64_label *l = u->labels + i;
    if (dir && l->file == u->file && strlen(l->name) == n && !memcmp(s, l->name, n)) {
      if (dir == 'f' && l->line > u->line) {
        return l;
      }
      if (dir == 'b' && l->line <= u->line) {
        hit = l;
      }
    }
    if (strcmp(l->name, s)) {
      continue;
    }
    /* Pass zero checks duplicate definitions within just this unit. Local
     * definitions shadow all exports. Equal weak definitions use link order. */
    if (!u->pass || l->binding <= a64_local) {
      if (l->file == u->file) {
        return l;
      }
    } else if (!hit || l->binding > hit->binding) {
      hit = l;
    }
  }
  return hit;
}

/* LLVM global merging emits an interior pointer as (record+field)+index.
 * Separate one symbolic base from signed numeric offsets, retaining the
 * base's defining unit for alias chains. The input is pass-local storage. */
static int a64_offset(char **name, uint64_t *delta, int wide) {
  char *p = *name;
  unsigned depth = 0;
  while (*p == '(') {
    ++depth;
    ++p;
  }
  *name = p;
  char *end = p + strcspn(p, "()+-");
  if (end == p) {
    return 0;
  }
  *delta = 0;
  p = end;
  while (*p) {
    if (*p == ')' && depth) {
      --depth;
      ++p;
      continue;
    }
    if ((*p != '+' && *p != '-') || !isdigit((unsigned char)p[1])) {
      return 0;
    }
    char *next;
    errno = 0;
    long long part = strtoll(p, &next, 0);
    if (errno || (!wide && (part < -65535 || part > 65535))) {
      return 0;
    }
    *delta += (uint64_t)part;
    p = next;
  }
  *end = 0;
  return !depth;
}

/* The assembler fixes .set to the section and offset of a definition in
 * this object. A different object's strong symbol can override references
 * to the weak name without changing the address of its independent alias. */
static a64_label *a64_alias_target(a64_unit *u, const a64_label *alias) {
  u->file = alias->file;
  /* Numeric references in a deferred .set use the position of the alias,
   * including earlier statements on the same physical line. */
  u->line = alias->statement;
  for (unsigned i = 0; i < u->count; i++) {
    a64_label *l = u->labels + i;
    if (l->file == alias->file && l->binding == a64_weak && !strcmp(l->name, alias->alias)) {
      return l;
    }
  }
  return a64_lookup(u, alias->alias);
}

static int a64_resolve_aliases(a64_unit *u) {
  /* Resolve .set chains before instructions or data refer to them. */
  for (unsigned i = 0; i < u->count; i++) {
    a64_label *l = u->labels + i, *target = l;
    if (!l->alias) {
      continue;
    }
    u->physical = l->line;
    snprintf(u->token, sizeof u->token, "%.63s", l->name);
    uint64_t offset = 0;
    while (target->alias) {
      if (target->data == 3) {
        return 0;
      }
      offset += target->constant;
      target->data = 3;
      target = a64_alias_target(u, target);
      if (!target) {
        return 0;
      }
    }
    while (l->alias) {
      a64_label *next = a64_alias_target(u, l);
      uint64_t address = target->pc + offset;
      if (target->data != 2 && ((target->data != 1 && offset) ||
                                (target->data == 1 && (address < 4096 || address > 32768)))) {
        return 0;
      }
      l->pc = target->data == 2 ? 0 : (unsigned)address;
      l->data = target->data;
      l->section = target->section;
      uint64_t part = l->constant;
      l->constant = target->constant + offset;
      offset -= part;
      l->alias = NULL;
      if (!l->data && (!strcmp(l->name, "main") || (!u->entry && !strcmp(l->name, "_start")))) {
        u->entry = l->pc;
      }
      l = next;
    }
  }
  return 1;
}

enum { a64_tdata = 4, a64_tbss = 5 };

/* Merge tentative definitions after binding, before assigning the TLS and
 * GOT ranges. A real definition takes precedence over a common allocation. */
static int a64_commons(a64_unit *u) {
  for (unsigned i = 0; i < u->count; i++) {
    a64_label *l = u->labels + i;
    if (!l->common_align) {
      continue;
    }
    unsigned size = l->common_size, align = l->common_align;
    if (l->binding == a64_common) {
      u->file = l->file;
      if (a64_lookup(u, l->name) != l) {
        continue;
      }
      for (unsigned j = i + 1; j < u->count; j++) {
        a64_label *other = u->labels + j;
        if (other->binding != a64_common || strcmp(other->name, l->name)) {
          continue;
        }
        if (size < other->common_size) {
          size = other->common_size;
        }
        if (align < other->common_align) {
          align = other->common_align;
        }
      }
    }
    l->pc = (u->bytes + align - 1) & ~(align - 1);
    if (l->pc + size > 32768) {
      u->physical = l->line;
      snprintf(u->token, sizeof u->token, "common %.50s", l->name);
      return 0;
    }
    u->bytes = l->pc + size;
  }
  return 1;
}

/* One private execution context, with an AArch64 variant-I static TLS block.
 * Pass one measures the sections independently. Place initialized TLS first,
 * then zero-filled TLS, even when the input switches between them. */
static int a64_tls_layout(a64_unit *u) {
  u->data_end = u->bytes;
  unsigned align = u->tls_align[1], bss = u->tls_align[2];
  if (!align && !bss) {
    return 1;
  }
  if (align < bss) {
    align = bss;
  }
  if (align < 16) {
    align = 16;
  }
  if (!bss) {
    bss = 1;
  }
  u->tp = (u->bytes + align - 1) & ~(align - 1);
  unsigned data = u->tp + align;
  unsigned zero = (data + u->cursor[1] + bss - 1) & ~(bss - 1);
  u->data_end = zero + u->cursor[2];
  if (u->data_end > 32768) {
    return 0;
  }
  u->cursor[1] = data;
  u->cursor[2] = zero;
  for (unsigned i = 0; i < u->count; i++) {
    a64_label *l = u->labels + i;
    if (l->data >= a64_tdata) {
      l->pc += u->cursor[l->data - 3];
    }
  }
  return 1;
}

/* Reserve distinct dispatch addresses just beyond the translated text. Only
 * unresolved strong imports reach here, including pointers loaded via GOT. */
static a64_label *a64_import_symbol(a64_unit *u, const char *name) {
  static const char *const names[a64_nimports] = {
      "memcpy", "memmove", "memset", "memcmp", "bcmp", "memchr", "putchar", "getchar",
      "__divti3", "__modti3", "__udivti3", "__umodti3"};
  for (unsigned i = 0; i < a64_nimports; i++) {
    if (!strcmp(name, names[i])) {
      u->imports[i].pc = u->text_end + 4 * (i + 1);
      return &u->imports[i];
    }
  }
  return NULL;
}

/* Apply the addend to S before selecting the page or low twelve bits.
 * The local GOT follows the data section and contains 8-byte addresses. */
enum { a64_direct, a64_got, a64_tprel, a64_gottprel, a64_abs64 };
static int a64_reloc_value(a64_unit *u, char *name, int kind, uint64_t *address) {
  int got = kind == a64_got || kind == a64_gottprel;
  int tls = kind == a64_tprel || kind == a64_gottprel;
  int suffix = strpbrk(name, "()+-") != NULL;
  uint64_t delta = 0;
  if (suffix && (got || !a64_offset(&name, &delta, kind == a64_abs64))) {
    return 0;
  }
  if ((kind == a64_direct || kind == a64_abs64) && !strcmp(name, "_GLOBAL_OFFSET_TABLE_")) {
    if (delta) {
      return 0;
    }
    *address = u->got_base;
    return 1;
  }
  a64_label *l = a64_lookup(u, name);
  /* A TLSIE slot contains a real TP offset. An unresolved weak symbol
   * cannot use the ordinary zero-address GOT convention here. */
  if (kind == a64_gottprel && (!l || l->data < a64_tdata)) {
    u->reason = l ? "initial-exec reference to non-TLS symbol" : "unresolved initial-exec TLS symbol";
    snprintf(u->token, sizeof u->token, "%.63s", name);
    return 0;
  }
  a64_binding *weak = l ? NULL : a64_weak_ref(u, name);
  /* An ABS64 table can bias an imported callback address and undo the
   * bias before BLR. Instruction relocations still require the entry. */
  if (!l && !weak && !tls && (!suffix || kind == a64_abs64)) {
    l = a64_import_symbol(u, name);
  }
  if ((!l && (!weak || tls)) || (l && (l->data == 2 || tls != (l->data >= a64_tdata)))) {
    return 0;
  }
  uint64_t value = (l ? l->pc : 0) + delta - (tls ? u->tp : 0);
  /* An ABS64 initializer can encode an integer derived from a pointer,
   * including high tag bits or a negative addend on a null weak symbol.
   * Only actual guest text addresses can index the dispatch bitmap. */
  if (kind != a64_abs64 && (value > UINT32_MAX || (l && !l->data && value < a64_text_base))) {
    return 0;
  }
  if (l && !l->data && value >= a64_text_base && value < u->text_end) {
    u->targets[(value - a64_text_base) / 4] = 1;
  }
  if (got) {
    unsigned *slot = l ? &l->got : &weak->got;
    if (!*slot) {
      if (u->got_end > 32760) {
        return 0;
      }
      *slot = u->got_end;
      u->got_end += 8;
    }
    value = *slot;
  }
  *address = value;
  return 1;
}

static int a64_reloc(a64_unit *u, char *name, int kind, unsigned *address) {
  uint64_t value;
  if (!a64_reloc_value(u, name, kind, &value)) {
    return 0;
  }
  *address = (unsigned)value;
  return 1;
}

/* MOVW groups select one halfword after applying the addend. Local-exec
 * TLS uses a TP-relative offset, with a checked MOVZ followed by zero or
 * more unchecked MOVKs. The guest TLS block uses nonnegative offsets. */
static int a64_movw_reloc(a64_unit *u, char *s, int width, int keep, uint64_t *shift) {
  int tls = !strncmp(s, ":tprel_g", 8);
  if (!tls && strncmp(s, ":abs_g", 6)) {
    return 0;
  }
  s += tls ? 8 : 6;
  if (*s < '0' || *s > (tls ? '2' : '3')) {
    return 0;
  }
  unsigned bits = 16u * (*s++ - '0');
  int truncate = !strncmp(s, "_nc:", 4);
  unsigned address;
  if (bits >= (unsigned)width || (truncate ? bits == (tls ? 32u : 48u) : *s != ':') ||
      (tls && keep != truncate) ||
      !a64_reloc(u, s + (truncate ? 4 : 1), tls ? a64_tprel : a64_direct, &address) ||
      (!truncate && bits == 0 && address > 65535)) {
    return 0;
  }
  *shift = bits;
  a64_emit(u, "b=%lluULL;", (unsigned long long)address & (65535ULL << bits));
  return 1;
}

/* Field positions and counts often use expressions such as #(64-WIDTH).
 * Resolve absolute constants only. Relocatable symbols stay in a64_reloc. */
static int a64_count_expr(a64_unit *u, const char **text, unsigned priority,
                          unsigned depth, uint64_t *value) {
  if (depth >= 32) {
    return 0;
  }
  const char *p = *text;
  uint64_t result;
  if (*p == '(') {
    ++p;
    if (!a64_count_expr(u, &p, 1, depth + 1, &result) || *p != ')') {
      return 0;
    }
    ++p;
  } else if (*p == '+' || *p == '-') {
    int neg = *p++ == '-';
    if (!a64_count_expr(u, &p, 3, depth + 1, &result)) {
      return 0;
    }
    if (neg) {
      result = 0 - result;
    }
  } else if (isdigit((unsigned char)*p)) {
    int binary = p[0] == '0' && (p[1] == 'b' || p[1] == 'B');
    if (binary) {
      p += 2;
      if (*p != '0' && *p != '1') {
        return 0;
      }
    }
    char *end;
    errno = 0;
    result = strtoull(p, &end, binary ? 2 : 0);
    if (errno || end == p) {
      return 0;
    }
    p = end;
  } else {
    size_t len = strcspn(p, "()+-*<");
    if (!len) {
      return 0;
    }
    const a64_label *symbol = NULL;
    for (unsigned i = 0; i < u->count; i++) {
      const a64_label *label = u->labels + i;
      if (strlen(label->name) == len && !memcmp(p, label->name, len)) {
        symbol = a64_lookup(u, label->name);
        break;
      }
    }
    if (!symbol || symbol->data != 2 || symbol->alias) {
      return 0;
    }
    result = symbol->constant;
    p += len;
  }
  for (;;) {
    char op = *p;
    /* Assembler shifts and multiplication have equal precedence. */
    int shift = op == '<' && p[1] == '<';
    unsigned next = (shift || op == '*') ? 2 : (op == '+' || op == '-');
    if (next < priority) {
      break;
    }
    p += 1 + shift;
    uint64_t rhs;
    if (!a64_count_expr(u, &p, next + 1, depth + 1, &rhs)) {
      return 0;
    }
    if (shift) {
      if (rhs >= 64) {
        return 0;
      }
      result <<= rhs;
    } else {
      result = op == '*' ? result * rhs : op == '+' ? result + rhs : result - rhs;
    }
  }
  *text = p;
  *value = result;
  return 1;
}

static int a64_immediate(a64_unit *u, const char *s, uint64_t *value) {
  if (*s == '#') {
    ++s;
  }
  return a64_count_expr(u, &s, 1, 0, value) && !*s;
}

static int a64_value(a64_unit *u, char *s, const char *dst) {
  int r = a64_reg(s);
  uint64_t v;
  if (r >= 0) {
    a64_emit(u, "%s=%sr%d;", dst, a64_word_reg(s) ? "(unsigned)" : "", r);
    return 1;
  }
  int got = !strncmp(s, ":got_lo12:", 10);
  if (got || !strncmp(s, ":lo12:", 6)) {
    unsigned address;
    if (!a64_reloc(u, s + (got ? 10 : 6), got, &address)) {
      return 0;
    }
    v = address & 4095;
  } else if (!a64_immediate(u, s, &v)) {
    return 0;
  }
  a64_emit(u, "%s=%lluULL;", dst, (unsigned long long)v);
  return 1;
}

static int a64_modify(a64_unit *u, char *s, int width) {
  /* GNU accepts both ASR #3 and ASR 3. The tokenizer removes spaces. */
  char *p = s + strspn(s, "abcdefghijklmnopqrstuvwxyz");
  uint64_t shift = 0;
  if (*p) {
    if (!a64_immediate(u, p, &shift) || shift >= (unsigned)width) {
      return 0;
    }
    *p = 0;
  } else if (a64_is(s, "lsl lsr asr ror")) {
    return 0;
  }
  if (a64_is(s, "uxtb uxth uxtw uxtx sxtb sxth sxtw sxtx")) {
    if (shift > 4) {
      return 0;
    }
    int bits = s[3] == 'b' ? 8 : s[3] == 'h' ? 16 : s[3] == 'w' ? 32 : 64;
    if (bits < 64) {
      a64_emit(u, "b&=(1ULL<<%d)-1;", bits);
      if (*s == 's') {
        a64_emit(u, "b=(b^(1ULL<<%d))-(1ULL<<%d);", bits - 1, bits - 1);
      }
    }
  } else if (!strcmp(s, "lsr")) {
    a64_emit(u, "b>>=%u;", (unsigned)shift);
    return 1;
  } else if (!strcmp(s, "asr")) {
    /* Bias by the sign bit before shifting, then undo the shifted bias. */
    a64_emit(u, "b=((b^(1ULL<<%d))>>%u)-(1ULL<<%u);", width - 1, (unsigned)shift,
             (unsigned)width - 1 - (unsigned)shift);
    return 1;
  } else if (!strcmp(s, "ror")) {
    if (shift) {
      a64_emit(u, "b=(b>>%u)|(b<<%u);", (unsigned)shift, width - (unsigned)shift);
    }
    return 1;
  } else if (strcmp(s, "lsl")) {
    return 0;
  }
  a64_emit(u, "b<<=%u;", (unsigned)shift);
  return 1;
}

/* Shifted registers match the operation width. Byte, halfword and word
 * extensions select Wm even when the add/subtract result is 64 bits. */
static int a64_binary_operands(a64_unit *u, const char *op, char **v, int n,
                               int width) {
  int arithmetic = a64_is(op, "add adds sub subs");
  if (n < 2 || n > 3 || a64_reg(v[0]) < 0 || (a64_word_reg(v[0])) != (width == 32)) {
    return 0;
  }
  if (a64_reg(v[1]) < 0) {
    if (n == 2) {
      return 1;
    }
    uint64_t shift;
    if (!arithmetic || strncmp(v[2], "lsl", 3) || !a64_immediate(u, v[2] + 3, &shift) ||
        (shift != 0 && shift != 12)) {
      return 0;
    }
  } else {
    int extension = n == 3 && (!strncmp(v[2], "sxt", 3) || !strncmp(v[2], "uxt", 3));
    if (extension && !arithmetic) {
      return 0;
    }
    if (n == 3 && arithmetic && !strncmp(v[2], "ror", 3)) {
      return 0;
    }
    if (!a64_gpr(v[1], extension && v[2][3] != 'x' ? 32 : width)) {
      return 0;
    }
  }
  return n == 2 || a64_modify(u, v[2], width);
}

static int a64_address(a64_unit *u, char **v, int n, int i) {
  if (i >= n || *v[i] != '[') {
    return 0;
  }
  int end = i;
  while (end < n && !strchr(v[end], ']')) {
    end++;
  }
  if (end == n || end > i + 2 || n > end + 2) {
    return 0;
  }
  char *close = strchr(v[end], ']');
  int pre = !strcmp(close + 1, "!"), post = n == end + 2;
  if ((close[1] && !pre) || (post && (pre || end != i))) {
    return 0;
  }
  *close = 0;
  int base = a64_reg(v[i] + 1);
  if (base < 0 || base == 32 || a64_word_reg(v[i] + 1)) {
    return 0;
  }
  a64_emit(u, "a=r%d;", base);
  if (end > i || post) {
    if (!a64_value(u, v[i + 1], "b") || (end == i + 2 && !a64_modify(u, v[end], 64))) {
      return 0;
    }
    if (!post) {
      a64_emit(u, "a+=b;");
    }
    if (pre || post) {
      a64_emit(u, "r%d=%s;", base, post ? "a+b" : "a");
    }
  }
  return 1;
}

#include "arm64_atomic.inc"

/* Prefetch hints never read guest data or fault on an inaccessible address.
 * Validate their encoding even though there is no guest cache to update. */
static int a64_prefetch(a64_unit *u, char **v, int n, int unscaled) {
  if (n < 2 || n > 4) {
    return 0;
  }
  uint64_t imm;
  unsigned address;
  if (!a64_immediate(u, v[0], &imm)) {
    char *hint = v[0];
    for (char *p = hint; *p; p++) {
      *p = (char)tolower((unsigned char)*p);
    }
    if (!a64_is(hint, "pldl1keep pldl1strm pldl2keep pldl2strm pldl3keep pldl3strm "
                      "plil1keep plil1strm plil2keep plil2strm plil3keep plil3strm "
                      "pstl1keep pstl1strm pstl2keep pstl2strm pstl3keep pstl3strm "
                      "pldslckeep pldslcstrm plislckeep plislcstrm pstslckeep pstslcstrm")) {
      return 0;
    }
  } else if (imm > 31) {
    return 0;
  }
  if (unscaled) {
    return a64_base_imm9(u, v + 1, n - 1, &imm) >= 0;
  }
  if (v[1][0] != '[') {
    if (n != 2) {
      return 0;
    }
    if (a64_immediate(u, v[1], &imm)) {
      return !(imm & 3) && imm + 1048576 < 2097152;
    }
    return a64_reloc(u, v[1], 0, &address) && !(address & 3);
  }
  char *end = strchr(v[n - 1], ']');
  if (!end || end[1]) {
    return 0;
  }
  *end = 0;
  char *base = v[1] + 1;
  if (a64_reg(base) < 0 || a64_reg(base) == 32 || a64_word_reg(base)) {
    return 0;
  }
  if (n == 2) {
    return 1;
  }
  if (n == 3) {
    if (!strncmp(v[2], ":lo12:", 6)) {
      return a64_reloc(u, v[2] + 6, 0, &address) && !(address & 7);
    }
    return a64_gpr(v[2], 64) ||
           (a64_immediate(u, v[2], &imm) && imm <= 32760 && !(imm & 7));
  }
  char *mod = v[3];
  for (char *p = mod; *p && isalpha((unsigned char)*p); p++) {
    *p = (char)tolower((unsigned char)*p);
  }
  char *shift = mod + strspn(mod, "abcdefghijklmnopqrstuvwxyz");
  if (*shift) {
    if (!a64_immediate(u, shift, &imm) || (imm && imm != 3)) {
      return 0;
    }
    *shift = 0;
  } else if (!strcmp(mod, "lsl")) {
    return 0;
  }
  return (a64_gpr(v[2], 32) && a64_is(mod, "uxtw sxtw")) ||
         (a64_gpr(v[2], 64) && a64_is(mod, "lsl sxtx"));
}

static int a64_mem(a64_unit *u, char *op, char **v, int n) {
  int load = *op == 'l', pair = a64_is(op, "ldp stp ldpsw ldnp stnp"), i = 1 + pair;
  int size = op[strlen(op) - 1] == 'b'                ? 1
             : op[strlen(op) - 1] == 'h'              ? 2
             : strstr(op, "sw") || a64_word_reg(v[0]) ? 4
                                                      : 8;
  int sign = strstr(op, "rs") || !strcmp(op, "ldpsw");
  if (n <= i) {
    return 0;
  }
  /* GCC prefixes symbolic load offsets with the optional immediate '#'. */
  if (n == 3 && v[2][0] == '#' && v[2][1] == ':') {
    ++v[2];
  }
  int got_page = n == 3 && !strncmp(v[2], ":gotpage_lo15:", 14);
  if (got_page || (n == 3 && !strncmp(v[2], ":gottprel_lo12:", 15))) {
    unsigned address;
    size_t len = strlen(v[2]);
    if (strcmp(op, "ldr") || !a64_gpr(v[0], 64) || *v[1] != '[' ||
        !a64_gpr(v[1] + 1, 64) || a64_reg(v[1] + 1) == 32 || v[2][len - 1] != ']') {
      return 0;
    }
    v[2][len - 1] = 0;
    if (!a64_reloc(u, v[2] + (got_page ? 14 : 15),
                   got_page ? a64_got : a64_gottprel, &address)) {
      return 0;
    }
    /* GCC -fpic shares one ADRP across symbols. GOTPAGE_LO15 is relative
     * to Page(GOT), even when the slot falls on a later 4 KiB page. */
    unsigned offset = got_page ? address - (u->got_base & ~4095u) : address & 4095;
    if (offset > 32760 || (offset & 7)) {
      return 0;
    }
    a64_emit(u, "a=r%d+%u;", a64_reg(v[1] + 1), offset);
  } else if (op[2] == 't') {
    /* All guest memory is user memory. LDTR/STTR use ordinary byte accesses
     * with an unscaled signed offset, no writeback and no atomic alignment. */
    uint64_t offset;
    int base = a64_base_imm9(u, v + i, n - i, &offset);
    int width = size == 8 || (sign && (size == 4 || !a64_word_reg(v[0]))) ? 64 : 32;
    if (base < 0 || !a64_gpr(v[0], width)) {
      return 0;
    }
    a64_emit(u, "a=r%d+%lluULL;", base, (unsigned long long)offset);
  } else if (*v[i] != '[') {
    int literal = *v[i] == '=', word = a64_word_reg(v[0]);
    if (n != 2 || !a64_is(op, literal ? "ldr" : "ldr ldrsw") ||
        !a64_gpr(v[0], word && !sign ? 32 : 64)) {
      return 0;
    }
    char *s = v[i] + literal;
    uint64_t value;
    unsigned address;
    /* Tiny-model PIC addresses the GOT entry directly with a literal LDR. */
    int tls = !strncmp(s, ":gottprel:", 10);
    if (tls || !strncmp(s, ":got:", 5)) {
      if (literal || (tls && word) || strcmp(op, "ldr") ||
          !a64_reloc(u, s + (tls ? 10 : 5), tls ? a64_gottprel : a64_got, &address)) {
        return 0;
      }
      value = address;
    } else if (literal && a64_immediate(u, s, &value)) {
      if (word && value > UINT32_MAX && value < 0xffffffff80000000ULL) {
        return 0;
      }
    } else {
      if (!a64_reloc(u, s, 0, &address) || (!literal && (address & 3))) {
        return 0;
      }
      value = address;
    }
    if (literal) {
      a64_emit(u, "r%d=%lluULL;", a64_reg(v[0]),
               (unsigned long long)(word ? (uint32_t)value : value));
      return 1;
    }
    a64_emit(u, "a=%lluULL;", (unsigned long long)value);
  } else {
    if (!a64_address(u, v, n, i)) {
      return 0;
    }
  }
  a64_emit(u, "if(a<4096||a>%d)abort();", 65536 - size * (pair + 1));
  if (!load) {
    a64_store_range(u, size * (pair + 1));
  }
  for (int j = 0; j <= pair; j++) {
    int r = a64_reg(v[j]);
    if (r < 0) {
      return 0;
    }
    if (load) {
      a64_emit(u, "t=0;for(i=0;i<%d;i++)t|=(unsigned long long)m[a+i]<<(8*i);", size);
      if (sign) {
        a64_emit(u, "t=(t^(1ULL<<%d))-(1ULL<<%d);", size * 8 - 1, size * 8 - 1);
      }
      a64_emit(u, "r%d=%st;", r, a64_word_reg(v[j]) ? "(unsigned)" : "");
    } else {
      a64_emit(u, "for(i=0;i<%d;i++)m[a+i]=(unsigned char)(r%d>>(8*i));", size, r);
    }
    if (pair && !j) {
      a64_emit(u, "a+=%d;", size);
    }
  }
  return 1;
}
#ifdef ZIRAN_ASM_ARM64_VECTOR
#include "arm64_vector.inc"
#include "arm64_widen.inc"
#include "arm64_fp_extra.inc"
#endif
/* Normalize both BFM encodings and assembler aliases to a source slice,
 * destination shift and width. Avoid every shift by 64, including full masks. */
typedef struct {
  unsigned src, dst, bits;
} ArmField;

static int arm_field_layout(const char *op, unsigned w, uint64_t x, uint64_t y,
                            ArmField *field) {
  if (x >= w || y > w) {
    return 0;
  }
  unsigned src = 0, dst = 0, bits = y;
  if (a64_is(op, "bfm ubfm sbfm")) {
    if (y == w) {
      return 0;
    }
    if (y < x) {
      dst = w - x;
      bits = y + 1;
    } else {
      src = x;
      bits = y - x + 1;
    }
  } else if (a64_is(op, "ubfx sbfx bfxil")) {
    src = x;
  } else {
    dst = x;
  }
  if (!bits || src + bits > w || dst + bits > w) {
    return 0;
  }
  *field = (ArmField){src, dst, bits};
  return 1;
}

static int a64_field(a64_unit *u, const char *op, char **v, int n, int d, unsigned w) {
  int clear = !strcmp(op, "bfc");
  uint64_t x, y;
  ArmField field;
  if (n != 4 - clear || d == 31 || (!clear && !a64_gpr(v[1], w)) ||
      !a64_immediate(u, v[n - 2], &x) || !a64_immediate(u, v[n - 1], &y) ||
      !arm_field_layout(op, w, x, y, &field)) {
    return 0;
  }
  if (clear) {
    a64_emit(u, "a=0;");
  } else if (!a64_value(u, v[1], "a")) {
    return 0;
  }
  unsigned src = field.src, dst = field.dst, bits = field.bits;
  a64_emit(u, "b=~0ULL>>%u;t=(a>>%u)&b;", 64 - bits, src);
  if (*op == 's') {
    a64_emit(u, "t=(t^(1ULL<<%u))-(1ULL<<%u);", bits - 1, bits - 1);
  }
  a64_emit(u, "t<<=%u;", dst);
  if (*op == 'b') {
    a64_emit(u, "t|=r%d&~(b<<%u);", d, dst);
  }
  return 1;
}

/* Static ELF TLSDESC relaxation preserves all four instruction slots. The
 * linker replaces ADRP/LDR/ADD/BLR with MOVZ/MOVK/NOP/NOP. GCC can use a
 * different resolver register from Clang. Validate the LDR/BLR pair but
 * leave that register and LR untouched in the relaxed sequence. */
static int a64_tlsdesc(a64_unit *u, const char *op, char **v, int n) {
  if (!u->desc_stage) {
    if (n != 2 || strcmp(op, "adrp") || !a64_is(v[0], "x0 X0") ||
        strncmp(v[1], ":tlsdesc:", 9)) {
      return 0;
    }
    u->descriptor = a64_lookup(u, v[1] + 9);
    if (!u->descriptor || u->descriptor->data < a64_tdata) {
      u->reason = u->descriptor ? "TLSDESC reference to non-TLS symbol" : "unresolved TLSDESC symbol";
      snprintf(u->token, sizeof u->token, "%.63s", v[1] + 9);
      return 0;
    }
    /* The static guest block fits in 16 bits, so MOVZ clears X0. */
    a64_emit(u, "r0=0;");
  } else if (u->desc_stage <= 2) {
    int load = u->desc_stage == 1;
    if (n != 3 || strcmp(op, load ? "ldr" : "add") ||
        !a64_is(v[1], load ? "[x0 [X0" : "x0 X0")) {
      return 0;
    }
    char *rel = v[2] + (*v[2] == '#');
    if (strncmp(rel, ":tlsdesc_lo12:", 14)) {
      return 0;
    }
    if (load) {
      size_t end = strlen(rel) - 1;
      int reg = a64_reg(v[0]);
      if (rel[end] != ']' || !a64_gpr(v[0], 64) || reg < 1 || reg > 30) {
        return 0;
      }
      u->desc_reg = reg;
      rel[end] = 0;
    } else if (!a64_is(v[0], "x0 X0")) {
      return 0;
    }
    if (a64_lookup(u, rel + 14) != u->descriptor) {
      return 0;
    }
    if (load) {
      a64_emit(u, "r0=(r0&~65535ULL)|%u;", u->descriptor->pc - u->tp);
    }
  } else if (u->desc_stage == 3) {
    if (strcmp(op, ".tlsdesccall") || n != 1 || a64_lookup(u, v[0]) != u->descriptor) {
      return 0;
    }
  } else {
    if (strcmp(op, "blr") || n != 1 || !a64_gpr(v[0], 64) || a64_reg(v[0]) != u->desc_reg) {
      return 0;
    }
    u->desc_stage = 0;
    u->descriptor = NULL;
    return 1;
  }
  u->desc_stage++;
  return 1;
}

/* AAPCS64 passes two 128-bit integers in X1:X0 and X3:X2. Shift the
 * dividend into q:p one bit at a time, replacing consumed bits with the
 * quotient. Unsigned halves also handle the signed minimum's magnitude. */
static void a64_divide_pair(a64_unit *u, unsigned kind) {
  int sign = kind == a64_divti || kind == a64_modti;
  int rem = kind == a64_modti || kind == a64_umodti;
  a64_emit(u, "if(!(r2|r3))abort();");
  if (sign) {
    a64_emit(u, "b=%s>>63;"
                "if(r1>>63){r0=0-r0;r1=~r1+(r0==0);}"
                "if(r3>>63){r2=0-r2;r3=~r3+(r2==0);}", rem ? "r1" : "(r1^r3)");
  }
  a64_emit(u, "p=0;q=0;for(i=0;i<128;i++){"
              "q=(q<<1)|(p>>63);p=(p<<1)|(r1>>63);"
              "r1=(r1<<1)|(r0>>63);r0<<=1;"
              "if(q>r3||(q==r3&&p>=r2)){q=q-r3-(p<r2);p-=r2;r0|=1;}}");
  if (rem) {
    a64_emit(u, "r0=p;r1=q;");
  }
  if (sign) {
    a64_emit(u, "if(b){r0=0-r0;r1=~r1+(r0==0);}");
  }
}

/* AAPCS64 uses X2 for size_t. Validate full-width ranges before indexing
 * memory, preserving the destination in X0 for all three writing calls. */
static void a64_import_calls(a64_unit *u) {
  for (unsigned j = 0; j < a64_nimports; j++) {
    unsigned pc = u->imports[j].pc;
    if (!pc) {
      continue;
    }
    if (j >= a64_divti && j <= a64_umodti) {
      a64_emit(u, "if(a==%u){L%u:", pc, pc);
      a64_divide_pair(u, j);
      a64_emit(u, "a=r30;goto dispatch;}");
      continue;
    }
    /* BL/BLR set the continuation before dispatch. Tail calls preserve LR. */
    if (j == a64_putchar || j == a64_getchar) {
      a64_emit(u, "if(a==%u){L%u:r0=(unsigned)%s;a=r30;goto dispatch;}", pc, pc,
               j == a64_putchar ? "putchar((int)(unsigned)r0)" : "getchar()");
      continue;
    }
    a64_emit(u, "if(a==%u){L%u:if(r2){if(r2>65536||r0<4096||r0>65536-r2)abort();",
             pc, pc);
    if (j != a64_fill && j != a64_search) {
      a64_emit(u, "if(r1<4096||r1>65536-r2)abort();");
    }
    if (j <= a64_fill) {
      if (u->exclusive) {
        a64_emit(u, ARM_MONITOR_INVALIDATE("r0", "r2"));
      }
      if (j == a64_move) {
        a64_emit(u, "if(r0>r1){for(i=(unsigned)r2;i>0;i--)m[r0+i-1]=m[r1+i-1];}else ");
      }
      a64_emit(u, "for(i=0;i<r2;i++)m[r0+i]=%s;}",
               j == a64_fill ? "(unsigned char)r1" : "m[r1+i]");
    } else if (j == a64_search) {
      a64_emit(u, "}for(i=0;i<r2&&m[r0+i]!=(unsigned char)r1;i++){}r0=i==r2?0:r0+i;");
    } else {
      a64_emit(u, "}for(i=0;i<r2&&m[r0+i]==m[r1+i];i++){}r0=i==r2?0:%s;",
               j == a64_bcmp ? "1" : "(unsigned)(m[r0+i]-m[r1+i])");
    }
    a64_emit(u, "a=r30;goto dispatch;}");
  }
}

static int a64_ins(a64_unit *u, char *op, char **v, int n) {
  if (u->desc_stage || (!strcmp(op, "adrp") && !strncmp(v[1], ":tlsdesc:", 9))) {
    return a64_tlsdesc(u, op, v, n);
  }
  int conditional = 0;
#ifdef ZIRAN_ASM_ARM64_VECTOR
  int vector_result = a64_fp_extra(u, op, v, n);
  if (vector_result < 0) {
    vector_result = a64_widen(u, op, v, n);
  }
  if (vector_result < 0) {
    vector_result = a64_vector(u, op, v, n);
  }
  if (vector_result >= 0) {
    return vector_result;
  }
#endif
  int atomic_result = a64_atomic(u, op, v, n);
  if (atomic_result >= 0) {
    return atomic_result;
  }
  int w = a64_word_reg(v[0]) ? 32 : 64, d = a64_reg(v[0]);
  uint64_t k = 0;
  const char *cc = a64_cc(n ? v[n - 1] : "");
  if (a64_is(op, "prfm prfum")) {
    return a64_prefetch(u, v, n, op[3] == 'u');
  }
  if (!strcmp(op, "nop")) {
    return !n;
  }
  if (a64_is(op, "cfinv axflag xaflag")) {
    if (n) {
      return 0;
    }
    if (*op == 'c') {
      a64_emit(u, "C^=1;");
    } else if (*op == 'a') {
      a64_emit(u, "N=0;Z|=V;C&=!V;V=0;");
    } else {
      /* Compute N and V before replacing the input C and Z. */
      a64_emit(u, "N=!(C|Z);V=Z&!C;t=C|Z;Z&=C;C=t;");
    }
    return 1;
  }
  if (a64_is(op, "setf8 setf16")) {
    if (n != 1 || !a64_gpr(v[0], 32)) {
      return 0;
    }
    unsigned bits = op[4] == '8' ? 8 : 16;
    a64_emit(u, "a=r%d;N=(a>>%u)&1;Z=!(a&%u);V=N^((a>>%u)&1);", d, bits - 1,
             (1u << bits) - 1, bits);
    return 1;
  }
  if (!strcmp(op, "rmif")) {
    uint64_t mask;
    if (n != 3 || !a64_gpr(v[0], 64) || !a64_immediate(u, v[1], &k) || k > 63 ||
        !a64_immediate(u, v[2], &mask) || mask > 15) {
      return 0;
    }
    /* Each selected bit comes from the low nibble after rotating right. */
    for (unsigned bit = 0; bit < 4; bit++) {
      if (mask & (1u << bit)) {
        a64_emit(u, "%c=(r%d>>%u)&1;", "VCZN"[bit], d, (unsigned)(k + bit) & 63);
      }
    }
    return 1;
  }
  if (n == 2 && a64_is(op, "mrs msr")) {
    int read = !strcmp(op, "mrs");
    if (a64_is(v[read], "tpidr_el0 TPIDR_EL0")) {
      if (!a64_gpr(v[!read], 64)) {
        return 0;
      }
      a64_emit(u, read ? "r%d=a64_tp;" : "a64_tp=r%d;", a64_reg(v[!read]));
      return 1;
    }
  }
  /* GCC spells the implicit high-group shift explicitly. It is part of
   * the relocation, so do not apply the shift twice. */
  char *rel = n >= 3 ? v[2] + (*v[2] == '#') : NULL;
  if (rel && !strcmp(op, "add") && !strncmp(rel, ":tprel_", 7)) {
    int high = !strncmp(rel, ":tprel_hi12:", 12);
    int low = !strncmp(rel, ":tprel_lo12:", 12);
    unsigned offset;
    if ((n != 3 && !(n == 4 && high && a64_is(v[3], "lsl#12 lsl12"))) ||
        (!high && !low && strncmp(rel, ":tprel_lo12_nc:", 15)) ||
        !a64_gpr(v[0], 64) || !a64_gpr(v[1], 64) ||
        !a64_reloc(u, rel + (high || low ? 12 : 15), a64_tprel, &offset) ||
        (low && offset >= 4096) || (high && offset >= 16777216)) {
      return 0;
    }
    a64_emit(u, "r%d=r%d+%u;", d, a64_reg(v[1]), offset & (high ? ~4095u : 4095u));
    return 1;
  }
  if (!strcmp(op, "mrs")) {
    if (n != 2 || d < 0 || w != 64 || !a64_is(v[1], "nzcv NZCV")) {
      return 0;
    }
    a64_emit(u, "r%d=(N<<31)|(Z<<30)|(C<<29)|(V<<28);", d);
    return 1;
  }
  if (!strcmp(op, "msr")) {
    if (n != 2 || !a64_is(v[0], "nzcv NZCV") || *v[1] != 'x' || a64_reg(v[1]) < 0 ||
        !a64_value(u, v[1], "a")) {
      return 0;
    }
    a64_emit(u, "N=(a>>31)&1;Z=(a>>30)&1;C=(a>>29)&1;V=(a>>28)&1;");
    return 1;
  }
  if (a64_is(op, "ret br blr")) {
    if (!n && !strcmp(op, "ret")) {
      d = 30;
    } else if (n != 1 || d < 0 || w != 64 || d == 31) {
      return 0;
    }
    a64_emit(u, "a=r%d;", d);
    if (strcmp(op, "ret")) {
      a64_emit(u, "if(!a)abort();");
    }
    if (!strcmp(op, "blr")) {
      u->targets[(u->pc - a64_text_base) / 4 + 1] = 1;
      a64_emit(u, "r30=%u;", u->pc + 4);
    }
    if (strcmp(op, "ret") || d != 30) {
      u->indirect = 1;
    }
    a64_emit(u, "goto dispatch;");
    return 1;
  }
  /* BC.cond adds a consistency hint without changing the NZCV predicate. */
  const char *branch_cc = !strncmp(op, "bc.", 3) ? a64_cc(op + 3)
                          : *op == 'b' ? a64_cc(op + (op[1] == '.' ? 2 : 1))
                                       : NULL;
  if (a64_is(op, "b bl cbz cbnz tbz tbnz") || branch_cc) {
    if (!n) {
      return 0;
    }
    a64_label *l = a64_lookup(u, v[n - 1]);
    /* LLD resolves an undefined weak CALL26/JUMP26 to the next instruction.
     * BL still writes LR. No external function body is synthesized. */
    if (!l && n == 1 && a64_is(op, "bl b") && a64_weak_ref(u, v[0])) {
      if (!strcmp(op, "bl")) {
        u->targets[(u->pc - a64_text_base) / 4 + 1] = 1;
        a64_emit(u, "r30=%u;", u->pc + 4);
      }
      return 1;
    }
    if (!l && n == 1 && a64_is(op, "bl b")) {
      l = a64_import_symbol(u, v[0]);
    }
    if (!l || l->data) {
      return 0;
    }
    if (*op == 't' || *op == 'c') {
      if (d < 0 || d == 31 || n != (*op == 't' ? 3 : 2) ||
          (*op == 't' && (!a64_immediate(u, v[1], &k) || k >= (unsigned)w))) {
        return 0;
      }
      if (!a64_value(u, v[0], "a")) {
        return 0;
      }
      if (*op == 't') {
        a64_emit(u, "a=(a>>%u)&1;", (unsigned)k);
      }
      a64_emit(u, "if(%sa)", strchr(op, 'n') ? "" : "!");
    } else if (n != 1) {
      return 0;
    } else if (branch_cc) {
      a64_emit(u, "if(%s)", branch_cc);
    } else if (!strcmp(op, "bl")) {
      u->targets[(u->pc - a64_text_base) / 4 + 1] = 1;
      a64_emit(u, "r30=%u;", u->pc + 4);
    }
    a64_emit(u, "goto L%u;", l->pc);
    return 1;
  }
  if (d < 0) {
    return 0;
  }
  if (a64_is(op, "ldr str ldrb strb ldrh strh ldrsw ldrsh ldrsb ldur stur ldurb sturb "
                 "ldurh sturh ldursb ldursh ldursw ldp stp ldpsw ldnp stnp "
                 "ldtr sttr ldtrb sttrb ldtrh sttrh ldtrsb ldtrsh ldtrsw")) {
    return a64_mem(u, op, v, n);
  }
  if (n == 2 && !strcmp(op, "adrp") && !strncmp(v[1], ":gottprel:", 10)) {
    unsigned address;
    if (!a64_gpr(v[0], 64) || !a64_reloc(u, v[1] + 10, a64_gottprel, &address)) {
      return 0;
    }
    a64_emit(u, "r%d=%u;", d, address & ~4095u);
    return 1;
  }
  if (a64_is(op, "adr adrp")) {
    unsigned address;
    int got = !strncmp(v[1], ":got:", 5), page = !strncmp(v[1], ":pg_hi21:", 9);
    if (n != 2 || w != 64 || ((got || page) && !op[3]) ||
        !a64_reloc(u,
                   v[1] + (got    ? 5
                           : page ? 9
                                  : 0),
                   got, &address)) {
      return 0;
    }
    a64_emit(u, "r%d=%u;", d, address & (op[3] ? ~4095u : ~0u));
    return 1;
  }
  if (a64_is(op, "bfm ubfm sbfm bfc bfi bfxil ubfx sbfx ubfiz sbfiz")) {
    if (!a64_field(u, op, v, n, d, w)) {
      return 0;
    }
  } else if (a64_is(op, "abs cnt ctz")) {
    if (n != 2 || d == 31 || !a64_gpr(v[1], w) || !a64_value(u, v[1], "a")) {
      return 0;
    }
    if (*op == 'a') {
      /* Unsigned negation preserves the most negative two's-complement value. */
      a64_emit(u, "t=(a>>%d)?0ULL-a:a;", w - 1);
    } else if (op[1] == 'n') {
      a64_emit(u, "t=0;while(a){a&=a-1;t++;}");
    } else {
      a64_emit(u, "t=0;while(t<%d&&!(a&1)){a>>=1;t++;}", w);
    }
  } else if (a64_is(op, "smin smax umin umax")) {
    int sign = *op == 's';
    if (n != 3 || d == 31 || !a64_gpr(v[1], w) || !a64_value(u, v[1], "a")) {
      return 0;
    }
    if (a64_gpr(v[2], w)) {
      if (!a64_value(u, v[2], "b")) {
        return 0;
      }
    } else {
      if (!a64_immediate(u, v[2], &k) || k + (sign ? 128 : 0) > 255) {
        return 0;
      }
      a64_emit(u, "b=%lluULL;", (unsigned long long)(w == 32 ? (uint32_t)k : k));
    }
    unsigned long long bias = sign ? 1ULL << (w - 1) : 0;
    a64_emit(u, "t=(a^%lluULL)%c(b^%lluULL)?a:b;", bias, op[2] == 'i' ? '<' : '>',
             bias);
  } else if (a64_is(op, "crc32b crc32h crc32w crc32x crc32cb crc32ch crc32cw crc32cx")) {
    char size = op[strlen(op) - 1];
    int bits = size == 'b' ? 8 : size == 'h' ? 16 : size == 'w' ? 32 : 64;
    if (n != 3 || !a64_gpr(v[0], 32) || !a64_gpr(v[1], 32) ||
        !a64_gpr(v[2], bits == 64 ? 64 : 32) || !a64_value(u, v[1], "a") ||
        !a64_value(u, v[2], "b")) {
      return 0;
    }
    /* Reflected IEEE or Castagnoli polynomial, without initial/final inversion. */
    a64_emit(u, "t=a;for(i=0;i<%d;i++){t=(t>>1)^(((t^b)&1)?%uULL:0);b>>=1;}", bits,
             op[5] == 'c' ? 0x82f63b78u : 0xedb88320u);
  } else if (!strcmp(op, "extr")) {
    if (n != 4 || d == 31 || !a64_gpr(v[1], w) || !a64_gpr(v[2], w) ||
        !a64_immediate(u, v[3], &k) || k >= (unsigned)w || !a64_value(u, v[1], "a") ||
        !a64_value(u, v[2], "b")) {
      return 0;
    }
    if (k) {
      a64_emit(u, "t=(a<<%u)|(b>>%u);", w - (unsigned)k, (unsigned)k);
    } else {
      a64_emit(u, "t=b;");
    }
  } else if (a64_is(op, "clz cls rev rev16 rev32 rev64 rbit")) {
    if (n != 2 || d == 31 || !a64_gpr(v[1], w) ||
        (w == 32 && a64_is(op, "rev32 rev64")) || !a64_value(u, v[1], "a")) {
      return 0;
    }
    if (*op == 'c') {
      int sign = op[2] == 's';
      if (sign) {
        a64_emit(u, "if(a>>%d)a=~a;", w - 1);
      }
      a64_emit(u, "t=0;for(i=%d;i>0;i--){if((a>>(i-1))&1)break;t++;}", w - sign);
    } else {
      int group = !strcmp(op, "rev16") ? 16 : !strcmp(op, "rev32") ? 32 : w;
      int step = op[1] == 'b' ? 1 : 8;
      a64_emit(u, "t=0;for(i=0;i<%d;i+=%d)t|=((a>>i)&%d)<<(i^%d);", w, step,
               (1 << step) - 1, group - step);
    }
  } else if (a64_is(op, "umulh smulh")) {
    if (n != 3 || w != 64 || d == 31 || !a64_gpr(v[1], 64) || !a64_gpr(v[2], 64) ||
        !a64_value(u, v[1], "a") || !a64_value(u, v[2], "b")) {
      return 0;
    }
    /* Carry out of the three middle 32-bit limbs contributes to the high half. */
    a64_emit(u, "lo=(a&4294967295ULL)*(b&4294967295ULL);p=(a>>32)*(unsigned)b;q=(b>>32)"
                "*(unsigned)a;t=(a>>32)*(b>>32)+(p>>32)+(q>>32)+(((lo>>32)+(unsigned)p+"
                "(unsigned)q)>>32);");
    if (*op == 's') {
      a64_emit(u, "if(a>>63)t-=b;if(b>>63)t-=a;");
    }
  } else if (a64_is(op, "cset csetm")) {
    if (n != 2 || d == 31 || !cc || a64_is(v[1], "al nv")) {
      return 0;
    }
    a64_emit(u, "t=%s(%s);", op[4] ? "-1ULL*" : "", cc);
  } else if (a64_is(op, "csel csinc csinv csneg cinc cinv cneg")) {
    int alias = op[1] != 's';
    if (!cc || n != 4 - alias || d == 31 || !a64_gpr(v[1], w) ||
        !a64_gpr(v[2 - alias], w) || (alias && a64_is(v[n - 1], "al nv")) ||
        !a64_value(u, v[1], "a") || !a64_value(u, v[2 - alias], "b")) {
      return 0;
    }
    a64_emit(u, "t=%s(%s)?a:%s;", alias ? "!" : "", cc,
             strstr(op, "inc")   ? "b+1"
             : strstr(op, "inv") ? "~b"
             : strstr(op, "neg") ? "-b"
                                 : "b");
  } else if (a64_is(op, "mov movk movn movz mvn neg negs ngc ngcs")) {
    char *operand = v[1] + (*v[1] == '#');
    if (*operand == ':') {
      if (n != 2 || d == 31 || !a64_is(op, "movz movk") ||
          !a64_movw_reloc(u, operand, w, !strcmp(op, "movk"), &k)) {
        return 0;
      }
    } else if ((n != 2 && n != 3) || !a64_value(u, v[1], "b")) {
      return 0;
    }
    if (n == 3 && (!strncmp(op, "mov", 3)) &&
        (strncmp(v[2], "lsl#", 4) || !a64_immediate(u, v[2] + 3, &k) || k % 16 ||
         k >= (unsigned)w)) {
      return 0;
    }
    if (n == 3 && !a64_modify(u, v[2], w)) {
      return 0;
    }
    if (!strcmp(op, "movk")) {
      a64_emit(u, "t=(r%d&~(65535ULL<<%u))|b;", d, (unsigned)k);
    } else if (*op == 'n') {
      a64_emit(u, "a=0;");
      op = op[1] == 'g' ? (op[3] ? "sbcs" : "sbc") : (op[3] ? "subs" : "sub");
      goto arithmetic;
    } else {
      a64_emit(u, "t=%sb;", a64_is(op, "mvn movn") ? "~" : "");
    }
  } else if (a64_is(op, "sxtb sxth sxtw uxtb uxth uxtw")) {
    if (n != 2 || d == 31 || (op[3] == 'w' && w != 64) ||
        (!a64_gpr(v[1], 32) && !(w == 64 && a64_gpr(v[1], 64))) ||
        !a64_value(u, v[1], "b") || !a64_modify(u, op, w)) {
      return 0;
    }
    a64_emit(u, "t=b;");
  } else {
    int compare = a64_is(op, "cmp cmn tst ccmp ccmn");
    conditional = a64_is(op, "ccmp ccmn");
    if (n < 3 - compare || n > 4 || !a64_value(u, v[1 - compare], "a") ||
        !a64_value(u, v[2 - compare], "b")) {
      return 0;
    }
    if (conditional) {
      if (n != 4 || d == 31 || !cc ||
          (!a64_gpr(v[1], w) && (!a64_immediate(u, v[1], &k) || k > 31)) ||
          !a64_immediate(u, v[2], &k) || k > 15) {
        return 0;
      }
      a64_emit(u, "if(!(%s)){N=%u;Z=%u;C=%u;V=%u;}else{", cc, (unsigned)k >> 3,
               (unsigned)(k >> 2) & 1, (unsigned)(k >> 1) & 1, (unsigned)k & 1);
    }
    if (compare) {
      d = 32;
      op = !strcmp(op, "tst") ? "ands" : strstr(op, "cmn") ? "adds" : "subs";
    }
    if (a64_is(op, "madd msub mul mneg smull umull smaddl umaddl smsubl umsubl smnegl "
                   "umnegl")) {
      int acc = strstr(op, "add") || strstr(op, "sub");
      if (n != 3 + acc) {
        return 0;
      }
      if (acc && !a64_value(u, v[3], "t")) {
        return 0;
      }
      if (*op == 's') {
        a64_emit(u, "a=(int)a;b=(int)b;");
      }
      a64_emit(u, "t=%s%sa*b;", acc ? "t" : "",
               strstr(op, "sub") || strstr(op, "neg") ? "-" : "+");
    } else if (a64_is(op, "lsl lsr asr ror lslv lsrv asrv rorv")) {
      /* Only register counts wrap. Immediate encodings stop at width-1. */
      if (n != 3 || d == 31 || !a64_gpr(v[1], w)) {
        return 0;
      }
      if (a64_gpr(v[2], w)) {
        a64_emit(u, "b&=%d;", w - 1);
      } else if (op[3] || !a64_immediate(u, v[2], &k) || k >= (unsigned)w) {
        return 0;
      }
      if (*op == 'r') {
        a64_emit(u, "t=(a>>b)|(a<<((-b)&%d));", w - 1);
      } else if (*op == 'a') {
        a64_emit(u, "t=((a^(1ULL<<%d))>>b)-((1ULL<<%d)>>b);", w - 1, w - 1);
      } else {
        a64_emit(u, "t=a%sb;", op[2] == 'l' ? "<<" : ">>");
      }
    } else if (a64_is(op, "udiv sdiv")) {
      if (n != 3) {
        return 0;
      }
      if (*op == 's') {
        a64_emit(u,
                 "if(a>>%d)a|=~0ULL<<%d;if(b>>%d)b|=~0ULL<<%d;t=(a^b)>>63;if(a>>63)a=-"
                 "a;if(b>>63)b=-b;",
                 w - 1, w - 1, w - 1, w - 1);
      }
      a64_emit(u, "t=b?%s:0;", *op == 's' ? "(t?-(a/b):a/b)" : "a/b");
    } else {
      if (a64_is(op, "adc adcs sbc sbcs")) {
        if (n != 3 || d == 31 || !a64_gpr(v[1], w) || !a64_gpr(v[2], w)) {
          return 0;
        }
      } else if (!conditional &&
                 !a64_binary_operands(u, op, v + 1 - compare, n - 1 + compare, w)) {
        return 0;
      }
      if (a64_is(op, "and ands bic bics orr orn eor eon")) {
        a64_emit(u, "t=a%c%sb;",
                 *op == 'o'   ? '|'
                 : *op == 'e' ? '^'
                              : '&',
                 a64_is(op, "bic bics orn eon") ? "~" : "");
        if (strchr(op, 's')) {
          a64_emit(u, "N=(t>>%d)&1;Z=!(%st);C=0;V=0;", w - 1,
                   w == 32 ? "(unsigned)" : "");
        }
      } else {
      arithmetic:;
        int sub = *op == 's', carry = a64_is(op, "adc adcs sbc sbcs");
        if (!carry && !a64_is(op, "add adds sub subs")) {
          return 0;
        }
        if (sub) {
          a64_emit(u, "b=~b;");
        }
        if (w == 32) {
          a64_emit(u, "b=(unsigned)b;");
        }
        a64_emit(u, "t=%s(a+b+%s);", w == 32 ? "(unsigned)" : "",
                 carry ? "C"
                 : sub ? "1"
                       : "0");
        if (op[3]) {
          a64_emit(u, "V=((~(a^b)&(a^t))>>%d)&1;N=t>>%d;Z=!t;C=t<a||(t==a&&%s);", w - 1,
                   w - 1,
                   carry ? "C"
                   : sub ? "1"
                         : "0");
        }
        if (conditional) {
          a64_emit(u, "}");
        }
      }
    }
  }
  if (d != 32) {
    a64_emit(u, "r%d=%st;", d, w == 32 ? "(unsigned)" : "");
  }
  return 1;
}

/* LLVM switch tables contain either byte offsets or instruction counts.
 * Subtract the guest labels before scaling so the table and ADR agree. */
static int a64_data_value(a64_unit *u, char *s, int size, uint64_t *value) {
  if (a64_immediate(u, s, value)) {
    return 1;
  }
  /* PREL entries use either a table anchor or the address of this field.
   * Relative C++ vtables use (method@PLT-table)-address_point. A statically
   * linked call resolves to the winning definition of that method. */
  char *expr = s + (*s == '(');
  char *minus = strchr(expr, '-');
  /* A directional numeric label (1b or 2f) is also a valid anchor. */
  size_t digits = minus ? strspn(minus + 1, "0123456789") : 0;
  if (minus && minus != expr && minus[1] &&
      (!digits || minus[1 + digits] == 'b' || minus[1 + digits] == 'f')) {
    int scaled = 0;
    int64_t addend = 0;
    if (expr != s) {
      char *end = strchr(minus + 1, ')');
      if (!end) {
        return 0;
      }
      *end++ = 0;
      if (!strcmp(end, ">>2")) {
        scaled = 1;
      } else if (!strcmp(end, "/4")) {
        scaled = 2;
      } else if (*end) {
        char *tail;
        if ((*end != '-' && *end != '+') || !isdigit((unsigned char)end[1])) {
          return 0;
        }
        errno = 0;
        addend = strtoll(end, &tail, 0);
        if (errno || *tail || addend < -65535 || addend > 65535) {
          return 0;
        }
      }
    }
    *minus++ = 0;
    char *plt = strchr(expr, '@');
    if (plt) {
      if (strcmp(plt, "@PLT") || size != 4 || scaled) {
        return 0;
      }
      *plt = 0;
    }
    a64_label place = {.data = 1, .pc = u->bytes};
    a64_label *base = !strcmp(minus, ".") ? &place : a64_lookup(u, minus);
    a64_label *target = a64_lookup(u, expr);
    if (!target || !base || target->data > 1 || base->data > 1 ||
        (plt && (target->data || !base->data)) ||
        (target->data != base->data && (size < 4 || scaled || !base->data))) {
      return 0;
    }
    int64_t delta = (int64_t)target->pc - base->pc + addend;
    if (scaled) {
      if (delta % 4 || target->data || (scaled == 1 && delta < 0) ||
          target->file != u->file || base->file != u->file ||
          u->sections[target->section].root != u->sections[base->section].root) {
        return 0;
      }
      delta /= 4;
    }
    if (size < 8 && (delta < -(1LL << (8 * size - 1)) || delta >= (1LL << (8 * size)))) {
      return 0;
    }
    *value = (uint64_t)delta;
    return 1;
  }
  if (size == 8) {
    return a64_reloc_value(u, s, a64_abs64, value);
  }
  unsigned address;
  if (size < 2 || !a64_reloc(u, s, 0, &address) ||
      (size == 2 && address > 65535)) {
    return 0;
  }
  *value = address;
  return 1;
}

/* Each section has its own location counter. A nested switch can split
 * both a contiguous data table and a fall-through instruction sequence. */
static void a64_save_position(a64_unit *u) {
  if (u->section != UINT32_MAX) {
    u->sections[u->section].pos = u->data ? u->bytes : u->pc;
  }
}

static void a64_switch(a64_unit *u, unsigned index) {
  a64_save_position(u);
  u->previous = u->section;
  u->section = index;
  a64_named_section *s = &u->sections[index];
  u->data = s->kind;
  if (u->data) {
    u->bytes = s->pos;
  } else {
    u->pc = s->pos;
  }
}

static unsigned a64_origin(int kind) {
  return !kind ? a64_text_base : kind == 1 ? 4096 : 0;
}

/* A numbered fragment can follow a lower-numbered fragment that appears
 * later in the source. Record alignment sites in the unpadded stream.
 * One-based indices keep label references valid across reallocations. */
static int a64_defer_alignment(a64_unit *u, unsigned offset, unsigned boundary, unsigned limit) {
  if (u->nalignments == u->alignment_cap) {
    unsigned cap = u->alignment_cap ? u->alignment_cap * 2 : 8;
    a64_alignment *p = realloc(u->alignments, cap * sizeof *p);
    if (!p) {
      return 0;
    }
    u->alignments = p;
    u->alignment_cap = cap;
  }
  a64_named_section *s = &u->sections[u->section];
  u->alignments[u->nalignments++] = (a64_alignment){offset, boundary, limit, 0, 0};
  if (s->last_align) {
    u->alignments[s->last_align - 1].next = u->nalignments;
  } else {
    s->first_align = u->nalignments;
  }
  s->last_align = u->nalignments;
  return 1;
}

/* Align the section as a whole, then concatenate its subsections without
 * gaps except for explicit alignment directives. TLS stays block-relative. */
static int a64_layout_sections(a64_unit *u) {
  unsigned text = a64_text_base, data = 4096;
  for (unsigned i = 0; i < u->nsections; i++) {
    a64_named_section *root = &u->sections[i];
    if (root->number) {
      continue;
    }
    unsigned *end = !root->kind ? &text : root->kind == 1 ? &data : &u->cursor[root->kind - 3];
    root->pad = (0u - *end) & (root->align - 1);
    *end += root->pad;
    unsigned j = i;
    do {
      a64_named_section *s = &u->sections[j];
      s->base = *end;
      unsigned extra = 0;
      unsigned limit = s->kind ? 32768u : a64_text_base + 16777216u;
      for (unsigned k = s->first_align; k;) {
        a64_alignment *a = &u->alignments[k - 1];
        unsigned pad = (0u - (s->base + a->offset + extra)) & (a->boundary - 1);
        if (pad <= a->limit) {
          extra += pad;
          if (extra > limit) {
            return 0;
          }
        }
        a->padding = extra;
        k = a->next;
      }
      *end += s->pos - a64_origin(s->kind) + extra;
      if (*end > limit) {
        return 0;
      }
      j = s->next;
    } while (j);
  }
  u->pc = text;
  u->bytes = data;
  u->entry = 0;
  for (unsigned i = 0; i < u->count; i++) {
    a64_label *l = &u->labels[i];
    if (l->data == 2 || l->common_align) {
      continue;
    }
    l->pc += u->sections[l->section].base - a64_origin(l->data);
    if (l->alignment) {
      l->pc += u->alignments[l->alignment - 1].padding;
    }
    if (!l->data && (!strcmp(l->name, "main") || (!u->entry && !strcmp(l->name, "_start")))) {
      u->entry = l->pc;
    }
  }
  return 1;
}

static void a64_text_at(a64_unit *u, unsigned pc, unsigned size) {
  if (u->next_pc && u->next_pc != pc) {
    a64_emit(u, "goto L%u;", u->next_pc);
  }
  u->next_pc = pc + size;
}

static int a64_stack_closed(a64_unit *u) {
  if (!u->stack.depth) {
    return 1;
  }
  u->physical = u->stack.frames[u->stack.depth - 1].line;
  strcpy(u->token, ".pushsection without matching .popsection");
  return 0;
}

static int a64_new_section(a64_unit *u, const char *name, int kind, unsigned root, unsigned number) {
  unsigned i = u->nsections;
  if (i == u->section_cap) {
    unsigned cap = i ? i * 2 : 8;
    a64_named_section *p = realloc(u->sections, cap * sizeof *p);
    if (!p) {
      return 0;
    }
    u->sections = p;
    u->section_cap = cap;
  }
  if (!u->pass) {
    u->sections[i] = (a64_named_section){.name = name, .kind = kind, .root = root,
        .number = number, .align = 1, .pos = a64_origin(kind)};
  }
  u->nsections++;
  return 1;
}

/* Section indices stay in discovery order for source-order replay. Only
 * the layout walk follows the numerically sorted chain within each root. */
static int a64_subsection(a64_unit *u, unsigned root, unsigned number) {
  unsigned i = a64_fragment_before(u->sections, root, number);
  if (u->sections[i].number != number) {
    unsigned child = u->nsections;
    if (u->pass || !a64_new_section(u, u->sections[root].name, u->sections[root].kind, root, number)) {
      return 0;
    }
    u->sections[child].next = u->sections[i].next;
    u->sections[i].next = child;
    i = child;
  } else if (u->pass && i == u->nsections) {
    u->nsections++;
  }
  a64_switch(u, i);
  return 1;
}

static int a64_subnumber(a64_unit *u, const char *op, const char *s, unsigned *number) {
  uint64_t value;
  if (!s || *s == '-' || !a64_num(s, &value) || value > INT32_MAX) {
    snprintf(u->token, sizeof u->token, "%.16s requires a subsection in 0..2147483647", op);
    return 0;
  }
  *number = (unsigned)value;
  return 1;
}

/* GCC switches back from .rodata with a bare .section name. Remember
 * the ELF flags within this input unit, including non-.text code sections. */
static int a64_select_section(a64_unit *u, char *name, const char *flags,
                              const char *type, unsigned number) {
  if (*name == '"') {
    size_t len = strlen(name);
    if (len < 3 || name[len - 1] != '"') {
      return 0;
    }
    name[len - 1] = 0;
    name++;
  }
  if (!*name) {
    return 0;
  }
  int kind = strncmp(name, ".text", 5) || (name[5] && name[5] != '.');
  if (!strncmp(name, ".tdata", 6) && (!name[6] || name[6] == '.')) {
    kind = a64_tdata;
  } else if (!strncmp(name, ".tbss", 5) && (!name[5] || name[5] == '.')) {
    kind = a64_tbss;
  }
  /* A section attribute can give TLS objects arbitrary ELF names. The T
   * flag selects TLS and the section type distinguishes template from BSS. */
  if (flags && (strchr(flags, 'T') || kind >= a64_tdata)) {
    if (strchr(flags, 'x') || !strchr(flags, 'a')) {
      return 0;
    }
    if (type) {
      if (a64_is(type, "@nobits %nobits")) {
        kind = a64_tbss;
      } else if (a64_is(type, "@progbits %progbits")) {
        kind = a64_tdata;
      } else {
        return 0;
      }
    } else if (kind < a64_tdata) {
      kind = a64_tdata;
    }
  } else if (flags) {
    kind = !strchr(flags, 'x');
  }
  unsigned i = u->first_section;
  while (i < u->nsections && strcmp(name, u->sections[i].name)) {
    i++;
  }
  if (i == u->nsections) {
    if (!a64_new_section(u, name, kind, i, 0)) {
      return 0;
    }
  } else if (flags && kind != u->sections[i].kind) {
    return 0;
  }
  kind = u->sections[i].kind;
  if (kind >= a64_tdata && !u->tls_align[kind - 3]) {
    u->tls_align[kind - 3] = 1;
  }
  return a64_subsection(u, i, number);
}

static int a64_directive(a64_unit *u, char *op, char **v, int n) {
  if (!strcmp(op, ".tlsdesccall")) {
    return !u->pass || a64_tlsdesc(u, op, v, n);
  }
  if (u->desc_stage) {
    return 0;
  }
  if (!strcmp(op, ".file")) {
    /* Numbered .file entries belong to the current unit's debug line table. */
    if (n && *v[0] == '"') {
      if (!a64_stack_closed(u)) {
        return 0;
      }
      u->file++;
      u->first_section = u->nsections;
      if (!a64_select_section(u, ".text", NULL, NULL, 0)) {
        return 0;
      }
      u->previous = UINT32_MAX;
    }
    return 1;
  }
  if (!strcmp(op, ".subsection")) {
    unsigned number;
    return a64_subnumber(u, op, n == 1 ? v[0] : NULL, &number) &&
           a64_subsection(u, u->sections[u->section].root, number);
  }
  if (!strcmp(op, ".pushsection")) {
    arm_section_frame frame = {u->section, u->previous, u->physical};
    int flags;
    const char *error = arm_section_push(&u->stack, frame, v, n, &flags);
    if (error) {
      strcpy(u->token, error);
      return 0;
    }
    unsigned number = 0;
    if (flags == 2 && !a64_subnumber(u, op, v[1], &number)) {
      return 0;
    }
    return a64_select_section(u, v[0], n > flags ? v[flags] : NULL,
                              n > flags + 1 ? v[flags + 1] : NULL, number);
  }
  if (a64_is(op, ".popsection .previous")) {
    arm_section_frame frame = {u->section, u->previous, u->physical};
    const char *error = arm_section_restore(&u->stack, op, n, &frame);
    if (error) {
      strcpy(u->token, error);
      return 0;
    }
    a64_switch(u, frame.current);
    u->previous = frame.previous;
    return 1;
  }
  /* LDR =expr materializes the value directly, so no pending pool remains. */
  if (a64_is(op, ".ltorg .pool")) {
    return !n;
  }
  if (a64_is(op, ".text .data .rodata .bss .section .tdata .tbss")) {
    if (!strcmp(op, ".section")) {
      return a64_select_section(u, v[0], n > 1 ? v[1] : NULL, n > 2 ? v[2] : NULL, 0);
    }
    unsigned number = 0;
    return (!n || a64_subnumber(u, op, n == 1 ? v[0] : NULL, &number)) &&
           a64_select_section(u, op, NULL, NULL, number);
  }
  /* Protected visibility prevents interposition outside the linked image.
   * It does not export a local label or change strong/weak resolution.
   * Unused declarations need no definition; check references at use. */
  if (a64_is(op, ".protected .weakref")) {
    int redirect = !strcmp(op, ".weakref");
    if (!n || (redirect && n != 2)) {
      return 0;
    }
    for (int i = 0; i < n; i++) {
      if (isdigit((unsigned char)v[i][0])) {
        return 0;
      }
      for (const char *p = v[i]; *p; p++) {
        if (!isalnum((unsigned char)*p) && !strchr("_.$", *p)) {
          return 0;
        }
      }
    }
    return !redirect || u->pass || a64_bind(u, v[0], a64_weak, v[1]);
  }
  if (a64_is(op, ".global .globl .weak .local")) {
    unsigned kind = !strcmp(op, ".weak") ? a64_weak
                    : !strcmp(op, ".local") ? a64_local
                                             : a64_global;
    for (int i = 0; !u->pass && i < n; i++) {
      if (!a64_bind(u, v[i], kind, NULL)) {
        return 0;
      }
    }
    return n != 0;
  }
  if (!strncmp(op, ".cfi_", 5) ||
      a64_is(op,
             ".type .size .loc .arch .cpu .ident .hidden "
             ".extern .arch_extension .end .variant_pcs .addrsig .addrsig_sym")) {
    return 1;
  }
  uint64_t k;
  if (a64_is(op, ".equ .equiv .set")) {
    if (n != 2) {
      return 0;
    }
    if (!u->pass) {
      if (a64_lookup(u, v[0])) {
        return 0;
      }
      char *alias = a64_immediate(u, v[1], &k) ? NULL : v[1];
      if (alias && !a64_offset(&alias, &k, 0)) {
        return 0;
      }
      /* GCC's .LANCHOR symbols capture the data location at this directive,
       * not the cursor at a later ADRP, pointer initializer or alias use. */
      if (alias && !strcmp(alias, ".")) {
        uint64_t at = u->bytes + k;
        if (!u->data || at > 32768 || (u->data == 1 && at < 4096)) {
          return 0;
        }
        u->labels[u->count++] = (a64_label){.name = v[0], .pc = (unsigned)at,
            .line = u->physical, .data = u->data, .file = u->file, .section = u->section,
            .alignment = u->sections[u->section].last_align};
      } else {
        u->labels[u->count++] = (a64_label){.name = v[0], .line = u->physical, .data = 2,
            .constant = k, .alias = alias, .file = u->file, .statement = u->line};
      }
    }
    return 1;
  }
  if (a64_is(op, ".comm .lcomm")) {
    uint64_t align = 1;
    if (n < 2 || n > 3 || !a64_num(v[1], &k) || k > 28672) {
      return 0;
    }
    if (n == 3) {
      if (!a64_num(v[2], &align) || !align || align > 16384 || (align & (align - 1))) {
        return 0;
      }
    } else {
      while (align < 16 && align < k) {
        align *= 2;
      }
    }
    if (!u->pass) {
      if (a64_lookup(u, v[0])) {
        return 0;
      }
      u->labels[u->count++] = (a64_label){
          .name = v[0], .line = u->physical, .data = 1, .file = u->file,
          .binding = !strcmp(op, ".comm") ? a64_common : a64_local,
          .common_size = (unsigned)k, .common_align = (unsigned)align};
    }
    return 1;
  }
  if (a64_is(op, ".align .balign .p2align")) {
    uint64_t fill = 0, limit = 16384;
    if (!n || n > 3 || !a64_num(v[0], &k) || k > 16384 ||
        (n >= 2 && *v[1] && (!a64_num(v[1], &fill) || fill > 255)) ||
        (n == 3 && (!a64_num(v[2], &limit) || limit > UINT32_MAX))) {
      return 0;
    }
    if (strcmp(op, ".balign")) {
      if (k > 14) {
        return 0;
      }
      k = 1u << k;
    }
    if (!k || (k & (k - 1))) {
      return 0;
    }
    if (u->data >= a64_tdata && k > u->tls_align[u->data - 3]) {
      u->tls_align[u->data - 3] = (unsigned)k;
    }
    /* GCC uses .p2align 5,,15 before functions. The third operand skips
     * the entire alignment when the necessary padding exceeds the limit. */
    unsigned at = u->data ? u->bytes : u->pc;
    if (!u->pass) {
      at -= a64_origin(u->data);
      a64_named_section *s = &u->sections[u->section];
      a64_named_section *root = &u->sections[s->root];
      if (k > root->align) {
        root->align = (unsigned)k;
      }
      if (s->number) {
        return a64_defer_alignment(u, at, (unsigned)k, (unsigned)limit);
      }
    }
    unsigned pad = (0u - at) & (unsigned)(k - 1);
    if (pad > limit) {
      return 1;
    }
    if (u->data) {
      if (pad > 32768 - u->bytes || (fill && u->data == a64_tbss)) {
        return 0;
      }
      if (u->pass && fill) {
        memset(u->initializers + u->bytes, (int)fill, pad);
      }
      u->bytes += pad;
    } else {
      if (fill || u->pc - a64_text_base + pad > 16777216) {
        return 0;
      }
      /* Leave a branch target for every omitted-fill NOP, including LR
       * continuations immediately before an alignment directive. */
      if (u->pass && pad) {
        a64_text_at(u, u->pc, pad);
        for (unsigned i = 0; i < pad; i += 4) {
          a64_emit(u, "\nL%u:;", u->pc + i);
        }
      }
      u->pc += pad;
    }
    return 1;
  }
  if (!u->data || !n) {
    return 0;
  }
  if (a64_is(op, ".zero .space .skip")) {
    uint64_t fill = 0;
    if (n > 2 || !a64_num(v[0], &k) || k > 32768 - u->bytes ||
        (n == 2 && (!a64_num(v[1], &fill) || fill > 255 || (fill && u->data == a64_tbss)))) {
      return 0;
    }
    if (u->pass && fill) {
      memset(u->initializers + u->bytes, (int)fill, (size_t)k);
    }
    u->bytes += k;
    return 1;
  }
  int size = a64_is(op, ".byte")                  ? 1
             : a64_is(op, ".short .hword .2byte") ? 2
             : a64_is(op, ".word .long .4byte")   ? 4
             : a64_is(op, ".quad .xword .8byte")  ? 8
                                                  : 0;
  if (!size) {
    return 0;
  }
  for (int i = 0; i < n; i++) {
    if (u->bytes + size > 32768) {
      return 0;
    }
    /* Pass two knows every symbol, including forward function pointers.
     * Keep data writes in the initializer, never in the instruction stream. */
    if (u->pass) {
      if (!a64_data_value(u, v[i], size, &k) || (u->data == a64_tbss && k)) {
        return 0;
      }
      for (int j = 0; j < size; j++, k >>= 8) {
        u->initializers[u->bytes + j] = (unsigned char)k;
      }
    }
    u->bytes += size;
  }
  return 1;
}

typedef int (*a64_reader)(a64_unit *, void *, char *, char **, int);

static int a64_line(a64_unit *u, char *s, a64_reader read, void *context) {
  s += strspn(s, " \t\r");
  char *p = s + strcspn(s, " \t\r:");
  if (*p == ':') {
    *p++ = 0;
    if (!*s) {
      return 0;
    }
    if (!u->pass) {
      if (!isdigit((unsigned char)*s) && a64_lookup(u, s)) {
        return 0;
      }
      u->labels[u->count++] = (a64_label){.name = s, .pc = u->data ? u->bytes : u->pc,
          .line = u->line, .data = u->data, .file = u->file, .section = u->section,
          .alignment = read ? 0 : u->sections[u->section].last_align};
    }
    s = p + strspn(p, " \t\r");
  }
  if (!*s) {
    return 1;
  }
  p = s + strcspn(s, " \t\r");
  if (*p) {
    *p++ = 0;
  }
  snprintf(u->token, sizeof u->token, "%.63s", s);
  if (read && *s == '.') {
    return read(u, context, s, NULL, 0);
  }
  if (a64_is(s, ".ascii .asciz .string")) {
    if (!u->data) {
      return 0;
    }
    do {
      p += strspn(p, " \t\r");
      if (*p != '"') {
        return 0;
      }
      p++;
      while (*p && *p != '"') {
        unsigned c = (unsigned char)*p++;
        if (c == '\\') {
          if (!*p) {
            return 0;
          }
          if (*p >= '0' && *p <= '7') {
            c = 0;
            for (int j = 0; j < 3 && *p >= '0' && *p <= '7'; j++) {
              c = 8 * c + (*p++ - '0');
            }
          } else {
            const char *esc = "nrtbfv\\\"";
            const char *at = strchr(esc, *p++);
            if (!at) {
              return 0;
            }
            c = "\n\r\t\b\f\v\\\""[at - esc];
          }
        }
        if (u->bytes >= 32768 || c > 255 || (u->data == a64_tbss && c)) {
          return 0;
        }
        if (u->pass) {
          u->initializers[u->bytes] = (unsigned char)c;
        }
        u->bytes++;
      }
      if (*p != '"') {
        return 0;
      }
      p++;
      if (strcmp(s, ".ascii") && ++u->bytes > 32768) {
        return 0;
      }
      p += strspn(p, " \t\r");
      if (!*p) {
        return 1;
      }
    } while (*p++ == ',');
    return 0;
  }
  char *v[64] = {"", "", "", "", "", ""};
  int n = 0;
  char *q = p;
  while (*p) {
    if (isspace((unsigned char)*p)) {
      p++;
      continue;
    }
    if (!n) {
      v[n++] = q;
    }
    if (*p == ',') {
      if (n == 64 || (v[n - 1] == q &&
                      !(n == 2 && a64_is(s, ".align .balign .p2align")))) {
        return 0;
      }
      *q++ = 0;
      v[n++] = q;
      p++;
    } else {
      *q++ = *p++;
    }
  }
  *q = 0;
  if (n && !*v[n - 1]) {
    return 0;
  }
  if (*s == '.') {
    return a64_directive(u, s, v, n);
  }
  if (u->data || n > 6) {
    return 0;
  }
  /* Fold the mnemonic only. Operands may name case-sensitive symbols. */
  for (char *c = s; *c; ++c) {
    *c = (char)tolower((unsigned char)*c);
  }
  if (read) {
    if (!read(u, context, s, v, n)) {
      return 0;
    }
  } else if (!u->pass) {
    u->exclusive |= a64_exclusive(s);
  } else {
    a64_text_at(u, u->pc, 4);
    a64_emit(u, "\nL%u:r32=0;", u->pc);
    if (!a64_ins(u, s, v, n)) {
      return 0;
    }
  }
  u->pc += 4;
  return !u->failed;
}

static int a64_scan(a64_unit *u, const char *source, size_t length, char *text,
                    a64_reader read, void *context) {
  u->line = 0;
  u->physical = 1;
  u->file = 0;
  u->section = UINT32_MAX;
  u->first_section = u->nsections = 0;
  if (!read && !a64_select_section(u, ".text", NULL, NULL, 0)) {
    return 0;
  }
  u->data = 0;
  u->bytes = 4096;
  u->pc = a64_text_base;
  char *start = text + u->pass * (length + 1), *q = start;
  int comment = 0, quoted = 0, escaped = 0;
  for (size_t i = 0; i <= length; i++) {
    char c = i == length ? '\n' : source[i];
    if (c == '\n') {
      comment = 0;
    }
    if (comment) {
      continue;
    }
    if (quoted) {
      if (c == '\n') {
        return 0;
      }
      if (!escaped && c == '"') {
        quoted = 0;
      }
      escaped = !escaped && c == '\\';
      *q++ = c;
      continue;
    }
    if (c == '"') {
      quoted = 1;
    }
    if (c == '/' && i + 1 < length && source[i + 1] == '/') {
      comment = 1;
      continue;
    }
    if (c == '\n' || c == ';') {
      *q++ = 0;
      u->line++;
      if (!a64_line(u, start, read, context)) {
        return 0;
      }
      if (c == '\n' && i < length) {
        u->physical++;
      }
      start = q;
    } else {
      *q++ = c;
    }
  }
  return 1;
}

ZIRAN_ASM_API int ziran_asm_lower_aarch64(const char *source, size_t length,
                                          char **program, char *error,
                                          size_t capacity) {
  a64_unit state = {0}, *u = &state;
  int ok = 0;
  char *text = NULL;
  if (program) {
    *program = NULL;
  }
  if (error && capacity) {
    *error = 0;
  }
  if (!source || !program || !length || length > 4194304 || memchr(source, 0, length)) {
    goto done;
  }
  text = malloc(2 * (length + 1));
  u->labels = calloc(length / 2 + 1, sizeof(a64_label));
  u->initializers = calloc(32768, 1);
  if (!text || !u->labels || !u->initializers) {
    goto done;
  }
#ifdef ZIRAN_ASM_ARM64_VECTOR
  a64_vector_prelude(u);
#endif
  a64_emit(
      u, "#include <stdlib.h>\n#include <stdio.h>\nint main(void){static unsigned char "
         "m[65536];unsigned long long a,b,t,lo,p,q;unsigned N=0,Z=0,C=0,V=0,i;\n");
  for (int i = 0; i <= 32; i++) {
    a64_emit(u, "unsigned long long r%d=%d;", i, i == 31 ? 65536 : 0);
  }
#ifdef ZIRAN_ASM_ARM64_VECTOR
  a64_vector_locals(u);
#endif
  for (u->pass = 0; u->pass < 2; u->pass++) {
    if (u->pass) {
      if (!a64_layout_sections(u) || !a64_link(u) || !a64_commons(u) || !a64_resolve_aliases(u) ||
          !a64_tls_layout(u)) {
        goto done;
      }
      for (unsigned i = 0; i < u->nsections; i++) {
        a64_named_section *s = &u->sections[i];
        s->pos = s->base + (s->kind >= a64_tdata ? u->cursor[s->kind - 3] : 0);
      }
      /* An exported entry wins over local labels with the same spelling. */
      u->file = UINT32_MAX;
      a64_label *entry = a64_lookup(u, "main");
      if (!entry) {
        entry = a64_lookup(u, "_start");
      }
      if (entry && !entry->data) {
        u->entry = entry->pc;
      }
      u->text_end = u->pc;
      u->targets = calloc((u->text_end - a64_text_base) / 4 + 1, 1);
      if (!u->targets) {
        goto done;
      }
      u->got_base = u->got_end = (u->data_end + 7) & ~7u;
      a64_emit(u, "unsigned long long a64_tp=%u;", u->tp);
      if (u->exclusive) {
        a64_emit(u, ARM_MONITOR_DECL "unsigned a64_pair=0;");
      }
      a64_emit(u, "goto init;");
    }
    if (!a64_scan(u, source, length, text, NULL, NULL)) {
      goto done;
    }
    if (u->desc_stage || !a64_stack_closed(u)) {
      goto done;
    }
    a64_save_position(u);
  }
  u->pc = u->text_end;
  if (u->pc == a64_text_base || u->entry >= u->pc) {
    goto done;
  }
  for (unsigned i = 0; i < u->nsections; i++) {
    a64_named_section *s = &u->sections[i];
    if (!s->kind && s->pad) {
      a64_text_at(u, s->base - s->pad, s->pad);
      for (unsigned pc = s->base - s->pad; pc < s->base; pc += 4) {
        a64_emit(u, "\nL%u:;", pc);
      }
    }
  }
  a64_text_at(u, u->pc, 0);
  a64_emit(u, "\nL%u:abort();dispatch:if(!a)return (int)(r0&255);", u->pc);
  for (unsigned i = a64_text_base; i < u->pc; i += 4) {
    if (u->indirect || u->targets[(i - a64_text_base) / 4]) {
      a64_emit(u, "if(a==%u)goto L%u;", i, i);
    }
  }
  a64_import_calls(u);
  a64_emit(u, "abort();init:;");
  for (unsigned i = 4096; i < u->data_end; i++) {
    if (u->initializers[i]) {
      a64_emit(u, "m[%u]=%u;", i, (unsigned)u->initializers[i]);
    }
  }
  for (unsigned i = 0; i < u->count + a64_nimports; i++) {
    a64_label *l = i < u->count ? u->labels + i : u->imports + (i - u->count);
    if (l->got) {
      a64_emit(u, "for(i=0;i<8;i++)m[%u+i]=(unsigned char)(%uULL>>(8*i));", l->got,
               l->pc - (l->data >= a64_tdata ? u->tp : 0));
    }
  }
  a64_emit(u, "goto L%u;}\n", u->entry ? u->entry : a64_text_base);
  if (!u->failed) {
    *program = u->out;
    ok = 1;
  }
done:
  if (!ok) {
    free(u->out);
    if (error && capacity) {
      snprintf(error, capacity,
               "AArch64 line %u: %s %.63s", u->physical,
               u->reason ? u->reason : "invalid or unsupported statement", u->token);
    }
  }
  free(text);
  free(u->bindings);
  free(u->sections);
  free(u->alignments);
  free(u->stack.frames);
  free(u->labels);
  free(u->targets);
  free(u->initializers);
  return ok;
}
