/* Wide add/subtract take an already wide first source. SHLL is the
 * full-element shift, whose immediate cannot be encoded by USHLL. */
static int a64_wide_add(a64_unit *u, const char *op, char **v, a64_vec d, a64_vec x,
                        int high) {
  int shift = !strncmp(op, "shll", 4);
  a64_vec small = shift ? x : a64_shape(v[2]);
  uint64_t amount;
  if (d.count < 2 || d.bits * d.count != 128 || small.bits * 2 != d.bits ||
      small.count != d.count * (1 + high) ||
      (shift ? !a64_immediate(u, v[2], &amount) || amount != (unsigned)small.bits
             : !a64_same(d, x))) {
    return 0;
  }
  if (!shift) {
    a64_read_vec(u, x, "A");
  }
  a64_read_vec(u, small, "B");
  a64_emit(u, "for(i=0;i<%d;i++){b=B[i+%d];", d.count, high ? d.count : 0);
  if (shift) {
    a64_emit(u, "R[i]=b<<%d;}", small.bits);
  } else {
    if (*op == 's') {
      unsigned sign = 1u << (small.bits - 1);
      a64_emit(u, "b=(b^%uULL)-%uULL;", sign, sign);
    }
    a64_emit(u, "R[i]=A[i]%sb;}", op[1] == 'a' ? "+" : "-");
  }
  return a64_write_vec(u, d);
}

/* All intermediate arithmetic is modulo 2^64. For signed doubling the only
 * overflowing product is MIN*MIN. Saturate it before the separate saturating
 * accumulation, including when the accumulator has the opposite sign. */
static int a64_widen_explicit(a64_unit *u, const char *op, char **v, int n) {
  int wide =
      a64_is(op, "saddw saddw2 uaddw uaddw2 ssubw ssubw2 usubw usubw2 shll shll2");
  int upper = a64_is(op, "sqdmulh sqrdmulh");
  int doubling =
      upper || a64_is(op, "sqdmull sqdmull2 sqdmlal sqdmlal2 sqdmlsl sqdmlsl2");
  int indexed = n == 3 && strchr(v[2], '[');
  if (!wide && !doubling &&
      !(indexed && a64_is(op, "smull smull2 umull umull2 smlal smlal2 umlal umlal2 "
                              "smlsl smlsl2 umlsl umlsl2"))) {
    return -1;
  }
  if (upper && !indexed) {
    return -1; /* Non-indexed multiply-high is handled by a64_vec_math. */
  }
  if (n != 3) {
    return 0;
  }
  a64_vec d = a64_shape(v[0]), x = a64_shape(v[1]);
  if (d.base < 0 || d.lane >= 0 || x.base < 0 || x.lane >= 0) {
    return 0;
  }
  int high = op[strlen(op) - 1] == '2';
  if (wide) {
    return a64_wide_add(u, op, v, d, x, high);
  }
  a64_vec y = a64_shape(v[2]);
  int scalar = d.count == 1;
  if ((x.bits != 16 && x.bits != 32) || d.bits != x.bits * (upper ? 1 : 2) ||
      (scalar
           ? !doubling || high || x.count != 1
           : x.count != d.count * (1 + high) || (!upper && d.bits * d.count != 128)) ||
      (indexed ? y.lane < 0 || y.bits != x.bits || (y.bits == 16 && y.base >= 32)
               : !a64_same(x, y))) {
    return 0;
  }
  int offset = high ? d.count : 0;
  int sub = strstr(op, "mlsl") != NULL, acc = sub || strstr(op, "mlal");
  a64_read_vec(u, x, "A");
  a64_read_vec(u, y, "B");
  if (acc) {
    a64_read_vec(u, d, "D");
  }
  a64_emit(u, "for(i=0;i<%d;i++){a=A[i+%d];b=B[%s%d];", d.count, offset,
           indexed ? "" : "i+", indexed ? y.lane : offset);
  if (*op == 's') {
    a64_emit(u, "Word sign=1ULL<<%d;", x.bits - 1);
    if (doubling) {
      a64_emit(u, "Word top=1ULL<<%d;unsigned overflow=a==sign&&b==sign;", d.bits - 1);
    }
    a64_emit(u, "a=(a^sign)-sign;b=(b^sign)-sign;");
  }
  if (upper) {
    /* Only the low destination bits survive, so logical shift is sufficient. */
    a64_emit(u, "R[i]=overflow?a64_saturated(top-1):((a*b+%uULL)>>%d);",
             op[2] == 'r' ? 1u << (x.bits - 2) : 0, x.bits - 1);
  } else {
    a64_emit(u, doubling ? "t=overflow?a64_saturated(top-1):2*a*b;" : "t=a*b;");
    if (acc) {
      a64_emit(u, "a=D[i];b=a%st;", sub ? "-" : "+");
      if (doubling) {
        a64_emit(u, "if((%s(a^t)&(a^b)&top)!=0)b=a64_saturated((a&top)?top:top-1);",
                 sub ? "" : "~");
      }
      a64_emit(u, "t=b;");
    }
    a64_emit(u, "R[i]=t;");
  }
  a64_emit(u, "}");
  return a64_write_vec(u, d);
}

/* Clang's mnemonic suffix describes the result. Recover the input widths
 * before using the same validation and arithmetic as explicit operands. */
static int a64_widen(a64_unit *u, const char *op, char **v, int n) {
  const char *dot = strchr(op, '.');
  if (!dot) {
    return a64_widen_explicit(u, op, v, n);
  }
  char name[12];
  size_t len = (size_t)(dot - op);
  if (!len || len >= sizeof name) {
    return -1;
  }
  memcpy(name, op, len);
  name[len] = 0;
  int high = name[len - 1] == '2';
  if (high) {
    name[len - 1] = 0;
  }
  int upper = !high && a64_is(name, "sqdmulh sqrdmulh");
  int narrow = a64_is(name, "addhn subhn raddhn rsubhn");
  int wide = a64_is(name, "saddw uaddw ssubw usubw");
  int shift = !strcmp(name, "shll");
  int product =
      a64_is(name, "sqdmull sqdmlal sqdmlsl smull umull smlal umlal smlsl umlsl");
  if (!upper && !narrow && !wide && !shift && !product &&
      !a64_is(name, "saddl uaddl ssubl usubl sabdl uabdl sabal uabal")) {
    return -1;
  }
  if (high) {
    name[len - 1] = '2';
  }
  if (n != 3) {
    return 0;
  }
  a64_vec d = a64_list_register(v[0], dot, ""), x = a64_list_register(v[1], dot, "");
  if (!a64_same(d, x) || d.count < 2 ||
      (narrow ? d.bits == 64 || d.count * d.bits != (high ? 128 : 64)
              : !upper && (d.bits == 8 || d.count * d.bits != 128))) {
    return 0;
  }
  int bits = upper ? d.bits : narrow ? 2 * d.bits : d.bits / 2;
  int count = upper ? d.count : narrow ? 128 / bits : d.count * (1 + high);
  char kind = bits == 8 ? 'b' : bits == 16 ? 'h' : bits == 32 ? 's' : 'd';
  char dst[32], left[32], right[32];
  char *args[] = {dst, left, shift ? v[2] : right};
  snprintf(dst, sizeof dst, "v%d%s", d.base / 2, dot);
  if (wide) {
    snprintf(left, sizeof left, "v%d%s", x.base / 2, dot);
  } else {
    snprintf(left, sizeof left, "v%d.%d%c", x.base / 2, count, kind);
  }
  if (!shift) {
    char *index = strchr(v[2], '[');
    uint64_t lane = 0;
    if (index) {
      char *end = strchr(index + 1, ']');
      if ((!product && !upper) || !end || end[1] || index[1] == '#') {
        return 0;
      }
      *end = *index = 0;
      if (!a64_immediate(u, index + 1, &lane) || lane > 7) {
        return 0;
      }
    }
    a64_vec y = a64_list_register(v[2], dot, "");
    if (!a64_same(d, y)) {
      return 0;
    }
    if (index) {
      snprintf(right, sizeof right, "v%d.%c[%u]", y.base / 2, kind, (unsigned)lane);
    } else {
      snprintf(right, sizeof right, "v%d.%d%c", y.base / 2, count, kind);
    }
  }
  int result = a64_widen_explicit(u, name, args, n);
  return result < 0 ? a64_vector(u, name, args, n) : result;
}
