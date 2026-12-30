/* Mask registers store one bit per lane. A mask destination clears every
 * bit above the active lane count, even for a 128-bit EVEX instruction. */
static int lower_mask(Assembler *a, const char *op, Operand *v, int n) {
  Operand d = v[0], s = v[1], t = v[2];
  size_t len = strlen(op);
  int w = vector_bits(op[len - 1]);
  if (!w || n < 2) {
    return as_fail(a, "unsupported ZX mask operation");
  }
  if (!strncmp(op, "kmov", 4)) {
    if (s.kind == REG) {
      return lower_read(a, "x", s, w) &&
             lower_emit(a, "K[%d]=(%s)x;", d.reg, lower_type(w));
    }
    if (d.kind == REG) {
      return lower_emit(a, "x=(%s)K[%d];", lower_type(w), s.reg) &&
             lower_write(a, d, "x");
    }
    if (d.kind == KREG && s.kind == KREG) {
      return lower_emit(a, "K[%d]=(%s)K[%d];", d.reg, lower_type(w), s.reg);
    }
    return as_fail(a, "ZX mask moves require registers");
  }
  if (d.kind != KREG || s.kind != KREG) {
    return as_fail(a, "expected mask registers");
  }
  if (!lower_emit(a, "m=~0ULL>>%d;x=K[%d]&m;y=K[%d]&m;", 64 - w, s.reg,
                  t.kind == KREG ? t.reg : d.reg)) {
    return 0;
  }
  if (!strncmp(op, "ktest", 5) || !strncmp(op, "kortest", 7)) {
    return lower_emit(a, op[1] == 'o' ? "zf=(x|y)==0;cf=(x|y)==m;sf=of=pf=0;"
                                      : "zf=(x&y)==0;cf=(x&~y)==0;sf=of=pf=0;");
  }
  if (!strncmp(op, "kshift", 6) && !t.symbol) {
    int count = (unsigned char)t.value;
    return lower_emit(a, "K[%d]=(x%s%d)&m;", d.reg, op[6] == 'l' ? "<<" : ">>",
                      count < 64 ? count : 0) &&
           (count < 64 || lower_emit(a, "K[%d]=0;", d.reg));
  }
  if (!strncmp(op, "kunpck", 6)) {
    return lower_emit(a, "K[%d]=((x<<%d)&m)|(y&(%lluULL));", d.reg, w / 2,
                      (1ULL << (w / 2)) - 1);
  }

  static const struct {
    const char *name, *expr;
  } clauses[] = {{"kand", "x&y"}, {"kandn", "~x&y"},   {"kor", "x|y"},
                 {"kxor", "x^y"}, {"kxnor", "~(x^y)"}, {"knot", "~x"},
                 {"kadd", "x+y"}};

  for (size_t k = 0; k < sizeof clauses / sizeof *clauses; ++k) {
    if (strlen(clauses[k].name) == len - 1 && !strncmp(op, clauses[k].name, len - 1)) {
      return lower_emit(a, "K[%d]=(%s)&m;", d.reg, clauses[k].expr);
    }
  }
  return as_fail(a, "unsupported ZX mask instruction");
}

static int vector_mask(Assembler *a, const char *op, Operand *v, int n) {
  Operand d = v[0], s = v[1], t = v[2];
  size_t len = strlen(op);
  int w = vector_bits(op[len - 1]);
  if (!strncmp(op, "pmovm2", 6) && w && s.kind == KREG && d.kind == XMM) {
    return lower_emit(a, "for(i=0;i<%d;++i)R[i]=0ULL-((K[%d]>>i)&1);", d.width / w,
                      s.reg) &&
           vector_result(a, d, 1, w, d.width);
  }
  if (d.kind != KREG || s.kind != XMM) {
    return as_fail(a, "expected a vector mask result");
  }
  const char *expr = NULL;
  int sign = 0;
  if (!strncmp(op, "pmov", 4) && len == 7 && op[6] == 'm') {
    w = vector_bits(op[4]);
    expr = "x>=h";
    t = s;
  } else if (!strncmp(op, "ptestm", 6)) {
    expr = "(x&y)!=0";
  } else if (!strncmp(op, "ptestnm", 7)) {
    expr = "(x&y)==0";
  } else if (!strncmp(op, "pcmpeq", 6)) {
    expr = "x==y";
  } else if (!strncmp(op, "pcmpgt", 6)) {
    expr = "x>y";
    sign = 1;
  } else if (!strncmp(op, "pcmp", 4) && n == 4 && v[3].kind == IMM && !v[3].symbol) {
    static const char *const predicates[] = {"x==y", "x<y",  "x<=y", "0",
                                             "x!=y", "x>=y", "x>y",  "1"};
    sign = op[4] != 'u';
    expr = predicates[v[3].value & 7];
  }
  if (!expr || !w || t.kind != XMM || s.width != t.width) {
    return as_fail(a, "unsupported ZX vector mask operation");
  }
  return vector_read(a, "A", s, w) && vector_read(a, "B", t, w) &&
         lower_emit(a,
                    "h=1ULL<<%d;u=%s;t=0;for(i=0;i<%d;++i){x=A[i]^u;y=B[i]^u;if(%s)t|="
                    "1ULL<<i;}K[%d]=t;\n",
                    w - 1, sign ? "h" : "0", s.width / w, expr, d.reg);
}

static int vector_select(Assembler *a, const char *op, Operand d, Operand s,
                         Operand t) {
  int blend = strstr(op, "blend") != NULL, compress = strstr(op, "compress") != NULL;
  int w = vector_bits(op[strlen(op) - 1]);
  if (strstr(op, "ps")) {
    w = 32;
  } else if (strstr(op, "pd")) {
    w = 64;
  }
  if (!w || d.kind != XMM || s.kind != XMM || (blend && t.kind != XMM)) {
    return as_fail(a, "expected vector mask inputs");
  }
  if (!vector_read(a, "A", s, w) || !vector_read(a, "D", d, w) ||
      (blend && !vector_read(a, "B", t, w))) {
    return 0;
  }
  if (!lower_emit(a, "N=%d;u=%s;for(i=0;i<N;++i)R[i]=%s;", d.width / w,
                  d.mask ? "0" : "~0ULL", d.zero ? "0" : "D[i]")) {
    return 0;
  }
  if (d.mask && !lower_emit(a, "u=K[%d];", d.mask)) {
    return 0;
  }
  return lower_emit(a, "j=0;for(i=0;i<N;++i){if((u>>i)&1){%s}%s}",
                    blend      ? "R[i]=B[i];"
                    : compress ? "R[j++]=A[i];"
                               : "R[i]=A[j++];",
                    blend ? "else R[i]=A[i];" : "") &&
         vector_result(a, d, 1, w, d.width);
}
