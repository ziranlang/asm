/* VORR/VBIC encode one byte shifted by a multiple of eight within each
 * halfword or word. VAND is the assembler alias for the inverted clear mask. */
static int a32_neon_mask(a32_state *s, const char *op, const char *type, a32_vec d,
                         const char *arg, int w) {
  unsigned mask;
  if (d.size < 64 || !a32_in("i16 u16 s16 i32 u32 s32", type) || *arg == '=' ||
      !a32_number(arg, &mask) || s->lines[s->index].close || s->lines[s->index].write) {
    return 0;
  }
  if (!strcmp(op, "vand")) {
    if (w == 16 && mask > 65535 && mask < 0xffff8000u) {
      return 0;
    }
    mask = ~mask & (w == 16 ? 65535u : 0xffffffffu);
  }
  for (int shift = 0; shift < w; shift += 8) {
    if (mask & ~(255u << shift)) {
      continue;
    }
    if (!a32_vread(s, d, "A", w)) {
      return 0;
    }
    A32_OUT("for(vi=0;vi<%d;vi++)R[vi]=A[vi]%s%uu;", d.size / w,
            !strcmp(op, "vorr") ? "|" : "&~", mask);
    return a32_vwrite(s, d, w);
  }
  return 0;
}

/* VEXT indexes a concatenation of two equal-size inputs. The assembler
 * expresses the offset in elements, including for a byte-wise rotation. */
static int a32_extract(a32_state *s, const char *type, char **a, int count) {
  if (count != 4 || !a32_in("8 16 32 64", type)) {
    return 0;
  }
  a32_vec d = a32_vreg(a[0]), left = a32_vreg(a[1]), right = a32_vreg(a[2]);
  unsigned offset;
  int w = atoi(type), lanes = d.size / w;
  if (d.size < 64 || left.size != d.size || right.size != d.size || *a[3] != '#' ||
      !a32_number(a[3], &offset) || offset >= (unsigned)lanes ||
      !a32_vread(s, left, "A", w) || !a32_vread(s, right, "B", w)) {
    return 0;
  }
  A32_OUT("for(vi=0;vi<%d;++vi){va=vi+%u;R[vi]=va<%d?A[va]:B[va-%d];}", lanes, offset,
          lanes, lanes);
  return a32_vwrite(s, d, w);
}

/* VTBL zeroes missing bytes. VTBX preserves them from the old destination.
 * The table can overlap either the index vector or the result. */
static int a32_table(a32_state *s, const char *op, char *p) {
  if (tolower((unsigned char)*p) != 'd') {
    return 0;
  }
  a32_vec d = {a32_structure_reg(&p, 1), 64, 0};
  if (d.base < 0 || !a32_take(&p, ',')) {
    return 0;
  }
  a32_structure_list list = {0};
  if (*p == '{') {
    if (!a32_structure_regs(&p, &list, 8) || list.lane != -1) {
      return 0;
    }
    for (int i = 1; i < list.count; i++) {
      if (list.reg[i] != list.reg[0] + i) {
        return 0;
      }
    }
  } else {
    /* A bare Q operand names only its low D register in Clang's assembler.
     * The braced list above expands Q operands to both D registers. */
    list.reg[0] = a32_structure_reg(&p, 1);
    list.count = 1;
    if (list.reg[0] < 0 || !a32_take(&p, ',')) {
      return 0;
    }
  }
  /* An unbraced Q index likewise selects the low D register. */
  a32_vec index = {a32_structure_reg(&p, 1), 64, 0};
  if (index.base < 0 || *p || !a32_vread(s, index, "B", 8) ||
      !a32_vread(s, d, "D", 8)) {
    return 0;
  }
  A32_OUT("read_lanes(A,%d,8,%d);for(vi=0;vi<8;++vi)R[vi]=B[vi]<%d?A[B[vi]]:%s;",
          list.reg[0], list.count * 64, list.count * 8,
          !strcmp(op, "vtbx") ? "D[vi]" : "0");
  return a32_vwrite(s, d, 8);
}

/* Keep the sum unsigned even for signed lanes. Signed overflow changes
 * the left sign when the operand signs agree (add) or differ (subtract). */
static int a32_saturating_addsub(a32_state *s, int sub, char **a, int count, char kind,
                                 int w) {
  a32_vec d = a32_vreg(a[0]), left = count == 2 ? d : a32_vreg(a[1]),
          right = a32_vreg(a[count - 1]);
  if ((kind != 's' && kind != 'u') || d.size < 64 || left.size != d.size ||
      right.size != d.size || s->lines[s->index].close || s->lines[s->index].write ||
      !a32_vread(s, left, "A", w) || !a32_vread(s, right, "B", w)) {
    return 0;
  }
  A32_OUT("for(vi=0;vi<%d;vi++){Word top=1ULL<<%d,mask=top+(top-1);"
          "va=A[vi];vb=B[vi];R[vi]=(va%svb)&mask;",
          d.size / w, w - 1, sub ? "-" : "+");
  if (kind == 's') {
    A32_OUT("if((va^R[vi])&%s(va^vb)&top){R[vi]=(va&top)?top:top-1;fpscr|=134217728;}",
            sub ? "" : "~");
  } else {
    A32_OUT("if(%s){R[vi]=%s;fpscr|=134217728;}", sub ? "va<vb" : "R[vi]<va",
            sub ? "0" : "mask");
  }
  A32_OUT("}");
  return a32_vwrite(s, d, w);
}

/* Unified syntax permits a bare shift amount. Exclude the literal-pool
 * syntax also understood by the general ARM number parser. */
static int a32_neon_shift_amount(const char *p, unsigned max, unsigned *shift) {
  return *p != '=' && a32_number(p, shift) && *shift && *shift <= max;
}

/* Narrow Q to D. Round after shifting so a carry out of a full-width source
 * survives until saturation. QC remains set until explicitly cleared. */
static int a32_narrow(a32_state *s, const char *op, char **a, int count, char kind,
                      int w) {
  int move = a32_in("vmovn vqmovn vqmovun", op);
  int saturate = op[1] == 'q';
  /* Non-saturating narrowing discards the upper bits for both signednesses. */
  if (!saturate && (kind == 's' || kind == 'u')) {
    kind = 'i';
  }
  int to_unsigned = a32_in("vqmovun vqshrun vqrshrun", op);
  int round = a32_in("vrshrn vqrshrn vqrshrun", op);
  unsigned shift = 0;
  a32_vec d = a32_vreg(a[0]), src = a32_vreg(a[1]);
  if (w < 16 || d.size != 64 || src.size != 128 || count != (move ? 2 : 3) ||
      (saturate ? (kind != 's' && kind != 'u') : kind != 'i') ||
      (to_unsigned && kind != 's') ||
      (!move && !a32_neon_shift_amount(a[2], w / 2, &shift)) ||
      !a32_vread(s, src, "A", w)) {
    return 0;
  }
  A32_OUT("for(vi=0;vi<%d;++vi){va=A[vi];", 128 / w);
  if (kind == 's') {
    A32_OUT("vs=(long long)(va<<%d)>>%d;vs>>=%u;", 64 - w, 64 - w, shift);
  } else {
    A32_OUT("va>>=%u;", shift);
  }
  const char *value = kind == 's' ? "vs" : "va";
  if (round) {
    A32_OUT("%s+=(long long)((A[vi]>>%u)&1);", value, shift - 1);
  }
  if (saturate) {
    long long lo = kind == 's' && !to_unsigned ? -(1LL << (w / 2 - 1)) : 0;
    long long hi = (1LL << (w / 2)) + lo - 1;
    if (kind == 's') {
      A32_OUT("if(vs<%lldLL){vs=%lldLL;fpscr|=134217728;}", lo, lo);
    }
    A32_OUT("if(%s>%lldLL){%s=%lldLL;fpscr|=134217728;}", value, hi, value, hi);
  }
  A32_OUT("R[vi]=%s;}", value);
  return a32_vwrite(s, d, w / 2);
}

/* The indexed encoding spends one or two register bits on the lane number.
 * Snapshot the scalar before broadcasting, including when it aliases Vd. */
static int a32_multiplier(a32_state *s, char **a, int count, int w, int size) {
  a32_vec src = a32_vreg(a[2]);
  a32_line *line = s->lines + s->index;
  if (count == 3) {
    return !line->close && !line->write && src.size == size &&
           a32_vread(s, src, "B", w);
  }
  unsigned lane;
  if (count != 4 || line->close != 4 || line->write || src.size != 64 ||
      (w != 16 && w != 32) || src.base >= w / 2 || !isdigit((unsigned char)*a[3]) ||
      !a32_number(a[3], &lane) || lane >= 64u / w || !a32_vread(s, src, "B", w)) {
    return 0;
  }
  return a32_emit(s, "vb=B[%u];for(vi=0;vi<%d;vi++)B[vi]=vb;", lane, size / w);
}

/* Doubling can overflow only for MIN * MIN. Saturate the product before
 * adding or subtracting it. Word arithmetic keeps 64-bit overflow defined. */
static int a32_doubling(a32_state *s, const char *op, char **a, int count, int w) {
  int high = a32_in("vqdmulh vqrdmulh", op);
  int acc = a32_in("vqdmlal vqdmlsl", op), sub = !strcmp(op, "vqdmlsl");
  a32_vec d = a32_vreg(a[0]), left = a32_vreg(a[1]);
  if (count < 3 || (w != 16 && w != 32) || d.size < 64 ||
      (high ? left.size != d.size : d.size != 128 || left.size != 64) ||
      !a32_vread(s, left, "A", w) || !a32_multiplier(s, a, count, w, left.size) ||
      (acc && !a32_vread(s, d, "D", 2 * w))) {
    return 0;
  }
  A32_OUT("k=1ULL<<%d;for(vi=0;vi<%d;vi++){", 2 * w - 1, left.size / w);
  A32_OUT("va=(A[vi]^(1ULL<<%d))-(1ULL<<%d);vb=(B[vi]^(1ULL<<%d))-(1ULL<<%d);", w - 1,
          w - 1, w - 1, w - 1);
  A32_OUT("t=va*vb*2;if(t==k){t=k-1;fpscr|=134217728;}");
  if (!strcmp(op, "vqrdmulh")) {
    A32_OUT("else t+=1ULL<<%d;", w - 1);
  }
  if (acc) {
    A32_OUT("x=D[vi];y=x%st;if((%s(x^t)&(x^y)&k)){y=(x&k)?k:k-1;fpscr|=134217728;}t=y;",
            sub ? "-" : "+", sub ? "" : "~");
  }
  A32_OUT("R[vi]=t>>%d;}", high ? w : 0);
  return a32_vwrite(s, d, high ? w : 2 * w);
}

/* Sign-extend before shifting. At the full source width signed and unsigned
 * lanes produce the same bits, so the encoding also accepts .iN. */
static int a32_shift_long(a32_state *s, char **a, int count, char kind, int w) {
  a32_vec d = a32_vreg(a[0]), src = a32_vreg(a[1]);
  unsigned shift;
  if (count != 3 || d.size != 128 || src.size != 64 || w > 32 ||
      s->lines[s->index].close || s->lines[s->index].write ||
      !a32_neon_shift_amount(a[2], w, &shift) ||
      !(kind == 's' || kind == 'u' || (kind == 'i' && shift == (unsigned)w)) ||
      !a32_vread(s, src, "A", w)) {
    return 0;
  }
  unsigned bias = kind == 's' ? 1u << (w - 1) : 0;
  A32_OUT("for(vi=0;vi<%d;vi++)R[vi]=((A[vi]^%uu)-%uu)<<%u;", 64 / w, bias, bias,
          shift);
  return a32_vwrite(s, d, 2 * w);
}

/* VPADDL and VPADAL pair adjacent lanes within one D or Q register. The
 * non-widening forms instead concatenate the reductions of two D inputs. */
static int a32_pairwise(a32_state *s, const char *op, char **a, int count, char kind,
                        int w) {
  a32_vec d = a32_vreg(a[0]), src = a32_vreg(a[1]);
  int acc = !strcmp(op, "vpadal"), wide = acc || !strcmp(op, "vpaddl");
  /* In the two-operand spelling of VPADD/VPMIN/VPMAX, Vd is also Vn. */
  if (!wide && count == 2) {
    src = d;
  }
  if ((wide && count != 2) || w > 32 || d.size < 64 || d.size != src.size ||
      !(kind == 's' || kind == 'u' || (kind == 'i' && !strcmp(op, "vpadd"))) ||
      !a32_vread(s, src, "A", w)) {
    return 0;
  }
  unsigned bias = kind == 's' ? 1u << (w - 1) : 0;
  if (wide) {
    if (acc && !a32_vread(s, d, "D", 2 * w)) {
      return 0;
    }
    A32_OUT("for(vi=0;vi<%d;vi++){va=(A[2*vi]^%uu)-%uu;vb=(A[2*vi+1]^%uu)-%uu;"
            "R[vi]=%sva+vb;}",
            d.size / (2 * w), bias, bias, bias, bias, acc ? "D[vi]+" : "");
    return a32_vwrite(s, d, 2 * w);
  }
  a32_vec right = a32_vreg(a[count - 1]);
  if (d.size != 64 || right.size != 64 || !a32_vread(s, right, "B", w)) {
    return 0;
  }
  int pairs = 32 / w;
  for (int i = 0; i < 2; i++) {
    const char *buf = i ? "B" : "A";
    A32_OUT("for(vi=0;vi<%d;vi++){va=%s[2*vi];vb=%s[2*vi+1];", pairs, buf, buf);
    if (!strcmp(op, "vpadd")) {
      A32_OUT("R[vi+%d]=va+vb;}", i * pairs);
    } else {
      A32_OUT("R[vi+%d]=(va^%uu)%s(vb^%uu)?va:vb;}", i * pairs, bias,
              !strcmp(op, "vpmax") ? ">" : "<", bias);
    }
  }
  return a32_vwrite(s, d, w);
}

/* Count within a lane, excluding the sign bit itself for VCLS. Saturating
 * negation and absolute value share the same single exceptional input. */
static int a32_neon_unary(a32_state *s, const char *op, const char *type, a32_vec d,
                          a32_vec b, int w) {
  int population = !strcmp(op, "vcnt"), zeros = !strcmp(op, "vclz");
  if (d.size < 64 || b.size != d.size || w > 32 ||
      !(population ? !strcmp(type, "8")
        : zeros    ? a32_in("i8 i16 i32", type)
                   : *type == 's') ||
      !a32_vread(s, b, "A", w)) {
    return 0;
  }
  A32_OUT("for(vi=0;vi<%d;vi++){va=A[vi];", d.size / w);
  if (population) {
    A32_OUT("vb=0;while(va){va&=va-1;vb++;}R[vi]=vb;");
  } else if (zeros || !strcmp(op, "vcls")) {
    if (!zeros) {
      A32_OUT("if(va>>%d)va=~va;", w - 1);
    }
    A32_OUT("vb=0;for(k=%d;k>0;k--){if((va>>(k-1))&1)break;vb++;}R[vi]=vb;",
            w - !zeros);
  } else {
    A32_OUT("vb=1ULL<<%d;if(va==vb){fpscr|=134217728;R[vi]=vb-1;}else R[vi]=%s;", w - 1,
            !strcmp(op, "vqabs") ? "va<vb?va:0ULL-va" : "0ULL-va");
  }
  A32_OUT("}");
  return a32_vwrite(s, d, w);
}

/* Shift by k positive places to the right. For signed lanes clamp the
 * effective count at the sign bit. A rounded shift beyond the lane is zero. */
static int a32_right_lane(a32_state *s, int w, int sign, int round) {
  if (sign) {
    A32_OUT("vb=(long long)(va<<%d)>>(k>=%d?63:%d+k);", 64 - w, w, 64 - w);
  } else {
    A32_OUT("vb=k>=%d?0:va>>k;", w);
  }
  if (round) {
    A32_OUT("if(k<=%d)vb+=(va>>(k-1))&1;else vb=0;", w);
  }
  return 1;
}

/* VSHL and its saturating variants interpret only the low signed byte
 * of each count. As in A64, check magnitudes before shifting so INT64_MIN
 * and shifts larger than the lane never require signed overflow. */
static int a32_neon_shift(a32_state *s, const char *op, char **a, int count, char kind,
                          int w) {
  a32_vec d = a32_vreg(a[0]), b = count == 2 ? d : a32_vreg(a[1]);
  const char *operand = a[count - 1];
  int imm = *operand == '#', sat = op[1] == 'q', round = strchr(op, 'r') != NULL;
  int convert = !strcmp(op, "vqshlu");
  unsigned amount = 0;
  if (d.size < 64 || d.size != b.size ||
      (kind != 's' && kind != 'u' && !(imm && !sat && kind == 'i')) ||
      (convert && (kind != 's' || !imm)) || !a32_vread(s, b, "A", w)) {
    return 0;
  }
  if (imm) {
    if (round || !a32_number(operand, &amount) || amount >= (unsigned)w) {
      return 0;
    }
  } else {
    a32_vec shifts = a32_vreg(operand);
    if (shifts.size != d.size || !a32_vread(s, shifts, "B", w)) {
      return 0;
    }
  }
  A32_OUT("for(vi=0;vi<%d;vi++){va=A[vi];", d.size / w);
  if (imm) {
    A32_OUT("k=%u;", amount);
  } else {
    A32_OUT("k=B[vi]&255;if(k>=128){k=256-k;");
    if (!a32_right_lane(s, w, kind == 's', round)) {
      return 0;
    }
    A32_OUT("}else{");
  }
  if (sat) {
    A32_OUT("Word top=1ULL<<%d,mask=top+(top-1);", w - 1);
    if (convert) {
      A32_OUT("if(va&top){va=0;fpscr|=134217728;}");
    }
    if (kind == 's' && !convert) {
      A32_OUT("Word limit=(va&top)?top:top-1,mag=(va&top)?(0ULL-va)&mask:va;");
    } else {
      A32_OUT("Word limit=mask,mag=va;");
    }
    A32_OUT("if(!va)vb=0;else "
            "if(k>=%d||mag>(limit>>k)){vb=limit;fpscr|=134217728;}else vb=va<<k;",
            w);
  } else {
    A32_OUT("vb=k>=%d?0:va<<k;", w);
  }
  if (!imm) {
    A32_OUT("}");
  }
  A32_OUT("R[vi]=vb;}");
  return a32_vwrite(s, d, w);
}

/* ARM permits a full-width right shift. Split out the rounding bit so
 * neither a carry out of bit 63 nor a shift by 64 is lost to host rules. */
static int a32_neon_immediate(a32_state *s, const char *op, char **a, int count,
                              char kind, int w) {
  a32_vec d = a32_vreg(a[0]), b = a32_vreg(a[1]);
  int left = !strcmp(op, "vsli"), insert = left || !strcmp(op, "vsri");
  unsigned n;
  if (count != 3 || d.size < 64 || b.size != d.size || s->lines[s->index].close ||
      s->lines[s->index].write ||
      (left ? (*a[2] != '#' || !a32_number(a[2], &n) || n >= (unsigned)w)
            : !a32_neon_shift_amount(a[2], w, &n)) ||
      (insert ? !isdigit((unsigned char)kind) : kind != 's' && kind != 'u') ||
      !a32_vread(s, b, "A", w) || !a32_vread(s, d, "D", w)) {
    return 0;
  }
  A32_OUT("for(vi=0;vi<%d;vi++){va=A[vi];", d.size / w);
  if (left) {
    A32_OUT("R[vi]=(va<<%u)|(D[vi]&((1ULL<<%u)-1));", n, n);
  } else if (insert) {
    if (n == (unsigned)w) {
      A32_OUT("R[vi]=D[vi];");
    } else {
      A32_OUT("R[vi]=(va>>%u)|(D[vi]&(~0ULL<<%u));", n, w - n);
    }
  } else {
    A32_OUT("k=%u;", n);
    if (!a32_right_lane(s, w, kind == 's', op[1] == 'r')) {
      return 0;
    }
    A32_OUT("R[vi]=vb%s;", a32_in("vsra vrsra", op) ? "+D[vi]" : "");
  }
  A32_OUT("}");
  return a32_vwrite(s, d, w);
}

/* Advanced SIMD uses default NaNs, flush-to-zero and nearest-even regardless
 * of scalar FPSCR controls. Merge exceptions without changing those controls. */
static int a32_neon_fp_lane(a32_state *s, const char *op) {
  A32_OUT("a64_fpcr=0x3000000U;a64_fpsr=0;");
  if (a32_in("vmin vmax", op)) {
    int minimum = !strcmp(op, "vmin");
    A32_OUT("va=a64_input(va,32);vb=a64_input(vb,32);"
            "if(a64_nan(va,32)==2||a64_nan(vb,32)==2)a64_fpsr|=1;"
            "if(a64_nan(va,32)||a64_nan(vb,32))R[vi]=0x7fc00000U;"
            "else{vp=real_value(va,32);vq=real_value(vb,32);"
            "R[vi]=vp==vq?(va%s vb):vp%s vq?va:vb;}",
            minimum ? "|" : "&", minimum ? "<" : ">");
  } else if (a32_in("vrecps vrsqrts", op)) {
    /* ARMv7 rounds the product separately. Zero times infinity yields the
     * refinement constant, including when an input flushed to zero. */
    int root = !strcmp(op, "vrsqrts");
    A32_OUT("va=a64_input(va,32);vb=a64_input(vb,32);"
            "if((!(va&0x7fffffffU)&&(vb&0x7fffffffU)==0x7f800000U)||"
            "(!(vb&0x7fffffffU)&&(va&0x7fffffffU)==0x7f800000U))R[vi]=%s;"
            "else{R[vi]=a32_calc(va,vb,0,32,2);"
            "R[vi]=a32_calc(%s,R[vi]^0x80000000U,0,32,1);",
            root ? "0x3fc00000U" : "0x40000000U", root ? "0x40400000U" : "0x40000000U");
    if (root) {
      A32_OUT("R[vi]=a32_calc(R[vi],0x3f000000U,0,32,2);");
    }
    A32_OUT("}");
  } else if (a32_in("vadd vsub vabd", op)) {
    A32_OUT("R[vi]=a32_calc(va,vb%s,0,32,1)%s;",
            !strcmp(op, "vadd") ? "" : "^0x80000000U",
            !strcmp(op, "vabd") ? "&0x7fffffffU" : "");
  } else if (a32_in("vmul vmla vmls", op)) {
    A32_OUT("R[vi]=a32_calc(va,vb,0,32,2);");
    if (strcmp(op, "vmul")) {
      A32_OUT("R[vi]=a32_calc(D[vi],R[vi]%s,0,32,1);",
              !strcmp(op, "vmls") ? "^0x80000000U" : "");
    }
  } else {
    return 0;
  }
  return a32_emit(s, "fpscr|=a64_fpsr;");
}

static int a32_neon_pair_fp(a32_state *s, const char *op, char **a, int count) {
  a32_vec d = a32_vreg(a[0]), b = count == 2 ? d : a32_vreg(a[1]),
          c = a32_vreg(a[count - 1]);
  if (d.size != 64 || b.size != 64 || c.size != 64 || !a32_vread(s, b, "A", 32) ||
      !a32_vread(s, c, "B", 32)) {
    return 0;
  }
  A32_OUT("for(vi=0;vi<2;vi++){va=vi?B[0]:A[0];vb=vi?B[1]:A[1];");
  if (!a32_neon_fp_lane(s, !strcmp(op, "vpadd")   ? "vadd"
                           : !strcmp(op, "vpmin") ? "vmin"
                                                  : "vmax")) {
    return 0;
  }
  A32_OUT("}");
  return a32_vwrite(s, d, 32);
}
