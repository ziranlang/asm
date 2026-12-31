/* Normalize the named predicates before encoding so the object writer and
 * portable lowering share the same immediate and RIP displacement. */
static char *simd_compare_alias(char *op, Operand *v, int *n) {
  static const char *const names[] = {"cmpeqps",  "cmpltps",  "cmpleps",  "cmpunordps",
                                      "cmpneqps", "cmpnltps", "cmpnleps", "cmpordps"};
  int vex = *op == 'v';
  if (*n == 2 + vex && !strncmp(op + vex, "cmp", 3)) {
    for (int k = 0; k < 8; ++k) {
      if (!strcmp(op + vex, names[k])) {
        v[*n].kind = IMM;
        v[(*n)++].value = k;
        return vex ? "vcmpps" : "cmpps";
      }
    }
  }
  return op;
}

/* Extract raw sign bits, including negative zero and signaling NaNs. Lane
 * zero supplies bit zero. The destination is cleared above the last bit. */
static int simd_sign_mask(Assembler *a, Operand d, Operand s, int n, int vex,
                          int bits) {
  if (n != 2 || d.kind != REG || (d.width != 32 && d.width != 64) ||
      !((bits == 8 && !vex && s.kind == MM && s.width == 64) ||
        (s.kind == XMM && (s.width == 128 || (vex && s.width == 256))))) {
    return as_fail(a, "expected sign mask register operands");
  }
  return vector_read(a, "A", s, bits) &&
         lower_emit(a, "t=0;for(i=0;i<%d;++i)t|=(A[i]>>%d)<<i;", s.width / bits,
                    bits - 1) &&
         lower_write(a, d, "t");
}

/* Truth bits in order LT, EQ, GT, unordered. Predicates 16..31 differ
 * only in signaling, which does not change the masked result in ZX. */
static int simd_compare_ps(Assembler *a, Operand d, Operand left, int vex, int imm) {
  static const unsigned truth[] = {2,  1, 3,  8, 13, 14, 12, 7,
                                   10, 9, 11, 0, 5,  6,  4,  15};
  a->portable->floating = 1;
  return vector_read(a, "A", left, 32) &&
         lower_emit(
             a,
             "for(i=0;i<%d;++i){double P=real_value(A[i],32),Q=real_value(B[i],32);"
             "w=P<Q?1:P==Q?2:P>Q?4:8;R[i]=0ULL-((%u&w)!=0);}",
             d.width / 32, truth[imm & (vex ? 15 : 7)]) &&
         vector_result(a, d, vex, 32, d.width);
}

/* Round binary32 magnitudes directly, preserving the sign of zero and the
 * NaN payload. Bit 2 selects the default ZX rounding mode (nearest even).
 * Bit 3 suppresses precision exceptions, already masked in portable ZX. */
static int simd_round_ps(Assembler *a, Operand d, int vex, int imm) {
  static const char *const increment[] = {"y>h||(y==h&&(x&u))", "y&&v", "y&&!v", "0"};
  int mode = imm & 4 ? 0 : imm & 3;
  return lower_emit(a,
                    "for(i=0;i<%d;++i){v=B[i]&0x80000000ULL;x=B[i]^v;w=x>>23;"
                    "if(x>0x7f800000)x|=0x400000;"
                    "else if(w<127){if(%s)x=0x3f800000;else x=0;}"
                    "else if(w<150){u=1ULL<<(150-w);h=u>>1;y=x&(u-1);x-=y;if(%s)x+=u;}"
                    "R[i]=v|x;}",
                    d.width / 32,
                    mode == 0   ? "x>0x3f000000"
                    : mode == 1 ? "x&&v"
                    : mode == 2 ? "x&&!v"
                                : "0",
                    increment[mode]) &&
         vector_result(a, d, vex, 32, d.width);
}

static int simd_compare_or_round(Assembler *a, Operand *v, int n, int vex,
                                 int compare) {
  Operand d = v[0], left = compare && vex ? v[1] : d;
  if (n != 3 + (compare && vex) || d.kind != XMM ||
      (d.width != 128 && !(vex && d.width == 256)) || left.kind != XMM ||
      left.width != d.width || v[n - 1].kind != IMM || v[n - 1].symbol) {
    return as_fail(a, "expected packed single registers and constant control");
  }
  Operand src = v[n - 2];
  if ((src.kind != XMM && src.kind != MEM) || (src.width && src.width != d.width)) {
    return as_fail(a, "expected packed single operand of matching width");
  }
  if (!float_source(a, src, 32, d.width, !vex)) {
    return 0;
  }
  int imm = (unsigned char)v[n - 1].value;
  return compare ? simd_compare_ps(a, d, left, vex, imm)
                 : simd_round_ps(a, d, vex, imm);
}
