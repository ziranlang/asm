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
static int a32_table(a32_state *s, const char *op, char **a, int count) {
  if (count < 3 || count > 6) {
    return 0;
  }
  a32_vec d = a32_vreg(a[0]), index = a32_vreg(a[count - 1]);
  char *dash = strchr(a[1], '-');
  if (dash) {
    *dash++ = 0;
  }
  a32_vec first = a32_vreg(a[1]);
  if (d.size != 64 || first.size != 64 || index.size != 64) {
    return 0;
  }
  int regs = count - 2;
  if (dash) {
    a32_vec end = a32_vreg(dash);
    regs = end.base - first.base + 1;
    if (count != 3 || end.size != 64 || regs < 1 || regs > 4) {
      return 0;
    }
  } else {
    for (int i = 1; i < regs; ++i) {
      a32_vec next = a32_vreg(a[i + 1]);
      if (next.size != 64 || next.base != first.base + i) {
        return 0;
      }
    }
  }
  if (!a32_vread(s, index, "B", 8) || !a32_vread(s, d, "D", 8)) {
    return 0;
  }
  A32_OUT("read_lanes(A,%d,8,%d);for(vi=0;vi<8;++vi)R[vi]=B[vi]<%d?A[B[vi]]:%s;",
          first.base, regs * 64, regs * 8, !strcmp(op, "vtbx") ? "D[vi]" : "0");
  return a32_vwrite(s, d, 8);
}

/* Narrow Q to D. Round after shifting so a carry out of a full-width source
 * survives until saturation. QC remains set until explicitly cleared. */
static int a32_narrow(a32_state *s, const char *op, char **a, int count, char kind,
                      int w) {
  int move = a32_in("vqmovn vqmovun", op);
  int saturate = op[1] == 'q';
  int to_unsigned = a32_in("vqmovun vqshrun vqrshrun", op);
  int round = a32_in("vrshrn vqrshrn vqrshrun", op);
  unsigned shift = 0;
  a32_vec d = a32_vreg(a[0]), src = a32_vreg(a[1]);
  if (w < 16 || d.size != 64 || src.size != 128 || count != (move ? 2 : 3) ||
      (saturate ? (kind != 's' && kind != 'u') : kind != 'i') ||
      (to_unsigned && kind != 's') ||
      (!move && (*a[2] != '#' || !a32_number(a[2], &shift) || !shift ||
                 shift > (unsigned)w / 2)) ||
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
    return !line->close && src.size == size && a32_vread(s, src, "B", w);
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
  if (count != 3 || d.size != 128 || src.size != 64 || w > 32 || *a[2] != '#' ||
      !a32_number(a[2], &shift) || !shift || shift > (unsigned)w ||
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
