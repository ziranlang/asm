/* Windows x64 UNWIND_INFO version 1. Build records backwards so that
 * multi-slot operands stay little-endian while code offsets descend.
 * https://learn.microsoft.com/cpp/build/exception-handling-x64 */
static int seh_code(Assembler *a, unsigned op, unsigned extra, unsigned value) {
  AsmSEH *s = &a->seh;
  size_t offset = as_here(a) - s->start;
  if (offset > 255 || s->slots + 1 + extra > 255) {
    return as_fail(a, "SEH prologue exceeds Windows unwind limits");
  }
  s->slots += 1 + extra;
  unsigned char *p = s->codes + sizeof s->codes - 2 * s->slots;
  p[0] = (unsigned char)offset;
  p[1] = (unsigned char)op;
  as_put(p + 2, value, 2 * (int)extra);
  return 1;
}

static int seh_rva(Assembler *a, unsigned symbol, size_t delta) {
  return as_fix(a, symbol, 0x10003, as_here(a), (int64_t)delta) && as_int(a, 0, 4);
}

static int seh_finish(Assembler *a) {
  AsmSEH *s = &a->seh;
  size_t length = as_here(a) - s->start;
  if (!s->ended || !length || a->symbols[s->symbol - 1].section != s->text ||
      a->symbols[s->symbol - 1].value != s->start) {
    return as_fail(a, "missing SEH prologue or mismatched procedure label");
  }
  unsigned xdata = as_section(a, ".xdata", 2, 4);
  unsigned pdata = as_section(a, ".pdata", 2, 4);
  if (!xdata || !pdata || a->sections.items[xdata - 1].size % 4 ||
      a->sections.items[pdata - 1].size % 12) {
    return as_fail(a, "invalid SEH data section");
  }
  a->section = xdata;
  char label[48];
  snprintf(label, sizeof label, ".L$unwind$%u", s->symbol);
  unsigned info = as_label(a, label, 1);
  unsigned char header[] = {1, (unsigned char)s->prologue, (unsigned char)s->slots,
                            (unsigned char)s->frame};
  if (!info || !as_emit(a, header, sizeof header, 0) ||
      !as_emit(a, s->codes + sizeof s->codes - 2 * s->slots, 2 * s->slots, 0) ||
      ((s->slots & 1) && !as_int(a, 0, 2))) {
    return 0;
  }
  a->section = pdata;
  if (!seh_rva(a, s->symbol, 0) || !seh_rva(a, s->symbol, length) ||
      !seh_rva(a, info, 0)) {
    return 0;
  }
  a->section = s->text;
  memset(s, 0, sizeof *s);
  return 1;
}

static int as_seh(Assembler *a, char *op, char *args) {
  AsmSEH *s = &a->seh;
  if (!a->coff || a->mode != 64) {
    return as_fail(a, "SEH requires AMD64 COFF output");
  }
  if (!strcmp(op, ".seh_proc")) {
    if (s->text || !(a->sections.items[a->section - 1].flags & 4) ||
        !(s->symbol = as_symbol(a, args))) {
      return as_fail(a, "invalid SEH procedure");
    }
    s->text = a->section;
    s->start = as_here(a);
    return 1;
  }
  if (!s->text || s->text != a->section) {
    return as_fail(a, "SEH directive outside procedure");
  }
  if (!strcmp(op, ".seh_endproc")) {
    return !*args && seh_finish(a);
  }
  if (s->ended || as_here(a) - s->start > 255) {
    return as_fail(a, "SEH directive outside prologue");
  }
  if (!strcmp(op, ".seh_endprologue")) {
    s->prologue = (unsigned)(as_here(a) - s->start);
    s->ended = 1;
    return !*args;
  }
  int64_t offset;
  if (!strcmp(op, ".seh_stackalloc")) {
    if (!asm_eval(args, &offset) || offset <= 0 || offset > UINT32_MAX || offset % 8) {
      return as_fail(a, "invalid SEH stack allocation");
    }
    if (offset <= 128) {
      return seh_code(a, 2 | (((unsigned)offset / 8 - 1) << 4), 0, 0);
    }
    return offset / 8 <= UINT16_MAX ? seh_code(a, 1, 1, (unsigned)offset / 8)
                                    : seh_code(a, 0x11, 2, (unsigned)offset);
  }
  char *p[2];
  int n = as_fields(args, p, 2);
  Operand reg = as_empty();
  int xmm = !strcmp(op, ".seh_savexmm");
  if (n < 1 || !as_register(p[0] + (*p[0] == '%'), &reg) ||
      (xmm ? reg.kind != XMM || reg.width != 128 || reg.reg < 6 || reg.reg > 15
           : reg.kind != REG || reg.width != 64 ||
                 !(reg.reg == 3 || (reg.reg >= 5 && reg.reg <= 7) || reg.reg >= 12))) {
    return as_fail(a, "expected a nonvolatile Windows register");
  }
  unsigned field = (unsigned)reg.reg << 4;
  if (!strcmp(op, ".seh_pushreg")) {
    return n == 1 && seh_code(a, field, 0, 0);
  }
  if (n != 2 || !asm_eval(p[1], &offset) || offset < 0 || offset > UINT32_MAX) {
    return as_fail(a, "invalid SEH register offset");
  }
  if (!strcmp(op, ".seh_setframe")) {
    if (s->frame || offset > 240 || offset % 16) {
      return as_fail(a, "invalid SEH frame offset or repeated frame");
    }
    s->frame = (unsigned)reg.reg | (unsigned)offset;
    return seh_code(a, 3, 0, 0);
  }
  if (xmm || !strcmp(op, ".seh_savereg")) {
    unsigned scale = xmm ? 16 : 8;
    unsigned code = field | (xmm ? 8 : 4);
    if (offset % scale) {
      return as_fail(a, "unaligned SEH save offset");
    }
    return offset / scale <= UINT16_MAX ? seh_code(a, code, 1, (unsigned)offset / scale)
                                        : seh_code(a, code + 1, 2, (unsigned)offset);
  }
  return as_fail(a, "unsupported SEH directive");
}
