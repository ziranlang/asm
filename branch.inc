/* A numeric branch target is an offset from the beginning of this section.
 * Subtract the address following the chosen instruction, modulo the IP width.
 * This also handles negative offsets printed as unsigned addresses. */
static int branch_delta(uint64_t target, uint64_t next, int ip, int size,
                        uint64_t *delta) {
  uint64_t mask = UINT64_MAX >> (64 - ip);
  uint64_t sign = UINT64_C(1) << (size * 8 - 1);
  if (target > mask && target < UINT64_MAX - (mask >> 1)) {
    return 0;
  }
  *delta = (target - next) & mask;
  return *delta < sign || *delta > mask - sign;
}

static int branch_loop(const char *op, int *address) {
  static const char *const names[] = {"loopne", "loope", "loop", "loopnz", "loopz"};
  if (!strcmp(op, "jcxz") || !strcmp(op, "jecxz") || !strcmp(op, "jrcxz")) {
    *address = op[1] == 'c' ? 16 : op[1] == 'e' ? 32 : 64;
    return 0xe3;
  }
  for (size_t i = 0; i < sizeof names / sizeof *names; ++i) {
    size_t n = strlen(names[i]);
    if (strncmp(op, names[i], n)) continue;
    if (op[n]) {
      int width = as_suffix(op[n]);
      if (width < 16 || op[n + 1]) continue;
      *address = width;
    }
    return 0xe0 + (int)i % 3;
  }
  return 0;
}

/* A direct IR branch carries its own symbol ID. With no addend, every
 * displacement inside the bounded object fits rel32. Keep narrow range
 * checks and weak references that a later strong import can upgrade. */
static int branch_fix(Assembler *a, unsigned id, unsigned type, size_t offset,
                      int64_t addend, int size) {
  if (a->measure_text && a->section == 1 && size == 4 && !addend && id &&
      a->symbols[id - 1].bind != 2) {
    return 1;
  }
  return addend >= INT64_MIN + size && as_fix(a, id, type, offset, addend - size);
}

static int as_relative(Assembler *a, const char *op, Operand target, unsigned id,
                       int width, int address, int force_short) {
  int call = !strcmp(op, "call"), jump = !strcmp(op, "jmp");
  int begin = !strcmp(op, "xbegin");
  int cc = *op == 'j' ? x86_condition(op + 1) : -1;
  int counter = 0;
  int loop = call || jump || begin || cc >= 0 ? 0 : branch_loop(op, &counter);
  if ((!call && !jump && !begin && cc < 0 && !loop) ||
      (address && (!loop || (counter && address != counter))) ||
      (force_short && (call || begin)) || (width && target.width && width != target.width)) {
    return as_fail(a, "invalid relative branch");
  }
  if (!address) address = counter ? counter : a->mode;
  if ((address == 16 && a->mode == 64) || (address == 64 && a->mode != 64)) {
    return as_fail(a, "invalid loop counter size");
  }
  if (!width) width = target.width;
  size_t start = as_here(a);
  uint64_t delta = 0;
  if (begin && !width && !target.symbol) {
    /* XBEGIN always uses EIP or RIP even with a 16-bit displacement. */
    width = branch_delta(target.value, start + 4 + (a->mode != 16),
                         a->mode == 64 ? 64 : 32, 2, &delta) ? 16 : 32;
  }
  if (!width) width = begin && a->mode == 64 ? 32 : a->mode;
  if ((width != 16 && width != 32 && width != 64) ||
      (width == 64 && (a->mode != 64 || begin)) ||
      (width == 32 && a->mode == 64 && !begin)) {
    return as_fail(a, "invalid branch operand size");
  }
  int ip = begin ? (a->mode == 64 ? 64 : 32) : width;
  unsigned char bytes[8];
  int n = 0;
  if ((width == 16) != (a->mode == 16)) bytes[n++] = 0x66;
  if (address != a->mode) bytes[n++] = 0x67;
  int size = width == 16 ? 2 : 4;
  if (loop || force_short || (!call && !begin && !target.symbol &&
                              branch_delta(target.value, start + n + 2, ip, 1, &delta))) {
    size = 1;
    bytes[n++] = (unsigned char)(loop ? loop : jump ? 0xeb : 0x70 + cc);
  } else if (begin) {
    bytes[n++] = 0xc7;
    bytes[n++] = 0xf8;
  } else if (call || jump) {
    bytes[n++] = call ? 0xe8 : 0xe9;
  } else {
    bytes[n++] = 0x0f;
    bytes[n++] = (unsigned char)(0x80 + cc);
  }
  if (target.symbol) {
    unsigned type = size == 1 ? RX_PC8 : size == 2 ? RX_PC16 :
                    a->mode == 64 && !begin ? RX_PLT32 : RX_PC32;
    if (!branch_fix(a, id, type, start + n, target.value, size)) {
      return 0;
    }
    delta = 0;
  } else if (!branch_delta(target.value, start + n + size, ip, size, &delta)) {
    return as_fail(a, "relative branch target out of range");
  }
  as_put(bytes + n, delta, size);
  return as_emit(a, bytes, (size_t)(n + size), 0);
}

/* KNC puts the mask in the complemented VEX.vvvv field. The short form
 * uses map zero, so it needs the longer VEX prefix. */
static int as_mask_branch(Assembler *a, int nonzero, Operand mask, Operand target,
                          int force_short) {
  if (a->mode != 64 || mask.kind != KREG || mask.reg < 0 || mask.reg > 7 ||
      target.kind != IMM) return as_fail(a, "invalid Knights Corner branch");
  size_t start = as_here(a);
  uint64_t delta = 0;
  int short_form = force_short || (!target.symbol &&
                     branch_delta(target.value, start + 5, 64, 1, &delta));
  int size = short_form ? 1 : 4;
  unsigned char bytes[7];
  int n = 0;
  bytes[n++] = short_form ? 0xc4 : 0xc5;
  if (short_form) bytes[n++] = 0xe0;
  bytes[n++] = (short_form ? 0x78 : 0xf8) ^ (mask.reg << 3);
  bytes[n++] = (short_form ? 0x74 : 0x84) + nonzero;
  if (target.symbol) {
    if (target.value < INT64_MIN + size ||
        !as_fix(a, as_symbol(a, target.symbol), short_form ? RX_PC8 : RX_PC32,
                start + n, target.value - size)) return 0;
  } else if (!branch_delta(target.value, start + n + size, 64, size, &delta)) {
    return as_fail(a, "mask branch target out of range");
  }
  as_put(bytes + n, delta, size);
  return as_emit(a, bytes, (size_t)(n + size), 0);
}
