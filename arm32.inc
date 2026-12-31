#ifndef A32_LOWER_INCLUDED
#define A32_LOWER_INCLUDED
/* Like portable.inc, emit typed C and direct jumps. ARM needs its own parser:
 * predication, shifter carry and the link register have no x86 equivalent.
 * Only compiler-owned names and parsed numbers enter generated source. */
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "arm_sections.inc"

typedef struct {
  const char *name;
  int code, tls, limit;
  unsigned align, root, number, next, base, end;
} a32_section;

typedef struct {
  char *label, *op, *arg[20];
  int count, line, close, write, thumb, atomic;
  int file, binding, tls, rank;
  unsigned section, fragment;
  int table_owner, table_target, alias, redirect;
  unsigned address, pc, common_size, common_align, got_slot;
} a32_line;

typedef struct {
  const char *name, *weak_target;
  int file, kind;
} a32_binding;

typedef struct {
  a32_binding *bindings;
  int nbindings, binding_cap;
  a32_line *lines;
  a32_section *sections;
  arm_section_stack stack;
  int *order;
  int count, index, entry, it[4], left;
  uint64_t externals;
  unsigned tp, tls_align, got_base;
  int exclusive;
  char *out;
  size_t size, cap;
} a32_state;

static int a32_emit(a32_state *s, const char *fmt, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  if (n < 0 || (size_t)n >= sizeof buf || s->size + n >= 16777216) {
    return 0;
  }
  if (s->size + n >= s->cap) {
    size_t cap = (s->size + n + 1) * 2;
    char *p = realloc(s->out, cap);
    if (!p) {
      return 0;
    }
    s->out = p;
    s->cap = cap;
  }
  memcpy(s->out + s->size, buf, n + 1);
  s->size += n;
  return 1;
}

static int a32_reg(const char *p) {
  static const char *const names[] = {
      "r0",  "r1",  "r2",  "r3",  "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11",
      "r12", "r13", "r14", "r15", "sb", "sl", "fp", "ip", "sp", "lr", "pc"};
  for (int i = 0; i < 23; i++) {
    if (!strcmp(p, names[i])) {
      return i < 16 ? i : i - 7;
    }
  }
  return -1;
}

static int a32_number(const char *p, unsigned *v) {
  char *end;
  if (*p == '#' || *p == '=') {
    p++;
  }
  long long n = strtoll(p, &end, 0);
  if (end == p || *end || n < -2147483648LL || n > 4294967295LL) {
    return 0;
  }
  *v = (unsigned)n;
  return 1;
}

static char *a32_skip(char *p) {
  while (isspace((unsigned char)*p)) {
    p++;
  }
  return p;
}

/* A single bracketed address with no writeback or post-index. Check the
 * separators before the general tokenizer discards them. */
static int a32_address_syntax(char *p) {
  p = a32_skip(p);
  if (*p != '[') {
    return 0;
  }
  int fields = 0;
  do {
    if (++fields > 3) {
      return 0;
    }
    p = a32_skip(p + 1);
    size_t n = strcspn(p, ",[]{}! \t\r");
    if (!n) {
      return 0;
    }
    p = a32_skip(p + n);
  } while (*p == ',');
  if (fields == 3 && *p == '#') {
    p = a32_skip(p + strcspn(p, ",[]{}! \t\r"));
  }
  return *p == ']' && !*a32_skip(p + 1);
}

/* EHABI .vsave describes a contiguous block of saved double registers.
 * It does not itself change SP or lay out bytes in a literal pool. */
static int a32_saved_regs(char *p) {
  if (*p++ != '{') {
    return 0;
  }
  int previous = -1, range = 0;
  for (;;) {
    p = a32_skip(p);
    if ((*p != 'd' && *p != 'D') || !isdigit((unsigned char)p[1])) {
      return 0;
    }
    long reg = strtol(p + 1, &p, 10);
    if (reg > 31 ||
        (previous >= 0 && (range ? reg <= previous : reg != previous + 1))) {
      return 0;
    }
    previous = (int)reg;
    p = a32_skip(p);
    if (*p == '}') {
      return !*a32_skip(p + 1);
    }
    if (*p != ',' && (*p != '-' || range)) {
      return 0;
    }
    range = *p++ == '-';
  }
}

static int a32_parse(a32_state *s, char *src) {
  int line = 1, thumb = 0;
  while (*src) {
    char *p = src;
    while (*src && *src != ';' && *src != '\n' && *src != '@' &&
           strncmp(src, "//", 2)) {
      if (*src == '"') {
        src++;
        while (*src && *src != '"' && *src != '\n') {
          if (*src == '\\' && src[1]) {
            src++;
          }
          src++;
        }
        if (*src != '"') {
          return 0;
        }
      }
      src++;
    }
    char c = *src;
    if (c) {
      *src++ = 0;
    }
    if (c == '@' || c == '/') {
      while (*src && *src != '\n') {
        src++;
      }
    }
    p = a32_skip(p);
    int here = line;
    line += c == '\n';
    if (!*p || *p == '#') {
      continue;
    }
    if (s->count >= 16384) {
      return 0;
    }
    a32_line *l = &s->lines[s->count++];
    l->line = here;
    l->thumb = thumb;
    char *q = p + strcspn(p, ": \t\r");
    if (*q == ':') {
      *q = 0;
      l->label = p;
      p = a32_skip(q + 1);
      if (!*p) {
        continue;
      }
    }
    l->op = p;
    while (*p && !isspace((unsigned char)*p)) {
      *p = (char)tolower((unsigned char)*p);
      p++;
    }
    if (*p) {
      *p++ = 0;
    }
    if (!strcmp(l->op, ".thumb") || !strcmp(l->op, ".thumb_func")) {
      thumb = 1;
    }
    if (!strcmp(l->op, ".arm")) {
      thumb = 0;
    }
    if (!strcmp(l->op, ".code")) {
      thumb = !strncmp(a32_skip(p), "16", 2);
    }
    if (!strcmp(l->op, ".vsave")) {
      if (!a32_saved_regs(a32_skip(p))) {
        return 0;
      }
      continue;
    }
    /* Preserve GNU TLS pool arithmetic as a single relocation operand. */
    if (!strcmp(l->op, ".word") || !strcmp(l->op, ".long") ||
        !strcmp(l->op, ".4byte")) {
      char *close = strchr(p, ')');
      char *suffix = close ? a32_skip(close + 1) : NULL;
      if (suffix && *suffix == '+' && *a32_skip(suffix + 1) == '(' && !strchr(p, ',')) {
        l->arg[l->count++] = a32_skip(p);
        continue;
      }
    }
    if (!strcmp(l->op, ".ascii") || !strcmp(l->op, ".asciz") ||
        !strcmp(l->op, ".string")) {
      l->arg[l->count++] = a32_skip(p);
      continue;
    }
    /* Preserve list punctuation, lane indices and base writeback. VFP lists
     * can also exceed the generic operand array (up to 32 S registers). */
    if (!strncmp(l->op, "vpush", 5) || !strncmp(l->op, "vpop", 4) ||
        !strncmp(l->op, "vtbl", 4) || !strncmp(l->op, "vtbx", 4) ||
        ((!strncmp(l->op, "vld", 3) || !strncmp(l->op, "vst", 3)) &&
         (l->op[3] == 'm' || (l->op[3] >= '1' && l->op[3] <= '4')))) {
      l->arg[l->count++] = a32_skip(p);
      continue;
    }
    if (!strncmp(l->op, "ldrex", 5) || !strncmp(l->op, "strex", 5) ||
        !strncmp(l->op, "clrex", 5) || !strncmp(l->op, "dmb", 3) ||
        !strncmp(l->op, "dsb", 3) || !strncmp(l->op, "isb", 3)) {
      l->arg[0] = a32_skip(p);
      l->atomic = 1;
      s->exclusive = 1;
      continue;
    }
    if ((!strncmp(l->op, "pld", 3) || !strncmp(l->op, "pli", 3) ||
         !strncmp(l->op, "tbb", 3) || !strncmp(l->op, "tbh", 3)) &&
        !a32_address_syntax(p)) {
      return 0;
    }
    /* Preserve a missing fill operand in .p2align N,,max_skip. */
    if (!strcmp(l->op, ".align") || !strcmp(l->op, ".p2align") ||
        !strcmp(l->op, ".balign")) {
      char *comma = strchr(p, ',');
      if (comma && *a32_skip(comma + 1) == ',') {
        *comma = 0;
        char *boundary = a32_skip(p);
        char *end = boundary + strcspn(boundary, " \t\r");
        if (*a32_skip(end)) {
          return 0;
        }
        *end = 0;
        l->arg[l->count++] = boundary;
        l->arg[l->count++] = "0";
        p = a32_skip(comma + 1) + 1;
      }
    }
    int brackets = 0, braces = 0;
    while (*(p = a32_skip(p))) {
      if (strchr(",[]{}!", *p)) {
        if (*p == '[') {
          brackets++;
        }
        if (*p == ']') {
          brackets--;
        }
        if (*p == '{') {
          braces++;
        }
        if (*p == '}') {
          braces--;
        }
        if (brackets < 0 || braces < 0) {
          return 0;
        }
        if (*p == ']') {
          l->close = l->count;
        }
        if (*p == '!') {
          l->write = 1;
        }
        p++;
        continue;
      }
      if (l->count == 20) {
        return 0;
      }
      l->arg[l->count++] = p;
      p += strcspn(p, " \t\r,[]{}!");
      if (*p) {
        if (*p == '[') {
          brackets++;
        }
        if (*p == ']') {
          brackets--;
        }
        if (*p == '{') {
          braces++;
        }
        if (*p == '}') {
          braces--;
        }
        if (brackets < 0 || braces < 0) {
          return 0;
        }
        if (*p == ']') {
          l->close = l->count;
        }
        if (*p == '!') {
          l->write = 1;
        }
        *p++ = 0;
      }
    }
    if (brackets || braces) {
      return 0;
    }
  }
  return s->count > 0;
}

static const char *const a32_cc[] = {"z",    "!z",   "c",        "!c",      "n",
                                     "!n",   "v",    "!v",       "c&&!z",   "!c||z",
                                     "n==v", "n!=v", "!z&&n==v", "z||n!=v", "1"};

static int a32_condition(const char *p) {
  static const char *const names[] = {"eq", "ne", "cs", "cc", "mi", "pl",
                                      "vs", "vc", "hi", "ls", "ge", "lt",
                                      "gt", "le", "al", "hs", "lo"};
  for (int i = 0; i < 17; i++) {
    if (!strcmp(p, names[i])) {
      return i < 15 ? i : i - 13;
    }
  }
  return -1;
}

static int a32_in(const char *list, const char *op) {
  size_t len = strlen(op);
  while (*list) {
    size_t n = strcspn(list, " ");
    if (n == len && !memcmp(list, op, n)) {
      return 1;
    }
    list += n;
    if (*list) {
      list++;
    }
  }
  return 0;
}

#include "arm32_units.inc"

#define A32_OUT(...)                                                                   \
  do {                                                                                 \
    if (!a32_emit(s, __VA_ARGS__))                                                     \
      return 0;                                                                        \
  } while (0)

#include "arm32_tls.inc"
#include "arm32_sections.inc"

/* Allocate external addresses above all code labels and below saved links.
 * The caller resolves local definitions before consulting this list. */
enum {
  A32_PUTCHAR,
  A32_GETCHAR,
  A32_IDIV,
  A32_UIDIV,
  A32_IDIVMOD,
  A32_UIDIVMOD,
  A32_LLSL,
  A32_LLSR,
  A32_LASR,
  A32_LDIVMOD,
  A32_ULDIVMOD,
  A32_MEMCPY,
  A32_MEMMOVE,
  A32_MEMSET,
  A32_EABI_COPY,
  A32_EABI_COPY4,
  A32_EABI_COPY8,
  A32_EABI_MOVE,
  A32_EABI_MOVE4,
  A32_EABI_MOVE8,
  A32_EABI_SET,
  A32_EABI_SET4,
  A32_EABI_SET8,
  A32_EABI_CLEAR,
  A32_EABI_CLEAR4,
  A32_EABI_CLEAR8,
  A32_MEMCMP,
  A32_BCMP,
  A32_MEMCHR,
  A32_READ_TP,
  A32_TLS_GET_ADDR,
  A32_COPY_CHK,
  A32_MOVE_CHK,
  A32_SET_CHK
};

static unsigned a32_external(a32_state *s, const char *name) {
  name = a32_reference(s, name);
  if (a32_binding_kind(s, name, s->lines[s->index].file) == A32_LOCAL) {
    return 0;
  }
  static const char *const names[] = {
      "putchar",         "getchar",          "__aeabi_idiv",     "__aeabi_uidiv",
      "__aeabi_idivmod", "__aeabi_uidivmod", "__aeabi_llsl",     "__aeabi_llsr",
      "__aeabi_lasr",    "__aeabi_ldivmod",  "__aeabi_uldivmod", "memcpy",
      "memmove",         "memset",           "__aeabi_memcpy",   "__aeabi_memcpy4",
      "__aeabi_memcpy8", "__aeabi_memmove",  "__aeabi_memmove4", "__aeabi_memmove8",
      "__aeabi_memset",  "__aeabi_memset4",  "__aeabi_memset8",  "__aeabi_memclr",
      "__aeabi_memclr4", "__aeabi_memclr8",  "memcmp",           "bcmp",
      "memchr",          "__aeabi_read_tp",  "__tls_get_addr",   "__memcpy_chk",
      "__memmove_chk",   "__memset_chk"};
  for (unsigned i = 0; i < sizeof names / sizeof *names; i++) {
    if (!strcmp(name, names[i])) {
      s->externals |= UINT64_C(1) << i;
      return 131072 + 4 * i;
    }
  }
  return 0;
}

static int a32_resolve_alias(a32_state *s, int index, int depth);

/* Clang may merge records and express an interior pointer as (base+N)+M.
 * Resolve these only after data layout. Keep addends out of code IDs and
 * external dispatch keys, and reject cycles in chains of .set aliases. */
static int a32_data_address(a32_state *s, const char *expr, unsigned *value,
                            int depth) {
  char label[256];
  int parens = 0;
  while (*expr == '(') {
    parens++;
    expr++;
  }
  size_t n = strcspn(expr, "()+-");
  if (!n || n >= sizeof label || depth > 32) {
    return 0;
  }
  memcpy(label, expr, n);
  label[n] = 0;
  int i = a32_lookup(s, label);
  if (i < 0) {
    return 0;
  }
  a32_line *base = s->lines + i;
  if (base->alias && !a32_resolve_alias(s, i, depth + 1)) {
    return 0;
  }
  if (base->tls || base->address >= 65536) {
    return 0;
  }
  long long result = base->address;
  expr += n;
  while (*expr) {
    if (*expr == ')' && parens) {
      parens--;
      expr++;
      continue;
    }
    if ((*expr != '+' && *expr != '-') || !isdigit((unsigned char)expr[1])) {
      return 0;
    }
    char *end;
    long long delta = strtoll(expr, &end, 0);
    if (delta < -65536 || delta > 65536) {
      return 0;
    }
    result += delta;
    expr = end;
  }
  if (parens || result < 0 || result > 65536) {
    return 0;
  }
  *value = (unsigned)result;
  return 1;
}

/* Bind an alias in its defining object, even when first encountered through
 * another unit's relocation. Direct calls need the terminal instruction label
 * as well as the address (including the Thumb bit) used by function pointers. */
static int a32_resolve_alias(a32_state *s, int index, int depth) {
  a32_line *l = s->lines + index;
  if (!l->alias) {
    return 1;
  }
  if (l->alias < 0 || depth > 32) {
    return 0;
  }
  int saved = s->index;
  s->index = index;
  l->alias = -1;
  int i = a32_lookup(s, l->arg[1]);
  if (i >= 0) {
    if (!a32_resolve_alias(s, i, depth + 1)) {
      return 0;
    }
    a32_line *target = s->lines + i;
    l->address = target->address;
    l->tls = target->tls;
    l->redirect = target->redirect ? target->redirect : i + 1;
  } else if (!a32_data_address(s, l->arg[1], &l->address, depth)) {
    return 0;
  }
  if (!strcmp(l->op, ".thumb_set") &&
      (!l->redirect || !(l->address & 1) || l->address < 65536)) {
    return 0;
  }
  l->alias = 0;
  s->index = saved;
  return 1;
}

/* Code pointers occupy a disjoint range from data and saved continuations. */
static int a32_constant(a32_state *s, const char *p, unsigned *v) {
  if (a32_number(p, v)) {
    return 1;
  }
  if (*p == '#' || *p == '=') {
    p++;
  }
  int low = !strncmp(p, ":lower16:", 9), high = !strncmp(p, ":upper16:", 9);
  if (low || high) {
    p += 9;
  }
  int i = a32_lookup(s, p);
  if (i < 0) {
    *v = a32_external(s, p);
    if (!*v && a32_binding_kind(s, p, s->lines[s->index].file) != A32_WEAK &&
        !a32_data_address(s, p, v, 0)) {
      return 0;
    }
  } else {
    if (s->lines[i].tls) {
      return 0;
    }
    *v = s->lines[i].address;
  }
  if (low) {
    *v &= 65535;
  }
  if (high) {
    *v >>= 16;
  }
  return 1;
}

static int a32_value(a32_state *s, const char *dst, const char *p) {
  int r = a32_reg(p);
  unsigned k;
  if (r == 15 && s->lines[s->index].pc) {
    return a32_emit(s, "%s=%uu;", dst, s->lines[s->index].pc);
  }
  if (r >= 0 && r < 15) {
    return a32_emit(s, "%s=r%d;", dst, r);
  }
  if (!a32_constant(s, p, &k)) {
    return 0;
  }
  return a32_emit(s, "%s=%uu;", dst, k);
}

/* Shift one bit at a time to cover counts 0, 32 and >32 without C overshifts. */
static int a32_shift(a32_state *s, const char *op, char **a, int count) {
  if (!strcmp(op, "rrx")) {
    if (count) {
      return 0;
    }
    A32_OUT("h=y&1;y=(y>>1)|(c<<31);");
    return 1;
  }
  if (count != 1 || !a32_value(s, "k", a[0])) {
    return 0;
  }
  A32_OUT("k&=255;while(k){");
  if (!strcmp(op, "lsl") || !strcmp(op, "asl")) {
    A32_OUT("h=y>>31;y=(y<<1)&4294967295u;");
  } else if (!strcmp(op, "lsr")) {
    A32_OUT("h=y&1;y>>=1;");
  } else if (!strcmp(op, "asr")) {
    A32_OUT("h=y&1;y=(y>>1)|(y&2147483648u);");
  } else if (!strcmp(op, "ror")) {
    A32_OUT("h=y&1;y=(y>>1)|(h<<31);");
  } else {
    return 0;
  }
  A32_OUT("k--;}");
  return 1;
}

static int a32_operand(a32_state *s, char **a, int count) {
  if (count < 1 || !a32_value(s, "y", a[0])) {
    return 0;
  }
  if (count > 1) {
    return a32_shift(s, a[1], a + 2, count - 2);
  }
  /* Unrotated immediates and Thumb byte replication preserve carry. */
  unsigned k;
  if (a32_number(a[0], &k) && k > 255) {
    unsigned byte = k & 255;
    if (!s->lines[s->index].thumb ||
        !(k == byte * 0x01010101u || k == byte * 0x00010001u ||
          k == ((k >> 8) & 255) * 0x01000100u)) {
      A32_OUT("h=y>>31;");
    }
  }
  return 1;
}

/* A32 Operand2 may spell out imm8 and its even rotation. Keep the encoding
 * distinction: #4,#2 and #1 yield the same value but different carry rules.
 * h is shifter carry, separate from the incoming c used by ADC and SBC. */
static int a32_alu_operand(a32_state *s, const char *op, char **a, int count) {
  if (count < 2 || a32_reg(a[0]) >= 0) {
    return a32_operand(s, a, count);
  }
  unsigned byte, rotate;
  if (count != 2 || s->lines[s->index].thumb ||
      !a32_in("mov mvn and eor sub rsb add adc sbc rsc tst teq cmp cmn orr bic", op) ||
      *a[0] == '=' || *a[1] == '=' || !a32_number(a[0], &byte) || byte > 255 ||
      !a32_number(a[1], &rotate) || rotate > 30 || (rotate & 1)) {
    return 0;
  }
  if (rotate) {
    byte = (byte >> rotate) | (byte << (32 - rotate));
    A32_OUT("h=%u;", byte >> 31);
  }
  A32_OUT("y=%uu;", byte);
  return 1;
}

static int a32_alu(a32_state *s, char *op, char **a, int count, int flags) {
  int cmp = a32_in("cmp cmn tst teq", op), d = cmp ? 0 : a32_reg(a[0]);
  /* A32 non-flag-setting ADD/SUB to PC interwork like BX. The S forms
   * are exception returns, which require privileged state. */
  if (d < 0 || count < 2 ||
      (d == 15 &&
       (flags || s->lines[s->index].thumb || count < 3 || !a32_in("add sub", op)))) {
    return 0;
  }
  A32_OUT("h=c;");
  if (a32_in("lsl lsr asr asl ror rrx", op)) {
    int i = count == 2 && strcmp(op, "rrx") ? 0 : 1;
    if (!a32_value(s, "y", a[i]) || !a32_shift(s, op, a + i + 1, count - i - 1)) {
      return 0;
    }
    A32_OUT("t=y;");
  } else if (a32_in("mov movw movt mvn neg", op)) {
    if (!a32_alu_operand(s, op, a + 1, count - 1)) {
      return 0;
    }
    if (!strcmp(op, "movt")) {
      A32_OUT("t=(r%d&65535)|(y<<16);", d);
    } else if (!strcmp(op, "neg")) {
      A32_OUT("x=0;");
      op = "sub";
    } else {
      A32_OUT("t=%sy;", !strcmp(op, "mvn") ? "~" : "");
    }
  } else {
    int i = cmp || count == 2 ? 0 : 1;
    if (!a32_value(s, "x", a[i]) || !a32_alu_operand(s, op, a + i + 1, count - i - 1)) {
      return 0;
    }
    if (a32_in("and tst", op)) {
      A32_OUT("t=x&y;");
    } else if (a32_in("eor teq", op)) {
      A32_OUT("t=x^y;");
    } else if (!strcmp(op, "orr")) {
      A32_OUT("t=x|y;");
    } else if (!strcmp(op, "bic")) {
      A32_OUT("t=x&~y;");
    } else if (!strcmp(op, "orn")) {
      A32_OUT("t=x|~y;");
    } else if (!strcmp(op, "mul")) {
      A32_OUT("t=x*y;");
    } else if (!a32_in("add adc sub sbc rsb rsc cmp cmn addw subw", op)) {
      return 0;
    }
  }
  if (a32_in("add adc sub sbc rsb rsc cmp cmn addw subw", op)) {
    int sub = a32_in("sub sbc rsb rsc cmp subw", op);
    if (a32_in("rsb rsc", op)) {
      A32_OUT("t=x;x=y;y=t;");
    }
    if (sub) {
      A32_OUT("y^=4294967295u;");
    }
    A32_OUT("t=x+y+%s;", a32_in("adc sbc rsc", op) ? "c" : sub ? "1" : "0");
    if (flags || cmp) {
      A32_OUT("h=t>>32;v=((~(x^y)&(x^t))>>31)&1;");
    }
  }
  A32_OUT("t&=4294967295u;");
  if (flags || cmp) {
    A32_OUT("n=t>>31;z=t==0;c=h;");
  }
  if (d == 15) {
    A32_OUT("r15=t;goto dispatch;");
  } else if (!cmp) {
    A32_OUT("r%d=t;", d);
  }
  return 1;
}

#include "arm_exclusive.inc"

static int a32_store_range(a32_state *s, int bytes) {
  return !s->exclusive || a32_emit(s, ARM_MONITOR_INVALIDATE("addr", "%d"), bytes);
}

static int a32_transfer(a32_state *s, int load, int r, int width, int sign) {
  A32_OUT("if(addr>%d)abort();", 65536 - width);
  if (load) {
    A32_OUT("t=0;");
  } else if (!a32_store_range(s, width)) {
    return 0;
  }
  for (int i = 0; i < width; i++) {
    if (load) {
      A32_OUT("t|=(unsigned long long)mem[addr+%d]<<%d;", i, i * 8);
    } else {
      A32_OUT("mem[addr+%d]=(r%d>>%d)&255;", i, r, i * 8);
    }
  }
  if (sign) {
    A32_OUT("if(t&%uu)t|=%uu;", 1u << (width * 8 - 1), ~0u << (width * 8));
  }
  if (load) {
    A32_OUT("r%d=t;", r);
  }
  return 1;
}

/* Preload hints have no architectural register, flag or memory effect.
 * In particular they must not issue a checked load for an unmapped address. */
static int a32_preload(const a32_line *l) {
  char *const *a = l->arg;
  int base = a32_reg(a[0]);
  if (base < 0 || (base == 15 && !strcmp(l->op, "pldw"))) {
    return 0;
  }
  if (l->count == 1) {
    return 1;
  }
  unsigned n;
  if (*a[1] == '#') {
    return l->count == 2 && a32_number(a[1], &n) &&
           (n <= 4095 || 0u - n <= (l->thumb && base != 15 ? 255u : 4095u));
  }
  int neg = *a[1] == '-';
  int index = a32_reg(a[1] + neg);
  if (index < 0 || index == 15 || (l->thumb && (neg || index == 13 || base == 15))) {
    return 0;
  }
  if (l->count == 2) {
    return 1;
  }
  if (l->count == 3) {
    return !l->thumb && !strcmp(a[2], "rrx");
  }
  if (l->count != 4 || *a[3] != '#' || !a32_number(a[3], &n)) {
    return 0;
  }
  if (!strcmp(a[2], "lsl")) {
    return n <= (l->thumb ? 3u : 31u);
  }
  return !l->thumb && n &&
         ((a32_in("lsr asr", a[2]) && n <= 32) || (!strcmp(a[2], "ror") && n <= 31));
}

static int a32_memory(a32_state *s, char *op, char **a, int count) {
  a32_line *l = s->lines + s->index;
  int load = *op == 'l', d = a32_reg(a[0]);
  if (count < 2 || d < 0) {
    return 0;
  }
  int width = strchr(op, 'b') ? 1 : strchr(op, 'h') ? 2 : 4;
  if (!l->close) {
    int literal = *a[1] == '=';
    if (!load || count != 2) {
      return 0;
    }
    if (literal) {
      if (!a32_value(s, "t", a[1])) {
        return 0;
      }
      A32_OUT("r%d=t;", d);
    } else {
      /* GCC addresses successive literal words as .Lpool+4, .Lpool+8. */
      unsigned address;
      if (!a32_data_address(s, a[1], &address, 0) || address > 65536u - width) {
        return 0;
      }
      A32_OUT("addr=%u;", address);
      if (!a32_transfer(s, 1, d, width, width < 4 && op[3] == 's')) {
        return 0;
      }
    }
    if (d == 15) {
      A32_OUT("goto dispatch;");
    }
    return 1;
  }
  int pair = a32_in("ldrd strd", op), second = -1;
  if (pair) {
    second = a32_reg(a[1]);
    if (second < 0 || second >= 15 || count < 3) {
      return 0;
    }
    a++;
    count--;
  }
  int base = a32_reg(a[1]), post = count + pair > l->close;
  if (base < 0 || l->close < 2 ||
      (base == 15 && (!load || post || l->write || !l->pc))) {
    return 0;
  }
  if (!a32_value(s, "x", a[1])) {
    return 0;
  }
  A32_OUT("y=0;");
  int negative = count > 2 && a[2][0] == '-';
  if (negative) {
    a[2]++;
  }
  if (count > 2 && !a32_operand(s, a + 2, count - 2)) {
    return 0;
  }
  A32_OUT("k=(x%sy)&4294967295u;addr=%s;", negative ? "-" : "+", post ? "x" : "k");
  if (!a32_transfer(s, load, d, width, load && width < 4 && op[3] == 's')) {
    return 0;
  }
  if (pair) {
    A32_OUT("addr+=4;");
    if (!a32_transfer(s, load, second, 4, 0)) {
      return 0;
    }
  }
  if (post || l->write) {
    A32_OUT("r%d=k;", base);
  }
  if (d == 15 && load) {
    A32_OUT("goto dispatch;");
  }
  return 1;
}

static int a32_multi(a32_state *s, char *op, char **a, int count) {
  int stack = *op == 'p', load = !strcmp(op, "pop") || *op == 'l',
      base = stack ? 13 : a32_reg(a[0]),
      down = a32_in("push stmfd stmdb ldmdb stmda ldmda", op),
      offset = a32_in("stmib ldmib stmda ldmda", op) ? 4 : 0;
  if (offset && s->lines[s->index].thumb) {
    return 0;
  }
  if (base < 0 || base >= 15) {
    return 0;
  }
  unsigned mask = 0;
  int bytes = 0;
  for (int i = !stack; i < count; i++) {
    char *end = strchr(a[i], '-');
    if (end) {
      *end++ = 0;
    }
    int r = a32_reg(a[i]), last = end ? a32_reg(end) : r;
    if (r < 0 || last < r) {
      return 0;
    }
    for (; r <= last; r++) {
      if (mask & (1u << r)) {
        return 0;
      }
      mask |= 1u << r;
      bytes += 4;
    }
  }
  if (!mask) {
    return 0;
  }
  /* Transfer registers in ascending address order. IB and DA start one
   * word above the IA and DB ranges, with identical base writeback. */
  A32_OUT("addr=r%d-%d+%d;", base, down ? bytes : 0, offset);
  for (int r = 0; r < 16; r++) {
    if (mask & (1u << r)) {
      if (!a32_transfer(s, load, r, 4, 0)) {
        return 0;
      }
      A32_OUT("addr+=4;");
    }
  }
  if (stack || s->lines[s->index].write) {
    A32_OUT("r%d%s=%d;", base, down ? "-" : "+", bytes);
  }
  if (load && (mask & 32768)) {
    A32_OUT("goto dispatch;");
  }
  return 1;
}

/* Calculate a quotient in t without signed C overflow on INT_MIN / -1. */
static int a32_quotient(a32_state *s, int sign) {
  if (sign) {
    A32_OUT("h=(x^y)>>31;if(x>>31)x=4294967296ULL-x;if(y>>31)y=4294967296ULL-y;");
  }
  A32_OUT("t=0;if(y)t=x/y;");
  if (sign) {
    A32_OUT("if(h)t=0ULL-t;");
  }
  return 1;
}

/* Preserve all source registers until the full result has been computed. */
static int a32_multiply(a32_state *s, const char *op, char **a, int count, int flags) {
  int div = a32_in("udiv sdiv", op), wide = strlen(op) == 5;
  if (count != (div ? 3 : 4)) {
    return 0;
  }
  int r[4];
  for (int i = 0; i < count; i++) {
    r[i] = a32_reg(a[i]);
    if (r[i] < 0 || r[i] >= 15) {
      return 0;
    }
  }
  A32_OUT("x=r%d;y=r%d;", r[1 + wide], r[2 + wide]);
  if (div) {
    if (!a32_quotient(s, *op == 's')) {
      return 0;
    }
  } else if (wide) {
    A32_OUT("t=x*y;");
    if (*op == 's') {
      A32_OUT("if(x>>31)t-=y<<32;if(y>>31)t-=x<<32;");
    }
    if (op[3] == 'a') {
      A32_OUT("t+=r%d+(r%d<<32);", r[0], r[1]);
    }
    if (flags) {
      A32_OUT("n=(t>>63)&1;z=t==0;");
    }
    A32_OUT("r%d=(t>>32)&4294967295u;", r[1]);
  } else {
    A32_OUT("t=r%d%sx*y;", r[3], op[2] == 's' ? "-" : "+");
  }
  A32_OUT("r%d=t&4294967295u;", r[0]);
  return 1;
}

static int a32_bits(a32_state *s, const char *op, char **a, int count) {
  int d = a32_reg(a[0]);
  if (count < 2 || d < 0 || d >= 15) {
    return 0;
  }
  if (a32_in("ubfx sbfx bfi bfc", op)) {
    unsigned lo, w;
    int clear = !strcmp(op, "bfc");
    if (count != 4 - clear || !a32_number(a[count - 2], &lo) ||
        !a32_number(a[count - 1], &w) || lo >= 32 || !w || w > 32 - lo) {
      return 0;
    }
    unsigned mask = UINT32_MAX >> (32 - w);
    if (clear) {
      A32_OUT("y=0;");
    } else if (!a32_value(s, "y", a[1])) {
      return 0;
    }
    if (*op == 'b') {
      A32_OUT("t=(r%d&%uu)|((y&%uu)<<%u);", d, ~(mask << lo), mask, lo);
    } else {
      A32_OUT("t=(y>>%u)&%uu;", lo, mask);
      if (*op == 's') {
        A32_OUT("if(t&%uu)t|=%uu;", 1u << (w - 1), ~mask);
      }
    }
  } else if (a32_in("uxtb uxth sxtb sxth", op)) {
    if (!a32_operand(s, a + 1, count - 1)) {
      return 0;
    }
    unsigned mask = op[3] == 'b' ? 255 : 65535;
    A32_OUT("t=y&%u;", mask);
    if (*op == 's') {
      A32_OUT("if(t&%u)t|=%uu;", (mask + 1) / 2, ~mask);
    }
  } else {
    if (count != 2 || !a32_value(s, "y", a[1])) {
      return 0;
    }
    if (!strcmp(op, "clz")) {
      A32_OUT("t=0;while(t<32&&!(y&2147483648u)){t++;y<<=1;}");
    } else if (!strcmp(op, "rbit")) {
      A32_OUT("t=0;k=32;while(k){t=(t<<1)|(y&1);y>>=1;k--;}");
    } else {
      A32_OUT("t=((y&16711935)<<8)|((y>>8)&16711935);");
      if (!strcmp(op, "rev")) {
        A32_OUT("t=((t&65535)<<16)|(t>>16);");
      }
      if (!strcmp(op, "revsh")) {
        A32_OUT("t&=65535;if(t&32768)t|=4294901760u;");
      }
    }
  }
  A32_OUT("r%d=t;", d);
  return 1;
}

/* Reserve a word-aligned slot per call above code and external pointers.
 * BL and BLX save the caller's instruction set in LR bit zero, even when
 * the callee switches modes. BX and loads into PC share this dispatch key. */
static unsigned a32_link(const a32_state *s, int i) {
  return 0x30000u + 4u * i + s->lines[i].thumb;
}

#include "arm32_atomic.inc"
#include "arm32_dsp.inc"
#include "arm32_parallel.inc"

static int a32_body(a32_state *s, char *op, char **a, int count, int flags) {
  if (!strcmp(op, "nop")) {
    return count == 0;
  }
  if (!count) {
    return 0;
  }
  if (a32_in(A32_PARALLEL, op)) {
    return !flags && a32_parallel(s, op, a, count);
  }
  if (a32_in(A32_EXTEND_ADD, op)) {
    return !flags && a32_extend_add(s, op, a, count);
  }
  if (a32_in(A32_SATURATE, op)) {
    return !flags && a32_saturate(s, op, a, count);
  }
  if (a32_in(A32_DUAL_MULTIPLY " usad8 usada8", op)) {
    return !flags && a32_packed_sum(s, op, a, count);
  }
  if (a32_in("pkhbt pkhtb", op)) {
    return !flags && a32_pack(s, op, a, count);
  }
  if (a32_in(A32_HIGH_MULTIPLY, op)) {
    return !flags && a32_high_multiply(s, op, a, count);
  }
  if (a32_in(A32_HALF_MULTIPLY, op)) {
    return !flags && a32_half_multiply(s, op, a, count);
  }
  if (a32_in("mrs msr", op)) {
    return !flags && a32_status(s, op, a, count);
  }
  if (!strcmp(op, "mrc")) {
    return !flags && a32_read_tp(s, a, count);
  }
  if (!strcmp(op, "adr")) {
    if (count != 2) {
      return 0;
    }
    int d = a32_reg(a[0]);
    int target = a32_lookup(s, a[1]);
    if (d < 0 || d >= 15 || target < 0 || s->lines[target].tls) {
      return 0;
    }
    A32_OUT("r%d=%u;", d, s->lines[target].address);
    return 1;
  }
  if (a32_in("mla mls umull smull umlal smlal udiv sdiv", op)) {
    return a32_multiply(s, op, a, count, flags);
  }
  if (a32_in("ubfx sbfx bfi bfc uxtb uxth sxtb sxth clz rbit rev rev16 revsh", op)) {
    return a32_bits(s, op, a, count);
  }
  if (a32_in("push pop ldm ldmia ldmdb ldmfd ldmib ldmda "
             "stm stmia stmdb stmfd stmib stmda",
             op)) {
    return a32_multi(s, op, a, count);
  }
  if (a32_in("ldr str ldrb strb ldrh strh ldrsh ldrsb ldrd strd", op)) {
    return a32_memory(s, op, a, count);
  }
  if (a32_in("b bl bx blx cbz cbnz", op)) {
    int test = !strncmp(op, "cb", 2);
    if (count != 1 + test) {
      return 0;
    }
    int r = a32_reg(a[test]);
    if (test) {
      int d = a32_reg(a[0]);
      if (d < 0) {
        return 0;
      }
      A32_OUT("if(r%d%s0)", d, op[2] == 'z' ? "==" : "!=");
    }
    if (!strcmp(op, "bx") || (!strcmp(op, "blx") && r >= 0)) {
      if (r < 0 || r == 15 || flags) {
        return 0;
      }
      A32_OUT("r15=r%d;", r);
      if (op[1] == 'l') {
        A32_OUT("r14=%u;", a32_link(s, s->index));
      }
      A32_OUT("goto dispatch;");
      return 1;
    }
    char *suffix = strstr(a[test], "(PLT)");
    if (suffix && !suffix[5]) {
      *suffix = 0;
    }
    int target = a32_lookup(s, a[test]);
    if (target < 0) {
      unsigned external = test ? 0 : a32_external(s, a[test]);
      /* LLD relocates a missing weak B/BL to the next instruction. BL
       * still writes its interworking return address. */
      if (!external &&
          (!a32_in("b bl", op) ||
           a32_binding_kind(s, a[test], s->lines[s->index].file) != A32_WEAK)) {
        return 0;
      }
      if (op[1] == 'l') {
        A32_OUT("r14=%u;", a32_link(s, s->index));
      }
      if (external) {
        A32_OUT("r15=%u;goto dispatch;", external);
      }
      return 1;
    }
    if (op[1] == 'l') {
      A32_OUT("r14=%u;", a32_link(s, s->index));
    }
    if (s->lines[target].tls) {
      return 0;
    }
    if (s->lines[target].redirect) {
      target = s->lines[target].redirect - 1;
    }
    A32_OUT("goto L%d;", target);
    return 1;
  }
  if (count == 2 && !strcmp(op, "mov") && a32_reg(a[0]) == 15) {
    int r = a32_reg(a[1]);
    if (flags || r < 0 || r == 15) {
      return 0;
    }
    /* Thumb MOV to PC stays in Thumb state even for a raw, even block
     * address. BX and A32 MOV select the state from the operand instead.
     * Keep the synthetic zero link used to return from the entry point. */
    if (s->lines[s->index].thumb) {
      A32_OUT("r15=r%d;if(r15)r15|=1;goto dispatch;", r);
      return 1;
    }
    return a32_body(s, "bx", a + 1, 1, 0);
  }
  return a32_alu(s, op, a, count, flags);
}

#ifdef ZIRAN_ASM_ARM32_VECTOR
#include "arm32_vector.inc"
#endif
/* GCC places A32 PIC tables in .rodata and anchors each offset at the
 * NOP immediately after ADD pc,pc,Rm. The architectural PC is one word
 * past that NOP. Narrow entries count instructions, full words count bytes.
 * Keep the actual loaded offset in Rm and map it to a direct C branch. */
static int a32_arm_table_entry(a32_state *s, const char *expr, int width,
                               unsigned *value) {
  char target[256], anchor[256];
  int end = 0;
  const char *format =
      width == 4 ? "%255[^-]-%255[^-]-4%n" : "(%255[^-]-%255[^-]-4)/4%n";
  a32_line *entry = s->lines + s->index;
  if (entry->thumb || entry->count != 1 || entry->tls ||
      sscanf(expr, format, target, anchor, &end) != 2 || !end || expr[end]) {
    return 0;
  }
  int i = a32_lookup(s, anchor), j = a32_lookup(s, target);
  if (i < 2 || i >= s->index || j <= s->index || s->lines[i].file != entry->file ||
      s->lines[j].file != entry->file || s->lines[j].address != 65536u + 4u * j) {
    return 0;
  }
  int nop = i;
  while (nop < s->index && !s->lines[nop].op) {
    nop++;
  }
  if (nop >= s->index || s->lines[nop].thumb || strcmp(s->lines[nop].op, "nop")) {
    return 0;
  }
  a32_line *add = s->lines + i - 1, *load = add - 1;
  const char *op = width == 4 ? "ldr" : width == 2 ? "ldrh" : "ldrb";
  if (!load->op || strcmp(load->op, op) || load->count < 3 || load->thumb ||
      load->close != load->count || load->write || load->file != entry->file ||
      add->file != entry->file || !add->op || strcmp(add->op, "add") || add->thumb ||
      add->count != (width == 4 ? 3 : 5) || a32_reg(add->arg[0]) != 15 ||
      a32_reg(add->arg[1]) != 15 || a32_reg(add->arg[2]) < 0 ||
      a32_reg(add->arg[2]) >= 15 || a32_reg(add->arg[2]) != a32_reg(load->arg[0]) ||
      (width != 4 && (strcmp(add->arg[3], "lsl") || strcmp(add->arg[4], "#2")))) {
    return 0;
  }
  unsigned code = add->section;
  const char *data = s->sections[entry->section].name;
  if (!s->sections[code].code || load->section != code ||
      s->lines[nop].section != code || s->lines[j].section != code ||
      (strcmp(data, ".rodata") && strncmp(data, ".rodata.", 8))) {
    return 0;
  }
  unsigned offset = 0;
  for (int k = s->lines[nop].rank + 1; k < s->lines[j].rank; k++) {
    a32_line *l = s->lines + s->order[k];
    if (!l->op ||
        (a32_in(".align .p2align", l->op) && l->count && !strcmp(l->arg[0], "2"))) {
      continue;
    }
    if (*l->op == '.' || l->thumb) {
      return 0;
    }
    offset += width == 4 ? 4 : 1;
  }
  if ((width == 1 && offset > 255) || (width == 2 && offset > 65535)) {
    return 0;
  }
  entry->table_owner = i;
  entry->table_target = j;
  entry->pc = *value = offset;
  add->table_owner = i;
  return 1;
}

static int a32_arm_table_branch(a32_state *s, a32_line *add) {
  int reg = a32_reg(add->arg[2]);
  for (int i = s->index + 1; i < s->count; i++) {
    a32_line *entry = s->lines + i;
    if (entry->table_owner == s->index + 1) {
      A32_OUT("if(r%d==%u)goto L%d;", reg, entry->pc, entry->table_target);
    }
  }
  A32_OUT("abort();\n");
  return 1;
}

/* Clang subtracts the instruction plus four, GCC the inline table label. Keep
 * code labels as direct control flow: guest label IDs are not byte offsets
 * and truncating their differences to the encoded width would misbranch. */
static int a32_table_entry(a32_state *s, a32_line *l, int width) {
  char target[256], anchor[256];
  int end = 0;
  if (l->count != 1 || !l->thumb) {
    return 0;
  }
  int clang =
      sscanf(l->arg[0], "(%255[^-]-(%255[^+]+4))/2%n", target, anchor, &end) == 2 &&
      end;
  if (!clang &&
      sscanf(l->arg[0], "(%255[^-]-%255[^)])/2%n", target, anchor, &end) != 2) {
    return 0;
  }
  int i = a32_lookup(s, anchor), j = a32_lookup(s, target);
  if (!end || l->arg[0][end] || i < 0 || i > s->index || j <= s->index ||
      s->lines[i].file != l->file || s->lines[j].file != l->file ||
      s->lines[j].address != 65537u + 4u * j) {
    return 0;
  }
  if (clang) {
    while (i < s->index && !s->lines[i].op) {
      i++;
    }
  } else {
    do {
      i--;
    } while (i >= 0 && !s->lines[i].op);
    if (i < 0 || s->lines[i].file != l->file) {
      return 0;
    }
  }
  if (i >= s->index || !s->lines[i].thumb ||
      strcmp(s->lines[i].op, width == 1 ? "tbb" : "tbh")) {
    return 0;
  }
  int prev = s->index - 1;
  while (prev > i && !s->lines[prev].op) {
    prev--;
  }
  if (prev != i && s->lines[prev].table_owner != i + 1) {
    return 0;
  }
  l->table_owner = i + 1;
  l->table_target = j;
  return 1;
}

static int a32_table_branch(a32_state *s, a32_line *l) {
  int half = l->op[2] == 'h';
  unsigned shift;
  if (!l->thumb || s->left || l->count != (half ? 4 : 2) || a32_reg(l->arg[0]) != 15 ||
      (half && (strcmp(l->arg[2], "lsl") || *l->arg[3] != '#' ||
                !a32_number(l->arg[3], &shift) || shift != 1))) {
    return 0;
  }
  int reg = a32_dsp_reg(s, l->arg[1]);
  if (reg < 0) {
    return 0;
  }
  int slot = 0;
  for (int i = s->index + 1; i < s->count; i++) {
    a32_line *entry = s->lines + i;
    if (!entry->op) {
      continue;
    }
    if (entry->table_owner != s->index + 1) {
      break;
    }
    A32_OUT("if(r%d==%d)goto L%d;", reg, slot++, entry->table_target);
  }
  return slot && a32_emit(s, "abort();\n");
}

static int a32_instruction(a32_state *s, a32_line *l) {
  char *op = l->op;
#ifdef ZIRAN_ASM_ARM32_VECTOR
  if (*op == 'v') {
    return a32_vector(s, op, l->arg, l->count);
  }
#endif
  if (l->table_owner == s->index + 1 && !l->thumb) {
    return a32_arm_table_branch(s, l);
  }
  if (a32_in("tbb tbh", op)) {
    return a32_table_branch(s, l);
  }
  size_t len = strlen(op);
  if (len > 2 && (!strcmp(op + len - 2, ".w") || !strcmp(op + len - 2, ".n"))) {
    if (l->atomic && (l->thumb || op[len - 1] == 'n')) {
      return 0;
    }
    len -= 2;
    op[len] = 0;
  }
  if (!strncmp(op, "it", 2)) {
    if (s->left || len > 5 || l->count != 1) {
      return 0;
    }
    int cc = a32_condition(l->arg[0]);
    if (cc < 0 || cc == 14) {
      return 0;
    }
    for (size_t i = 1; i < len; i++) {
      if (op[i] != 't' && op[i] != 'e') {
        return 0;
      }
      s->it[len - 1 - i] = cc ^ (op[i] == 'e');
    }
    s->left = (int)len - 1;
    return 1;
  }
  int cc = 14;
  if (len > 2 && !a32_in("adcs sbcs rscs movs bics teq mls lsls muls umulls smulls "
                         "umlals smlals umlal smlal smmls umaal",
                         op)) {
    int cond = a32_condition(op + len - 2);
    if (cond >= 0) {
      cc = cond;
      len -= 2;
      op[len] = 0;
    }
  }
  if (a32_in("pld pldw pli", op)) {
    return cc == 14 && !s->left && l->count && a32_preload(l);
  }
  if (l->atomic && l->thumb && !s->left && cc != 14) {
    return 0;
  }
  if (s->left && s->it[--s->left] != cc) {
    return 0;
  }
  int flags = len > 1 && op[len - 1] == 's' && !a32_in("mls mrs smmls", op);
  if (flags) {
    op[len - 1] = 0;
  }
  if (cc != 14) {
    A32_OUT("if(%s){", a32_cc[cc]);
  }
  if (l->atomic ? (flags || !a32_atomic(s, op, l->arg[0], cc))
                : !a32_body(s, op, l->arg, l->count, flags)) {
    return 0;
  }
  if (cc != 14) {
    A32_OUT("}");
  }
  A32_OUT("\n");
  return 1;
}

/* Quoted data retains spaces, separators and GNU comment markers. */
static int a32_string(a32_state *s, char *text, unsigned *pos, int nul) {
  for (;;) {
    if (*text++ != '"') {
      return 0;
    }
    while (*text && *text != '"') {
      unsigned ch = (unsigned char)*text++;
      if (ch == '\\') {
        ch = (unsigned char)*text++;
        if (ch >= '0' && ch <= '7') {
          ch -= '0';
          for (int j = 1; j < 3 && *text >= '0' && *text <= '7'; j++) {
            ch = 8 * ch + (*text++ - '0');
          }
        } else if (ch == 'b') {
          ch = 8;
        } else if (ch == 'f') {
          ch = 12;
        } else if (ch == 'v') {
          ch = 11;
        } else if (ch == 'a') {
          ch = 7;
        } else if (ch == 'n') {
          ch = 10;
        } else if (ch == 'r') {
          ch = 13;
        } else if (ch == 't') {
          ch = 9;
        } else if (ch != '"' && ch != '\\') {
          return 0;
        }
      }
      if (*pos >= 32768 || ch > 255 || (ch && s->lines[s->index].tls == A32_TBSS)) {
        return 0;
      }
      A32_OUT("mem[%u]=%u;", (*pos)++, ch);
    }
    if (*text != '"') {
      return 0;
    }
    if (nul) {
      (*pos)++;
    }
    text = a32_skip(text + 1);
    if (!*text) {
      return *pos <= 32768;
    }
    if (*text != ',') {
      return 0;
    }
    text = a32_skip(text + 1);
  }
}

/* R_ARM_ABS32 retains the addend when an undefined weak symbol resolves
 * to zero. Only apply this to word initializers, never to a direct load,
 * branch or alias. A supplied definition uses normal symbol resolution. */
static int a32_weak_word(a32_state *s, const char *expr, unsigned *value) {
  char symbol[256];
  size_t n = strcspn(expr, "+-");
  if (!n || n >= sizeof symbol || !expr[n] || !isdigit((unsigned char)expr[n + 1]) ||
      !a32_number(expr + n, value)) {
    return 0;
  }
  memcpy(symbol, expr, n);
  symbol[n] = 0;
  return a32_binding_kind(s, symbol, s->lines[s->index].file) == A32_WEAK &&
         a32_lookup(s, symbol) < 0 && !a32_external(s, symbol);
}

#include "arm32_elf.inc"

/* Clang's relative vtables encode each method (or adjustment thunk)
 * relative to the address point of its subtable. The pointer can be shared
 * by several slots. Preserve the function's Thumb bit for the following BLX.
 * Guest code IDs are above data, so these offsets always fit signed PREL31. */
static int a32_vtable_entry(a32_state *s, const char *expr, unsigned *value) {
  char method[256], table[256];
  int end = 0;
  unsigned offset;
  if (sscanf(expr, "(%255[^(](prel31)-%255[^)])-%n", method, table, &end) != 2 ||
      !end || !isdigit((unsigned char)expr[end]) || !a32_number(expr + end, &offset) ||
      (offset & 3) || offset > 32768) {
    return 0;
  }
  int target = a32_lookup(s, method), base = a32_lookup(s, table);
  a32_line *entry = s->lines + s->index;
  if (target < 0 || base < 0 || entry->count != 1 || entry->tls ||
      s->lines[base].section != entry->section || s->lines[base].tls ||
      s->lines[base].address > 32768 ||
      s->lines[base].address + offset > entry->address) {
    return 0;
  }
  if (s->lines[target].redirect) {
    target = s->lines[target].redirect - 1;
  }
  a32_line *fn = s->lines + target;
  if (fn->address != 65536u + 4u * target + fn->thumb) {
    return 0;
  }
  *value = fn->address - (s->lines[base].address + offset);
  return 1;
}

/* PIC switch tables use a data base. GNU computed gotos also subtract
 * two block labels and can load the displacement with LDRSB or LDRSH.
 * Reject narrow differences that would truncate a guest dispatch key. */
static int a32_relative_entry(a32_state *s, const char *expr, int width,
                              unsigned *value) {
  char target[256], table[256];
  int end = 0;
  if (sscanf(expr, "%255[^-]-%255[^-]%n", target, table, &end) != 2 || expr[end]) {
    return 0;
  }
  /* GCC's Thumb word tables use BX and explicitly set bit zero. Guest
   * Thumb labels already carry that bit, so consume the tag exactly once. */
  char *tag = strchr(target, '+');
  if (tag) {
    if (width != 4 || strcmp(tag, "+1") || !s->lines[s->index].thumb) {
      return 0;
    }
    *tag = 0;
  }
  int i = a32_lookup(s, target), j = a32_lookup(s, table);
  if (i < 0 || j < 0 || s->lines[i].address != 65536u + 4u * i + s->lines[i].thumb ||
      s->lines[j].tls ||
      (tag && (!s->lines[i].thumb || s->lines[j].address >= 32768 ||
               s->lines[i].file != s->lines[s->index].file ||
               s->lines[j].file != s->lines[s->index].file))) {
    return 0;
  }
  a32_line *base = &s->lines[j];
  if (base->address >= 32768 || width < 4) {
    if (base->address != 65536u + 4u * j + base->thumb ||
        base->file != s->lines[i].file || base->thumb != s->lines[i].thumb) {
      return 0;
    }
    int delta = 4 * (i - j);
    if ((width == 1 && (delta < -128 || delta > 127)) ||
        (width == 2 && (delta < -32768 || delta > 32767))) {
      return 0;
    }
  }
  *value = s->lines[i].address - base->address;
  return 1;
}

/* Both GOT_PREL and GOT_BREL reference the same pointer-sized slot for a
 * definition. Look it up in the referencing unit so private names stay local. */
static int a32_got_slot(a32_state *s, int i, unsigned *next, unsigned *value) {
  if (i >= 0 && s->lines[i].got_slot) {
    *value = s->lines[i].got_slot;
    return 1;
  }
  if (*next > 32764) {
    return 0;
  }
  for (int b = 0; b < 4; b++) {
    A32_OUT("mem[%u]=%u;", *next + b, (*value >> (8 * b)) & 255);
  }
  *value = *next;
  if (i >= 0) {
    s->lines[i].got_slot = *next;
  }
  *next += 4;
  return 1;
}

/* GCC loads _GLOBAL_OFFSET_TABLE_ relative to an ADD's PC, then uses
 * symbol(GOT) to fetch a pointer or symbol(GOTOFF) for a direct address. */
static int a32_got_offset(a32_state *s, const char *expr, unsigned *next,
                          unsigned *value) {
  char symbol[256], kind[16];
  int end = 0;
  if (sscanf(expr, "%255[^(](%15[^)])%n", symbol, kind, &end) != 2 || !end ||
      expr[end] || !a32_in("GOT GOTOFF", kind) ||
      (!strchr("._$", *symbol) && !isalpha((unsigned char)*symbol))) {
    return 0;
  }
  int i = a32_lookup(s, symbol);
  if ((i < 0 && !a32_external(s, symbol) &&
       a32_binding_kind(s, symbol, s->lines[s->index].file) != A32_WEAK) ||
      !a32_constant(s, symbol, value)) {
    return 0;
  }
  if (!strcmp(kind, "GOT") && !a32_got_slot(s, i, next, value)) {
    return 0;
  }
  *value -= s->got_base;
  return 1;
}

/* Clang pools contain symbol-(anchor+bias), or a GOT_PREL relocation
 * where the assembler also subtracts the pool location. Pair the offset
 * with the synthetic PC of the anchored instruction, independent of width. */
static int a32_pool(a32_state *s, char *expr, unsigned *next, unsigned *value) {
  char symbol[256], anchor[256], place[256], bias, kind[16];
  int end = 0;
  int gcc_tls = a32_gcc_tls_pool(expr, symbol, kind, anchor, &bias);
  int got = gcc_tls || sscanf(expr, "%255[^ (](%15[^)])-((%255[^+]+%c)-%255[^)])%n",
                              symbol, kind, anchor, &bias, place, &end) == 5;
  if (!got) {
    if (sscanf(expr, "%255[^-]-(%255[^+]+%c)%n", symbol, anchor, &bias, &end) != 3) {
      return 0;
    }
  }
  int i = a32_lookup(s, anchor);
  if ((!gcc_tls && (!end || expr[end])) || i < 0 || s->lines[i].tls) {
    return 0;
  }
  int dynamic = got && a32_in("TLSGD TLSLDM", kind);
  if (dynamic || (got && !strcmp(kind, "GOTTPOFF"))) {
    int target = a32_lookup(s, symbol);
    if (target < 0 || !s->lines[target].tls) {
      return 0;
    }
    /* Local-dynamic resolves the module base; TLSLDO supplies the field. */
    *value = !strcmp(kind, "TLSLDM")
                 ? 0
                 : s->lines[target].address - s->tp - (dynamic ? s->tls_align : 0);
  } else if (!got && !strcmp(symbol, "_GLOBAL_OFFSET_TABLE_")) {
    *value = s->got_base;
  } else if ((got && strcmp(kind, "GOT_PREL")) || !a32_constant(s, symbol, value)) {
    return 0;
  }
  while (!s->lines[i].op) {
    int next_rank = s->lines[i].rank + 1;
    if (next_rank >= s->count ||
        s->lines[s->order[next_rank]].section != s->lines[i].section) {
      return 0;
    }
    i = s->order[next_rank];
  }
  if (*s->lines[i].op == '.') {
    return 0;
  }
  a32_line *ins = s->lines + i;
  if (bias != (ins->thumb ? '4' : '8') ||
      (gcc_tls && !a32_gcc_tls_anchor(s, ins, kind))) {
    return 0;
  }
  if (got) {
    int j = gcc_tls ? s->index : a32_lookup(s, place);
    if (j < 0 || s->lines[j].address != s->lines[s->index].address ||
        (dynamic && *next > 32760u)) {
      return 0;
    }
    /* A statically linked TLS index contains module 1 and an offset
     * relative to its template, excluding the thread control block. */
    unsigned slot = *next;
    if (dynamic) {
      A32_OUT("mem[%u]=1;", slot);
      *next += 4;
    }
    int definition = !strcmp(kind, "GOT_PREL") ? a32_lookup(s, symbol) : -1;
    if (!a32_got_slot(s, definition, next, value)) {
      return 0;
    }
    if (dynamic) {
      *value = slot;
    }
  }
  ins->pc = 65536u + 4u * i + (ins->thumb ? 4 : 8);
  *value -= ins->pc;
  return 1;
}

/* Aligned EABI helpers promise aligned pointers, not a multiple-of-word
 * length. Keep byte tails and the libc destination return in r0. */
static int a32_memory_calls(a32_state *s) {
  /* Fortified libc calls add the destination size in r3. Check it before
   * any guest access, then share the ordinary helper's copy and return. */
  for (int i = A32_COPY_CHK; i <= A32_SET_CHK; i++) {
    if (s->externals & (UINT64_C(1) << i)) {
      int plain = A32_MEMCPY + (i - A32_COPY_CHK);
      s->externals |= UINT64_C(1) << plain;
      A32_OUT("if(r15==%d){if(r2>r3)abort();r15=%d;}\n", 131072 + 4 * i,
              131072 + 4 * plain);
    }
  }
  for (int i = A32_MEMCPY; i <= A32_EABI_CLEAR8; i++) {
    if (!(s->externals & (1u << i))) {
      continue;
    }
    int fill = i == A32_MEMSET || i >= A32_EABI_SET;
    int move = i == A32_MEMMOVE || (i >= A32_EABI_MOVE && i <= A32_EABI_MOVE8);
    /* memset(dst, byte, count) vs __aeabi_memset(dst, count, byte). */
    A32_OUT("if(r15==%d){k=%s;if(k){if(k>65536||r0>65536-k)abort();", 131072 + 4 * i,
            i >= A32_EABI_SET ? "r1" : "r2");
    if (!fill) {
      A32_OUT("if(r1>65536-k)abort();");
    }
    if (s->exclusive) {
      A32_OUT(ARM_MONITOR_INVALIDATE("r0", "k"));
    }
    if (fill) {
      A32_OUT("t=%s;while(k){k--;mem[r0+k]=t;}", i == A32_MEMSET       ? "r1&255"
                                                 : i >= A32_EABI_CLEAR ? "0"
                                                                       : "r2&255");
    } else {
      if (move) {
        A32_OUT("if(r0>r1){while(k){k--;mem[r0+k]=mem[r1+k];}}else ");
      }
      A32_OUT("{t=0;while(t<k){mem[r0+t]=mem[r1+t];t++;}}");
    }
    A32_OUT("}r15=r14;goto dispatch;}\n");
  }
  /* Inspect unsigned bytes up to the first match or difference. Check each
   * access so an early match never requires a readable suffix. */
  for (int i = A32_MEMCMP; i <= A32_MEMCHR; i++) {
    if (!(s->externals & (1u << i))) {
      continue;
    }
    A32_OUT("if(r15==%d){k=0;t=0;while(k<r2){if(r0+k>=65536)abort();x=mem[r0+k];",
            131072 + 4 * i);
    if (i == A32_MEMCHR) {
      A32_OUT("if(x==(r1&255)){t=r0+k;break;}");
    } else {
      A32_OUT("if(r1+k>=65536)abort();y=mem[r1+k];if(x!=y){t=%s;break;}",
              i == A32_BCMP ? "1" : "(x-y)&4294967295u");
    }
    A32_OUT("k++;}r0=t;r15=r14;goto dispatch;}\n");
  }
  return 1;
}

static int a32_layout_section(a32_state *s, int section, unsigned *cursor) {
  unsigned pos = *cursor;
  int instructions = 0;
  unsigned prior = UINT32_MAX;
  for (int k = 0; k < s->count; k++) {
    s->index = s->order[k];
    a32_line *l = s->lines + s->index;
    /* A GCC .set .LANCHORn, . + N follows its TLS section cursor. */
    if (l->op && !strcmp(l->op, ".set") && l->count == 4 && !strcmp(l->arg[1], ".")) {
      l->tls = s->sections[l->section].tls;
    }
    if (l->tls != section) {
      continue;
    }
    a32_section *sec = s->sections + l->section;
    if (prior != l->section) {
      if (prior != UINT32_MAX) {
        s->sections[prior].end = pos;
      }
      prior = l->section;
      pos = (pos + sec->align - 1) & ~(sec->align - 1);
      sec->base = pos;
      if (pos > 32768) {
        return 0;
      }
    }
    l->address = pos;
    char *op = l->op;
    if (!op) {
      continue;
    }
    if (*op != '.') {
      instructions++;
      continue;
    }
    /* Protected exports bind within this static image just like other
     * definitions. Visibility alone does not make a symbol global. */
    if (!strcmp(op, ".protected")) {
      if (!l->count) {
        return 0;
      }
      for (int j = 0; j < l->count; j++) {
        if (a32_lookup(s, l->arg[j]) < 0 &&
            a32_binding_kind(s, l->arg[j], l->file) != A32_WEAK) {
          return 0;
        }
      }
    } else if (a32_in(".ascii .asciz .string", op)) {
      if (!a32_string(s, l->arg[0], &pos, strcmp(op, ".ascii") != 0)) {
        return 0;
      }
    } else if (a32_in(".comm .lcomm", op)) {
      /* Allocate tentative definitions together after initialized data. */
      continue;
    } else if (a32_in(".equ .set .equiv .thumb_set", op)) {
      /* GCC groups private objects around .set .LANCHORn, . + N. The
       * location counter belongs to this unit's current data section. */
      if (!sec->code && !strcmp(op, ".set") && l->count == 4 &&
          !strcmp(l->arg[1], ".") && !strcmp(l->arg[2], "+")) {
        unsigned offset;
        if (!isdigit((unsigned char)*l->arg[3]) || !a32_number(l->arg[3], &offset) ||
            offset > 32768 - pos) {
          return 0;
        }
        l->address = pos + offset;
        continue;
      }
      if (l->count != 2) {
        return 0;
      }
      l->alias = !a32_number(l->arg[1], &l->address);
      if (!l->alias && !strcmp(op, ".thumb_set")) {
        return 0;
      }
      l->label = l->arg[0];
    } else if (a32_in(".byte .short .hword .word .long .2byte .4byte", op)) {
      int width = !strcmp(op, ".byte") ? 1 : a32_in(".short .hword .2byte", op) ? 2 : 4;
      pos += width * l->count;
      if (!l->count || pos > 32768) {
        return 0;
      }
    } else if (a32_in(".zero .space .align .p2align .balign", op)) {
      unsigned k;
      if (!l->count || !a32_number(l->arg[0], &k) || k > 32768) {
        return 0;
      }
      int padding = !a32_in(".zero .space", op);
      unsigned fill = 0, limit = UINT32_MAX;
      if (l->count > 2 + padding ||
          (l->count >= 2 && (!a32_number(l->arg[1], &fill) || fill > 255)) ||
          (l->count == 3 && !a32_number(l->arg[2], &limit)) ||
          (fill && section == A32_TBSS)) {
        return 0;
      }
      if (padding) {
        /* The section pass validated the boundary. Apply padding only
         * after all lower-numbered fragments have advanced the cursor. */
        unsigned boundary = !strcmp(op, ".balign") ? k : 1u << k;
        k = (0u - pos) & (boundary - 1);
        if (k > limit) {
          k = 0;
        }
      }
      if (fill && k) {
        A32_OUT("t=%u;while(t<%u){mem[t]=%u;t++;}", pos, pos + k, fill);
      }
      pos += k;
      if (pos > 32768) {
        return 0;
      }
    } else if (!a32_in(
                   ".thumb "
                   ".thumb_func .arm "
                   ".code .syntax .arch .arch_extension .cpu .fpu .global .globl "
                   ".type .size .ltorg .pool .end .file .ident .eabi_attribute "
                   ".hidden .weak "
                   ".addrsig .addrsig_sym .local .extern .unreq .object_arch .weakref",
                   op) &&
               strncmp(op, ".cfi_", 5)) {
      return 0;
    }
  }
  if (prior != UINT32_MAX) {
    s->sections[prior].end = pos;
  }
  *cursor = pos;
  return section != A32_DATA || instructions;
}

static int a32_generate(a32_state *s) {
  if (!a32_sections(s) || !a32_unwind_frames(s)) {
    return 0;
  }
#ifdef ZIRAN_ASM_ARM32_VECTOR
  const char *helpers[] = {
      vector_helpers,    vector_fp_helpers, "static unsigned a64_fpcr,a64_fpsr;\n",
      a64_fp_exact_code, a64_fp_round_code, a64_fp_status_code,
      a32_vfp_code,      a64_fp_half_code,  a32_half_code};
  size_t helper_count = 2;
  for (int i = 0; i < s->count; i++) {
    const char *op = s->lines[i].op;
    if (op && *op == 'v' && strstr(op, ".f")) {
      helper_count = sizeof helpers / sizeof *helpers;
      if (strstr(op, ".f16")) {
        break;
      }
      helper_count -= 2;
    }
  }
  for (size_t i = 0; i < helper_count; i++) {
    const char *p = helpers[i];
    size_t remaining = strlen(p);
    while (remaining) {
      int chunk = remaining > 900 ? 900 : (int)remaining;
      A32_OUT("%.*s", chunk, p);
      remaining -= chunk;
      p += chunk;
    }
    A32_OUT("\n");
  }
#endif
  A32_OUT("#include <stdio.h>\n#include <stdlib.h>\nint main(void){%sunsigned char "
          "mem[65536]%s;unsigned long long "
          "r0=0,r1=0,r2=0,r3=0,r4=0,r5=0,r6=0,r7=0,r8=0,r9=0,r10=0,r11=0,r12=0,r13="
          "65536,r14=0,r15=0,n=0,z=0,c=0,v=0,q=0,ge=0,x,y,t,k,h,addr;\n",
          s->tls_align ? "" : "static ", s->tls_align ? "={0}" : "");
#ifdef ZIRAN_ASM_ARM32_VECTOR
  A32_OUT("unsigned long long fpscr=0;\n");
  if (!a32_vector_init(s)) {
    return 0;
  }
#endif
  if (s->exclusive) {
    A32_OUT(ARM_MONITOR_DECL);
  }
  unsigned pos = 256;
  if (!a32_layout_section(s, A32_DATA, &pos) || !a32_place_commons(s, &pos)) {
    return 0;
  }
  if (s->tls_align) {
    s->tp = (pos + s->tls_align - 1) & ~(s->tls_align - 1);
    pos = s->tp + s->tls_align;
    if (pos > 32768 || !a32_layout_section(s, A32_TDATA, &pos) ||
        !a32_layout_section(s, A32_TBSS, &pos)) {
      return 0;
    }
  } else {
    s->tp = (pos + 7) & ~7u;
  }
  for (s->index = 0; s->index < s->count; s->index++) {
    a32_line *l = s->lines + s->index;
    if (l->tls && l->op && !strcmp(l->op, ".set") && l->count == 4 &&
        l->address >= s->sections[l->section].end) {
      return 0;
    }
  }
  unsigned tls_end = pos;
  unsigned next = (pos + 3) & ~3u;
  s->got_base = next;
  /* Label-only lines take the address of the following statement. */
  int code = 0;
  for (int k = s->count - 1; k >= 0; k--) {
    int i = s->order[k];
    a32_line *l = s->lines + i;
    if (k + 1 < s->count && l->section != s->lines[s->order[k + 1]].section) {
      code = 0;
    }
    if (l->op && strncmp(l->op, ".cfi_", 5)) {
      code = *l->op != '.';
    }
    if (code && l->label) {
      l->address = 65536u + 4u * i + l->thumb;
    }
  }
  for (int i = 0; i < s->count; i++) {
    if (!a32_resolve_alias(s, i, 0)) {
      return 0;
    }
  }
  if (s->entry && s->lines[s->entry - 1].redirect) {
    s->entry = s->lines[s->entry - 1].redirect;
  }
  for (s->index = 0; s->index < s->count; s->index++) {
    a32_line *l = s->lines + s->index;
    char *op = l->op;
    if (!op || !a32_in(".byte .short .hword .word .long .2byte .4byte", op)) {
      continue;
    }
    int width = !strcmp(op, ".byte") ? 1 : a32_in(".short .hword .2byte", op) ? 2 : 4;
    if (width < 4 && *l->arg[0] == '(' && a32_table_entry(s, l, width)) {
      continue;
    }
    pos = l->address;
    for (int j = 0; j < l->count; j++) {
      unsigned value;
      if (!a32_constant(s, l->arg[j], &value) &&
          !a32_data_relative(s, l->arg[j], width, pos, &value) &&
          !a32_relative_entry(s, l->arg[j], width, &value) &&
          !a32_arm_table_entry(s, l->arg[j], width, &value) &&
          (width != 4 || (!a32_weak_word(s, l->arg[j], &value) &&
                          !a32_vtable_entry(s, l->arg[j], &value) &&
                          !a32_tls_offset(s, l->arg[j], &value) &&
                          !a32_got_offset(s, l->arg[j], &next, &value) &&
                          !a32_pool(s, l->arg[j], &next, &value)))) {
        return 0;
      }
      if (l->tls == A32_TBSS && value) {
        return 0;
      }
      for (int b = 0; b < width; b++) {
        A32_OUT("mem[%u]=%u;", pos++, (value >> (8 * b)) & 255);
      }
    }
  }
  A32_OUT("goto L%d;\n", s->entry ? s->entry - 1 : 0);
  for (int k = 0; k < s->count; k++) {
    s->index = s->order[k];
    a32_line *l = s->lines + s->index;
    if (s->left && k && s->lines[s->order[k - 1]].section != l->section) {
      return 0;
    }
    A32_OUT("L%d:;", s->index);
    if (l->op && *l->op != '.' && !a32_instruction(s, l)) {
      return 0;
    }
  }
  if (s->left) {
    return 0;
  }
  A32_OUT("L%d:return (int)(r0&255);dispatch:if(!r15)return (int)(r0&255);\n",
          s->count);
  for (int i = 0; i < s->count; i++) {
    char *op = s->lines[i].op;
    if (s->lines[i].label && s->lines[i].address >= 65536 &&
        !a32_in(".equ .set .equiv .thumb_set", op ? op : "")) {
      A32_OUT("if(r15==%u)goto L%d;\n", s->lines[i].address, i);
    }
    if (op && a32_in("bl blx", op)) {
      A32_OUT("if(r15==%u)goto L%d;\n", a32_link(s, i),
              s->lines[i].rank + 1 < s->count ? s->order[s->lines[i].rank + 1]
                                              : s->count);
    }
  }
  /* AAPCS returns the full int in r0, including EOF. A tail branch keeps LR. */
  if (s->externals & (1u << A32_PUTCHAR)) {
    A32_OUT("if(r15==131072){r0=(unsigned)putchar((int)r0);r15=r14;goto dispatch;}\n");
  }
  if (s->externals & (1u << A32_GETCHAR)) {
    A32_OUT("if(r15==131076){r0=(unsigned)getchar();r15=r14;goto dispatch;}\n");
  }
  /* ARM EABI divmod returns quotient in r0 and remainder in r1. A zero
   * denominator requires a platform __aeabi_idiv0 policy we do not model. */
  for (int i = A32_IDIV; i <= A32_UIDIVMOD; i++) {
    if (!(s->externals & (1u << i))) {
      continue;
    }
    A32_OUT("if(r15==%d){if(!r1)abort();x=r0;y=r1;", 131072 + 4 * i);
    if (!a32_quotient(s, i == A32_IDIV || i == A32_IDIVMOD)) {
      return 0;
    }
    if (i >= A32_IDIVMOD) {
      A32_OUT("r1=(r0-t*r1)&4294967295u;");
    }
    A32_OUT("r0=t&4294967295u;r15=r14;goto dispatch;}\n");
  }
  /* Shift counts in the EABI contract are 0..63. Use unsigned operations
   * for sign fill, including at zero where a complementary shift is unsafe. */
  for (int i = A32_LLSL; i <= A32_LASR; i++) {
    if (!(s->externals & (1u << i))) {
      continue;
    }
    A32_OUT("if(r15==%d){if(r2>=64)abort();x=r0|(r1<<32);", 131072 + 4 * i);
    if (i == A32_LASR) {
      A32_OUT("t=(x>>63)?~((~x)>>r2):x>>r2;");
    } else {
      A32_OUT("t=x%sr2;", i == A32_LLSL ? "<<" : ">>");
    }
    A32_OUT("r0=t&4294967295u;r1=t>>32;r15=r14;goto dispatch;}\n");
  }
  /* Long divmod consumes two register pairs and returns both pairs. Use
   * unsigned magnitudes so negating the most negative operand is defined. */
  for (int i = A32_LDIVMOD; i <= A32_ULDIVMOD; i++) {
    if (!(s->externals & (1u << i))) {
      continue;
    }
    A32_OUT("if(r15==%d){x=r0|(r1<<32);y=r2|(r3<<32);if(!y)abort();", 131072 + 4 * i);
    if (i == A32_LDIVMOD) {
      A32_OUT("h=(x^y)>>63;k=x>>63;if(k)x=0ull-x;if(y>>63)y=0ull-y;");
    }
    A32_OUT("t=x/y;x-=t*y;");
    if (i == A32_LDIVMOD) {
      A32_OUT("if(h)t=0ull-t;if(k)x=0ull-x;");
    }
    A32_OUT("r0=t&4294967295u;r1=t>>32;r2=x&4294967295u;r3=x>>32;"
            "r15=r14;goto dispatch;}\n");
  }
  if (s->externals & (1u << A32_READ_TP)) {
    A32_OUT("if(r15==%d){r0=%u;r15=r14;goto dispatch;}\n", 131072 + 4 * A32_READ_TP,
            s->tp);
  }
  if (s->externals & (1u << A32_TLS_GET_ADDR)) {
    unsigned base = s->tp + s->tls_align;
    if (!s->tls_align || tls_end <= base) {
      return 0;
    }
    A32_OUT("if(r15==%d){if(r0>65528)abort();addr=r0;", 131072 + 4 * A32_TLS_GET_ADDR);
    if (!a32_transfer(s, 1, 0, 4, 0)) {
      return 0;
    }
    A32_OUT("if(r0!=1)abort();addr+=4;");
    if (!a32_transfer(s, 1, 0, 4, 0)) {
      return 0;
    }
    A32_OUT("if(r0>=%u)abort();r0+=%u;r15=r14;goto dispatch;}\n", tls_end - base, base);
  }
  if (!a32_memory_calls(s)) {
    return 0;
  }
  A32_OUT("abort();return 1;}\n");
  return 1;
}

#undef A32_OUT

ZIRAN_ASM_API int ziran_asm_lower_arm(const char *source, size_t length, char **program,
                                      char *error, size_t capacity) {
  a32_state s = {0};
  char *src = NULL;
  int ok = 0;
  if (program) {
    *program = NULL;
  }
  if (error && capacity) {
    *error = 0;
  }
  if (program && source && length && length <= 4194304 && !memchr(source, 0, length)) {
    src = malloc(length + 1);
    s.lines = calloc(length < 16384 ? length : 16384, sizeof *s.lines);
    if (src && s.lines) {
      memcpy(src, source, length);
      src[length] = 0;
      ok = a32_parse(&s, src) && a32_bind_units(&s) && a32_generate(&s);
    }
  }
  if (ok) {
    *program = s.out;
  } else {
    free(s.out);
    if (error && capacity) {
      snprintf(error, capacity, "ARM line %d: invalid or unsupported assembly",
               s.index < s.count ? s.lines[s.index].line : 0);
    }
  }
  free(src);
  free(s.bindings);
  free(s.stack.frames);
  free(s.sections);
  free(s.order);
  free(s.lines);
  return ok;
}
#endif
