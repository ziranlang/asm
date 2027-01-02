/* GNU x86-64 source -> shared ELF object model. The assembler does no I/O. */
#include "ziran_asm.h"
#include "../elf/ziran_elf.h"
#include "encoding.h"
#include "../bytes/ieee754.h"
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "expand.inc"
#include "nasm_expand.inc"
#include "encoding.inc"
#include "coff.inc"
#include "symbol_index.inc"
#include "section_table.inc"

/* Symbols and sections use one-based indices throughout. Never retain pointers
 * into growable tables across calls that can intern a name. */
enum { ASM_LIMIT = 64 * 1024 * 1024, ASM_NEST = 64 };

enum {
  RX_64 = 1,
  RX_PC32 = 2,
  RX_PLT32 = 4,
  RX_32 = 10,
  RX_32S = 11,
  RX_16 = 12,
  RX_PC16 = 13,
  RX_PC8 = 15
};

typedef struct {
  unsigned text, frame, depth;
  size_t start, last, fde;
  int64_t cfa, saved[ASM_NEST];
} AsmCFI;

typedef struct {
  unsigned text, symbol, slots, prologue, frame, ended;
  size_t start;
  unsigned char codes[510];
} AsmSEH;

/* Symbol names outlive the source buffers and must stay at fixed addresses
 * as the symbol array grows. Release them together after relocation. */
typedef struct AsmSpellings {
  struct AsmSpellings *next;
  size_t left;
  char bytes[];
} AsmSpellings;

typedef struct {
  AsmSections sections;
  size_t total;
  unsigned section, stack[ASM_NEST], depth;
  AsmNames names;
  AsmSpellings *spellings;
  uint64_t equ_lengths[32];
  ziran_elf_symbol *symbols;
  ziran_elf_reloc *relocs;
  size_t nsym, nrel, symcap, relcap;
  unsigned numbers[10];
  AsmCFI cfi;
  AsmSEH seh;
  int intel, mode, coff, nasm, measure_text;
  const char *scope;
  size_t scope_length;
  uint32_t scope_hash;
  struct Portable *portable;
  const char *reason;
} Assembler;

/* Once addresses are resolved, only steps and the exported section bytes
 * need to overlap the consumer's graph. Also used on early error exits. */
static void as_dispose_tables(Assembler *a) {
  as_sections_free(&a->sections);
  while (a->spellings) {
    AsmSpellings *next = a->spellings->next;
    free(a->spellings);
    a->spellings = next;
  }
  free(a->names.slots);
  free(a->symbols);
  free(a->relocs);
  a->names = (AsmNames){0};
  a->symbols = NULL;
  a->scope = NULL;
  a->relocs = NULL;
  a->nsym = a->nrel = a->symcap = a->relcap = 0;
}

static int as_fail(Assembler *a, const char *why) {
  a->reason = why;
  return 0;
}

static char *as_strip(char *s) {
  while (isspace((unsigned char)*s)) {
    ++s;
  }
  size_t n = strlen(s);
  while (n && isspace((unsigned char)s[n - 1])) {
    s[--n] = 0;
  }
  return s;
}

/* Commas inside an address tuple, string or character are data. */
static int as_fields(char *s, char **out, int limit) {
  int count = 0, level = 0, quote = 0;
  if (!*s) {
    return 0;
  }
  char *begin = s;
  for (;; ++s) {
    if (!*s || (!quote && !level && *s == ',')) {
      int end = !*s;
      if (count == limit || quote || level) {
        return -1;
      }
      *s = 0;
      out[count++] = as_strip(begin);
      if (end) {
        return count;
      }
      begin = s + 1;
    } else if (quote) {
      if (*s == '\\' && s[1]) {
        ++s;
      } else if (*s == quote) {
        quote = 0;
      }
    } else if (*s == '"' || *s == '\'') {
      quote = *s;
    } else if (*s == '(' || *s == '[') {
      ++level;
    } else if (*s == ')' || *s == ']') {
      if (--level < 0) {
        return -1;
      }
    }
  }
}

typedef struct {
  size_t length;
  uint32_t hash;
  int local;
} AsmIdentifier;

/* Validate and hash a spelling in one pass. Only NASM operands and labels
 * use the enclosing scope. Explicit symbol names always start unqualified. */
static inline int as_identifier(const Assembler *a, const char *name,
                                AsmIdentifier *key) {
  if (!*name || isdigit((unsigned char)*name)) {
    return 0;
  }
  int local = a && a->nasm && *name == '.' && name[1] != '.' && a->scope;
  uint32_t hash = local ? a->scope_hash : 2166136261u;
  const char *p = name;
  for (; *p; ++p) {
    unsigned char c = (unsigned char)*p;
    if (nasm_token_class[c] != 1 && !(c >= 128 && isalnum(c))) {
      return 0;
    }
    hash = (hash ^ c) * 16777619u;
  }
  *key = (AsmIdentifier){(size_t)(p - name), hash, local};
  return 1;
}

static int as_ident(const char *name) {
  AsmIdentifier key;
  return as_identifier(NULL, name, &key);
}

static char *as_spelling(Assembler *a, size_t size) {
  AsmSpellings *block = a->spellings;
  if (!block || size > block->left) {
    size_t capacity = block ? 16384 : 1024;
    if (size > capacity) {
      capacity = size;
    }
    block = malloc(sizeof *block + capacity);
    if (!block) {
      return NULL;
    }
    block->next = a->spellings;
    block->left = capacity;
    a->spellings = block;
  }
  block->left -= size;
  return block->bytes + block->left;
}

/* Input is a validated identifier. The current NASM scope is immutable
 * until the next non-local definition. Reuse its hash for every suffix. */
static unsigned as_intern(Assembler *a, const char *name, AsmIdentifier key) {
  const char *scope = key.local ? a->scope : NULL;
  size_t length = key.length;
  size_t prefix = scope ? a->scope_length : 0;
  if (prefix + length >= ASM_LIMIT) {
    return as_fail(a, "label too long");
  }
  AsmNameSlot *slot =
      as_names_prepare(&a->names, a->symbols, scope, prefix, name, length, key.hash);
  if (!slot || slot->id) {
    return slot ? slot->id : 0;
  }
  if (a->nsym == a->symcap) {
    size_t cap = a->symcap ? 2 * a->symcap : 64;
    if (cap > ASM_LIMIT / sizeof(*a->symbols)) {
      return 0;
    }
    ziran_elf_symbol *table = realloc(a->symbols, cap * sizeof(*table));
    if (!table) {
      return 0;
    }
    a->symbols = table;
    a->symcap = cap;
  }
  char *owned = as_spelling(a, prefix + length + 1);
  if (!owned) {
    return 0;
  }
  if (prefix) {
    memcpy(owned, scope, prefix);
  }
  memcpy(owned + prefix, name, length + 1);
  ziran_elf_symbol *sym = &a->symbols[a->nsym++];
  memset(sym, 0, sizeof(*sym));
  sym->name = owned;
  slot->id = (unsigned)a->nsym;
  ++a->names.count;
  return slot->id;
}

static unsigned as_symbol(Assembler *a, const char *name) {
  AsmIdentifier key;
  if (!as_identifier(NULL, name, &key) || (!a->nasm && strchr(name, '@'))) {
    return 0;
  }
  return as_intern(a, name, key);
}

static unsigned as_section(Assembler *a, const char *name, unsigned flags,
                           unsigned align) {
  unsigned id = as_sections_get(&a->sections, name, flags, align);
  if (!id) {
    as_fail(a, "cannot add assembly section");
  }
  return id;
}

static size_t as_here(Assembler *a) {
  return a->sections.items[a->section - 1].size;
}

static int as_emit(Assembler *a, const unsigned char *data, size_t n, int fill) {
  ziran_elf_section *s = &a->sections.items[a->section - 1];
  if (!n) {
    return 1;
  }
  if (n > ASM_LIMIT - a->total) {
    return as_fail(a, "object exceeds size limit");
  }
  if (s->type == 8) {
    if (data || fill) {
      return as_fail(a, "initialized data in NOBITS section");
    }
  } else if (!a->measure_text || a->section != 1) {
    /* Direct NASM uses native text offsets for labels and code pointers.
     * Only the distinct literal and data sections need backing bytes. */
    size_t *capacity = &a->sections.info[a->section].capacity;
    if (s->size + n > *capacity) {
      size_t next = *capacity ? *capacity * 2 : 128;
      if (next < s->size + n) {
        next = s->size + n;
      }
      unsigned char *buf = realloc((void *)s->data, next);
      if (!buf) {
        return as_fail(a, "allocation failed");
      }
      s->data = buf;
      *capacity = next;
    }
    unsigned char *start = (unsigned char *)s->data + s->size;
    if (data) {
      memcpy(start, data, n);
    } else {
      memset(start, fill, n);
    }
  }
  s->size += n;
  a->total += n;
  return 1;
}

static void as_put(unsigned char *p, uint64_t value, int width) {
  for (int i = 0; i < width; ++i) {
    p[i] = (unsigned char)value;
    value >>= 8;
  }
}

static int as_int(Assembler *a, uint64_t value, int width) {
  unsigned char data[8];
  as_put(data, value, width);
  return as_emit(a, data, (size_t)width, 0);
}

static int as_fix(Assembler *a, unsigned sym, unsigned type, size_t offset,
                  int64_t addend) {
  if (!sym) {
    return 0;
  }
  if (a->nrel == a->relcap) {
    size_t cap = a->relcap ? a->relcap * 2 : 64;
    if (cap > ASM_LIMIT / sizeof(*a->relocs)) {
      return 0;
    }
    ziran_elf_reloc *p = realloc(a->relocs, cap * sizeof(*p));
    if (!p) {
      return 0;
    }
    a->relocs = p;
    a->relcap = cap;
  }
  ziran_elf_reloc *r = &a->relocs[a->nrel++];
  r->section = a->section;
  r->symbol = sym;
  r->offset = offset;
  r->type = type;
  r->addend = addend;
  return 1;
}

static unsigned as_label(Assembler *a, const char *name, int defining) {
  char local[48];
  if (isdigit((unsigned char)name[0]) &&
      (defining ? !name[1] : ((name[1] == 'f' || name[1] == 'b') && !name[2]))) {
    unsigned digit = (unsigned)(name[0] - '0');
    if (defining) {
      ++a->numbers[digit];
    }
    unsigned id = a->numbers[digit] + (name[1] == 'f');
    if (!id) {
      return 0;
    }
    snprintf(local, sizeof(local), ".L$number$%u$%u", digit, id);
    name = local;
  }
  AsmIdentifier key;
  if (!as_identifier(a, name, &key) || (!a->nasm && strchr(name, '@'))) {
    return 0;
  }
  unsigned id = as_intern(a, name, key);
  if (id && a->nasm && defining && *name != '.') {
    a->scope = a->symbols[id - 1].name;
    a->scope_length = key.length;
    a->scope_hash = key.hash;
  }
  if (id && defining) {
    ziran_elf_symbol *sym = &a->symbols[id - 1];
    if (sym->section) {
      return as_fail(a, "duplicate label");
    }
    sym->section = a->section;
    sym->value = as_here(a);
  }
  return id;
}

/* A symbolic value is one symbol plus a constant. Bind the name now so
 * forward and backward numeric labels retain their statement-local meaning. */
static int as_value(Assembler *a, char *s, Operand *v, unsigned *branch) {
  if (asm_eval(s, &v->value)) {
    return 1;
  }
  char *p = s;
  while (isalnum((unsigned char)*p) || *p == '_' || *p == '.' || *p == '$' ||
         (a->nasm && *p == '@')) {
    ++p;
  }
  if (p == s) {
    return 0;
  }
  char *end = p;
  if (branch && !strncmp(p, "@PLT", 4)) {
    p += 4;
  }
  p = as_strip(p);
  if (*p && ((*p != '+' && *p != '-') || !asm_eval(p, &v->value))) {
    return 0;
  }
  *end = 0;
  unsigned id = as_label(a, s, 0);
  if (!id) {
    return 0;
  }
  v->symbol = a->symbols[id - 1].name;
  if (branch) {
    *branch = id;
  }
  return 1;
}

static int as_finish(Assembler *a) {
  if (a->seh.text) {
    return as_fail(a, "missing .seh_endproc");
  }
  if (a->cfi.text) {
    return as_fail(a, "missing .cfi_endproc");
  }
  if (a->depth) {
    return as_fail(a, "missing .popsection");
  }
  for (size_t i = 0; i < a->nsym; ++i) {
    ziran_elf_symbol *s = &a->symbols[i];
    if (!s->section) {
      if (!strncmp(s->name, ".L", 2)) {
        return as_fail(a, "undefined local label");
      }
      if (!s->bind) {
        s->bind = 1;
      }
    }
  }
  size_t keep = 0;
  for (size_t i = 0; i < a->nrel; ++i) {
    ziran_elf_reloc r = a->relocs[i];
    ziran_elf_symbol *s = &a->symbols[r.symbol - 1];
    if (s->section == r.section && !s->bind &&
        (r.type == RX_PC32 || r.type == RX_PLT32 || r.type == RX_PC16 ||
         r.type == RX_PC8)) {
      int size = r.type == RX_PC8 ? 1 : r.type == RX_PC16 ? 2 : 4;
      int64_t min = -(INT64_C(1) << (8 * size - 1)), max = -min - 1;
      int64_t d = (int64_t)s->value - (int64_t)r.offset;
      if (r.addend < min - d || r.addend > max - d) {
        return as_fail(a, "relative offset out of range");
      }
      if (!a->measure_text || r.section != 1) {
        as_put((unsigned char *)a->sections.items[r.section - 1].data + r.offset,
               (uint64_t)(d + r.addend), size);
      }
    } else {
      a->relocs[keep++] = r;
    }
  }
  a->nrel = keep;
  return 1;
}

static Operand as_empty(void) {
  Operand x = {.reg = -1, .base = -1, .index = -1, .scale = 1};
  return x;
}

static int as_register(const char *s, Operand *v) {
  /* The eight legacy registers share the same two-letter word name
   * after a width prefix. Select the encoding once, including low-byte
   * aliases, without scanning every spelling for each symbol or literal. */
  int prefix = *s == 'r' || *s == 'e';
  const char *word = s + prefix;
  if (*word && word[1]) {
    int reg = -1, width = *s == 'r' ? 64 : *s == 'e' ? 32 : 16;
    if (!word[2] &&
        (word[1] == 'x' || (!prefix && (word[1] == 'l' || word[1] == 'h')))) {
      reg = word[0] == 'a'   ? 0
            : word[0] == 'c' ? 1
            : word[0] == 'd' ? 2
            : word[0] == 'b' ? 3
                             : -1;
      if (reg >= 0 && word[1] != 'x') {
        width = 8;
        reg += word[1] == 'h' ? 16 : 0;
      }
    } else if (!word[2] || (!prefix && word[2] == 'l' && !word[3])) {
      if (word[1] == 'p') {
        reg = word[0] == 's' ? 4 : word[0] == 'b' ? 5 : -1;
      }
      if (word[1] == 'i') {
        reg = word[0] == 's' ? 6 : word[0] == 'd' ? 7 : -1;
      }
      if (word[2]) {
        width = 8;
      }
    }
    if (reg >= 0) {
      v->kind = REG;
      v->reg = reg;
      v->width = width;
      return 1;
    }
  }
  if (*s && s[1] == 's' && !s[2]) {
    const char *segments = "ecsdfg";
    const char *segment = strchr(segments, *s);
    if (segment) {
      v->kind = SEG;
      v->width = 16;
      v->reg = (int)(segment - segments);
      return 1;
    }
  }
  if ((*s == 'c' || *s == 'd' || *s == 't') && s[1] == 'r' && s[2] >= '0' &&
      s[2] <= '8' && !s[3]) {
    v->kind = *s == 'c' ? CTRLREG : *s == 'd' ? DBGREG : TESTREG;
    v->reg = s[2] - '0';
    return 1;
  }
  if ((!strncmp(s, "tmm", 3) || !strncmp(s, "bnd", 3)) && s[3] >= '0' &&
      s[3] <= (*s == 't' ? '7' : '3') && !s[4]) {
    v->kind = *s == 't' ? TMM : BNDREG;
    v->reg = s[3] - '0';
    v->width = *s == 't' ? 8192 : 128;
    return 1;
  }
  if (*s == 'k' && s[1] >= '0' && s[1] <= '7' && !s[2]) {
    v->kind = KREG;
    v->reg = s[1] - '0';
    v->width = 64;
    return 1;
  }
  if (!strcmp(s, "st") ||
      (!strncmp(s, "st(", 3) && s[3] >= '0' && s[3] <= '7' && s[4] == ')' && !s[5])) {
    v->kind = ST;
    v->reg = s[2] ? s[3] - '0' : 0;
    v->width = 80;
    return 1;
  }
  int mm = !strncmp(s, "mm", 2);
  int zmm = !strncmp(s, "zmm", 3);
  int ymm = !strncmp(s, "ymm", 3);
  int xmm = !strncmp(s, "xmm", 3) || ymm || zmm || mm;
  if (!xmm && *s != 'r') {
    return 0;
  }
  s += mm ? 2 : xmm ? 3 : 1;
  if (!isdigit((unsigned char)*s)) {
    return 0;
  }
  int id = *s++ - '0';
  if (isdigit((unsigned char)*s)) {
    id = 10 * id + *s++ - '0';
  }
  if (id >= (mm ? 8 : xmm ? 32 : 16) || (xmm && *s) || (!xmm && id < 8)) {
    return 0;
  }
  int width = zmm ? 512 : ymm ? 256 : xmm && !mm ? 128 : 64;
  if (*s) {
    if (s[1]) {
      return 0;
    }
    width = *s == 'b' ? 8 : *s == 'w' ? 16 : *s == 'd' ? 32 : 0;
    if (!width) {
      return 0;
    }
  }
  v->kind = mm ? MM : xmm ? XMM : REG;
  v->width = width;
  v->reg = id;
  return 1;
}

/* In Intel syntax an out-of-range register must not turn into an external
 * symbol. Leave ordinary names like xmm_table and k8data available. */
static int as_numbered_vector(const char *s) {
  if (*s == 'k') {
    ++s;
  } else if (!strncmp(s, "mm", 2) || !strncmp(s, "cr", 2) || !strncmp(s, "dr", 2) ||
             !strncmp(s, "tr", 2)) {
    s += 2;
  } else if (!strncmp(s, "xmm", 3) || !strncmp(s, "ymm", 3) || !strncmp(s, "zmm", 3) ||
             !strncmp(s, "tmm", 3) || !strncmp(s, "bnd", 3)) {
    s += 3;
  } else {
    return 0;
  }
  return *s && !s[strspn(s, "0123456789")];
}

/* A register fixes the address width, independently of the data width.
 * Distinguish a non-register term (-1) from an invalid register (-2). */
static int as_address_reg(const char *s, Operand *mem) {
  Operand v = as_empty();
  if (!strcmp(s, "rip") || !strcmp(s, "eip")) {
    v.kind = REG;
    v.reg = 16;
    v.width = *s == 'r' ? 64 : 32;
  } else if (!as_register(s, &v)) {
    return as_numbered_vector(s) ? -2 : -1;
  }
  /* VSIB vector indices do not set the address width. Keep them distinct
   * from general registers and RIP until the encoder checks the opcode. */
  if (v.kind == XMM) {
    return (v.width == 512 ? 32 : v.width == 256 ? 64 : 96) + v.reg;
  }
  if (v.kind != REG || v.width < 16 || (mem->address && mem->address != v.width)) {
    return -2;
  }
  mem->address = v.width;
  return v.reg;
}

static int as_scale(const char *s, Operand *v) {
  int64_t n;
  if (!asm_eval(s, &n) || (n != 1 && n != 2 && n != 4 && n != 8)) {
    return 0;
  }
  v->scale = (int)n;
  return 1;
}

static int as_att_mem(Assembler *a, char *s, Operand *v) {
  v->kind = MEM;
  char *left = strrchr(s, '(');
  if (!left || !strchr(left, '%')) {
    return as_value(a, s, v, 0);
  }
  char *end = strchr(left, ')');
  if (!end || end[1]) {
    return 0;
  }
  *left++ = 0;
  *end = 0;
  char *parts[3];
  int n = as_fields(left, parts, 3);
  if (n < 1) {
    return 0;
  }
  if (*parts[0] && (parts[0][0] != '%' ||
                    (v->base = as_address_reg(parts[0] + 1, v)) < 0 || v->base >= 32)) {
    return 0;
  }
  if (n > 1 &&
      (parts[1][0] != '%' || (v->index = as_address_reg(parts[1] + 1, v)) < 0)) {
    return 0;
  }
  if (n == 3 && !as_scale(parts[2], v)) {
    return 0;
  }
  s = as_strip(s);
  return !*s || as_value(a, s, v, 0);
}

/* NASM distributes a scale across an index and constant displacement.
 * Keep the original address width and let the encoder check the final SIB. */
static int nasm_scaled_index(Operand *v, char *group, char *scale) {
  size_t n = strlen(group);
  if (n < 3 || group[n - 1] != ')' || v->index >= 0 || !as_scale(scale, v)) {
    return 0;
  }
  group[n - 1] = 0;
  char *reg = as_strip(group + 1);
  char *end = (char *)nasm_token(reg);
  const char *rest = gas_space(end);
  int64_t delta = 0;
  if (*rest && ((*rest != '+' && *rest != '-') || !asm_eval(rest, &delta))) {
    return 0;
  }
  *end = 0;
  int index = as_address_reg(reg, v);
  if (index < 0 || index >= 16 || v->address == 16) {
    return 0;
  }
  v->index = index;
  v->value = (int64_t)((uint64_t)v->value + (uint64_t)delta * (unsigned)v->scale);
  return 1;
}

/* An unscaled stack pointer must occupy the base field, even when
 * written second. Use the same ordering for direct NASM operands. */
static int as_intel_reg_term(Operand *v, int reg) {
  if (reg >= 32) {
    if (v->index >= 0) {
      return 0;
    }
    v->index = reg;
  } else if (v->base < 0) {
    v->base = reg;
  } else if (v->index < 0) {
    if (reg == 4) {
      v->index = v->base;
      v->base = reg;
    } else {
      v->index = reg;
    }
  } else {
    return 0;
  }
  return 1;
}

static int as_intel_term(Assembler *a, Operand *v, char *s, int sign) {
  int64_t constant;
  char *star = strchr(s, '*');
  if (star && asm_eval(s, &constant)) {
    v->value = (int64_t)((uint64_t)v->value + (uint64_t)sign * (uint64_t)constant);
    return 1;
  }
  if (star) {
    *star = 0;
    char *left = as_strip(s), *right = as_strip(star + 1);
    if (a->nasm && sign > 0) {
      if (*left == '(' && !asm_eval(left, &constant)) {
        return nasm_scaled_index(v, left, right);
      }
      if (*right == '(' && !asm_eval(right, &constant)) {
        return nasm_scaled_index(v, right, left);
      }
    }
    int index = as_address_reg(left, v);
    if (index == -1) {
      index = as_address_reg(right, v);
      right = left;
    }
    if (index >= 0) {
      if (sign < 0 || v->index >= 0 || !as_scale(right, v)) {
        return 0;
      }
      v->index = index;
      return 1;
    }
    return 0;
  }
  int reg = as_address_reg(s, v);
  if (reg == -2) {
    return 0;
  }
  if (reg >= 0) {
    if (sign < 0) {
      return 0;
    }
    return as_intel_reg_term(v, reg);
  }
  Operand x = as_empty();
  if (!as_value(a, s, &x, 0)) {
    return 0;
  }
  if (x.symbol) {
    if (sign < 0 || v->symbol) {
      return 0;
    }
    v->symbol = x.symbol;
  }
  v->value = (int64_t)((uint64_t)v->value + (uint64_t)sign * (uint64_t)x.value);
  return 1;
}

/* Return the bracket without consuming any input on a speculative parse. */
static char *as_intel_bracket(Assembler *a, char *s, Operand *v) {
  static const struct {
    const char *name;
    int bits;
  } sizes[] = {{"byte", 8},         {"word", 16},      {"dword", 32},
               {"fword", 48},       {"qword", 64},     {"xmmword", 128},
               {"ymmword", 256},    {"zmmword", 512},  {"tbyte", 80},
               {"fpuenv14", 112},   {"fpuenv28", 224}, {"fpustate94", 752},
               {"fpustate108", 864}};

  for (size_t i = 0; *s != '[' && i < sizeof sizes / sizeof *sizes; ++i) {
    if (*s != sizes[i].name[0]) {
      continue;
    }
    size_t n = strlen(sizes[i].name);
    if (!strncmp(s, sizes[i].name, n) && isspace((unsigned char)s[n])) {
      s = (char *)gas_space(s + n);
      if (!strncmp(s, "ptr", 3) && isspace((unsigned char)s[3])) {
        s = (char *)gas_space(s + 3);
      } else if (!a->nasm) {
        return NULL;
      }
      v->width = sizes[i].bits;
      break;
    }
  }
  return *s == '[' ? s : NULL;
}

static int as_intel_mem(Assembler *a, char *s, Operand *v) {
  v->kind = MEM;
  s = as_intel_bracket(a, s, v);
  if (!s || s[strlen(s) - 1] != ']') {
    return 0;
  }
  s[strlen(s) - 1] = 0;
  s = as_strip(s + 1);
  if (a->nasm && !strncmp(s, "rel", 3) && isspace((unsigned char)s[3])) {
    v->base = 16;
    v->address = 64;
    s = as_strip(s + 3);
  } else if (a->nasm && !strncmp(s, "abs", 3) && isspace((unsigned char)s[3])) {
    s = as_strip(s + 3);
  }
  int sign = 1;
  for (;;) {
    s = as_strip(s);
    while (*s == '-' || *s == '+') {
      if (*s == '-') {
        sign = -sign;
      }
      s = as_strip(s + 1);
    }
    char *end = s;
    int depth = 0;
    while (*end && (depth || (*end != '+' && *end != '-'))) {
      if (*end == '(') {
        ++depth;
      }
      if (*end == ')') {
        --depth;
      }
      ++end;
    }
    char sep = *end;
    *end = 0;
    if (!as_intel_term(a, v, as_strip(s), sign)) {
      return 0;
    }
    if (!sep) {
      return 1;
    }
    sign = sep == '-' ? -1 : 1;
    s = end + 1;
  }
}

static int as_operand(Assembler *a, char *s, Operand *v, unsigned *branch) {
  if (!*s) {
    return 0;
  }
  if (a->intel) {
    if (strchr(s, '[') && *s != '\'') {
      return as_intel_mem(a, s, v);
    }
    if (as_register(s, v)) {
      return 1;
    }
    if (!branch && as_numbered_vector(s)) {
      return 0;
    }
    v->kind = IMM;
    if (!as_value(a, s, v, branch)) {
      return 0;
    }
    if (v->symbol && !branch && !a->nasm) {
      v->kind = MEM;
    }
    return 1;
  }
  if (branch && *s != '*') {
    v->kind = IMM;
    return as_value(a, s, v, branch);
  }
  if (branch) {
    s = as_strip(s + 1);
  }
  if (*s == '%' && (!strchr(s, '(') || !strncmp(s, "%st(", 4))) {
    return as_register(s + 1, v);
  }
  if (*s == '$' && !branch) {
    v->kind = IMM;
    return as_value(a, as_strip(s + 1), v, 0);
  }
  return as_att_mem(a, s, v);
}

static int as_suffix(char c) {
  return c == 'b' ? 8 : c == 'w' ? 16 : c == 'l' ? 32 : c == 'q' ? 64 : 0;
}

/* Strip a size suffix only from scalar instructions that accept one. This
 * keeps e.g. cmovb, movq with XMM registers, and SSE lane suffixes intact. */
static int as_mnemonic(char *op, Operand *v) {
  static const char *const scalar[] = {
      "adc",     "add",      "and",    "bsf",    "bsr",    "bswap",      "bt",
      "btr",     "bts",      "call",   "cmp",    "dec",    "div",        "idiv",
      "imul",    "inc",      "jmp",    "lea",    "mov",    "movabs",     "mul",
      "neg",     "not",      "or",     "pop",    "push",   "ret",        "rol",
      "ror",     "sal",      "sar",    "sbb",    "shl",    "shr",        "sub",
      "test",    "xchg",     "xor",    "btc",    "xadd",   "cmpxchg",    "rcl",
      "rcr",     "shld",     "shrd",   "lzcnt",  "tzcnt",  "popcnt",     "adcx",
      "adox",    "nop",      "movnti", "rdrand", "rdseed", "leave",      "andn",
      "bextr",   "blsi",     "blsmsk", "blsr",   "bzhi",   "mulx",       "pdep",
      "pext",    "rorx",     "sarx",   "shlx",   "shrx",   "blcfill",    "blsfill",
      "blcs",    "tzmsk",    "blcic",  "blsic",  "t1mskc", "blcmsk",     "blci",
      "sal.alt", "test.alt", "umov",   "ibts",   "xbts",   "cmpxchg486", "jmpe",
      "add.82",  "or.82",    "adc.82", "sbb.82", "and.82", "sub.82",     "xor.82",
      "cmp.82"};
  size_t n = strlen(op);
  if (!n) {
    return 0;
  }
  int w = as_suffix(op[n - 1]);
  if (strchr("xyz", op[n - 1]) && *op == 'v') {
    char size = op[n - 1];
    op[n - 1] = 0;
    if (!strcmp(op, "vcvtpd2ps") || !strcmp(op, "vcvtpd2dq") ||
        !strcmp(op, "vcvttpd2dq") || !strcmp(op, "vcvtdq2ph") ||
        !strcmp(op, "vcvtudq2ph") || !strcmp(op, "vcvtpd2ph") ||
        !strcmp(op, "vcvtqq2ph") || !strcmp(op, "vcvtuqq2ph") ||
        !strcmp(op, "vcvtps2phx") || !strcmp(op, "vfpclassph") ||
        !strcmp(op, "vcvtqq2ps") || !strcmp(op, "vcvtuqq2ps") ||
        !strcmp(op, "vcvtpd2udq") || !strcmp(op, "vcvttpd2udq") ||
        !strcmp(op, "vfpclassps") || !strcmp(op, "vfpclasspd") ||
        !strcmp(op, "vcvtneps2bf16")) {
      int bits = size == 'x' ? 128 : size == 'y' ? 256 : 512;
      if (v[1].kind == MEM) {
        v[1].width = bits;
      }
      return v[1].width == bits;
    }
    op[n - 1] = size;
  }
  if (*op == 'v' && (w == 32 || w == 64) && v[0].kind == REG) {
    char suffix = op[n - 1];
    op[n - 1] = 0;
    const EvexConversion *form = evex_conversion(op + 1);
    if (form && !form->to_float && form->bits != 16 && !strstr(op, "2usi")) {
      return v[0].width == w;
    }
    op[n - 1] = suffix;
  }
  const char *cv = op + (*op == 'v');
  if ((w == 32 || w == 64) &&
      (((!strncmp(cv, "cvtsi2sd", 8) || !strncmp(cv, "cvtsi2ss", 8) ||
         !strncmp(cv, "cvtsi2sh", 8)) &&
        strlen(cv) == 9) ||
       ((!strncmp(cv, "cvtusi2sh", 9) || !strncmp(cv, "cvtusi2ss", 9) ||
         !strncmp(cv, "cvtusi2sd", 9)) &&
        strlen(cv) == 10))) {
    Operand *src = &v[1 + (*op == 'v')];
    if (src->kind == MEM) {
      src->width = w;
    }
    op[n - 1] = 0;
    return src->width == w;
  }
  if (!w || v[0].kind == XMM || v[1].kind == XMM || v[0].kind == MM ||
      v[1].kind == MM) {
    return 1;
  }
  if ((!strcmp(op, "movzxw") || !strcmp(op, "movsxw")) && v[0].width == 16) {
    if (v[1].kind == MEM) {
      v[1].width = 16;
    }
    op[5] = 0;
    return v[1].width == 16;
  }
  if (n == 6 && (!strncmp(op, "movz", 4) || !strncmp(op, "movs", 4))) {
    int src = as_suffix(op[4]);
    if (!src || v[0].kind != REG || v[0].width != w) {
      return 0;
    }
    if (v[1].kind == MEM) {
      v[1].width = src;
    }
    if (v[1].width != src) {
      return 0;
    }
    if (!strcmp(op, "movslq")) {
      strcpy(op, "movsxd");
    } else {
      strcpy(op, op[3] == 'z' ? "movzx" : "movsx");
    }
    return 1;
  }
  if (n > 4 && !strncmp(op, "set", 3) && w == 8 && x86_condition(op + 3) < 0) {
    op[n - 1] = 0;
    return x86_condition(op + 3) >= 0;
  }
  if (n > 5 && !strncmp(op, "cmov", 4) && x86_condition(op + 4) < 0) {
    op[n - 1] = 0;
    return w >= 16 && v[0].width == w && x86_condition(op + 4) >= 0;
  }
  for (size_t i = 0; i < sizeof scalar / sizeof *scalar; ++i) {
    if (strlen(scalar[i]) != n - 1 || strncmp(op, scalar[i], n - 1)) {
      continue;
    }
    if ((!strcmp(scalar[i], "ret") || !strcmp(scalar[i], "leave") ||
         !strcmp(scalar[i], "nop")) &&
        v[0].kind == NONE) {
      return 1;
    }
    op[n - 1] = 0;
    if (v[0].kind == IMM && (!strcmp(op, "push") || !strcmp(op, "call") ||
                             !strcmp(op, "jmp") || !strcmp(op, "ret"))) {
      v[0].width = w;
    }
    if (v[0].kind == REG && v[0].width != w) {
      return 0;
    }
    for (int j = 0; j < 3; ++j) {
      if (v[j].kind == MEM) {
        v[j].width = w;
      }
    }
    break;
  }
  return 1;
}

/* A writemask belongs to the destination. A broadcast belongs to a
 * memory source and carries the number of elements, not the byte width. */
static int as_vector_operand(Assembler *a, char *s, Operand *v, int dest) {
  char *tag = strchr(s, '{');
  if (tag) {
    *tag++ = 0;
  }
  if (!as_operand(a, as_strip(s), v, 0)) {
    return 0;
  }
  while (tag) {
    char *end = strchr(tag, '}');
    if (!end) {
      return 0;
    }
    *end = 0;
    tag = as_strip(tag);
    if (!strcmp(tag, "z")) {
      if (!dest || v->kind != XMM || !v->mask || v->zero) {
        return 0;
      }
      v->zero = 1;
    } else if (!strncmp(tag, "1to", 3)) {
      if (dest || v->kind != MEM || v->broadcast) {
        return 0;
      }
      static const char *const lengths[] = {"2", "4", "8", "16", "32", "64"};
      for (size_t i = 0; i < sizeof lengths / sizeof *lengths; ++i) {
        if (!strcmp(tag + 3, lengths[i])) {
          v->broadcast = 2 << i;
        }
      }
      if (!v->broadcast) {
        return 0;
      }
    } else {
      if (!a->intel && *tag == '%') {
        ++tag;
      }
      if (!dest || v->mask || (v->kind != XMM && v->kind != MEM && v->kind != KREG) ||
          tag[0] != 'k' || tag[1] < '1' || tag[1] > '7' || tag[2]) {
        return 0;
      }
      v->mask = tag[1] - '0';
    }
    tag = as_strip(end + 1);
    if (!*tag) {
      break;
    }
    if (*tag++ != '{') {
      return 0;
    }
  }
  return 1;
}

#include "branch.inc"
#include "portable.inc"
#define ZIRAN_ASM_ARM32_VECTOR 1
#define ZIRAN_ASM_ARM64_VECTOR 1
#include "arm32.inc"
#include "arm64.inc"

static int as_named_branch(Assembler *a, const char *op, const char *args) {
  unsigned id = as_label(a, args, 0);
  if (!id) {
    return as_fail(a, "invalid operand");
  }
  Operand target = as_empty();
  target.kind = IMM;
  target.symbol = a->symbols[id - 1].name;
  return as_relative(a, op, target, id, 0, 0, 0) &&
         (!a->portable || lower_branch(a, op, target, id));
}

static int as_instruction(Assembler *a, char *op, char *args) {
  /* A bare NASM local jump has one symbolic operand. Keep expressions,
   * prefixes and decorated transfers on the general operand path. */
  if (*op == 'j' && *args == '.' && a->nasm && a->intel && as_ident(args) &&
      (!strcmp(op, "jmp") || x86_condition(op + 1) >= 0)) {
    return as_named_branch(a, op, args);
  }
  int lock = !strcmp(op, "lock");
  if (lock) {
    op = args;
    while (*args && !isspace((unsigned char)*args)) {
      if (a->nasm) {
        *args = (char)tolower((unsigned char)*args);
      }
      ++args;
    }
    if (!*args) {
      return as_fail(a, "missing LOCK instruction or operands");
    }
    *args++ = 0;
    args = as_strip(args);
  }
  int data = 0, address_prefix = 0, force_short = 0;
  while (!strcmp(op, "data16") || !strcmp(op, "data32") || !strcmp(op, "data64") ||
         !strcmp(op, "rex.w") || !strcmp(op, "rex.W") || !strcmp(op, "addr16") ||
         !strcmp(op, "addr32")) {
    int *width = *op == 'a' ? &address_prefix : &data;
    if (*width) {
      return as_fail(a, "repeated size prefix");
    }
    *width = op[4] == '1' ? 16 : op[4] == '3' ? 32 : 64;
    if (*width == 64 && a->mode != 64) {
      return as_fail(a, "invalid size prefix");
    }
    op = args;
    while (*args && !isspace((unsigned char)*args)) {
      ++args;
    }
    if (!*op) {
      return as_fail(a, "missing instruction after prefix");
    }
    if (*args) {
      *args++ = 0;
      args = as_strip(args);
    }
  }
  char *parts[5];
  Operand v[5];
  for (int i = 0; i < 5; ++i) {
    v[i] = as_empty();
  }
  int load = !strcmp(op, "{load}");
  if (load || !strcmp(op, "{evex}") || !strcmp(op, "{mvex}")) {
    int mvex = op[1] == 'm';
    op = args;
    while (*args && !isspace((unsigned char)*args)) {
      ++args;
    }
    if (!*args) {
      return as_fail(a, "missing operands after encoding prefix");
    }
    *args++ = 0;
    if (!load && *op != 'v' &&
        !(mvex && (!strcmp(op, "clevict0") || !strcmp(op, "clevict1")))) {
      return as_fail(a, "invalid vector instruction");
    }
    args = as_strip(args);
    v[0].evex = load ? 0 : mvex ? 2 : 1;
  }
  char stringop[32];
  if (!strcmp(op, "repz") || !strcmp(op, "repnz")) {
    op[strlen(op) - 1] = 'e';
  }
  if (!strcmp(op, "rep") || !strcmp(op, "repe") || !strcmp(op, "repne")) {
    if (strlen(args) > 16) {
      return 0;
    }
    snprintf(stringop, sizeof(stringop), "%s %s", op, args);
    op = stringop;
    *args = 0;
  }
  if (a->intel && !strncmp(args, "far", 3) &&
      (!args[3] || isspace((unsigned char)args[3]))) {
    if (!strcmp(op, "ret")) {
      op = "lret";
    } else if (!strcmp(op, "call")) {
      op = "lcall";
    } else if (!strcmp(op, "jmp")) {
      op = "ljmp";
    } else {
      return as_fail(a, "invalid far transfer");
    }
    args = as_strip(args + 3);
  }
  char sized[12];
  if (data && ((!strcmp(op, "nop") && !*args) || !strcmp(op, "lret") ||
               !strcmp(op, "retf") || !strcmp(op, "ljmp") || !strcmp(op, "lcall") ||
               !strcmp(op, "enter") || !strcmp(op, "leave") || !strcmp(op, "iret") ||
               !strcmp(op, "ret") || !strcmp(op, "push") || !strcmp(op, "pop"))) {
    snprintf(sized, sizeof sized, "%.5s%c", op,
             data == 16   ? 'w'
             : data == 32 ? 'l'
                          : 'q');
    op = sized;
    data = 0;
  }
  if (data == 64) {
    return as_fail(a, "invalid 64-bit prefix");
  }
  int n = as_fields(args, parts, 5);
  int far_indirect = n == 1 && (!strncmp(op, "lcall", 5) || !strncmp(op, "ljmp", 4));
  int mask_branch = !strcmp(op, "jkzd") || !strcmp(op, "jknzd");
  int branch = op[0] == 'j' || !strcmp(op, "call") || !strcmp(op, "callq") ||
               !strcmp(op, "callw") || !strcmp(op, "calll") ||
               !strncmp(op, "loop", 4) || !strcmp(op, "xbegin");
  if (a->intel && mask_branch && n == 2 && !strncmp(parts[1], "short ", 6)) {
    force_short = 1;
    parts[1] = as_strip(parts[1] + 6);
  }
  if (a->intel && branch && n == 1 && !strncmp(parts[0], "short ", 6)) {
    force_short = 1;
    parts[0] = as_strip(parts[0] + 6);
  }
  if (n < 0) {
    return as_fail(a, "invalid operand list");
  }
  /* Count from the destination in both dialects. The rounding operand
   * follows the register operands and precedes any immediate. */
  int control = -1;
  if (*op == 'v') {
    static const char *const names[] = {NULL,       "{rn-sae}", "{rd-sae}",
                                        "{ru-sae}", "{rz-sae}", "{sae}"};
    for (int i = 0; i < n; ++i) {
      if (*parts[i] != '{') {
        continue;
      }
      int rc = RC_RN;
      while (rc <= RC_SAE && strcmp(parts[i], names[rc])) {
        ++rc;
      }
      if (rc > RC_SAE || control >= 0 || v[0].evex == 2) {
        return as_fail(a, "invalid EVEX rounding decorator");
      }
      control = a->intel ? i : n - 1 - i;
      v[0].rounding = (X86Rounding)rc;
      v[0].evex = 1;
      --n;
      memmove(parts + i, parts + i + 1, (n - i) * sizeof *parts);
      --i;
    }
  }
  /* Keep the ID bound during operand parsing for both the relative fixup
   * and the portable transfer, including numeric and scoped labels. */
  unsigned target_id = 0;
  for (int i = 0; i < n; ++i) {
    int index = a->intel || !strncmp(op, "enter", 5) || !strncmp(op, "bound", 5)
                    ? i
                    : n - 1 - i;
    if (a->nasm && *op == 'f' && x87_nasm_register(parts[i], &v[index])) {
      continue;
    }
    if (a->nasm && n == 1 && !strcmp(op, "push")) {
      if (!nasm_push_operand(a, parts[i], &v[index])) {
        return as_fail(a, "invalid NASM push operand");
      }
      continue;
    }
    int target = (branch && (!mask_branch || index == 1)) || far_indirect;
    if (!(*op == 'v'
              ? as_vector_operand(a, parts[i], &v[index], index == 0)
              : as_operand(a, parts[i], &v[index], target ? &target_id : NULL))) {
      return as_fail(a, "invalid operand");
    }
  }
  /* Narrow the complement of an in-range NASM bit mask to its destination
   * width. Other immediates still go through the encoder's range checks. */
  if (a->nasm && n == 2 && *parts[1] == '~' && v[1].kind == IMM && !v[1].symbol &&
      (v[0].width == 8 || v[0].width == 16 || v[0].width == 32) &&
      (!strcmp(op, "and") || !strcmp(op, "or") || !strcmp(op, "xor") ||
       !strcmp(op, "test"))) {
    int64_t modulus = INT64_C(1) << v[0].width;
    if (v[1].value < 0 && v[1].value >= -modulus) {
      v[1].value += modulus;
    }
  }
  if (control >= 0) {
    /* GNU AT&T places the control after an integer source. Intel also
     * permits it after all registers. */
    int integer = n == 3 && v[2].kind == REG;
    if (n < 2 || (control != n - (integer || v[n - 1].kind == IMM) &&
                  !(integer && a->intel && control == n))) {
      return as_fail(a, "misplaced EVEX rounding decorator");
    }
  }
  for (int i = 0; i < n; ++i) {
    if (x86_special_kind(v[i].kind) && v[i].kind != SEG) {
      v[i].width = a->mode == 64 ? 64 : 32;
    }
  }
  if ((!a->intel || op == sized) && !x86_special_kind(v[0].kind) &&
      !x86_special_kind(v[1].kind) && !as_mnemonic(op, v)) {
    return as_fail(a, "invalid size suffix");
  }
  if (lock && !as_lockable(op, v, n)) {
    return as_fail(a, "unsupported LOCK operation or non-memory destination");
  }
  if (load && (n != 2 || v[0].kind != REG)) {
    return as_fail(a, "{load} requires a register destination and one source");
  }
  if (mask_branch && a->portable) {
    return as_fail(a, "unsupported ZX mask branch");
  }
  if (mask_branch) {
    return n == 2 && !data && !address_prefix &&
           as_mask_branch(a, op[2] == 'n', v[0], v[1], force_short);
  }
  if (!strcmp(op, "jmpe")) {
    if (data && v[0].width && v[0].width != data) {
      return as_fail(a, "conflicting JMPE width");
    }
    if (data) {
      v[0].width = data;
    }
    branch = data = 0;
  }
  if (branch && n == 1 && v[0].kind == IMM) {
    if (a->portable && (data || address_prefix)) {
      return as_fail(a, "unsupported ZX branch prefix");
    }
    return as_relative(a, op, v[0], target_id, data, address_prefix, force_short) &&
           (!a->portable || lower_branch(a, op, v[0], target_id));
  }
  if (address_prefix && !n) {
    v[0].address = address_prefix;
    address_prefix = 0;
  } else if (address_prefix && n == 2 &&
             (!strcmp(op, "mov") || !strcmp(op, "movabs"))) {
    Operand *mem = v[0].kind == MEM ? &v[0] : &v[1];
    if (mem->kind == MEM && mem->base < 0 && mem->index < 0) {
      mem->address = address_prefix;
      address_prefix = 0;
    }
  }
  if (data || address_prefix || force_short) {
    return as_fail(a, "expected direct branch after prefix");
  }
  unsigned char bytes[16];
  int disp = -1, imm = -1;
  op = simd_compare_alias(op, v, &n);
  int len = encode_x86_operands(a->mode, a->intel, load, op, v, bytes, &disp, &imm);
  if (len < 1 || len > 15) {
    return as_fail(a, "unsupported instruction or operand combination");
  }
  /* Emit before computing fixup offsets. The displacement is relative to
   * the end of the instruction, including this prefix. */
  if (lock && (len == 15 || !as_int(a, 0xf0, 1))) {
    return as_fail(a, "cannot encode LOCK prefix");
  }
  if (a->portable && !lower_prefixed(a, op, v, n, lock)) {
    return 0;
  }
  for (int i = 0; i < n; ++i) {
    if (!v[i].symbol) {
      continue;
    }
    int mem = v[i].kind == MEM;
    int offset = mem ? disp : imm;
    int address = v[i].address ? v[i].address : a->mode;
    int width = mem ? (address == 16 ? 2 : 4) : len - offset;
    if (mem && !strcmp(op, "movabs") && address == 64) {
      width = 8;
    }
    if (offset < 0 || (width != 2 && width != 4 && width != 8) ||
        offset > len - width) {
      return as_fail(a, "invalid symbolic operand");
    }
    int relative = mem ? v[i].base == 16 : branch;
    unsigned type = width == 2   ? (relative ? RX_PC16 : RX_16)
                    : relative   ? (mem || a->mode != 64 ? RX_PC32 : RX_PLT32)
                    : width == 8 ? RX_64
                    : (mem ? address == 64 : v[0].width == 64) ? RX_32S
                                                               : RX_32;
    int64_t adjustment = relative ? len - offset : 0;
    if (v[i].value < INT64_MIN + adjustment) {
      return 0;
    }
    if (!as_fix(a, as_symbol(a, v[i].symbol), type, as_here(a) + offset,
                v[i].value - adjustment)) {
      return 0;
    }
    memset(bytes + offset, 0, (size_t)width);
  }
  return as_emit(a, bytes, (size_t)len, 0);
}

/* Emit DWARF call frame instructions in .eh_frame. Each FDE points back to
 * the shared CIE and has one PC-relative relocation to the function start. */
static int as_uleb(Assembler *a, uint64_t n) {
  do {
    if (!as_int(a, (n & 127) | (n >= 128 ? 128 : 0), 1)) {
      return 0;
    }
    n >>= 7;
  } while (n);
  return 1;
}

static int as_cfi_start(Assembler *a) {
  /* v1, zR, code alignment 1, data alignment -8, RIP in column 16,
   * signed PC-relative 32-bit pointer. CFA = RSP+8, RIP at CFA-8. */
  static const unsigned char cie[] = {20,   0,    0,   0, 0,    0,    0,  0,
                                      1,    'z',  'R', 0, 1,    0x78, 16, 1,
                                      0x1b, 0x0c, 7,   8, 0x90, 1,    0,  0};
  AsmCFI *f = &a->cfi;
  if (f->text || !(a->sections.items[a->section - 1].flags & 4)) {
    return 0;
  }
  f->text = a->section;
  f->start = f->last = as_here(a);
  f->cfa = 8;
  char label[48];
  snprintf(label, sizeof(label), ".L$cfi$%u$%u", f->text, (unsigned)f->start);
  unsigned symbol = as_label(a, label, 1);
  f->frame = as_section(a, ".eh_frame", a->portable ? 0 : 2, 8);
  if (!symbol || !f->frame) {
    return 0;
  }
  a->section = f->frame;
  if (!as_here(a) && !as_emit(a, cie, sizeof cie, 0)) {
    return 0;
  }
  f->fde = as_here(a);
  return as_int(a, 0, 4) && as_int(a, f->fde + 4, 4) &&
         as_fix(a, symbol, RX_PC32, as_here(a), 0) && as_int(a, 0, 8) &&
         as_int(a, 0, 1);
}

static int as_cfi(Assembler *a, const char *op, char *args) {
  AsmCFI *f = &a->cfi;
  if (!strcmp(op, ".cfi_startproc")) {
    return !*args && as_cfi_start(a);
  }
  if (f->text != a->section) {
    return 0;
  }
  size_t pc = as_here(a);
  a->section = f->frame;
  if (!strcmp(op, ".cfi_endproc")) {
    if (*args || f->depth || !as_emit(a, NULL, (8 - as_here(a) % 8) % 8, 0)) {
      return 0;
    }
    unsigned char *p = (unsigned char *)a->sections.items[f->frame - 1].data + f->fde;
    as_put(p, as_here(a) - f->fde - 4, 4);
    as_put(p + 12, pc - f->start, 4);
    f->text = 0;
    return 1;
  }
  size_t delta = pc - f->last;
  f->last = pc;
  if (delta && delta < 64) {
    if (!as_int(a, 0x40 + delta, 1)) {
      return 0;
    }
  } else if (delta) {
    int w = delta < 256 ? 1 : delta < 65536 ? 2 : 4;
    if (!as_int(a, w == 1 ? 2 : w == 2 ? 3 : 4, 1) || !as_int(a, delta, w)) {
      return 0;
    }
  }
  if (!strcmp(op, ".cfi_remember_state")) {
    if (*args || f->depth == ASM_NEST) {
      return 0;
    }
    f->saved[f->depth++] = f->cfa;
    return as_int(a, 10, 1);
  }
  if (!strcmp(op, ".cfi_restore_state")) {
    if (*args || !f->depth) {
      return 0;
    }
    f->cfa = f->saved[--f->depth];
    return as_int(a, 11, 1);
  }
  int64_t offset;
  if (!strcmp(op, ".cfi_def_cfa_offset")) {
    if (!asm_eval(args, &offset) || offset < 0 || offset > INT32_MAX) {
      return 0;
    }
    f->cfa = offset;
    return as_int(a, 14, 1) && as_uleb(a, (uint64_t)offset);
  }
  if (!strcmp(op, ".cfi_adjust_cfa_offset")) {
    if (!asm_eval(args, &offset) || offset < -f->cfa || offset > INT32_MAX - f->cfa) {
      return 0;
    }
    f->cfa += offset;
    return as_int(a, 14, 1) && as_uleb(a, (uint64_t)f->cfa);
  }
  char *p[2];
  int n = as_fields(args, p, 2);
  if (n < 1) {
    return 0;
  }
  Operand addr = {.address = 64};
  int reg = as_address_reg(p[0] + (*p[0] == '%'), &addr);
  if (reg < 0 || reg > 15) {
    return 0;
  }
  static const unsigned dwarf[] = {0, 2, 1,  3,  7,  6,  4,  5,
                                   8, 9, 10, 11, 12, 13, 14, 15};
  if (!strcmp(op, ".cfi_def_cfa_register")) {
    return n == 1 && as_int(a, 13, 1) && as_uleb(a, dwarf[reg]);
  }
  if (!strcmp(op, ".cfi_def_cfa")) {
    if (n != 2 || !asm_eval(p[1], &offset) || offset < 0 || offset > INT32_MAX) {
      return 0;
    }
    f->cfa = offset;
    return as_int(a, 12, 1) && as_uleb(a, dwarf[reg]) && as_uleb(a, (uint64_t)offset);
  }
  if (!strcmp(op, ".cfi_restore")) {
    return n == 1 && as_int(a, 0xc0 + dwarf[reg], 1);
  }
  if (strcmp(op, ".cfi_offset") || n != 2 || !asm_eval(p[1], &offset) || offset > 0 ||
      offset % 8) {
    return 0;
  }
  return as_int(a, 0x80 + dwarf[reg], 1) && as_uleb(a, (uint64_t)(offset / -8));
}

static int as_select(Assembler *a, char **p, int n) {
  if (n < 1 || !*p[0]) {
    return 0;
  }
  /* A ZX image stores literal pools directly. GNU merge and string flags
   * permit an ELF linker to coalesce entries but do not require coalescing. */
  if (a->portable && n == 4 && (!strcmp(p[1], "\"aM\"") || !strcmp(p[1], "\"aMS\""))) {
    int64_t size;
    if (strcmp(p[2], "@progbits") || !asm_eval(p[3], &size) || size < 1 ||
        size > ASM_LIMIT) {
      return 0;
    }
    p[1] = "\"a\"";
    n = 3;
  }
  unsigned flags = !strcmp(p[0], ".text")                            ? 6
                   : !strcmp(p[0], ".data") || !strcmp(p[0], ".bss") ? 3
                   : !strcmp(p[0], ".rodata")                        ? 2
                                                                     : 0;
  unsigned group = 0;
  if (n > 1) {
    flags = 0;
    const char *q = p[1];
    if (*q++ != '"') {
      return 0;
    }
    while (*q && *q != '"') {
      if (*q == 'a') {
        flags |= 2;
      } else if (*q == 'x') {
        flags |= 4;
      } else if (*q == 'w') {
        flags |= 1;
      } else if (*q == 'G') {
        if (n != 5 || strcmp(p[4], "comdat") || !(group = as_symbol(a, p[3]))) {
          return 0;
        }
      } else {
        return 0;
      }
      ++q;
    }
    if (*q != '"' || q[1] || (n > 3 && !group)) {
      return 0;
    }
    if (n >= 3 && strcmp(p[2], "@progbits") && strcmp(p[2], "@nobits")) {
      return 0;
    }
  }
  unsigned idx = as_section(a, p[0], flags, 1);
  if (!idx) {
    return 0;
  }
  a->section = idx;
  ziran_elf_section *s = &a->sections.items[idx - 1];
  if (n > 1 && (s->flags != flags || (s->comdat && s->comdat != group))) {
    return 0;
  }
  if (group) {
    s->comdat = group;
  }
  if (n >= 3 && !strcmp(p[2], "@nobits")) {
    if (s->data || (a->measure_text && idx == 1 && s->size && s->type != 8)) {
      return 0;
    }
    s->type = 8;
  }
  return 1;
}

static int as_symbol_directive(Assembler *a, const char *op, char **p, int n) {
  if (n < 1) {
    return 0;
  }
  unsigned id = as_symbol(a, p[0]);
  if (!id) {
    return 0;
  }
  ziran_elf_symbol *sym = &a->symbols[id - 1];
  if (!strcmp(op, ".type")) {
    if (n != 2) {
      return 0;
    }
    if (!strcmp(p[1], "@function")) {
      sym->type = 2;
    } else if (!strcmp(p[1], "@object")) {
      sym->type = 1;
    } else {
      return 0;
    }
    return 1;
  }
  if (!strcmp(op, ".size")) {
    if (n != 2) {
      return 0;
    }
    int64_t value;
    if (asm_eval(p[1], &value) && value >= 0) {
      sym->size = (uint64_t)value;
    } else {
      char *minus = strchr(p[1], '-');
      if (!minus || strcmp(as_strip(minus + 1), sym->name) ||
          sym->section != a->section) {
        return 0;
      }
      *minus = 0;
      const char *end = as_strip(p[1]);
      uint64_t limit = as_here(a);
      if (strcmp(end, ".")) {
        unsigned last = as_symbol(a, end);
        if (!last || a->symbols[last - 1].section != a->section) {
          return 0;
        }
        limit = a->symbols[last - 1].value;
        sym = &a->symbols[id - 1];
      }
      if (limit < sym->value) {
        return 0;
      }
      sym->size = limit - sym->value;
    }
    return 1;
  }
  for (int i = 0; i < n; ++i) {
    id = as_symbol(a, p[i]);
    if (!id) {
      return 0;
    }
    sym = &a->symbols[id - 1];
    if (!strcmp(op, ".globl") || !strcmp(op, ".global") || !strcmp(op, ".extern")) {
      sym->bind = 1;
    } else if (!strcmp(op, ".weak")) {
      sym->bind = 2;
    } else if (!strcmp(op, ".hidden")) {
      sym->visibility = 2;
    } else {
      return as_fail(a, "unsupported directive");
    }
  }
  return 1;
}

static int as_data(Assembler *a, char **p, int n, int width) {
  for (int i = 0; i < n; ++i) {
    Operand x = as_empty();
    if (!as_value(a, p[i], &x, 0)) {
      return 0;
    }
    if (x.symbol) {
      if (width < 2 || !as_fix(a, as_symbol(a, x.symbol),
                               width == 8   ? RX_64
                               : width == 2 ? RX_16
                                            : RX_32,
                               as_here(a), x.value)) {
        return 0;
      }
      x.value = 0;
    }
    if (!as_int(a, (uint64_t)x.value, width)) {
      return 0;
    }
  }
  return n > 0;
}

#include "seh.inc"

static int as_directive(Assembler *a, char *op, char *args) {
  if (!strncmp(op, ".seh_", 5)) {
    return as_seh(a, op, args);
  }
  if (a->seh.text &&
      (!strcmp(op, ".text") || !strcmp(op, ".data") || !strcmp(op, ".bss") ||
       !strcmp(op, ".rodata") || !strcmp(op, ".section") ||
       !strcmp(op, ".pushsection") || !strcmp(op, ".popsection"))) {
    return as_fail(a, "section switch inside SEH procedure");
  }
  if (!strcmp(op, ".code16") || !strcmp(op, ".code32") || !strcmp(op, ".code64")) {
    if (*args || a->cfi.text || a->seh.text) {
      return as_fail(a, "invalid code mode switch");
    }
    a->mode = op[5] == '1' ? 16 : op[5] == '3' ? 32 : 64;
    return 1;
  }
  if (!strcmp(op, ".intel_syntax")) {
    a->intel = 1;
    return !strcmp(args, "noprefix");
  }
  if (!strcmp(op, ".att_syntax")) {
    a->intel = 0;
    return !*args || !strcmp(args, "prefix");
  }
  if (!strncmp(op, ".cfi_", 5)) {
    if (a->coff) {
      return as_fail(a, "CFI requires ELF output");
    }
    if (a->mode != 64) {
      return as_fail(a, "call frame information requires .code64");
    }
    unsigned saved = a->section;
    int ok = as_cfi(a, op, args);
    a->section = saved;
    return ok;
  }
  if (!strcmp(op, ".text") || !strcmp(op, ".data") || !strcmp(op, ".bss") ||
      !strcmp(op, ".rodata")) {
    return !*args && as_select(a, &op, 1);
  }
  if (!strcmp(op, ".popsection")) {
    if (*args || !a->depth) {
      return 0;
    }
    a->section = a->stack[--a->depth];
    return 1;
  }
  char *p[1024];
  int n = as_fields(args, p, 1024);
  if (n < 1) {
    return 0;
  }
  if (!strcmp(op, ".section") || !strcmp(op, ".pushsection")) {
    if (op[1] == 'p') {
      if (a->depth == ASM_NEST) {
        return 0;
      }
      a->stack[a->depth++] = a->section;
    }
    return as_select(a, p, n);
  }
  if (!strcmp(op, ".ascii") || !strcmp(op, ".asciz") || !strcmp(op, ".string")) {
    for (int i = 0; i < n; ++i) {
      const char *q = p[i];
      if (*q++ != '"') {
        return 0;
      }
      while (*q && *q != '"') {
        int byte = gas_byte(&q);
        if (byte < 0 || !as_int(a, (unsigned)byte, 1)) {
          return 0;
        }
      }
      if (*q != '"' || q[1] || (strcmp(op, ".ascii") && !as_int(a, 0, 1))) {
        return 0;
      }
    }
    return 1;
  }
  if (!strcmp(op, ".double") || !strcmp(op, ".float")) {
    int width = op[1] == 'd' ? 8 : 4;
    for (int i = 0; i < n; ++i) {
      char *end;
      double value = strtod(p[i], &end);
      if (end == p[i] || *end) {
        return 0;
      }
      uint8_t data[8];
      ziran_pack_float(data, value, width);
      if (!as_emit(a, data, (size_t)width, 0)) {
        return 0;
      }
    }
    return 1;
  }
  if (!strcmp(op, ".byte")) {
    return as_data(a, p, n, 1);
  }
  if (!strcmp(op, ".short") || !strcmp(op, ".word")) {
    return as_data(a, p, n, 2);
  }
  if (!strcmp(op, ".long")) {
    return as_data(a, p, n, 4);
  }
  if (!strcmp(op, ".quad")) {
    return as_data(a, p, n, 8);
  }
  int64_t count, fill = 0;
  if (!strcmp(op, ".org")) {
    Operand v = as_empty();
    if (n > 2 || !as_value(a, p[0], &v, 0) || (n == 2 && !asm_eval(p[1], &fill))) {
      return 0;
    }
    if (v.symbol) {
      unsigned id = as_symbol(a, v.symbol);
      if (!id || a->symbols[id - 1].section != a->section) {
        return 0;
      }
      v.value = (int64_t)((uint64_t)v.value + a->symbols[id - 1].value);
    }
    if (v.value < (int64_t)as_here(a) || v.value > ASM_LIMIT) {
      return 0;
    }
    return as_emit(a, NULL, (size_t)v.value - as_here(a), (unsigned char)fill);
  }
  if (!strcmp(op, ".p2align") || !strcmp(op, ".balign") || !strcmp(op, ".align")) {
    if (n > 3 || !asm_eval(p[0], &count) || count < 0) {
      return 0;
    }
    if (op[1] == 'p') {
      if (count > 26) {
        return 0;
      }
      count = (int64_t)1 << count;
    }
    if (!count || count > ASM_LIMIT || (count & (count - 1))) {
      return 0;
    }
    ziran_elf_section *sec = &a->sections.items[a->section - 1];
    fill = (sec->flags & 4) ? 0x90 : 0;
    int64_t max = ASM_LIMIT;
    if ((n >= 2 && *p[1] && !asm_eval(p[1], &fill)) ||
        (n == 3 && !asm_eval(p[2], &max)) || max < 0) {
      return 0;
    }
    size_t pad = (size_t)(-as_here(a)) & ((size_t)count - 1);
    if (pad > (size_t)max) {
      return 1;
    }
    if (sec->align < (uint64_t)count) {
      sec->align = (uint64_t)count;
    }
    return as_emit(a, NULL, pad, (unsigned char)fill);
  }
  if (!strcmp(op, ".zero") || !strcmp(op, ".space") || !strcmp(op, ".fill")) {
    if (!asm_eval(p[0], &count) || count < 0 || count > ASM_LIMIT) {
      return 0;
    }
    if (op[1] != 'f') {
      if (n > 2 || (n == 2 && !asm_eval(p[1], &fill))) {
        return 0;
      }
      return as_emit(a, NULL, (size_t)count, (unsigned char)fill);
    }
    int64_t width = 1;
    if (n > 3 || (n >= 2 && !asm_eval(p[1], &width)) || width < 1 || width > 8 ||
        (n == 3 && !asm_eval(p[2], &fill))) {
      return 0;
    }
    if (width == 1) {
      return as_emit(a, NULL, (size_t)count, (unsigned char)fill);
    }
    if (count * width > ASM_LIMIT) {
      return 0;
    }
    while (count--) {
      if (!as_int(a, (uint32_t)fill, (int)width)) {
        return 0;
      }
    }
    return 1;
  }
  return as_symbol_directive(a, op, p, n);
}

static int as_statement(Assembler *a, char *line) {
  char *op = as_strip(line);
  if (!*op) {
    return 1;
  }
  char *s = op;
  while (*s && *s != ':' && !isspace((unsigned char)*s)) {
    ++s;
  }
  if (*s == ':') {
    *s++ = 0;
    unsigned id = as_label(a, op, 1);
    if (!id || (a->portable && (a->sections.items[a->section - 1].flags & 4) &&
                !lower_label(a, id))) {
      return 0;
    }
    op = as_strip(s);
    if (!*op) {
      return 1;
    }
    s = op;
    while (*s && !isspace((unsigned char)*s)) {
      ++s;
    }
  }
  if (*s) {
    *s++ = 0;
  }
  s = as_strip(s);
  if (a->nasm) {
    for (char *p = op; *p; ++p) {
      *p = (char)tolower((unsigned char)*p);
    }
    if (!strcmp(op, "section") && !strcmp(s, ".text")) {
      return as_directive(a, ".text", s + strlen(s));
    }
    if (!strcmp(op, "global") || !strcmp(op, "extern")) {
      return as_directive(a, *op == 'g' ? ".global" : ".extern", s);
    }
    if (!strcmp(op, "bits") && !strcmp(s, "64")) {
      return 1;
    }
  }
  if (a->portable && *op == '.') {
    int metadata = lower_metadata(a, op, s);
    if (metadata >= 0) {
      return metadata;
    }
  }
  if (a->portable && !lower_statement_allowed(a, op)) {
    return 0;
  }
  if (*op == '.') {
    return as_directive(a, op, s);
  }
  size_t before = a->portable ? a->portable->code.len : 0;
  int ok = as_instruction(a, op, s);
  if (ok && a->portable) {
    a->portable->text_end = as_here(a);
    /* Form feed is C whitespace. It separates complete generated fragments,
     * including compound statements with internal newlines. */
    if (a->portable->code.len != before && !lower_emit(a, "\f")) {
      return 0;
    }
  }
  return ok;
}

#include "nasm_data.inc"
#include "nasm_literal_tables.inc"

/* GNU Intel input uses semicolons between instructions. Only opt into NASM
 * comments and dot-label scopes for an explicit NASM directive prologue. */
static int nasm_prologue(const char *source, size_t length) {
  size_t i = 0;
  while (i < length) {
    if (source[i] == ';') {
      while (i < length && source[i] != '\n') {
        ++i;
      }
    } else if (isspace((unsigned char)source[i])) {
      ++i;
    } else {
      break;
    }
  }
  if (i < length && source[i] == '%') {
    return 1;
  }
  static const char *const directives[] = {"section", "global", "extern", "bits",
                                           "default"};
  for (size_t k = 0; k < sizeof directives / sizeof *directives; ++k) {
    size_t n = strlen(directives[k]);
    if (length - i <= n || !isspace((unsigned char)source[i + n])) {
      continue;
    }
    size_t j = 0;
    while (j < n && tolower((unsigned char)source[i + j]) == directives[k][j]) {
      ++j;
    }
    if (j == n) {
      return 1;
    }
  }
  return 0;
}

static int as_assemble(const char *source, size_t length, unsigned char **object,
                       size_t *size, char *error, size_t capacity, int coff,
                       char **program, int intel, const ZiranAsmIncludes *includes,
                       const AsmSink *ir) {
  if (object) {
    *object = NULL;
  }
  if (size) {
    *size = 0;
  }
  if (!ir && !program && (!object || !size)) {
    if (error && capacity) {
      snprintf(error, capacity, "missing object output");
    }
    return 0;
  }
  int nasm = intel && source && length < GAS_BYTES && nasm_prologue(source, length);
  char *lines = NULL;
  if (nasm) {
    if (includes) {
      nasm_expand_input(source, length, includes, &lines, error, capacity);
    } else {
      ziran_nasm_expand(source, length, &lines, error, capacity);
    }
  } else {
    lines = asm_expand(source, length, 0, error, capacity);
  }
  if (!lines) {
    return 0;
  }
  Assembler a = {0};
  a.mode = 64;
  a.coff = coff;
  a.intel = intel;
  a.nasm = nasm;
  a.section = as_section(&a, ".text", 6, 1);
  unsigned line = 0;
  int ok = a.section != 0;
  Portable portable = {0};
  if (ok && (program || ir)) {
    portable.ir = ir ? ir->scalar : NULL;
    portable.flow = ir && !ir->scalar ? ir : NULL;
    a.portable = &portable;
  }
  NasmLiteralCursor cursor = {0};
  char original[160] = {0};
  for (char *s = lines; ok && *s;) {
    char *next = strchr(s, '\n');
    if (next) {
      *next++ = 0;
    }
    portable.line = ++line;
    snprintf(original, sizeof(original), "%.150s", s);
    ok = a.nasm ? nasm_literal_statement(&a, &cursor, s, next) : as_statement(&a, s);
    if (!next) {
      break;
    }
    s = next;
  }
  if (ok && a.nasm) {
    ok = nasm_data_finish(&a) && (!program || nasm_literal_finish(&a));
  }
  if (ok) {
    ok = as_finish(&a);
  }
  if (ok && program) {
    ok = lower_finish(&a, program, 0);
  }
  if (ok && ir) {
    ok = (portable.entry && portable.terminal && !portable.code.len &&
          (!portable.flow || flow_finish(&a))) ||
         as_fail(&a, "incomplete scalar IR main");
  }
  if (ok && !program && !ir) {
    ziran_elf_object model = {a.sections.items, a.sections.count, a.symbols, a.nsym,
                              a.relocs,         a.nrel,           0};
    ok = coff ? as_coff_write(&model, object, size, error, capacity)
              : ziran_elf_write(&model, object, size, error, capacity);
  } else if (!ok && error && capacity) {
    snprintf(error, capacity, "expanded line %u: %s: %s", line,
             a.reason ? a.reason : "invalid statement", original);
  }
  as_dispose_tables(&a);
  if (!ok) {
    free(portable.code.data);
  }
  free(portable.steps);
  free(lines);
  return ok;
}

ZIRAN_ASM_API int ziran_asm_x86_64(const char *source, size_t length,
                                   unsigned char **object, size_t *size, char *error,
                                   size_t capacity) {
  return as_assemble(source, length, object, size, error, capacity, 0, NULL, 0, NULL,
                     NULL);
}

ZIRAN_ASM_API int ziran_asm_coff_x86_64(const char *source, size_t length,
                                        unsigned char **object, size_t *size,
                                        char *error, size_t capacity) {
  return as_assemble(source, length, object, size, error, capacity, 1, NULL, 0, NULL,
                     NULL);
}

ZIRAN_ASM_API int ziran_asm_lower_x86_64(const char *source, size_t length, int intel,
                                         char **program, char *error, size_t capacity) {
  return ziran_asm_lower_file(source, length, intel, NULL, program, error, capacity);
}

static int as_path_suffix(const char *path, const char *suffix) {
  size_t n = strlen(path), m = strlen(suffix);
  return n >= m && !memcmp(path + n - m, suffix, m);
}

typedef enum { ASM_X86, ASM_ARM, ASM_AARCH64 } AsmArchitecture;

static AsmArchitecture as_architecture(const ZiranAsmIncludes *includes) {
  const char *path = includes ? includes->path : NULL;
  if (path &&
      (as_path_suffix(path, ".aarch64.s") || as_path_suffix(path, ".arm64.s"))) {
    return ASM_AARCH64;
  }
  if (path && (as_path_suffix(path, ".arm.s") || as_path_suffix(path, ".arm32.s") ||
               as_path_suffix(path, ".armv7.s"))) {
    return ASM_ARM;
  }
  return ASM_X86;
}

ZIRAN_ASM_API int ziran_asm_lower_file(const char *source, size_t length, int intel,
                                       const ZiranAsmIncludes *includes, char **program,
                                       char *error, size_t capacity) {
  if (!program) {
    return 0;
  }
  *program = NULL;
  AsmArchitecture arch = as_architecture(includes);
  if (arch == ASM_AARCH64) {
    return ziran_asm_lower_aarch64(source, length, program, error, capacity);
  }
  if (arch == ASM_ARM) {
    return ziran_asm_lower_arm(source, length, program, error, capacity);
  }
  return as_assemble(source, length, NULL, NULL, error, capacity, 0, program, intel,
                     includes, NULL);
}

ZIRAN_ASM_API int ziran_asm_ir_x86_64(const char *source, size_t length, int intel,
                                      const ZiranAsmIr *ir, char *error,
                                      size_t capacity) {
  if (!ir || !ir->constant_i32 || !ir->add_i32 || !ir->sub_i32 || !ir->return_i32) {
    return 0;
  }
  return as_assemble(source, length, NULL, NULL, error, capacity, 0, NULL, intel, NULL,
                     &(AsmSink){.scalar = ir});
}

ZIRAN_ASM_API int ziran_asm_flow_x86_64(const char *source, size_t length, int intel,
                                        const ZiranAsmFlow *flow, char *error,
                                        size_t capacity) {
  if (!flow || (flow->version != 1 && flow->version != 2) || !flow->emit) {
    return 0;
  }
  return as_assemble(source, length, NULL, NULL, error, capacity, 0, NULL, intel, NULL,
                     &(AsmSink){.flow = flow});
}

ZIRAN_ASM_API int ziran_asm_flow64_x86_64(const char *source, size_t length, int intel,
                                          const ZiranAsmFlow64 *flow, char *error,
                                          size_t capacity) {
  if (!flow || !flow->version || flow->version > 3 || !flow->emit) {
    return 0;
  }
  return as_assemble(source, length, NULL, NULL, error, capacity, 0, NULL, intel, NULL,
                     &(AsmSink){.wide = flow});
}

ZIRAN_ASM_API int ziran_asm_unit_x86_64(const char *source, size_t length, int intel,
                                        const ZiranAsmUnit *unit, char *error,
                                        size_t capacity) {
  return ziran_asm_unit_file(source, length, intel, NULL, unit, error, capacity);
}

ZIRAN_ASM_API int ziran_asm_unit_file(const char *source, size_t length, int intel,
                                      const ZiranAsmIncludes *includes,
                                      const ZiranAsmUnit *unit, char *error,
                                      size_t capacity) {
  AsmArchitecture arch = as_architecture(includes);
  if (arch != ASM_X86) {
    if (error && capacity) {
      snprintf(error, capacity, "direct IR unavailable for %s",
               arch == ASM_ARM ? "ARM32" : "AArch64");
    }
    return 0;
  }
  if (!unit || (!unit->version || unit->version > ZIRAN_ASM_UNIT_VERSION) || !unit->emit) {
    return 0;
  }
  /* File inputs keep NASM declaration checks and the same entry jump for
   * one unit as for a linked program. Raw instruction probes have no path. */
  if (includes && includes->path && intel && source && length < GAS_BYTES &&
      nasm_prologue(source, length)) {
    ZiranNasmSource input = {source, length, includes};
    return ziran_asm_unit_nasm(&input, 1, unit, error, capacity);
  }
  ZiranAsmFlow64 wide = {.version = 3};
  return as_assemble(source, length, NULL, NULL, error, capacity, 0, NULL, intel,
                     includes, &(AsmSink){.wide = &wide, .unit = unit});
}

#include "arm_ir.inc"
#include "nasm_link.inc"
