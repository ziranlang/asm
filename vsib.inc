/* AVX2 and AVX-512 vector-indexed addressing. L selects the larger
 * register width, so a qword index with 32-bit data narrows the vector
 * operand, while a dword index with 64-bit data narrows the index. */
static int x86_vsib(X86Output *o, const char *op, Operand d, Operand s, Operand t,
                    Operand u) {
  if (*op != 'v' || o->address == 16 || u.kind != NONE || d.zero || d.broadcast ||
      s.mask || s.zero || s.broadcast || t.mask || t.zero || t.broadcast) {
    return 0;
  }
  ++op;
  int integer = *op == 'p';
  op += integer;
  int store = !strncmp(op, "scatter", 7);
  if (!store && strncmp(op, "gather", 6)) {
    return 0;
  }
  op += store ? 7 : 6;
  int hint = 0;
  if (!integer && !strncmp(op, "pf", 2) && (op[2] == '0' || op[2] == '1')) {
    hint = 1 + (op[2] - '0') + 4 * store;
    op += 3;
  }
  if (*op != 'd' && *op != 'q') {
    return 0;
  }
  int qindex = *op++ == 'q';
  int w = !strcmp(op, integer ? "q" : "pd");
  if (!w && strcmp(op, integer ? "d" : "ps")) {
    return 0;
  }
  /* Intel disassemblers may print the mask as a separate operand. */
  if (o->intel && s.kind == KREG && !d.mask) {
    d.mask = s.reg;
    s = t;
    t.kind = NONE;
  }
  Operand mem = store || hint ? d : s;
  Operand reg = store ? s : d;
  if (!x86_mem(mem, 32 << w) || mem.index < 32 || mem.index >= 128) {
    return 0;
  }
  int index_bits = 512 >> ((mem.index >> 5) - 1);
  mem.index &= 31;
  if (hint) {
    if (s.kind != NONE) {
      return 0;
    }
    reg.reg = hint;
    reg.width = qindex && !w ? 256 : 512;
  } else if (reg.kind != XMM || (!store && reg.reg == mem.index)) {
    return 0;
  }
  int length = reg.width > index_bits ? reg.width : index_bits;
  int narrow = length == 512 ? 256 : 128;
  if (reg.width != (qindex && !w ? narrow : length) ||
      index_bits != (!qindex && w ? narrow : length)) {
    return 0;
  }
  unsigned code = 0x3800 | (hint ? 0xc6 : (store ? 0xa0 : 0x90) + 2 * !integer) | qindex;
  if (d.mask) {
    if (d.mask < 1 || d.mask > 7 || t.kind != NONE) {
      return 0;
    }
    /* V' carries the fifth index bit. X is just bit 3. */
    int high = mem.index & 16;
    mem.index &= 15;
    return evex_emit(o, 0x66, code, w, length, high, reg, mem, d, 4 << w);
  }
  if (d.evex || hint || store || length == 512 || reg.reg >= 16 || mem.index >= 16 ||
      !x86_vec(t, reg.width) || t.reg >= 16 || t.reg == reg.reg || t.reg == mem.index) {
    return 0;
  }
  return x86_simd(o, 1, 0x66, code, w, length, t.reg, reg, mem);
}
