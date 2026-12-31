/* Reuse portable_lanes and portable_float for the register file, alias-safe
 * unpacking and IEEE bit casts. ARM writes below 128 bits clear the high bits,
 * except for individual lane insertions. */
typedef struct {
  int base, bits, count, lane;
} a64_vec;

static int a64_width(char c) {
  switch (tolower((unsigned char)c)) {
  case 'b':
    return 8;
  case 'h':
    return 16;
  case 's':
    return 32;
  case 'd':
    return 64;
  case 'q':
    return 128;
  default:
    return 0;
  }
}

static a64_vec a64_parse_shape(const char *s, int allow_1d) {
  const a64_vec bad = {-1, 0, 0, -1};
  if (!s || !*s || !isdigit((unsigned char)s[1])) {
    return bad;
  }
  char *p;
  long reg = strtol(s + 1, &p, 10);
  if (reg > 31) {
    return bad;
  }
  int bits = a64_width(*s);
  if (bits && !*p) {
    return (a64_vec){2 * reg, bits, 1, -1};
  }
  if ((*s != 'v' && *s != 'V') || *p++ != '.') {
    return bad;
  }
  if (isdigit((unsigned char)*p)) {
    long count = strtol(p, &p, 10);
    bits = a64_width(*p);
    if (!bits || bits > 64 || p[1] || count > 16 ||
        (count * bits != 64 && count * bits != 128) || (count == 1 && !allow_1d)) {
      return bad;
    }
    return (a64_vec){2 * reg, bits, count, -1};
  }
  bits = a64_width(*p);
  if (!bits || bits > 64 || p[1] != '[' || !isdigit((unsigned char)p[2])) {
    return bad;
  }
  long lane = strtol(p + 2, &p, 10);
  if (strcmp(p, "]") || lane >= 128 / bits) {
    return bad;
  }
  return (a64_vec){2 * reg, bits, 1, lane};
}

static a64_vec a64_shape(const char *s) {
  return a64_parse_shape(s, 0);
}

static int a64_same(a64_vec x, a64_vec y) {
  return x.base >= 0 && y.base >= 0 && x.bits == y.bits && x.count == y.count &&
         x.lane < 0 && y.lane < 0;
}

static void a64_read_vec(a64_unit *u, a64_vec x, const char *name) {
  a64_emit(u, "read_lanes(%s,%d,%d,128);", name, x.base, x.bits);
}

static int a64_write_vec(a64_unit *u, a64_vec d) {
  if (d.lane >= 0) {
    a64_emit(u, "write_lanes(%d,%d,128);", d.base, d.bits);
  } else {
    if (d.count * d.bits <= 64) {
      a64_emit(u, "z[%d]=0;", d.base + 1);
    }
    a64_emit(u, "write_lanes(%d,%d,%d);", d.base, d.bits, d.bits * d.count);
  }
  return 1;
}

#include "arm64_fp_status.inc"
#include "arm64_structures.inc"
#include "arm64_compare.inc"
#include "arm64_recip.inc"

static int a64_vec_math(a64_unit *u, const char *op, a64_vec d, a64_vec x, a64_vec y,
                        a64_vec third, int n) {
  static const struct {
    const char *op, *expr;
    int args;
  } ops[] = {
      {"add", "a+b", 3},
      {"uqadd", "a>mask-b?a64_saturated(mask):a+b", 3},
      {"uqsub", "a<b?a64_saturated(0):a-b", 3},
      {"sqadd", "(~(a^b)&(a^(a+b))&top)?a64_saturated(a&top?top:top-1):a+b", 3},
      {"sqsub", "((a^b)&(a^(a-b))&top)?a64_saturated(a&top?top:top-1):a-b", 3},
      {"sqneg", "a==top?a64_saturated(top-1):0-a", 2},
      {"sqabs", "a==top?a64_saturated(top-1):s<0?0-a:a", 2},
      {"frintn", "rint(P)", 2},
      {"frinti", "a64_integral(P)", 2},
      {"frintx", "a64_integral(P)", 2},
      {"frinta", "round(P)", 2},
      {"frintp", "ceil(P)", 2},
      {"frintm", "floor(P)", 2},
      {"frintz", "trunc(P)", 2},
      {"sub", "a-b", 3},
      /* Bias signed lanes into unsigned order before taking distances.
       * Halving uses unsigned 64-bit arithmetic, then retains the low w bits. */
      {"sabd", "(a^top)>(b^top)?(a^top)-(b^top):(b^top)-(a^top)", 3},
      {"uabd", "a>b?a-b:b-a", 3},
      {"saba", "D[i]+((a^top)>(b^top)?(a^top)-(b^top):(b^top)-(a^top))", 3},
      {"uaba", "D[i]+(a>b?a-b:b-a)", 3},
      {"shadd", "((Word)s+(Word)h)>>1", 3},
      {"uhadd", "(a+b)>>1", 3},
      {"srhadd", "((Word)s+(Word)h+1)>>1", 3},
      {"urhadd", "(a+b+1)>>1", 3},
      {"shsub", "((Word)s-(Word)h)>>1", 3},
      {"uhsub", "(a-b)>>1", 3},
      {"mul", "a*b", 3},
      {"sqdmulh", "a==top&&b==top?a64_saturated(top-1):(s*h)>>(w-1)", 3},
      {"sqrdmulh", "a==top&&b==top?a64_saturated(top-1):(s*h+(1LL<<(w-2)))>>(w-1)", 3},
      {"sqrdmlah", "a64_rdm(D[i],s*h,w)", 3},
      {"sqrdmlsh", "a64_rdm(D[i],-s*h,w)", 3},
      {"mla", "D[i]+a*b", 3},
      {"mls", "D[i]-a*b", 3},
      {"neg", "0-a", 2},
      {"abs", "s<0?0-a:a", 2},
      {"and", "a&b", 3},
      {"orr", "a|b", 3},
      {"orn", "a|~b", 3},
      {"bic", "a&~b", 3},
      {"eor", "a^b", 3},
      {"not", "~a", 2},
      {"mvn", "~a", 2},
      {"bsl", "(D[i]&a)|(~D[i]&b)", 3},
      {"bit", "(D[i]&~b)|(a&b)", 3},
      {"bif", "(D[i]&b)|(a&~b)", 3},
      {"cmeq", "-(a==b)", 3},
      {"cmgt", "-(s>h)", 3},
      {"cmge", "-(s>=h)", 3},
      {"cmhi", "-(a>b)", 3},
      {"cmhs", "-(a>=b)", 3},
      {"cmtst", "-((a&b)!=0)", 3},
      {"smin", "s<h?a:b", 3},
      {"smax", "s>h?a:b", 3},
      {"umin", "a<b?a:b", 3},
      {"umax", "a>b?a:b", 3},
      {"zip1", "i&1?B[i/2]:A[i/2]", 3},
      {"zip2", "i&1?B[(i+l)/2]:A[(i+l)/2]", 3},
      {"uzp1", "i<l/2?A[2*i]:B[2*i-l]", 3},
      {"uzp2", "i<l/2?A[2*i+1]:B[2*i-l+1]", 3},
      {"trn1", "i&1?B[i-1]:a", 3},
      {"trn2", "i&1?b:A[i+1]", 3},
      {"addp", "i<l/2?A[2*i]+A[2*i+1]:B[2*i-l]+B[2*i-l+1]", 3},
      {"fadd", "P+Q", 3},
      {"fsub", "P-Q", 3},
      {"fmul", "P*Q", 3},
      {"fdiv", "Q==0?0:P/Q", 3},
      {"fsqrt", "sqrt(P)", 2},
      {"fnmul", "-P*Q", 3},
      {"fmadd", "fma(P,Q,T)", 4},
      {"fmsub", "fma(-P,Q,T)", 4},
      {"fnmadd", "fma(-P,Q,-T)", 4},
      {"fnmsub", "fma(P,Q,-T)", 4},
      {"fmla", "fma(P,Q,T)", 3},
      {"fmls", "fma(-P,Q,T)", 3},
      {"fabs", "a&~(1ULL<<(w-1))", 2},
      {"fneg", "a^(1ULL<<(w-1))", 2},
  };

  int fp = *op == 'f';
  /* Indexed half operations reserve one register bit for the lane number. */
  int indexed =
      n == 3 && y.lane >= 0 && y.bits == d.bits &&
      (a64_is(op, "fmul fmla fmls") || ((d.bits == 16 || d.bits == 32) &&
                                        a64_is(op, "mul mla mls sqrdmlah sqrdmlsh"))) &&
      (d.bits != 16 || y.base < 32);
  if (!a64_same(d, x) || (n >= 3 && !indexed && !a64_same(d, y)) ||
      (n == 4 && !a64_same(d, third))) {
    return 0;
  }
  if (fp && (d.bits < 16 || ((n == 4 || !strcmp(op, "fnmul")) && d.count != 1) ||
             (d.count == 1 && !indexed && a64_is(op, "fmla fmls")))) {
    return 0;
  }
  int doubling = a64_is(op, "sqdmulh sqrdmulh sqrdmlah sqrdmlsh");
  if (doubling && d.bits != 16 && d.bits != 32) {
    return 0;
  }
  if (!fp && !doubling && d.count == 1 &&
      !a64_is(op, "uqadd uqsub sqadd sqsub sqneg sqabs") &&
      (d.bits != 64 || !a64_is(op, "add sub neg abs cmeq cmgt cmge cmhi cmhs cmtst"))) {
    return 0;
  }
  if (d.bits != 8 && a64_is(op, "and orr orn bic eor not mvn bsl bit bif")) {
    return 0;
  }
  if (d.bits == 64 && a64_is(op, "mul mla mls smin smax umin umax sabd uabd saba uaba "
                                 "shadd uhadd srhadd urhadd shsub uhsub")) {
    return 0;
  }
  for (size_t j = 0; j < sizeof ops / sizeof *ops; j++) {
    if (n != ops[j].args || strcmp(op, ops[j].op)) {
      continue;
    }
    a64_read_vec(u, x, "A");
    a64_read_vec(u, n >= 3 ? y : x, "B");
    a64_read_vec(u, n == 4 ? third : d, "D");
    a64_emit(u, "{unsigned w=%d,l=%d;for(i=0;i<l;i++){a=A[i];b=B[i];", d.bits, d.count);
    if (indexed) {
      a64_emit(u, "b=B[%d];", y.lane);
    }
    if (fp) {
      if (!a64_is(op, "fabs fneg")) {
        a64_emit(u, "a=a64_input(a,w);b=a64_input(b,w);");
        if (n == 4 || a64_is(op, "fmla fmls")) {
          a64_emit(u, "D[i]=a64_input(D[i],w);");
        }
      }
      a64_emit(u, "double P=a64_value(a,w),Q=a64_value(b,w),T=a64_value(D[i],w);");
    } else {
      a64_emit(u, "Word top=1ULL<<(w-1),mask=top+(top-1);long long s=(long "
                  "long)(a<<(64-w))>>(64-w),h=(long "
                  "long)(b<<(64-w))>>(64-w);");
    }
    int convert = fp && !a64_is(op, "fabs fneg");
    a64_emit(u, "R[i]=%s%s%s;", convert ? "a64_bits(" : "", ops[j].expr,
             convert ? ",w)" : "");
    if (fp) {
      a64_fp_flags(u, op);
    }
    a64_emit(u, "}}");
    return a64_write_vec(u, d);
  }
  return 0;
}

#include "arm64_round.inc"

static void a64_vector_prelude(a64_unit *u) {
  a64_emit(u, "%s", vector_helpers);
  a64_emit(u, "%s", vector_fp_helpers);
  /* QC is cumulative across lanes and instructions. Only an explicit MSR
   * replaces the status, including the other writable FPSR bits. */
  a64_emit(u,
           "static unsigned a64_fpsr,a64_fpcr;\n"
           "static Word a64_saturated(Word value){a64_fpsr|=1U<<27;return value;}\n");
  /* Round the signed product (negated first for subtraction). Bias the
   * accumulator to [0,2^w) and clamp only the final sum, so MIN*MIN
   * can cancel a negative accumulator without setting QC. */
  a64_emit(u, "static Word a64_rdm(Word d,long long p,unsigned w){"
              "long long top=1LL<<(w-1);"
              "long long sum=(long long)(d^top)+((p+(top>>1))>>(w-1));"
              "return sum<0?a64_saturated(top):sum>=2*top?a64_saturated(top-1):"
              "(Word)sum^top;}\n");
  a64_emit(u, "%s%s%s%s", a64_fp_exact_code, a64_fp_round_code, a64_fp_status_code,
           a64_fp_half_code);
  a64_emit(u, "%s", a64_fp_scaled_code);
  a64_emit(u, "%s", a64_estimate_code);
  a64_emit(u, "%s", a64_narrow_code);
}

static void a64_vector_locals(a64_unit *u) {
  (void)u;
}

/* Saturate before the C cast, including infinities and unordered inputs. */
static int a64_convert(a64_unit *u, const char *op, char **v, int n, a64_vec d,
                       a64_vec x) {
  int toint = *op == 'f', sign = toint ? op[5] == 's' : *op == 's';
  a64_vec f = toint ? x : d, j = toint ? d : x;
  const char *gpr = v[toint ? 0 : 1];
  int reg = a64_reg(gpr);
  if (f.base < 0 || f.bits < 16 || f.lane >= 0 || reg == 31) {
    return 0;
  }
  if (reg < 0 && !a64_same(f, j)) {
    return 0;
  }
  if (reg >= 0 && f.count != 1) {
    return 0;
  }
  int w = reg < 0 ? j.bits : *gpr == 'w' ? 32 : 64;
  uint64_t scale = 0;
  if (n == 3 && (!a64_is(op, "scvtf ucvtf fcvtzs fcvtzu") ||
                 !a64_immediate(u, v[2], &scale) || !scale || scale > (unsigned)w)) {
    return 0;
  }
  if (reg >= 0 && !toint) {
    a64_emit(u, "A[0]=r%d;", reg);
  } else {
    a64_read_vec(u, x, "A");
  }
  a64_emit(u, "for(i=0;i<%d;i++){", f.count);
  if (toint) {
    const char *limit = w == 16 ? (sign ? "32768.0" : "65536.0")
                        : sign  ? (w == 32 ? "2147483648.0" : "9223372036854775808.0")
                                : (w == 32 ? "4294967296.0" : "18446744073709551616.0");
    a64_emit(u, "double original=a64_value(a64_input(A[i],%d),%d),P=original,L=%s;",
             f.bits, f.bits, limit);
    if (scale) {
      /* Outside the integer range scaling cannot change saturation. */
      a64_emit(u, "if(P>=-L&&P<=L)P*=real_value(%lluULL,64);original=P;",
               (unsigned long long)(1023 + scale) << 52);
    }
    const char *rounding = op[4] == 'n'   ? "rint"
                           : op[4] == 'a' ? "round"
                           : op[4] == 'm' ? "floor"
                           : op[4] == 'p' ? "ceil"
                                          : NULL;
    a64_emit(u, "P=%s(P);", rounding ? rounding : "trunc");
    a64_emit(u, "if(P!=P||P>=L||P<%s)a64_fpsr|=1;else if(P!=original)a64_fpsr|=16;",
             sign ? "-L" : "0");
    if (sign) {
      a64_emit(u, "R[i]=P!=P?0:P>=L?%lluULL:P<=-L?%lluULL:(Word)(long long)P;",
               (1ULL << (w - 1)) - 1, 1ULL << (w - 1));
    } else {
      a64_emit(u, "R[i]=!(P>0)?0:P>=L?%lluULL:(Word)P;", ~0ULL >> (64 - w));
    }
  } else if (scale) {
    a64_emit(u, "R[i]=a64_fixed(A[i],%d,%d,%d,%u);", w, sign, f.bits, (unsigned)scale);
  } else {
    a64_emit(u, "R[i]=a64_from_int(A[i],%d,%d,%d);", w, sign, f.bits);
  }
  a64_emit(u, "}");
  if (toint && reg >= 0) {
    if (reg != 32) {
      a64_emit(u, "r%d=%sR[0];", reg, w == 32 ? "(unsigned)" : "");
    }
    return 1;
  }
  return a64_write_vec(u, d);
}

static int a64_vec_move(a64_unit *u, char *op, char **v, a64_vec d, a64_vec x) {
  int dest = a64_reg(v[0]), src = a64_reg(v[1]), fp = !strcmp(op, "fmov");
  if (dest == 31 || src == 31) {
    return 0;
  }
  if (dest >= 0) {
    int w = a64_word_reg(v[0]) ? 32 : 64, sign = !strcmp(op, "smov");
    if (x.base < 0 || x.count != 1 || x.bits > w) {
      return 0;
    }
    if (fp ? (x.lane >= 0 || (w != x.bits && x.bits != 16))
           : (x.lane < 0 || (sign ? x.bits >= w : (w == 64 && x.bits != 64)))) {
      return 0;
    }
    a64_read_vec(u, x, "A");
    a64_emit(u, "a=A[%d];", fp ? 0 : x.lane);
    if (sign) {
      a64_emit(u, "a=(long long)(a<<%d)>>%d;", 64 - x.bits, 64 - x.bits);
    }
    if (dest != 32) {
      a64_emit(u, "r%d=%sa;", dest, w == 32 ? "(unsigned)" : "");
    }
    return 1;
  }
  if (d.base < 0 || a64_is(op, "umov smov")) {
    return 0;
  }
  if (fp && (d.bits < 16 || d.lane >= 0)) {
    return 0;
  }
  if (!strcmp(op, "ins") && d.lane < 0) {
    return 0;
  }
  if (!strcmp(op, "dup") && (d.lane >= 0 || (d.count == 1 && x.lane < 0))) {
    return 0;
  }
  if (src >= 0) {
    if ((!(fp && d.bits == 16) && (d.bits == 64) == a64_word_reg(v[1])) ||
        (fp ? d.count != 1 : (d.lane < 0 && strcmp(op, "dup")))) {
      return 0;
    }
    a64_emit(u, "a=r%d;", src);
  } else if (x.base >= 0) {
    if (x.bits != d.bits) {
      return 0;
    }
    a64_read_vec(u, x, "A");
    if (x.lane >= 0 && !fp) {
      a64_emit(u, "a=A[%d];", x.lane);
    } else if (a64_same(d, x) &&
               (fp ? d.count == 1 : (!strcmp(op, "mov") && (*v[0] == 'v' || *v[0] == 'V')))) {
      a64_emit(u, "for(i=0;i<%d;i++)R[i]=A[i];", d.count);
      return a64_write_vec(u, d);
    } else {
      return 0;
    }
  } else if (fp) {
    const char *s = v[1] + (*v[1] == '#');
    char *end;
    double val = strtod(s, &end);
    /* A hexadecimal integer denotes the encoded FP imm8, not its value. */
    if (d.count > 1 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X') &&
        !strpbrk(s, ".pP")) {
      uint64_t imm;
      if (!a64_num(s, &imm) || imm > 255) {
        return 0;
      }
      unsigned exponent = ((imm >> 4) & 7) ^ 4;
      val = (imm & 128 ? -1.0 : 1.0) * (16 + (imm & 15)) * (1u << exponent) / 128;
    }
    if (end == s || *end || !isfinite(val) || (d.count > 1 && val == 0)) {
      return 0;
    }
    if ((d.bits == 16 || d.count > 1) && val != 0) {
      /* FMOV immediates have four fraction bits and exponents -3..4. */
      double mag = val < 0 ? -val : val;
      if (mag < 0.125 || mag >= 32) {
        return 0;
      }
      while (mag < 16) {
        mag *= 2;
      }
      if (mag != (int)mag) {
        return 0;
      }
    }
    a64_emit(u, "a=a64_bits(%.17e,%d);", val, d.bits);
  } else {
    return 0;
  }
  if (d.lane >= 0) {
    a64_read_vec(u, d, "R");
    a64_emit(u, "R[%d]=a;", d.lane);
  } else {
    a64_emit(u, "for(i=0;i<%d;i++)R[i]=a;", d.count);
  }
  return a64_write_vec(u, d);
}

/* Resolve a lane expression before folding register case. The spelling of
 * absolute symbols in the selector is significant. */
static a64_vec a64_indexed_reg(a64_unit *u, char *reg, const char *shape) {
  char *index = strchr(reg, '['), *end = index ? strchr(index, ']') : NULL;
  a64_vec bad = {-1, 0, 0, -1};
  if (!end || end[1] || index[1] == '#') {
    return bad;
  }
  *index = *end = 0;
  uint64_t lane;
  if (!a64_immediate(u, index + 1, &lane) || lane > 15) {
    return bad;
  }
  char suffix[8];
  snprintf(suffix, sizeof suffix, "[%u]", (unsigned)lane);
  return a64_list_register(reg, shape, suffix);
}

static int a64_copy_form(a64_unit *u, const char *op, char **v, int n) {
  size_t len = strcspn(op, ".");
  char name[5];
  if (len >= sizeof name) {
    return -1;
  }
  memcpy(name, op, len);
  name[len] = 0;
  if (!a64_is(name, "mov fmov ins dup smov umov") ||
      (!op[len] && !strchr(v[0], '[') && !strchr(v[1], '[') &&
       (tolower((unsigned char)*v[0]) != 'v' || !strcmp(name, "fmov")))) {
    return -1;
  }
  if (n != 2) {
    return 0;
  }
  const char *shape = op + len;
  if (!strcmp(name, "fmov") && *shape && !strchr(v[0], '[') && !strchr(v[1], '[')) {
    a64_vec d = a64_list_register(v[0], shape, "");
    return d.count >= 2 && d.bits >= 16 && a64_reg(v[1]) < 0 &&
           a64_vec_move(u, name, v, d, a64_shape(v[1]));
  }
  a64_vec r[2];
  for (int i = 0; i < 2; i++) {
    if (strchr(v[i], '[')) {
      if (tolower((unsigned char)*v[i]) != 'v') {
        return 0;
      }
      const char *element = shape;
      /* Darwin MOV Sn,Vm[index] takes its element width from Sn. */
      if (i && ((!*shape && a64_is(name, "mov dup") && r[0].count == 1 &&
                 r[0].lane < 0 && !strchr(v[i], '.')) ||
                (*shape && !strcmp(name, "dup")))) {
        element = r[0].bits == 8 ? ".b" : r[0].bits == 16 ? ".h" :
                  r[0].bits == 32 ? ".s" : ".d";
      }
      r[i] = a64_indexed_reg(u, v[i], element);
    } else if (tolower((unsigned char)*v[i]) == 'v') {
      r[i] = a64_list_register(v[i], shape, "");
    } else {
      r[i] = a64_shape(v[i]);
    }
    if (r[i].base < 0 && a64_reg(v[i]) < 0) {
      return 0;
    }
  }
  a64_vec d = r[0], x = r[1];
  if (!strcmp(name, "fmov")) {
    /* FMOV to/from the upper doubleword preserves the low half. */
    if (d.lane == 1 && d.bits == 64 && a64_gpr(v[1], 64)) {
      a64_emit(u, "z[%d]=r%d;", d.base + 1, a64_reg(v[1]));
      return 1;
    }
    if (x.lane == 1 && x.bits == 64 && a64_gpr(v[0], 64)) {
      if (a64_reg(v[0]) != 32) {
        a64_emit(u, "r%d=z[%d];", a64_reg(v[0]), x.base + 1);
      }
      return 1;
    }
    return 0;
  }
  /* Vn.1D is a whole vector for MOV, distinct from a scalar Dn even
   * though both have the same width and lane count. */
  int vector_dest = tolower((unsigned char)*v[0]) == 'v';
  int vector_src = tolower((unsigned char)*v[1]) == 'v';
  if (d.bits > 64 || x.bits > 64 || (x.base >= 0 && !vector_src) ||
      (*shape && d.base >= 0 && !vector_dest) ||
      (!strcmp(name, "dup") && vector_dest && d.count < 2) ||
      (!strcmp(name, "mov") && ((vector_dest && d.lane < 0 && x.lane >= 0) ||
                               (a64_reg(v[0]) >= 0 && x.bits < 32)))) {
    return 0;
  }
  return a64_vec_move(u, name, v, d, x);
}

/* A range occupies one comma-separated operand even when it names four
 * registers. Keep the address operand index separate from the transfer count. */
static int a64_reg_list(a64_unit *u, char **v, int n, a64_vec *regs, int allow_lane,
                        const char *arrangement, int *used) {
  if (n < 1 || *v[0] != '{') {
    return 0;
  }
  int count = 0;
  char *end = NULL;
  while (count < n && count < 4 && !end) {
    end = strchr(v[count++], '}');
  }
  if (!end || (end[1] && (!allow_lane || end[1] != '['))) {
    return 0;
  }
  *used = count;
  *end = 0;
  char suffix[8] = "";
  if (end[1]) {
    char *close = strchr(end + 2, ']');
    if (!close || close[1] || end[2] == '#') {
      return 0;
    }
    *close = 0;
    uint64_t lane;
    if (!a64_immediate(u, end + 2, &lane) || lane > 15) {
      return 0;
    }
    snprintf(suffix, sizeof suffix, "[%u]", (unsigned)lane);
  }
  char *range = count == 1 ? strchr(v[0], '-') : NULL;
  if (range) {
    *range++ = 0;
    count = 2;
  }
  for (int j = 0; j < count; j++) {
    const char *s = j == 0 ? v[0] + 1 : range ? range : v[j];
    regs[j] = a64_list_register(s, arrangement, suffix);
    if (regs[j].base < 0 || (*suffix ? regs[j].lane < 0 : regs[j].lane >= 0)) {
      return 0;
    }
    if (j && (regs[j].bits != regs[0].bits || regs[j].count != regs[0].count ||
              (!range && regs[j].base != (regs[0].base + 2 * j) % 64))) {
      return 0;
    }
  }
  if (range) {
    count = 1 + ((regs[1].base - regs[0].base + 64) % 64) / 2;
    if (count < 2 || count > 4) {
      return 0;
    }
    for (int j = 1; j < count; j++) {
      regs[j] = regs[0];
      regs[j].base = (regs[0].base + 2 * j) % 64;
    }
  }
  return count;
}

static int a64_table(a64_unit *u, char *op, char **v, int n, a64_vec d,
                     const char *shape) {
  a64_vec regs[4], idx = a64_list_register(v[n - 1], shape, "");
  /* Even an eight-byte lookup indexes complete 16-byte table registers. */
  int used, count = a64_reg_list(u, v + 1, n - 2, regs, 0, *shape ? ".16b" : "", &used);
  if (!count || used != n - 2 || d.bits != 8 || !a64_same(d, idx) || d.count < 2 ||
      regs[0].count != 16) {
    return 0;
  }
  for (int j = 0; j < count; j++) {
    a64_emit(u, "read_lanes(A+%d,%d,8,128);", j * 16, regs[j].base);
  }
  a64_read_vec(u, idx, "B");
  if (!strcmp(op, "tbx")) {
    a64_read_vec(u, d, "D");
  }
  a64_emit(u, "for(i=0;i<%d;i++)R[i]=B[i]<%d?A[B[i]]:%s;", d.count, 16 * count,
           !strcmp(op, "tbx") ? "D[i]" : "0");
  return a64_write_vec(u, d);
}

#include "arm64_permute.inc"

static int a64_vec_mem(a64_unit *u, const char *op, char **v, int n, a64_vec d,
                       const char *arrangement) {
  int load = *op == 'l', pair = a64_is(op, "stp ldp stnp ldnp"),
      list = arrangement != NULL;
  int count = 1 + pair, replicate = list && op[3] == 'r',
      interleave = list && op[2] != '1';
  int address = count;
  a64_vec regs[4] = {d};
  if (list) {
    count = a64_reg_list(u, v, n, regs, !replicate, arrangement, &address);
    if (!count ||
        ((interleave || replicate || regs[0].lane >= 0) && count != op[2] - '0')) {
      return 0;
    }
    d = regs[0];
    /* LD1/ST1 and replicate loads admit .1d, interleaved whole vectors do not. */
    if (interleave && !replicate && d.count == 1 && d.lane < 0) {
      return 0;
    }
  } else {
    if (d.count != 1 || d.lane >= 0) {
      return 0;
    }
    if (pair) {
      regs[1] = a64_shape(v[1]);
      if (!a64_same(d, regs[1]) || d.bits < 32) {
        return 0;
      }
    }
  }
  int bytes = d.bits / 8, size = bytes * d.count,
      total = count * (replicate ? bytes : size);
  if (n <= address) {
    return 0;
  }
  if (list) {
    if (n > address + 2 || !strchr(v[address], ']') || strchr(v[address], '!')) {
      return 0;
    }
    char *args[2] = {v[address], NULL};
    char immediate[16];
    if (n == address + 2) {
      char *post = v[address + 1];
      uint64_t step;
      if (a64_reg(post) == 32 && !a64_word_reg(post)) {
        /* Rm=31 encodes the fixed stride, even when spelled as XZR. */
        snprintf(immediate, sizeof immediate, "#%d", total);
        post = immediate;
      } else if (!a64_gpr(post, 64) &&
                 (!a64_immediate(u, post, &step) || step != (unsigned)total)) {
        return 0;
      }
      args[1] = post;
    }
    if (!a64_address(u, args, n - address, 0)) {
      return 0;
    }
  } else if (!a64_address(u, v, n, address)) {
    return 0;
  }
  a64_emit(u, "if(a<4096||a>%d)abort();", 65536 - total);
  if (!load) {
    a64_store_range(u, total);
  }
  for (int j = 0; j < count; j++) {
    int base = regs[j].base;
    if (d.lane >= 0) {
      a64_read_vec(u, regs[j], "R");
      if (load) {
        a64_emit(u, "R[%d]=0;for(i=0;i<%d;i++)R[%d]|=(Word)m[a+%d+i]<<(8*i);", d.lane,
                 bytes, d.lane, j * bytes);
        a64_write_vec(u, regs[j]);
      } else {
        a64_emit(u, "for(i=0;i<%d;i++)m[a+%d+i]=(unsigned char)(R[%d]>>(8*i));", bytes,
                 j * bytes, d.lane);
      }
      continue;
    }
    if (load) {
      a64_emit(u, "z[%d]=0;z[%d]=0;", base, base + 1);
    }
    a64_emit(u, "for(i=0;i<%d;i++){", size);
    if (replicate) {
      a64_emit(u, "b=a+%d+i%%%d;", j * bytes, bytes);
    } else if (interleave) {
      a64_emit(u, "b=a+%d+(i/%d)*%d+i%%%d;", j * bytes, bytes, count * bytes, bytes);
    } else {
      a64_emit(u, "b=a+%d+i;", j * size);
    }
    if (load) {
      a64_emit(u, "z[%d+i/8]|=(Word)m[b]<<((i&7)*8);}", base);
    } else {
      a64_emit(u, "m[b]=(unsigned char)(z[%d+i/8]>>((i&7)*8));}", base);
    }
  }
  return 1;
}

/* The 2 suffix selects the source half for long operations and the
 * destination half for narrow operations. Read aliases before writing. */
static int a64_resize(a64_unit *u, const char *op, char **v, int n, a64_vec d,
                      a64_vec x) {
  char name[16];
  size_t len = strlen(op);
  if (!len || len >= sizeof name) {
    return 0;
  }
  strcpy(name, op);
  int high = name[len - 1] == '2';
  if (high) {
    name[len - 1] = 0;
  }
  int narrow = d.bits * 2 == x.bits;
  a64_vec small = narrow ? d : x, wide = narrow ? x : d;
  int scalar = wide.count == 1;
  if (wide.bits != 2 * small.bits || small.count != wide.count * (1 + high) ||
      (scalar ? (high || !narrow) : wide.bits * wide.count != 128)) {
    return 0;
  }
  int offset = high ? wide.count : 0;
  uint64_t shift = 0;
  if (a64_is(name, "addhn subhn raddhn rsubhn")) {
    if (n != 3 || scalar || !narrow) {
      return 0;
    }
    a64_vec y = a64_shape(v[2]);
    if (!a64_same(x, y)) {
      return 0;
    }
    a64_read_vec(u, x, "A");
    a64_read_vec(u, y, "B");
    if (high) {
      a64_read_vec(u, d, "R");
    }
    /* Unsigned wrap is intentional before extracting the high half. */
    a64_emit(u, "for(i=0;i<%d;i++)R[i+%d]=(A[i]%sB[i]+%lluULL)>>%d;", x.count, offset,
             strstr(name, "add") ? "+" : "-", *name == 'r' ? 1ULL << (d.bits - 1) : 0,
             d.bits);
  } else if (a64_is(name, "fcvtl fcvtn")) {
    if (n != 2 || scalar || small.bits < 16 || narrow != (name[4] == 'n')) {
      return 0;
    }
    a64_read_vec(u, x, "A");
    if (narrow && high) {
      a64_read_vec(u, d, "R");
    }
    a64_emit(u, "for(i=0;i<%d;i++)R[i+%d]=", wide.count, narrow ? offset : 0);
    if (small.bits == 16) {
      a64_emit(u, "a64_half_precision(A[i+%d],%d,%d);", narrow ? 0 : offset, x.bits,
               d.bits);
    } else {
      a64_emit(u, "a64_precision(A[i+%d],%d);", narrow ? 0 : offset, x.bits);
    }
  } else if (a64_is(name, "sabdl uabdl sabal uabal")) {
    if (n != 3 || narrow || scalar) {
      return 0;
    }
    a64_vec y = a64_shape(v[2]);
    if (!a64_same(x, y)) {
      return 0;
    }
    a64_read_vec(u, x, "A");
    a64_read_vec(u, y, "B");
    int accumulate = name[3] == 'a';
    if (accumulate) {
      a64_read_vec(u, d, "D");
    }
    unsigned bias = *name == 's' ? 1u << (x.bits - 1) : 0;
    a64_emit(u,
             "for(i=0;i<%d;i++){a=A[i+%d]^%uULL;b=B[i+%d]^%uULL;"
             "R[i]=%s(a>b?a-b:b-a);}",
             d.count, offset, bias, offset, bias, accumulate ? "D[i]+" : "");
  } else if (!narrow) {
    int extend = a64_is(name, "sxtl uxtl"), sh = a64_is(name, "sshll ushll");
    int acc = a64_is(name, "smlal umlal smlsl umlsl"),
        mul = acc || a64_is(name, "smull umull");
    int sub = a64_is(name, "ssubl usubl smlsl umlsl");
    if (n != (extend ? 2 : 3) ||
        !(extend || sh || mul || sub || a64_is(name, "saddl uaddl"))) {
      return 0;
    }
    if (sh && (!a64_immediate(u, v[2], &shift) || shift >= (unsigned)x.bits)) {
      return 0;
    }
    a64_read_vec(u, x, "A");
    if (!extend && !sh) {
      a64_vec y = a64_shape(v[2]);
      if (!a64_same(x, y)) {
        return 0;
      }
      a64_read_vec(u, y, "B");
    }
    if (acc) {
      a64_read_vec(u, d, "D");
    }
    a64_emit(u, "for(i=0;i<%d;i++){a=A[i+%d];", d.count, offset);
    if (!extend && !sh) {
      a64_emit(u, "b=B[i+%d];", offset);
    }
    if (*name == 's') {
      a64_emit(u, "a=(long long)(a<<%d)>>%d;", 64 - x.bits, 64 - x.bits);
      if (!extend && !sh) {
        a64_emit(u, "b=(long long)(b<<%d)>>%d;", 64 - x.bits, 64 - x.bits);
      }
    }
    if (extend || sh) {
      a64_emit(u, "R[i]=a<<%u;}", (unsigned)shift);
    } else {
      a64_emit(u, "R[i]=%sa%sb;}", acc ? (sub ? "D[i]-" : "D[i]+") : "",
               mul   ? "*"
               : sub ? "-"
                     : "+");
    }
  } else {
    int plain = a64_is(name, "xtn sqxtn uqxtn sqxtun");
    int sat = strchr(name, 'q') != NULL;
    if ((scalar && !sat) || n != (plain ? 2 : 3)) {
      return 0;
    }
    if (!plain &&
        (!a64_is(name, "shrn rshrn sqshrn uqshrn sqshrun sqrshrn uqrshrn sqrshrun") ||
         !a64_immediate(u, v[2], &shift) || !shift || shift > (unsigned)d.bits)) {
      return 0;
    }
    a64_read_vec(u, x, "A");
    if (high) {
      a64_read_vec(u, d, "R");
    }
    a64_emit(u, "for(i=0;i<%d;i++){a=A[i];", x.count);
    int sign = sat && *name == 's';
    if (sign) {
      a64_emit(u, "a=(long long)(a<<%d)>>%d;", 64 - x.bits, 64 - x.bits);
    }
    if (shift) {
      /* Extract the rounding bit separately so UINT64_MAX never wraps. */
      a64_emit(u, "b=(a>>%u)&1;a=%sa>>%u;", (unsigned)shift - 1,
               sign ? "(long long)" : "", (unsigned)shift);
      if (*name == 'r' || strstr(name, "qr")) {
        a64_emit(u, "a+=b;");
      }
    }
    if (sat) {
      int outsign = sign && !strchr(name, 'u');
      unsigned long long limit = 1ULL << (d.bits - outsign);
      if (sign) {
        a64_emit(u, "if((long long)a<-%lldLL)a=a64_saturated(0-%lluULL);else ",
                 outsign ? (long long)limit : 0, outsign ? limit : 0);
      }
      a64_emit(u, "if(%sa>=%lluLL)a=a64_saturated(%lluULL);", sign ? "(long long)" : "",
               limit, limit - 1);
    }
    a64_emit(u, "R[i+%d]=a;}", offset);
  }
  return a64_write_vec(u, d);
}

/* The signed low byte of a register shift selects direction and magnitude.
 * Handle counts at and beyond the lane width before any C shift. */
static int a64_shift(a64_unit *u, const char *op, a64_vec d, a64_vec x,
                     const char *operand) {
  int sat = strchr(op, 'q') != NULL, sign = *op == 's',
      to_unsigned = !strcmp(op, "sqshlu");
  int rounding = a64_is(op, "srshr urshr srsra ursra srshl urshl sqrshl uqrshl");
  int accumulate = a64_is(op, "ssra usra srsra ursra"), insert = a64_is(op, "sli sri");
  int left = a64_is(op, "shl sli sqshl uqshl sqshlu");
  int variable = a64_is(op, "sshl ushl srshl urshl sqshl uqshl sqrshl uqrshl");
  uint64_t shift = 0;
  int imm = a64_immediate(u, operand, &shift);
  if (d.count == 1 && d.bits != 64 && !sat) {
    return 0;
  }
  if (imm) {
    if ((variable && !left) ||
        (left ? shift >= (unsigned)d.bits : !shift || shift > (unsigned)d.bits)) {
      return 0;
    }
  } else {
    a64_vec y = a64_shape(operand);
    if (!variable || !a64_same(d, y)) {
      return 0;
    }
    a64_read_vec(u, y, "B");
  }
  a64_read_vec(u, x, "A");
  if (accumulate || insert) {
    a64_read_vec(u, d, "D");
  }
  if (insert) {
    unsigned long long mask = ~0ULL >> (64 - d.bits);
    if (left) {
      a64_emit(u, "for(i=0;i<%d;i++)R[i]=(D[i]&%lluULL)|(A[i]<<%u);", d.count,
               (1ULL << shift) - 1, (unsigned)shift);
    } else if (shift == 64) {
      a64_emit(u, "for(i=0;i<%d;i++)R[i]=D[i];", d.count);
    } else {
      a64_emit(u, "for(i=0;i<%d;i++)R[i]=(D[i]&%lluULL)|(A[i]>>%u);", d.count,
               mask ^ (mask >> shift), (unsigned)shift);
    }
    return a64_write_vec(u, d);
  }
  a64_emit(u, "for(i=0;i<%d;i++){unsigned w=%d;Word top=1ULL<<(w-1),mask=top+(top-1);",
           d.count, d.bits);
  if (imm) {
    a64_emit(u, "int k=%d;", left ? (int)shift : -(int)shift);
  } else {
    a64_emit(u, "int k=(int)((B[i]&255)^128)-128;");
  }
  a64_emit(u, "a=A[i];");
  if (sign) {
    a64_emit(u, "if(a&top)a|=~mask;");
  }
  if (to_unsigned) {
    a64_emit(u, "if(a&top)a=a64_saturated(0);");
  }
  a64_emit(u, "if(k<0){unsigned right=-k;");
  if (sign) {
    a64_emit(u, "t=right>=w?(a&top?~0ULL:0):(Word)((long long)a>>right);");
  } else {
    a64_emit(u, "t=right>=w?0:a>>right;");
  }
  if (rounding) {
    a64_emit(u, "if(right<=w)t+=(a>>(right-1))&1;else t=0;");
  }
  a64_emit(u, "}else{");
  if (sat) {
    /* Compare magnitudes against the pre-shift limit to avoid signed overflow. */
    if (sign && !to_unsigned) {
      a64_emit(u,
               "Word neg=a&top,limit=neg?top:top-1,mag=neg?0-a:a;"
               "if(a&&(k>=w||mag>(limit>>k)))t=a64_saturated(limit);else t=a? a<<k:0;");
    } else {
      a64_emit(u, "if(a&&(k>=w||a>(mask>>k)))t=a64_saturated(mask);else t=a?a<<k:0;");
    }
  } else {
    a64_emit(u, "t=k>=w?0:a<<k;");
  }
  a64_emit(u, "}R[i]=%st;}", accumulate ? "D[i]+" : "");
  return a64_write_vec(u, d);
}

#include "arm64_shift_forms.inc"

/* MINV/MAXV reduce one vector to a scalar. MINP/MAXP concatenate the
 * adjacent-pair results from both inputs, even when the destination aliases. */
static int a64_extrema(a64_unit *u, const char *op, int n, a64_vec d, a64_vec x,
                       a64_vec y) {
  int across = op[4] == 'v';
  if (x.bits > 32 || x.bits != d.bits || x.count < 2 ||
      (across ? n != 2 || d.count != 1 || x.count < 4 : n != 3 || !a64_same(d, x))) {
    return 0;
  }
  unsigned bias = *op == 's' ? 1u << (x.bits - 1) : 0;
  const char *cmp = op[2] == 'i' ? "<" : ">";
  a64_read_vec(u, x, "A");
  if (across) {
    a64_emit(u, "a=A[0];for(i=1;i<%d;i++){b=A[i];if((b^%uULL)%s(a^%uULL))a=b;}R[0]=a;",
             x.count, bias, cmp, bias);
  } else {
    if (!a64_same(x, y)) {
      return 0;
    }
    a64_read_vec(u, y, "B");
    a64_emit(u,
             "for(i=0;i<%d;i++){if(i<%d){a=A[2*i];b=A[2*i+1];}"
             "else{a=B[2*i-%d];b=B[2*i+1-%d];}"
             "R[i]=(a^%uULL)%s(b^%uULL)?a:b;}",
             d.count, d.count / 2, d.count, d.count, bias, cmp, bias);
  }
  return a64_write_vec(u, d);
}

#include "arm64_arithmetic.inc"

/* A dot-product lane selects four bytes, even for a 64-bit result.
 * Snapshot all three registers before writing an overlapping accumulator. */
static int a64_dot(a64_unit *u, const char *op, char **v) {
  a64_vec d = a64_list_register(v[0], "", ""), x = a64_list_register(v[1], "", "");
  if (d.bits != 32 || d.count < 2 || x.bits != 8 || x.count != 4 * d.count) {
    return 0;
  }
  int matrix = a64_is(op, "smmla ummla usmmla");
  if (matrix && d.count != 4) {
    return 0;
  }
  char *index = strchr(v[2], '[');
  uint64_t lane = 0;
  a64_vec y;
  if (index) {
    char *end = strchr(index + 1, ']');
    if (matrix || !end || end[1] || index[1] == '#' || index - v[2] < 5 ||
        (memcmp(index - 3, ".4b", 3) && memcmp(index - 3, ".4B", 3))) {
      return 0;
    }
    *end = 0;
    index[-3] = 0;
    y = a64_list_register(v[2], ".16b", "");
    if (y.base < 0 || !a64_immediate(u, index + 1, &lane) || lane > 3) {
      return 0;
    }
  } else {
    y = a64_list_register(v[2], "", "");
    if (!strcmp(op, "sudot") || !a64_same(x, y)) {
      return 0;
    }
  }
  a64_read_vec(u, d, "D");
  a64_read_vec(u, x, "A");
  a64_read_vec(u, y, "B");
  /* MMLA stores a 2x2 result in row order. Each eight-byte half
   * represents a row of A or a column of B. */
  if (matrix) {
    a64_emit(u, "for(i=0;i<4;i++){unsigned j;R[i]=D[i];for(j=0;j<8;j++){"
                "a=A[8*(i/2)+j];b=B[8*(i&1)+j];");
  } else {
    a64_emit(u,
             "for(i=0;i<%d;i++){unsigned j;R[i]=D[i];for(j=0;j<4;j++){"
             "a=A[4*i+j];b=B[%s%u+j];",
             d.count, index ? "" : "4*i+", (unsigned)lane * 4);
  }
  if (*op == 's') {
    a64_emit(u, "a=(a^128)-128;");
  }
  if (a64_is(op, "sdot usdot smmla usmmla")) {
    a64_emit(u, "b=(b^128)-128;");
  }
  a64_emit(u, "R[i]+=a*b;}}");
  return a64_write_vec(u, d);
}

/* Clang also accepts the arrangement on the mnemonic, with a bare
 * register and optional index on the last operand. */
static int a64_three_reg_form(a64_unit *u, const char *op, char **v, int n) {
  const char *dot = strchr(op, '.');
  size_t len = dot ? (size_t)(dot - op) : strlen(op);
  if (len != 3 && len != 4 && len != 8) {
    return -1;
  }
  char name[9];
  for (size_t i = 0; i < len; i++) {
    name[i] = (char)tolower((unsigned char)op[i]);
  }
  name[len] = 0;
  if (dot && a64_is(name, "fadd fsub fdiv")) {
    a64_vec d = a64_fp_operand(v[0], dot), x = a64_fp_operand(v[1], dot);
    return n == 3 && d.count >= 2 &&
           a64_vec_math(u, name, d, x, a64_fp_operand(v[2], dot), d, n);
  }
  if (!a64_is(name, "mul mla mls sqrdmlah sqrdmlsh fmul fmla fmls") ||
      (!dot && len == 3 && tolower((unsigned char)*v[0]) != 'v')) {
    return -1;
  }
  if (n != 3) {
    return 0;
  }
  const char *shape = dot ? dot : "";
  a64_vec d = a64_list_register(v[0], shape, ""),
          x = a64_list_register(v[1], shape, "");
  int scalar_suffix = dot && *name == 'f' && a64_is(dot, ".h .s .d");
  if ((!dot && d.base < 0) || scalar_suffix) {
    d = a64_shape(v[0]);
    x = a64_shape(v[1]);
  }
  if (d.bits > 64 || (d.count == 1 && tolower((unsigned char)*v[0]) == 'v') ||
      (scalar_suffix && (d.count != 1 || d.bits != a64_width(dot[1])))) {
    return 0;
  }
  a64_vec y;
  if (strchr(v[2], '[')) {
    const char *element = d.bits == 16 ? ".h" : d.bits == 32 ? ".s" : ".d";
    y = a64_indexed_reg(u, v[2], dot ? element : "");
  } else {
    if (scalar_suffix) {
      return 0;
    }
    y = d.count == 1 ? a64_shape(v[2]) : a64_list_register(v[2], shape, "");
  }
  return a64_vec_math(u, name, d, x, y, d, n);
}

/* MOVI/MVNI broadcast a modified immediate. ORR/BIC use the same byte
 * shifts but merge into the old destination and cannot fill low bits. */
static int a64_vector_mask(a64_unit *u, const char *op, char **v, int n) {
  size_t len = strcspn(op, ".");
  char name[5];
  if (len >= sizeof name) {
    return -1;
  }
  memcpy(name, op, len);
  name[len] = 0;
  int move = a64_is(name, "movi mvni");
  int merge = a64_is(name, "orr bic");
  int vector = *v[0] == 'v' || *v[0] == 'V';
  if (!move && (!vector || !a64_is(name, "and orr orn bic eor not mvn bsl bit bif"))) {
    return -1;
  }
  const char *shape = op + len;
  a64_vec d = *shape ? a64_list_register(v[0], shape, "") : a64_shape(v[0]);
  if (d.base < 0 || d.lane >= 0 || d.bits > 64 || (vector && d.count < 2) ||
      (!vector && d.bits != 64) || n > 3) {
    return 0;
  }
  if (!move && d.bits == 8) {
    a64_vec x = a64_list_register(v[1], shape, "");
    a64_vec y = n == 3 ? a64_list_register(v[2], shape, "") : x;
    return a64_vec_math(u, name, d, x, y, d, n);
  }
  uint64_t k;
  if ((!move && !merge) || !a64_immediate(u, v[1], &k)) {
    return 0;
  }
  if (d.bits == 64) {
    if (strcmp(name, "movi") || n != 2) {
      return 0;
    }
    for (int j = 0; j < 64; j += 8) {
      unsigned byte = (k >> j) & 255;
      if (byte && byte != 255) {
        return 0;
      }
    }
  } else if (k > 255 || (d.bits == 8 && strcmp(name, "movi"))) {
    return 0;
  }
  if (n == 3) {
    uint64_t shift;
    int ones = !strncmp(v[2], "msl", 3) || !strncmp(v[2], "MSL", 3);
    if (d.bits == 8 || (!ones && strncmp(v[2], "lsl", 3) && strncmp(v[2], "LSL", 3)) ||
        !a64_immediate(u, v[2] + 3, &shift) || shift >= (unsigned)d.bits || shift % 8 ||
        (ones && (!move || d.bits != 32 || !shift || shift > 16))) {
      return 0;
    }
    k <<= shift;
    if (ones) {
      k |= (1ULL << shift) - 1;
    }
  }
  if (a64_is(name, "mvni bic")) {
    k = ~k;
  }
  if (merge) {
    a64_read_vec(u, d, "R");
  }
  a64_emit(u, "for(i=0;i<%d;i++)R[i]%s=%lluULL;", d.count,
           move ? "" : *name == 'b' ? "&" : "|", (unsigned long long)k);
  return a64_write_vec(u, d);
}

static int a64_vector(a64_unit *u, char *op, char **v, int n) {
  if (n < 2) {
    return -1;
  }
  int mask = a64_vector_mask(u, op, v, n);
  if (mask >= 0) {
    return mask;
  }
  int arithmetic = a64_arithmetic_form(u, op, v, n);
  if (arithmetic >= 0) {
    return arithmetic;
  }
  int rounded = a64_round_form(u, op, v, n);
  if (rounded >= 0) {
    return rounded;
  }
  int compare = a64_mask_compare(u, op, v, n);
  if (compare >= 0) {
    return compare;
  }
  int reciprocal = a64_recip(u, op, v, n);
  if (reciprocal >= 0) {
    return reciprocal;
  }
  int copy = a64_copy_form(u, op, v, n);
  if (copy >= 0) {
    return copy;
  }
  int permute = a64_permutation(u, op, v, n);
  if (permute >= 0) {
    return permute;
  }
  int product = a64_three_reg_form(u, op, v, n);
  if (product >= 0) {
    return product;
  }
  if (strlen(op) >= 4 && strlen(op) <= 6) {
    char name[7];
    for (int i = 0; (name[i] = (char)tolower((unsigned char)op[i])); i++) {
    }
    if (a64_is(name, "sdot udot usdot sudot smmla ummla usmmla")) {
      return n == 3 && a64_dot(u, name, v);
    }
  }
  if (n == 2 && a64_is(op, "mrs MRS") && a64_is(v[1], "fpsr FPSR")) {
    if (!a64_gpr(v[0], 64)) {
      return 0;
    }
    a64_emit(u, "r%d=a64_fpsr;", a64_reg(v[0]));
    return 1;
  }
  if (n == 2 && a64_is(op, "msr MSR") && a64_is(v[0], "fpsr FPSR")) {
    if (!a64_gpr(v[1], 64)) {
      return 0;
    }
    /* Preserve the legacy flag field, QC, IDC and the five exception bits. */
    a64_emit(u, "a64_fpsr=r%d&0xf800009fU;", a64_reg(v[1]));
    return 1;
  }
  a64_vec d = a64_shape(v[0]), x = a64_shape(v[1]);
  /* Clang places the arrangement on the conversion in packed-pixel
   * loops. Both operands must then be bare vectors of the same width. */
  size_t len = strcspn(op, ".");
  if (len == 5 || len == 6) {
    char name[7];
    memcpy(name, op, len);
    name[len] = 0;
    if (a64_is(name, "scvtf ucvtf fcvtzs fcvtzu fcvtns fcvtnu fcvtas fcvtau "
                     "fcvtms fcvtmu fcvtps fcvtpu")) {
      if (op[len]) {
        d = a64_fp_operand(v[0], op + len);
        x = a64_fp_operand(v[1], op + len);
        if (d.count < 2 || !a64_same(d, x)) {
          return 0;
        }
      }
      return n <= 3 && d.bits <= 64 && x.bits <= 64 && a64_convert(u, name, v, n, d, x);
    }
  }
  if (strchr(op, '.')) {
    int form = a64_shift_form(u, op, v, n);
    if (form >= 0) {
      return form;
    }
  }
  if (n == 2 && a64_is(op, "suqadd usqadd")) {
    return a64_mixed_add(u, op, d, x);
  }
  if (*v[0] == '{') {
    a64_structure structure;
    if (!a64_structure_parse(op, &structure)) {
      return 0;
    }
    return a64_vec_mem(u, structure.name, v, n, d, structure.arrangement);
  }
  if (d.base < 0 && (x.base < 0 || !a64_is(op, "mov umov smov fmov"))) {
    return -1;
  }
  if (a64_is(op, "ldr str ldur stur ldp stp ldnp stnp")) {
    return a64_vec_mem(u, op, v, n, d, NULL);
  }
  if (d.bits > 64 || x.bits > 64 || n > 4) {
    return 0;
  }
  if (n == 2 && a64_is(op, "mov fmov dup ins umov smov")) {
    return a64_vec_move(u, op, v, d, x);
  }
  if (d.base < 0 || d.lane >= 0) {
    return 0;
  }
  uint64_t k;
  if (a64_is(op, "fcmp fcmpe fccmp fccmpe")) {
    int conditional = op[2] == 'c';
    if (n != (conditional ? 4 : 2) || d.bits < 16 || d.count != 1) {
      return 0;
    }
    if (conditional) {
      const char *cc = a64_cc(v[3]);
      if (!cc || !a64_same(d, x) || !a64_immediate(u, v[2], &k) || k > 15) {
        return 0;
      }
      /* On a failed predicate neither operand is consumed. Even signalling
       * NaNs and flushed subnormals must leave the sticky flags unchanged. */
      a64_emit(u, "if(!(%s)){N=%u;Z=%u;C=%u;V=%u;}else{", cc, (unsigned)k >> 3,
               (unsigned)(k >> 2) & 1, (unsigned)(k >> 1) & 1, (unsigned)k & 1);
    }
    if (a64_same(d, x)) {
      a64_emit(u, "b=z[%d];", x.base);
    } else if (a64_is(v[1], "#0 #0.0")) {
      a64_emit(u, "b=0;");
    } else {
      return 0;
    }
    int threshold = a64_is(op, "fcmpe fccmpe") ? 0 : 1;
    a64_emit(u, "a=a64_input(z[%d],%d);b=a64_input(b,%d);", d.base, d.bits, d.bits);
    a64_emit(u, "if(a64_nan(a,%d)>%d||a64_nan(b,%d)>%d)a64_fpsr|=1;", d.bits, threshold,
             d.bits, threshold);
    a64_emit(u,
             "{double "
             "P=a64_value(a,%d),Q=a64_value(b,%d);N=P<Q;Z=P==Q;C=!N;V=P!=P||Q!=Q;}",
             d.bits, d.bits);
    if (conditional) {
      a64_emit(u, "}");
    }
    return 1;
  }
  if (x.base < 0 || x.lane >= 0) {
    return 0;
  }
  if (n == 2 && a64_is(op, "rbit cls clz")) {
    return a64_lane_bits(u, op, d, x);
  }
  if (a64_is(op, "sminp smaxp uminp umaxp")) {
    return a64_extrema(u, op, n, d, x, n == 3 ? a64_shape(v[2]) : x);
  }
  if (d.bits != x.bits && strcmp(op, "fcvt")) {
    return a64_resize(u, op, v, n, d, x);
  }
  if (n == 2 && !strcmp(op, "fcvt") && d.count == 1 && x.count == 1 &&
      ((x.bits == 16 && d.bits >= 32) || (d.bits == 16 && x.bits >= 32))) {
    a64_emit(u, "R[0]=a64_half_precision(z[%d],%d,%d);", x.base, x.bits, d.bits);
    return a64_write_vec(u, d);
  }
  if (n == 2 && !strcmp(op, "fcvt") && d.count == 1 && x.count == 1 &&
      x.bits + d.bits == 96) {
    a64_emit(u, "R[0]=a64_precision(z[%d],%d);", x.base, x.bits);
    return a64_write_vec(u, d);
  }
  if (n == 3 && a64_same(d, x) &&
      a64_is(op, "shl sshr ushr srshr urshr ssra usra srsra ursra sli sri "
                 "sshl ushl srshl urshl sqshl uqshl sqshlu sqrshl uqrshl")) {
    return a64_shift(u, op, d, x, v[2]);
  }
  a64_vec y = n >= 3 ? a64_shape(v[2]) : x, third = n == 4 ? a64_shape(v[3]) : d;
  if (n == 4 && !strcmp(op, "fcsel") && a64_same(d, x) && a64_same(d, y) &&
      d.bits >= 16 && d.count == 1 && a64_cc(v[3])) {
    a64_emit(u, "R[0]=(%s)?z[%d]:z[%d];", a64_cc(v[3]), x.base, y.base);
    return a64_write_vec(u, d);
  }
  return a64_vec_math(u, op, d, x, y, third, n);
}
