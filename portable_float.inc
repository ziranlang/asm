/* Default rounding only. Preserve the source bits in inactive scalar lanes.
 * The SDK C99 math implementation supplies sqrt and fused multiply-add. */
static const char vector_fp_helpers[] =
    "#include <math.h>\n"
    "typedef union {unsigned u;float f;} F32;typedef union {Word u;double f;} F64;\n"
    "static double real_value(Word x,unsigned w){F32 a;F64 "
    "b;if(w==32){a.u=(unsigned)x;return a.f;}b.u=x;return b.f;}\n"
    "static Word real_bits(double x,unsigned w){F32 a;F64 "
    "b;if(w==32){a.f=(float)x;return a.u;}b.f=x;return b.u;}\n";

/* Load only the required bytes. Packed singles expand in reverse order so
 * no unpacked lane overwrites a word that is still needed. */
static int float_source(Assembler *a, Operand s, int w, int bits, int aligned) {
  if (s.kind == XMM) {
    return vector_read(a, "B", s, w);
  }
  if (!vector_memory(a, s, bits, aligned, "B", 0, 0)) {
    return 0;
  }
  return w == 64 || bits == 32 ||
         lower_emit(
             a, "for(i=%d;i>0;--i){B[2*i-1]=B[i-1]>>32;B[2*i-2]=(unsigned)B[i-1];}\n",
             bits / 64);
}

static int vector_float(Assembler *a, const char *op, Operand *v, int n, int vex) {
  Operand d = v[0];
  size_t len = strlen(op);
  int w = op[len - 1] == 's' ? 32 : 64, scalar = op[len - 2] == 's';
  if (d.kind != XMM || n < 2 || n > 3) {
    return as_fail(a, "expected floating-point vector registers");
  }
  for (int k = 1; k < n; k++) {
    if (k == n - 1 && v[k].kind == MEM) {
      continue;
    }
    if (v[k].kind != XMM || v[k].width != d.width) {
      return as_fail(a, "expected equal-width vector registers");
    }
  }
  const char *expr = NULL;

  static const struct {
    const char *name, *expr;
  } binary[] = {{"add", "P+Q"},      {"sub", "P-Q"},
                {"mul", "P*Q"},      {"div", "P/Q"},
                {"min", "P<Q?P:Q"},  {"max", "P>Q?P:Q"},
                {"sqrt", "sqrt(Q)"}, {"addsub", "(i&1)?P+Q:P-Q"}};

  for (size_t k = 0; k < sizeof binary / sizeof *binary; ++k) {
    if (strlen(binary[k].name) == len - 2 && !strncmp(op, binary[k].name, len - 2)) {
      expr = binary[k].expr;
    }
  }
  char formula[96];
  int fused = 0;
  if (*op == 'f' && n == 3 && len >= 10) {
    const char *order = op + len - 5;
    int first = !strncmp(order, "132", 3), second = !strncmp(order, "213", 3);
    if (!first && !second && strncmp(order, "231", 3)) {
      return as_fail(a, "unsupported multiply-add order");
    }
    const char *sign = !strncmp(op, "fmaddsub", 8)   ? "(i&1?1:-1)*"
                       : !strncmp(op, "fmsubadd", 8) ? "(i&1?-1:1)*"
                       : strstr(op, "msub")          ? "-"
                                                     : "";
    snprintf(formula, sizeof formula, "fma(%s%s,%s,%s%s)", op[1] == 'n' ? "-" : "",
             first ? "T" : "P", second ? "T" : "Q", sign,
             first    ? "P"
             : second ? "Q"
                      : "T");
    expr = formula;
    fused = 1;
  }
  if (!expr) {
    return as_fail(a, "unsupported ZX floating-point vector operation");
  }
  a->portable->floating = 1;
  return vector_read(a, "A", n == 3 ? v[1] : d, w) &&
         float_source(a, v[n - 1], w, scalar ? w : d.width, !scalar && !vex) &&
         vector_read(a, "D", d, w) &&
         lower_emit(a,
                    "w=%d;for(i=0;i<%d;++i){if(%d&&i){R[i]=%s[i];}else{double "
                    "P=real_value(A[i],w),Q=real_value(B[i],w),T=real_value(D[i],w);R["
                    "i]=real_bits(%s,w);}}\n",
                    w, d.width / w, scalar, fused ? "D" : "A", expr) &&
         vector_result(a, d, vex, w, d.width);
}

/* The result is already in t, so the input may alias either the merge
 * register or the destination. Legacy SSE retains the destination's other
 * lanes. VEX takes them from its first source and clears above bit 127. */
static int scalar_merge(Assembler *a, Operand d, Operand merge, int bits, int vex) {
  if (merge.kind != XMM || d.kind != XMM || merge.width != 128 || d.width != 128) {
    return as_fail(a, "expected scalar XMM destination and merge source");
  }
  return lower_emit(a, "z[%d]=z[%d];z[%d]=(z[%d]&%s)|t;\n", vector_base(d) + 1,
                    vector_base(merge) + 1, vector_base(d), vector_base(merge),
                    bits == 32 ? "0xffffffff00000000ULL" : "0ULL") &&
         vector_clear_upper(a, d, vex);
}

/* Register moves copy even signaling NaNs bit-for-bit. Only conversions
 * change precision. A scalar memory source reads exactly its own width. */
static int scalar_transfer(Assembler *a, Operand d, Operand merge, Operand src,
                           int from, int to, int vex) {
  if (!float_source(a, src, from, from, 0)) {
    return 0;
  }
  if (from == to) {
    return lower_emit(a, "t=B[0];") && scalar_merge(a, d, merge, to, vex);
  }
  a->portable->floating = 1;
  return lower_emit(a, "t=real_bits(real_value(B[0],%d),%d);", from, to) &&
         scalar_merge(a, d, merge, to, vex);
}

/* Convert the unsigned magnitude directly at the target precision, avoiding
 * double rounding for a 64-bit integer converted to single precision. */
static int scalar_from_int(Assembler *a, Operand d, Operand merge, Operand src,
                           int bits, int vex) {
  if ((src.kind != REG && src.kind != MEM) || (src.width != 32 && src.width != 64)) {
    return as_fail(a, "expected dword or qword integer conversion source");
  }
  a->portable->floating = 1;
  const char *type = bits == 32 ? "float" : "double";
  return lower_read(a, "x", src, src.width) &&
         lower_emit(a, "h=1ULL<<%d;t=real_bits((x&h)?-(%s)(h-(x^h)):(%s)x,%d);",
                    src.width - 1, type, type, bits) &&
         scalar_merge(a, d, merge, bits, vex);
}

static int scalar_to_int(Assembler *a, Operand d, Operand src, int bits, int chop) {
  if (d.kind != REG || (src.kind != XMM && src.kind != MEM)) {
    return as_fail(a, "expected scalar conversion registers");
  }
  a->portable->floating = 1;
  return float_source(a, src, bits, bits, 0) &&
         lower_emit(a,
                    "{double F=%s(real_value(B[0],%d)),L=%s;"
                    "t=F>=-L&&F<L?(Word)(long long)F:1ULL<<%d;}\n",
                    chop ? "trunc" : "rint", bits,
                    d.width == 32 ? "2147483648.0" : "9223372036854775808.0",
                    d.width - 1) &&
         lower_write(a, d, "t");
}

static int scalar_compare(Assembler *a, Operand d, Operand src, int bits) {
  if (d.kind != XMM || (src.kind != XMM && src.kind != MEM)) {
    return as_fail(a, "expected scalar comparison registers");
  }
  a->portable->floating = 1;
  return float_source(a, src, bits, bits, 0) &&
         lower_emit(a,
                    "{double P=real_value(z[%d],%d),Q=real_value(B[0],%d);"
                    "pf=P!=P||Q!=Q;zf=pf||P==Q;cf=pf||P<Q;sf=of=0;}\n",
                    vector_base(d), bits, bits);
}

/* Width-changing packed conversions consume only the low input lanes that
 * fit the result. Out-of-range and unordered values produce the masked
 * integer indefinite value without evaluating an out-of-range C cast. */
static int vector_convert(Assembler *a, const char *op, Operand d, Operand s, int vex) {
  if (d.kind != XMM || s.kind != XMM) {
    return as_fail(a, "expected vector conversion registers");
  }

  static const struct {
    const char *name;
    int width, kind;
  } types[] = {{"ps", 32, 0}, {"pd", 64, 0},  {"dq", 32, 1},
               {"qq", 64, 1}, {"udq", 32, 2}, {"uqq", 64, 2}};

  int chop = op[3] == 't';
  const char *from = op + 3 + chop, *to = strchr(from, '2');
  if (!to) {
    return as_fail(a, "unsupported ZX conversion");
  }
  int w = 0, out = 0, src = 0, dst = 0;
  for (size_t k = 0; k < sizeof types / sizeof *types; ++k) {
    if (strlen(types[k].name) == (size_t)(to - from) &&
        !strncmp(from, types[k].name, to - from)) {
      w = types[k].width;
      src = types[k].kind;
    }
    if (!strcmp(to + 1, types[k].name)) {
      out = types[k].width;
      dst = types[k].kind;
    }
  }
  if (!w || !out) {
    return as_fail(a, "unsupported ZX conversion type");
  }
  a->portable->floating = 1;
  int count = s.width / w < d.width / out ? s.width / w : d.width / out;
  if (!vector_read(a, "A", s, w) ||
      !lower_emit(a, "w=%d;h=1ULL<<(w-1);for(i=0;i<%d;++i){x=A[i];", w, count)) {
    return 0;
  }
  if (dst) {
    const char *limit = dst == 1
                            ? (out == 32 ? "2147483648.0" : "9223372036854775808.0")
                            : (out == 32 ? "4294967296.0" : "18446744073709551616.0");
    if (!lower_emit(a, "double F=%s(real_value(x,w)),L=%s;R[i]=%s;",
                    chop ? "trunc" : "rint", limit,
                    dst == 1 ? "F>=-L&&F<L?(Word)(long long)F:(Word)L"
                             : "F>=0&&F<L?(Word)F:~0ULL")) {
      return 0;
    }
  } else if (!lower_emit(a, "R[i]=real_bits(%s,%d);",
                         src == 0   ? "real_value(x,w)"
                         : src == 1 ? "(x&h)?-(double)(h-(x^h)):(double)x"
                                    : "(double)x",
                         out)) {
    return 0;
  }
  return lower_emit(a, "}for(;i<%d;++i)R[i]=0;", d.width / out) &&
         vector_result(a, d, vex, out, d.width);
}
