/* ARMv7 barriers order this invocation's private byte array. There are no
 * concurrent observers, device transactions or mutable instruction bytes. */
static int a32_barrier(const char *op, char *option) {
  if (!*option || !strcmp(option, "sy")) {
    return 1;
  }
  unsigned imm;
  if (*option == '#' && a32_number(option, &imm)) {
    return imm == 15 || (strcmp(op, "isb") && imm >= 2 && imm < 15 && (imm & 2));
  }
  return strcmp(op, "isb") && a32_in("st ish ishst nsh nshst osh oshst", option);
}

/* Keep punctuation for exclusives so offsets cannot be mistaken for
 * post-indexing and a missing bracket never becomes a register operand. */
static int a32_atomic(a32_state *s, const char *op, char *p, int cc) {
  int thumb = s->lines[s->index].thumb;
  char *end = p + strlen(p);
  while (end > p && isspace((unsigned char)end[-1])) {
    *--end = 0;
  }
  for (char *q = p; *q; q++) {
    *q = (char)tolower((unsigned char)*q);
  }
  if (a32_in("clrex dmb dsb isb", op)) {
    if (!thumb && cc != 14) {
      return 0;
    }
    if (!strcmp(op, "clrex")) {
      return !*p && a32_emit(s, ARM_MONITOR_CLEAR);
    }
    return a32_barrier(op, p);
  }
  if (!a32_in("ldrex ldrexb ldrexh ldrexd strex strexb strexh strexd", op)) {
    return 0;
  }
  int load = *op == 'l', width = op[5] == 'd'   ? 8
                                 : op[5] == 'b' ? 1
                                 : op[5] == 'h' ? 2
                                                : 4;
  int regs[3], n = 0;
  while (*p != '[') {
    char *comma = strchr(p, ',');
    if (!comma || n == 3) {
      return 0;
    }
    char *tail = comma;
    while (tail > p && isspace((unsigned char)tail[-1])) {
      tail--;
    }
    *tail = 0;
    int r = a32_reg(p);
    if (r < 0 || r == 15 || (thumb && r == 13)) {
      return 0;
    }
    regs[n++] = r;
    p = a32_skip(comma + 1);
  }
  if (n < 2 - load || n > 2 - load + (width == 8) || end[-1] != ']') {
    return 0;
  }
  *--end = 0;
  p = a32_skip(p + 1);
  char *comma = strchr(p, ',');
  unsigned offset = 0;
  while (end > p && isspace((unsigned char)end[-1])) {
    *--end = 0;
  }
  if (comma) {
    char *arg = a32_skip(comma + 1);
    if (!thumb || width != 4 || *arg != '#' || !a32_number(arg, &offset) ||
        offset > 1020 || offset % 4) {
      return 0;
    }
    while (comma > p && isspace((unsigned char)comma[-1])) {
      comma--;
    }
    *comma = 0;
  }
  int base = a32_reg(p), first = regs[!load], second = -1;
  if (base < 0 || base == 15) {
    return 0;
  }
  if (width == 8) {
    second = n == 3 - load ? regs[n - 1] : first + 1;
    if (second >= 15 || second == first ||
        (thumb ? second == 13 : ((first & 1) || second != first + 1))) {
      return 0;
    }
  }
  if (!load && (regs[0] == base || regs[0] == first || regs[0] == second)) {
    return 0;
  }
  A32_OUT("addr=(unsigned)(r%d+%uu);if(addr>%du||(addr&%du))abort();", base, offset,
          65536 - width, width - 1);
  if (load) {
    A32_OUT(ARM_MONITOR_SET("addr", "%d"), width);
  } else {
    A32_OUT("r%d=!" ARM_MONITOR_MATCH("addr", "%d") ";" ARM_MONITOR_CLEAR "if(!r%d){",
            regs[0], width, regs[0]);
  }
  if (!a32_transfer(s, load, first, width == 8 ? 4 : width, 0)) {
    return 0;
  }
  if (width == 8) {
    A32_OUT("addr+=4;");
    if (!a32_transfer(s, load, second, 4, 0)) {
      return 0;
    }
  }
  if (!load) {
    A32_OUT("}");
  }
  return 1;
}
