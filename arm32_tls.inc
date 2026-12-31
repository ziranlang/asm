/* ARM ELF uses variant I TLS. The thread pointer precedes an eight-byte
 * control block and the aligned template. Keep initialized and zero-filled
 * storage separate, even when input units interleave their sections. */
enum { A32_DATA, A32_TDATA, A32_TBSS };

/* TPIDRURO is the only supported coprocessor register here. */
static int a32_read_tp(a32_state *s, char **a, int count) {
  unsigned opc1, opc2;
  if (count != 6 || strcmp(a[0], "p15") || !a32_number(a[1], &opc1) || opc1 ||
      strcmp(a[3], "c13") || strcmp(a[4], "c0") || !a32_number(a[5], &opc2) ||
      opc2 != 3 || *a[1] == '=' || *a[5] == '=') {
    return 0;
  }
  int dst = a32_reg(a[2]);
  return dst >= 0 && dst < 15 && !(dst == 13 && s->lines[s->index].thumb) &&
         a32_emit(s, "r%d=%u;", dst, s->tp);
}

/* Relocation names are case-insensitive. Keep symbol case intact. */
static void a32_tls_modifier(char *kind) {
  for (; *kind; kind++) {
    *kind = (char)toupper((unsigned char)*kind);
  }
}

static int a32_tls_offset(a32_state *s, const char *expr, unsigned *value) {
  char name[256], kind[16];
  int end = 0;
  if (sscanf(expr, "%255[^(](%15[^)])%n", name, kind, &end) != 2 || !end || expr[end]) {
    return 0;
  }
  a32_tls_modifier(kind);
  if (!a32_in("TPOFF TLSLDO", kind)) {
    return 0;
  }
  int i = a32_lookup(s, name);
  if (i < 0 || !s->lines[i].tls) {
    return 0;
  }
  *value = s->lines[i].address - s->tp - (!strcmp(kind, "TLSLDO") ? s->tls_align : 0);
  return 1;
}

/* GCC emits symbol(tlsgd) + (. - .LPICn - bias). The place is the word
 * itself, equivalent to Clang's explicit temporary label at that word. */
static int a32_gcc_tls_pool(const char *expr, char *symbol, char *kind, char *anchor,
                            char *bias) {
  int end = 0;
  if (sscanf(expr, "%255[^ (](%15[^)]) + ( . - %255[^ \t-] - %c ) %n", symbol, kind,
             anchor, bias, &end) != 4 ||
      !end || expr[end]) {
    return 0;
  }
  a32_tls_modifier(kind);
  return a32_in("TLSGD TLSLDM GOTTPOFF", kind);
}

static int a32_gcc_tls_anchor(a32_state *s, a32_line *ins, const char *kind) {
  a32_line *word = s->lines + s->index;
  if (word->section != ins->section || !s->sections[ins->section].code ||
      word->count != 1 || word->tls || ins->count != (ins->thumb ? 2 : 3)) {
    return 0;
  }
  int dst = a32_reg(ins->arg[0]);
  int offset = ins->thumb ? dst : a32_reg(ins->arg[2]);
  if (dst < 0 || dst >= 15 || dst == 13 || offset < 0 || offset >= 15 || offset == 13 ||
      a32_reg(ins->arg[1]) != 15) {
    return 0;
  }
  if (!ins->thumb && !strcmp(kind, "GOTTPOFF")) {
    return !strcmp(ins->op, "ldr") && ins->close == 3;
  }
  return !strcmp(ins->op, "add");
}
