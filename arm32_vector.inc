#include <errno.h>

/* S registers alias halves of D0..15. Q registers alias adjacent D pairs.
 * Snapshot operands with portable_lanes before any write, including VDUP. */
typedef struct {
  int base, size, half;
} a32_vec;

static a32_vec a32_vreg(const char *p) {
  a32_vec bad = {-1, 0, 0};
  if (!*p || !isdigit((unsigned char)p[1])) {
    return bad;
  }
  char *end;
  long r = strtol(p + 1, &end, 10);
  if (*end || r > 31) {
    return bad;
  }
  if (*p == 's') {
    return (a32_vec){r / 2, 32, r % 2};
  }
  if (*p == 'd') {
    return (a32_vec){r, 64, 0};
  }
  if (*p == 'q' && r < 16) {
    return (a32_vec){2 * r, 128, 0};
  }
  return bad;
}

static int a32_vector_init(a32_state *s) {
  return a32_emit(
      s, "unsigned vi;double vp,vq,vt;Word va,vb;long long vs,vu,vr;unsigned rm;");
}

static int a32_vread(a32_state *s, a32_vec reg, const char *buf, int w) {
  if (reg.size < w || (reg.size == 32 && w != 32)) {
    return 0;
  }
  A32_OUT("read_lanes(%s,%d,%d,%d);", buf, reg.base, w, reg.size == 32 ? 64 : reg.size);
  if (reg.half) {
    A32_OUT("%s[0]=%s[1];", buf, buf);
  }
  return 1;
}

static int a32_vwrite(a32_state *s, a32_vec reg, int w) {
  if (reg.size == 32) {
    if (w != 32) {
      return 0;
    }
    A32_OUT("va=R[0];read_lanes(R,%d,32,64);R[%d]=va;write_lanes(%d,32,64);", reg.base,
            reg.half, reg.base);
    return 1;
  }
  return reg.size >= w && a32_emit(s, "write_lanes(%d,%d,%d);", reg.base, w, reg.size);
}

#include "arm32_structure.inc"

/* addr is the lowest address. Check the entire block before the first
 * store and invalidate any overlapping exclusive reservation once. */
static int a32_vtransfer(a32_state *s, int load, a32_vec d, int regs) {
  int w = d.size, bytes = regs * w / 8;
  A32_OUT("if(addr>%du)abort();", 65536 - bytes);
  if (!load && !a32_store_range(s, bytes)) {
    return 0;
  }
  for (int j = 0; j < regs; j++) {
    int bit = d.base * 64 + d.half * 32 + j * w;
    a32_vec cur = {bit / 64, w, (bit % 64) / 32};
    if (load) {
      A32_OUT("R[0]=0;for(vi=0;vi<%d;vi++)R[0]|=(Word)mem[addr++]<<(vi*8);", w / 8);
      if (!a32_vwrite(s, cur, w)) {
        return 0;
      }
    } else {
      if (!a32_vread(s, cur, "A", w)) {
        return 0;
      }
      A32_OUT("for(vi=0;vi<%d;vi++)mem[addr++]=A[0]>>(vi*8);", w / 8);
    }
  }
  return 1;
}

/* Ranges and explicit runs may be combined. Q aliases expand to D pairs. */
static int a32_vmultiple(a32_state *s, const char *op, char *p) {
  int stack = a32_in("vpush vpop", op), load = op[1] == 'l' || !strcmp(op, "vpop");
  int db = a32_in("vpush vstmdb vldmdb", op);
  int base = stack ? 13 : a32_structure_reg(&p, 0);
  int write = stack || a32_take(&p, '!');
  if (base < 0 || base >= 15 || (db && !write) || (!stack && !a32_take(&p, ',')) ||
      !a32_take(&p, '{')) {
    return 0;
  }
  int kind = tolower((unsigned char)*p), first = -1, last = -1, range = 0;
  if (kind != 's' && kind != 'd' && kind != 'q') {
    return 0;
  }
  for (;;) {
    if (tolower((unsigned char)*p) != kind || !isdigit((unsigned char)p[1])) {
      return 0;
    }
    long reg = strtol(p + 1, &p, 10);
    if (reg > (kind == 'q' ? 15 : 31) ||
        (last >= 0 && (range ? reg < last : reg != last + 1))) {
      return 0;
    }
    if (first < 0) {
      first = (int)reg;
    }
    last = (int)reg;
    p = a32_skip(p);
    if (a32_take(&p, '}')) {
      break;
    }
    if (!range && a32_take(&p, '-')) {
      range = 1;
    } else if (a32_take(&p, ',')) {
      range = 0;
    } else {
      return 0;
    }
  }
  int regs = (last - first + 1) * (kind == 'q' ? 2 : 1);
  if (*p || (kind != 's' && regs > 16)) {
    return 0;
  }
  a32_vec d = kind == 's' ? (a32_vec){first / 2, 32, first % 2}
                          : (a32_vec){first * (kind == 'q' ? 2 : 1), 64, 0};
  int bytes = regs * d.size / 8;
  A32_OUT("addr=r%d;", base);
  if (db) {
    A32_OUT("addr-=%d;", bytes);
  }
  if (!a32_vtransfer(s, load, d, regs)) {
    return 0;
  }
  return !write || a32_emit(s, "r%d=addr-%d;", base, db ? bytes : 0);
}

static int a32_vmem(a32_state *s, char *op, char **a, int count) {
  int load = !strcmp(op, "vldr");
  a32_line *line = &s->lines[s->index];
  a32_vec d = a32_vreg(a[0]);
  if (count < 2 || count > 3 || !d.size || d.size > 64) {
    return 0;
  }
  int base = a32_reg(a[1]);
  /* Clang emits VLDR Sn/Dn, .LCPI... for hard-float constants. */
  if (!line->close) {
    unsigned address;
    if (!load || line->write || count != 2 || base >= 0 ||
        !a32_data_address(s, a[1], &address, 0) || (address & 3)) {
      return 0;
    }
    A32_OUT("addr=%uu;", address);
  } else {
    unsigned off = 0;
    if (base < 0 || base >= 15 || (count == 3 && !a32_number(a[2], &off))) {
      return 0;
    }
    A32_OUT("addr=(unsigned)(r%d+%uu);", base, off);
  }
  return a32_vtransfer(s, load, d, 1) &&
         (!line->write || a32_emit(s, "r%d=addr;", base));
}

/* Consecutive S registers may straddle two different D registers. */
static int a32_vmove_pair(a32_state *s, char **a) {
  int to_core = a32_reg(a[0]) >= 0;
  int r = a32_reg(a[to_core ? 0 : 2]), t = a32_reg(a[to_core ? 1 : 3]);
  a32_vec x = a32_vreg(a[to_core ? 2 : 0]), y = a32_vreg(a[to_core ? 3 : 1]);
  if (r < 0 || r >= 15 || t < 0 || t >= 15 || (to_core && r == t) || x.size != 32 ||
      y.size != 32 || 2 * x.base + x.half + 1 != 2 * y.base + y.half) {
    return 0;
  }
  if (to_core) {
    return a32_vread(s, x, "A", 32) && a32_vread(s, y, "B", 32) &&
           a32_emit(s, "r%d=A[0];r%d=B[0];", r, t);
  }
  A32_OUT("R[0]=r%d;", r);
  if (!a32_vwrite(s, x, 32)) {
    return 0;
  }
  A32_OUT("R[0]=r%d;", t);
  return a32_vwrite(s, y, 32);
}

static int a32_vswap(a32_state *s, a32_vec x, a32_vec y) {
  if (x.size != y.size || x.base == y.base || !a32_vread(s, x, "A", 64) ||
      !a32_vread(s, y, "B", 64)) {
    return 0;
  }
  A32_OUT("for(vi=0;vi<%d;vi++)R[vi]=A[vi];", x.size / 64);
  if (!a32_vwrite(s, y, 64)) {
    return 0;
  }
  A32_OUT("for(vi=0;vi<%d;vi++)R[vi]=B[vi];", x.size / 64);
  return a32_vwrite(s, x, 64);
}

/* VMOV.I64 expands each immediate bit to a full byte. Read the original
 * literal without truncating the high word in the core immediate parser. */
static int a32_vmask64(a32_state *s, a32_vec d, const char *p) {
  if (*p == '#') {
    p++;
  }
  char *end;
  errno = 0;
  unsigned long long bits = strtoull(p, &end, 0);
  if (errno == ERANGE || end == p || *end || d.size < 64) {
    return 0;
  }
  for (int i = 0; i < 64; i += 8) {
    unsigned byte = (bits >> i) & 255;
    if (byte != 0 && byte != 255) {
      return 0;
    }
  }
  A32_OUT("R[0]=R[1]=%lluULL;", bits);
  return a32_vwrite(s, d, 64);
}

static int a32_vmove(a32_state *s, char *op, char **a, int count, int w, char kind) {
  int dup = !strcmp(op, "vdup"), inv = !strcmp(op, "vmvn");
  a32_vec d = a32_vreg(a[0]), src = a32_vreg(a[1]);
  int rd = a32_reg(a[0]), rs = a32_reg(a[1]);
  a32_line *line = &s->lines[s->index];
  if (line->write || (line->close && count != 3) ||
      (dup && (!kind || w > 32 || d.size < 64 || (count == 3 && line->close != 3)))) {
    return 0;
  }
  if (count == 2 && w == 64 && kind != 'f' && !src.size && rs < 0) {
    return !inv && (kind == 'i' || kind == 's' || kind == 'u') &&
           a32_vmask64(s, d, a[1]);
  }
  if (count == 3 && !dup && !inv) {
    int rt = a32_reg(a[2]);
    a32_vec last = a32_vreg(a[2]);
    if (!line->close && d.size == 64 && rs >= 0 && rs < 15 && rt >= 0 && rt < 15) {
      A32_OUT("R[0]=r%d;R[1]=r%d;", rs, rt);
      return a32_vwrite(s, d, 32);
    }
    if (!line->close && last.size == 64 && rd >= 0 && rd < 15 && rs >= 0 && rs < 15 &&
        rd != rs) {
      A32_OUT("read_lanes(A,%d,32,64);r%d=A[0];r%d=A[1];", last.base, rd, rs);
      return 1;
    }
    unsigned lane;
    if (w > 32) {
      return 0;
    }
    if (line->close == 3 && (w == 32 || kind == 's' || kind == 'u') && rd >= 0 &&
        rd < 15 && src.size == 64 && a32_number(a[2], &lane) && lane < 64u / w) {
      A32_OUT("read_lanes(A,%d,%d,64);r%d=(unsigned)((%s)(A[%u]<<%d)>>%d);", src.base,
              w, rd, kind == 's' ? "long long" : "Word", lane, 64 - w, 64 - w);
      return 1;
    }
    if (line->close == 2 && d.size == 64 && rt >= 0 && rt < 15 &&
        a32_number(a[1], &lane) && lane < 64u / w) {
      A32_OUT("read_lanes(R,%d,%d,64);R[%u]=r%d;", d.base, w, lane, rt);
      return a32_vwrite(s, d, w);
    }
    return 0;
  }
  if (count != 2 && !dup) {
    return 0;
  }
  if (!dup && !inv && rd >= 0 && rd < 15 && src.size == 32) {
    return a32_vread(s, src, "A", 32) && a32_emit(s, "r%d=A[0];", rd);
  }
  if (!d.size) {
    return 0;
  }
  if (rs >= 0 && rs < 15 && !inv && count == 2) {
    if (!dup && d.size != 32) {
      return 0;
    }
    A32_OUT("va=r%d;", rs);
  } else if (src.size) {
    if (dup) {
      unsigned lane;
      if (count != 3 || src.size != 64 || !a32_number(a[2], &lane) || lane >= 64u / w) {
        return 0;
      }
      A32_OUT("read_lanes(A,%d,%d,64);va=A[%u];", src.base, w, lane);
    } else {
      if (src.size != d.size || !a32_vread(s, src, "A", w)) {
        return 0;
      }
      A32_OUT("for(vi=0;vi<%d;vi++)R[vi]=%sA[vi];", d.size / w, inv ? "~" : "");
      return a32_vwrite(s, d, w);
    }
  } else if (!dup && *a[1] == '#') {
    if (kind == 'f') {
      char *end;
      double f = strtod(a[1] + 1, &end);
      if (*end || end == a[1] + 1 || !(f >= -31 && f <= 31)) {
        return 0;
      }
      A32_OUT("va=real_bits(%.17g,%d);", f, w);
    } else {
      unsigned num;
      if (!a32_number(a[1], &num)) {
        return 0;
      }
      A32_OUT("va=%uu;", num);
    }
  } else {
    return 0;
  }
  A32_OUT("for(vi=0;vi<%d;vi++)R[vi]=%sva;", d.size / w, inv ? "~" : "");
  return a32_vwrite(s, d, w);
}

/* Inspect the original quiet bit before widening an S register to double. */
static int a32_nan_flag(a32_state *s, int w, int signaling) {
  int bit = w == 32 ? 22 : 51;
  return a32_emit(s,
                  "if((vp!=vp&&(%d||!(va&(1ULL<<%d))))||"
                  "(vq!=vq&&(%d||!(vb&(1ULL<<%d)))))fpscr|=1;",
                  signaling, bit, signaling, bit);
}

/* Use the shared C99 float packing, adjusting the nearest result by one
 * representable step for directed scalar rounding. NEON always uses nearest. */
static int a32_pack_single(a32_state *s, int scalar) {
  A32_OUT("va=real_bits(vp,32);vq=real_value(va,32);rm=%s;"
          "if(vp==vp&&vp!=vq){fpscr|=16;",
          scalar ? "(fpscr>>22)&3" : "0");
  A32_OUT("if((vp>vq&&(rm==1||(rm==3&&vp<0)))||"
          "(vp<vq&&(rm==2||(rm==3&&vp>0)))){"
          "if((vp>vq)==(vp>0))va++;else va--;}"
          "if((va&2147483647u)==2139095040u||fabs(vp)>=0x1p128)fpscr|=4;"
          "if(fabs(vp)<0x1p-126)fpscr|=8;}R[vi]=va;");
  return 1;
}

#include "arm32_vfp.inc"
#include "arm32_half.inc"

/* AArch32 explicit rounding modes share the VFP and SIMD converters.
 * R and X follow the control register, while only X reports inexact. */
static const char *a32_round_expr(char mode) {
  switch (mode) {
  case 'a':
    return "round(vp)";
  case 'n':
    return "rint(vp)";
  case 'p':
    return "ceil(vp)";
  case 'm':
    return "floor(vp)";
  case 'r':
  case 'x':
    return "a64_integral(vp)";
  default:
    return "trunc(vp)";
  }
}

static int a32_round_integral(a32_state *s, a32_vec d, a32_vec src, const char *type,
                              char mode) {
  int half = a32_in("f16 f16.f16", type);
  int w = half                          ? 16
          : a32_in("f32 f32.f32", type) ? 32
          : a32_in("f64 f64.f64", type) ? 64
                                        : 0;
  /* Scalar FP16 reads the low half of S and zero-extends the result into S.
   * SIMD uses standard FP controls, retaining FZ16 for half inputs. */
  int scalar = d.size == (half ? 32 : w);
  int lane = scalar ? d.size : w;
  const a32_line *line = &s->lines[s->index];
  if (!w || d.size < w || d.size != src.size || line->close || line->write ||
      (half && !(a32_fpscr_mask(s) & 0x80000u)) ||
      (!scalar && (w == 64 || mode == 'r')) || !a32_vread(s, src, "A", lane)) {
    return 0;
  }
  const char *control = scalar ? "(unsigned)fpscr"
                        : half ? "0x3000000U|(fpscr&0x80000U)"
                               : "0x3000000U";
  A32_OUT("a64_fpcr=%s;a64_fpsr=0;for(vi=0;vi<%d;vi++){"
          "va=a64_input(A[vi],%d);vp=%s(va,%d);vq=%s;"
          "vb=%s(vq,%d);if(vq==0)vb=va&(1ULL<<%d);"
          "R[vi]=a64_result(va,0,0,vb,%d,%d);}fpscr|=a64_fpsr;",
          control, d.size / lane, w, half ? "a64_value" : "real_value", w,
          a32_round_expr(mode), half ? "a64_bits" : "real_bits", w, w - 1, w,
          mode == 'x' ? 7 : 6);
  return a32_vwrite(s, d, lane);
}

static int a32_convert(a32_state *s, a32_vec d, a32_vec src, char *type, char rounding,
                       unsigned scale, int immediate) {
  char *from = strchr(type, '.');
  if (!from) {
    return 0;
  }
  *from++ = 0;
  if (immediate && (d.size == 32 || !strcmp(type, "f64") || !strcmp(from, "f64"))) {
    return a32_fixed(s, d, src, type, from, scale);
  }
  const char *types = "f32 f64 s32 u32";
  if (!a32_in(types, type) || !a32_in(types, from) ||
      (!(*type == 'f' || *from == 'f')) || !strcmp(type, from)) {
    return 0;
  }
  int w = type[1] == '6' ? 64 : 32, sw = from[1] == '6' ? 64 : 32;
  if ((immediate && (!scale || w != 32 || sw != 32)) ||
      ((w == 64 || sw == 64) && (d.size != w || src.size != sw))) {
    return 0;
  }
  if ((rounding && (*type == 'f' || (rounding == 'r' && d.size != 32))) || !d.size ||
      !src.size || d.size / w != src.size / sw || !a32_vread(s, src, "A", sw)) {
    return 0;
  }
  if (*from == 'f' && d.size != w) {
    A32_OUT("a64_fpcr=0x3000000U;a64_fpsr=0;for(vi=0;vi<%d;vi++)"
            "A[vi]=a64_input(A[vi],32);fpscr|=a64_fpsr;",
            d.size / w);
  }
  if (*from == 'f' && d.size == w) {
    A32_OUT("a64_fpcr=(unsigned)fpscr;a64_fpsr=0;");
    if (*type == 'f') {
      A32_OUT("R[0]=a64_precision(A[0],%d);fpscr|=a64_fpsr;", sw);
      return a32_vwrite(s, d, w);
    }
    A32_OUT("A[0]=a64_input(A[0],%d);fpscr|=a64_fpsr;", sw);
  }
  A32_OUT("for(vi=0;vi<%d;vi++){", d.size / w);
  if (*from == 'f') {
    A32_OUT("vp=real_value(A[vi],%d);", sw);
  } else {
    A32_OUT("vp=(double)(%s)A[vi];", *from == 's' ? "int" : "unsigned");
  }
  if (scale) {
    A32_OUT("vp=vp%s%llu.0;", *from == 'f' ? "*" : "/", 1ULL << scale);
  }
  if (*type == 'f') {
    if (w == 32) {
      if (!a32_pack_single(s, d.size == w)) {
        return 0;
      }
    } else {
      A32_OUT("R[vi]=real_bits(vp,64);");
    }
  } else {
    int sign = *type == 's';
    A32_OUT("vq=%s;", a32_round_expr(rounding));
    A32_OUT("if(vp!=vp){fpscr|=1;R[vi]=0;}"
            "else if(vq<%s){fpscr|=1;R[vi]=%s;}"
            "else if(vq>%s){fpscr|=1;R[vi]=%s;}"
            "else{if(vq!=vp)fpscr|=16;R[vi]=(unsigned)(long long)vq;}",
            sign ? "-2147483648.0" : "0.0", sign ? "2147483648u" : "0",
            sign ? "2147483647.0" : "4294967295.0",
            sign ? "2147483647u" : "4294967295u");
  }
  A32_OUT("}");
  return a32_vwrite(s, d, w);
}

#include "arm32_neon.inc"

/* Long operations widen each input before arithmetic. Word arithmetic keeps
 * even a full unsigned 32 by 32 product and wrapping accumulates defined. */
static int a32_long_op(a32_state *s, const char *op, char **a, int count, char kind,
                       int w) {
  a32_vec d = a32_vreg(a[0]), b = a32_vreg(a[1]);
  int move = !strcmp(op, "vmovl"), accumulate = a32_in("vmlal vmlsl vabal", op);
  int wide = a32_in("vaddw vsubw", op);
  if ((kind != 's' && kind != 'u') || w > 32 ||
      (count != 3 - move && !(count == 4 && a32_in("vmull vmlal vmlsl", op))) ||
      d.size != 128 || b.size != (wide ? 128 : 64) ||
      !a32_vread(s, b, "A", wide ? 2 * w : w)) {
    return 0;
  }
  if (!move && !a32_multiplier(s, a, count, w, 64)) {
    return 0;
  }
  if (accumulate && !a32_vread(s, d, "D", 2 * w)) {
    return 0;
  }
  A32_OUT("for(vi=0;vi<%d;vi++){va=A[vi];vb=%s;", 64 / w, move ? "0" : "B[vi]");
  if (kind == 's') {
    if (!wide) {
      A32_OUT("va=(long long)(va<<%d)>>%d;", 64 - w, 64 - w);
    }
    A32_OUT("vb=(long long)(vb<<%d)>>%d;", 64 - w, 64 - w);
  }
  if (a32_in("vabdl vabal", op)) {
    A32_OUT("t=(long long)va>(long long)vb?va-vb:vb-va;R[vi]=%st;}",
            accumulate ? "D[vi]+" : "");
    return a32_vwrite(s, d, 2 * w);
  }
  const char *expr = move                        ? "va"
                     : a32_in("vaddl vaddw", op) ? "va+vb"
                     : a32_in("vsubl vsubw", op) ? "va-vb"
                     : !strcmp(op, "vmlal")      ? "D[vi]+va*vb"
                     : !strcmp(op, "vmlsl")      ? "D[vi]-va*vb"
                                                 : "va*vb";
  A32_OUT("R[vi]=%s;}", expr);
  return a32_vwrite(s, d, 2 * w);
}

/* Each permutation has two destinations. Both halves use the same snapshots. */
static int a32_permute(a32_state *s, const char *op, a32_vec d, a32_vec b, int w) {
  if (d.size < 64 || d.size != b.size || d.base == b.base || w > 32 ||
      !a32_vread(s, d, "A", w) || !a32_vread(s, b, "B", w)) {
    return 0;
  }
  int lanes = d.size / w;
  for (int half = 0; half < 2; half++) {
    A32_OUT("for(vi=0;vi<%d;vi++){", lanes);
    if (!strcmp(op, "vzip")) {
      A32_OUT("va=(vi>>1)+%d;R[vi]=(vi&1)?B[va]:A[va];", half * lanes / 2);
    } else if (!strcmp(op, "vuzp")) {
      A32_OUT("va=2*vi+%d;R[vi]=va<%d?A[va]:B[va-%d];", half, lanes, lanes);
    } else {
      A32_OUT("va=(vi&~1u)+%d;R[vi]=(vi&1)?B[va]:A[va];", half);
    }
    A32_OUT("}");
    if (!a32_vwrite(s, half ? b : d, w)) {
      return 0;
    }
  }
  return 1;
}

/* Only VFMA and VFMS have packed forms. NEON always rounds to nearest. */
static int a32_fused(a32_state *s, const char *op, char **a, int w) {
  a32_vec d = a32_vreg(a[0]), b = a32_vreg(a[1]), c = a32_vreg(a[2]);
  if (w != 32 || d.size < 64 || b.size != d.size || c.size != d.size ||
      !a32_vread(s, d, "D", w) || !a32_vread(s, b, "A", w) ||
      !a32_vread(s, c, "B", w)) {
    return 0;
  }
  A32_OUT("a64_fpcr=0x3000000U;a64_fpsr=0;for(vi=0;vi<%d;vi++){"
          "R[vi]=a32_calc(A[vi]%s,B[vi],D[vi],32,5);}fpscr|=a64_fpsr;",
          d.size / w, !strcmp(op, "vfms") ? "^2147483648u" : "");
  return a32_vwrite(s, d, w);
}

static int a32_vecop(a32_state *s, char *op, char *type, char **a, int count) {
  if (!count) {
    return 0;
  }
  if (a32_in("vld1 vld2 vld3 vld4 vst1 vst2 vst3 vst4", op)) {
    return count == 1 && a32_structure(s, op, type, a[0]);
  }
  if (a32_in("vldm vstm vldmia vstmia vldmdb vstmdb vpush vpop", op)) {
    return count == 1 && (!*type || a32_in("32 64", type)) &&
           a32_vmultiple(s, op, a[0]);
  }
  if (a32_in("vldr vstr", op)) {
    return a32_vmem(s, op, a, count);
  }
  if (!strcmp(op, "vext")) {
    return a32_extract(s, type, a, count);
  }
  if (a32_in("vtbl vtbx", op)) {
    return count == 1 && a32_in("8 i8 u8 s8 p8", type) && a32_table(s, op, a[0]);
  }
  /* Permutations and lane copies operate on bits regardless of element type. */
  if (a32_in("vzip vuzp vtrn vswp vdup", op) ||
      (!strcmp(op, "vmov") && count == 3 && s->lines[s->index].close == 2)) {
    if (a32_in("s8 u8 i8 p8 s16 u16 i16 p16 s32 u32 i32 f32 s64 u64 i64 f64", type)) {
      type++;
    }
    if (a32_in("vzip vuzp vtrn", op) &&
        (s->lines[s->index].close || s->lines[s->index].write)) {
      return 0;
    }
  }
  if (!strcmp(op, "vswp") || (!strcmp(op, "vmov") && count == 4)) {
    if (s->lines[s->index].close || s->lines[s->index].write) {
      return 0;
    }
    if (!strcmp(op, "vmov")) {
      return !*type && a32_vmove_pair(s, a);
    }
    return count == 2 && (!*type || a32_in("8 16 32 64", type)) &&
           a32_vswap(s, a32_vreg(a[0]), a32_vreg(a[1]));
  }
  int indexed = count == 4 && a32_in("vmul vmla vmls", op);
  int doubling = a32_in("vqdmull vqdmlal vqdmlsl vqdmulh vqrdmulh", op);
  if (count < 2 || count > 4 ||
      (count == 4 && !indexed && !doubling && !a32_in("vmull vmlal vmlsl", op))) {
    return 0;
  }
  if (a32_in("vmsr vmrs", op)) {
    return count == 2 && !*type && a32_fpscr_transfer(s, !strcmp(op, "vmsr"), a);
  }
  a32_vec d = a32_vreg(a[0]), b = a32_vreg(a[1]);
  if (a32_in("vcvtb vcvtt", op) ||
      (!strcmp(op, "vcvt") && a32_in("f16.f32 f32.f16", type))) {
    return count == 2 && a32_half(s, op, type, d, b);
  }
  if (a32_in("vrinta vrintn vrintp vrintm vrintz vrintr vrintx", op)) {
    return count == 2 && a32_round_integral(s, d, b, type, op[5]);
  }
  if (a32_in("vcvt vcvtr vcvta vcvtn vcvtp vcvtm", op)) {
    unsigned scale = 0;
    if (count == 3 &&
        (op[4] || a[2][0] != '#' || !a32_number(a[2], &scale) || scale > 32)) {
      return 0;
    }
    if (a32_in("f16.s16 f16.u16 s16.f16 u16.f16", type)) {
      if ((count == 3 && (!scale || scale > 16)) || op[4] == 'r' ||
          (op[4] && *type == 'f')) {
        return 0;
      }
      return a32_half_integer(s, d, b, type, a32_round_expr(op[4]), scale);
    }
    return a32_convert(s, d, b, type, op[4], scale, count == 3);
  }
  if (!strcmp(op, "vmull") && !strcmp(type, "p8")) {
    if (count != 3 || d.size != 128 || b.size != 64 || !a32_vread(s, b, "A", 8) ||
        !a32_multiplier(s, a, count, 8, 64)) {
      return 0;
    }
    /* Polynomial bytes accumulate partial products without carries. */
    A32_OUT("for(vi=0;vi<8;vi++){t=0;for(k=0;k<8;k++)if((B[vi]>>k)&1)t^=A[vi]<<k;R[vi]="
            "t;}");
    return a32_vwrite(s, d, 16);
  }
  char kind = *type;
  int fp = kind == 'f';
  if (*type &&
      !a32_in("8 16 32 64 i8 i16 i32 i64 s8 s16 s32 s64 u8 u16 u32 u64 f32 f64",
              type)) {
    return 0;
  }
  int w = *type ? atoi(type + !!isalpha((unsigned char)*type)) : 32;
  if (count == 2 && !b.size && a32_in("vand vbic vorr", op)) {
    return a32_neon_mask(s, op, type, d, a[1], w);
  }
  char *alias[3];
  int fp_alias =
      fp && (!a32_in("vclt vcle", op) || *a[1] == '#') &&
      a32_in("vadd vsub vmul vdiv vabd vmax vmin vceq vcgt vcge vclt vcle vacgt vacge "
             "vaclt vacle vrecps vrsqrts",
             op);
  /* In-place integer operations use the old destination as their first
   * input. Expand before snapshotting so aliasing is identical to Vd,Vd,Vm. */
  int integer_alias = d.size >= 64 && (kind == 'i' || kind == 's' || kind == 'u') &&
                      (a32_in("vadd vsub", op) || (w <= 32 && !strcmp(op, "vmul")));
  if (count == 2 &&
      (fp_alias || integer_alias ||
       a32_in("vaddw vsubw vqdmulh vqrdmulh vshr vrshr vsra vrsra", op))) {
    if (s->lines[s->index].close || s->lines[s->index].write) {
      return 0;
    }
    alias[0] = alias[1] = a[0];
    alias[2] = a[1];
    a = alias;
    b = d;
    count = 3;
  }
  if (a32_in("vrecpe vrsqrte", op)) {
    if (count != 2 || !a32_in("u32 f32", type) || d.size < 64 || d.size != b.size ||
        !a32_vread(s, b, "A", 32)) {
      return 0;
    }
    A32_OUT("a64_fpcr=0x3000000U;a64_fpsr=0;for(vi=0;vi<%d;vi++)"
            "R[vi]=a64_estimate(A[vi],32,%d,%d);fpscr|=a64_fpsr;",
            d.size / 32, !strcmp(op, "vrsqrte"), !fp);
    return a32_vwrite(s, d, 32);
  }
  if (fp && a32_in("vpadd vpmin vpmax", op)) {
    return w == 32 && a32_neon_pair_fp(s, op, a, count);
  }
  if (fp &&
      a32_in(
          "vadd vsub vmul vnmul vdiv vsqrt vmla vmls vnmla vnmls vfma vfms vfnma vfnms",
          op)) {
    if (d.size == w) {
      return a32_vfp(s, op, a, count, w);
    }
    if (w != 32 || a32_in("vdiv vsqrt vnmul vnmla vnmls vfnma vfnms", op)) {
      return 0;
    }
  }
  if (a32_in("vqadd vqsub", op)) {
    return a32_saturating_addsub(s, op[2] == 's', a, count, kind, w);
  }
  if (a32_in("vcnt vclz vcls vqabs vqneg", op)) {
    return count == 2 && a32_neon_unary(s, op, type, d, b, w);
  }
  if (a32_in("vshl vrshl vqshl vqrshl vqshlu", op)) {
    return a32_neon_shift(s, op, a, count, kind, w);
  }
  if (a32_in("vsli vsri vshr vrshr vsra vrsra", op)) {
    return a32_neon_immediate(s, op, a, count, kind, w);
  }
  if (!strcmp(op, "vshll")) {
    return a32_shift_long(s, a, count, kind, w);
  }
  if (a32_in("vpaddl vpadal vpadd vpmax vpmin", op)) {
    return a32_pairwise(s, op, a, count, kind, w);
  }
  if (doubling) {
    return kind == 's' && a32_doubling(s, op, a, count, w);
  }
  if (a32_in("vfma vfms", op)) {
    return count == 3 && fp && a32_fused(s, op, a, w);
  }
  if (a32_in("vmovl vaddl vsubl vaddw vsubw vabdl vabal vmull vmlal vmlsl", op)) {
    return a32_long_op(s, op, a, count, kind, w);
  }
  if (a32_in("vaddhn vraddhn vsubhn vrsubhn", op)) {
    if (count != 3 || w < 16 || (kind != 'i' && kind != 's' && kind != 'u') ||
        d.size != 64 || b.size != 128 || !a32_vread(s, b, "A", w)) {
      return 0;
    }
    a32_vec other = a32_vreg(a[2]);
    if (other.size != 128 || !a32_vread(s, other, "B", w)) {
      return 0;
    }
    /* Wrap before extracting the upper half. Neither carry nor borrow
     * saturates, and both Q operands may overlap the D destination. */
    A32_OUT("for(vi=0;vi<%d;vi++)R[vi]=(A[vi]%sB[vi]+%lluULL)>>%d;", 128 / w,
            strstr(op, "add") ? "+" : "-", op[1] == 'r' ? 1ULL << (w / 2 - 1) : 0,
            w / 2);
    return a32_vwrite(s, d, w / 2);
  }
  if (a32_in("vmovn vqmovn vqmovun vshrn vrshrn vqshrn vqrshrn vqshrun vqrshrun", op)) {
    return !s->lines[s->index].close && !s->lines[s->index].write &&
           a32_narrow(s, op, a, count, kind, w);
  }
  if (a32_in("vzip vuzp vtrn", op)) {
    return count == 2 && a32_in("8 16 32", type) && a32_permute(s, op, d, b, w);
  }
  if (!strcmp(op, "vnmul") && (!fp || d.size != w)) {
    return 0;
  }
  if (a32_in("vmov vmvn vdup", op)) {
    return a32_vmove(s, op, a, count, w, kind);
  }
  if (!d.size || d.size < w || (d.size == 32 && w != 32)) {
    return 0;
  }
  if (a32_in("vcmp vcmpe", op) && fp && count == 2 && d.size == w) {
    if (!a32_vread(s, d, "A", w)) {
      return 0;
    }
    if (a32_in("#0 #0.0", a[1])) {
      A32_OUT("B[0]=0;");
    } else if (b.size != w || !a32_vread(s, b, "B", w)) {
      return 0;
    }
    A32_OUT("a64_fpcr=(unsigned)fpscr;a64_fpsr=0;va=a64_input(A[0],%d);"
            "vb=a64_input(B[0],%d);fpscr|=a64_fpsr;"
            "vp=real_value(va,%d);vq=real_value(vb,%d);",
            w, w, w, w);
    return a32_nan_flag(s, w, op[4] != 0) &&
           a32_emit(
               s, "fpscr=(fpscr&268435455u)|((Word)(vp==vq?6:vp<vq?8:vp>vq?2:3)<<28);");
  }
  if (a32_in("vrev16 vrev32 vrev64", op)) {
    int block = atoi(op + 4);
    if (count != 2 || fp || w >= block || d.size < 64 || b.size != d.size ||
        !a32_vread(s, b, "A", w)) {
      return 0;
    }
    A32_OUT("for(vi=0;vi<%d;vi++)R[vi]=A[vi^%d];", d.size / w, block / w - 1);
    return a32_vwrite(s, d, w);
  }
  if (fp && !a32_in("vabs vneg", op) && (w != 32 || d.size < 64)) {
    return 0;
  }
  int compare = a32_in("vceq vcge vcgt vcle vclt vacge vacgt vacle vaclt", op);
  int absolute = compare && op[1] == 'a';
  if (compare && (d.size < 64 || w > 32 || (absolute && !fp))) {
    return 0;
  }
  int unary = a32_in("vneg vabs vsqrt", op);
  if (count != 3 - unary + indexed || d.size != b.size || !a32_vread(s, b, "A", w) ||
      !a32_vread(s, d, "D", w)) {
    return 0;
  }
  if (indexed) {
    if (d.size < 64 || (!a32_in("i16 i32 s16 s32 u16 u32 f32", type)) ||
        !a32_multiplier(s, a, count, w, d.size)) {
      return 0;
    }
  } else if (compare && !absolute && a32_in("#0 #0.0", a[2])) {
    A32_OUT("for(vi=0;vi<%d;vi++)B[vi]=0;", d.size / w);
  } else if (!unary) {
    a32_vec other = a32_vreg(a[2]);
    if (other.size != d.size || !a32_vread(s, other, "B", w)) {
      return 0;
    }
  }

  static const struct {
    const char *name, *integer;
  } ops[] = {{"vadd", "va+vb"},
             {"vsub", "va-vb"},
             {"vmul", "va*vb"},
             {"vmla", "D[vi]+va*vb"},
             {"vmls", "D[vi]-va*vb"},
             {"vneg", "0ULL-va"},
             {"vabs", "vs<0?0ULL-va:va"},
             {"vand", "va&vb"},
             {"vorr", "va|vb"},
             {"veor", "va^vb"},
             {"vbic", "va&~vb"},
             {"vorn", "va|~vb"},
             {"vbsl", "(D[vi]&va)|(~D[vi]&vb)"},
             {"vbit", "(va&vb)|(D[vi]&~vb)"},
             {"vbif", "(va&~vb)|(D[vi]&vb)"},
             {"vmax", "vs>vu?va:vb"},
             {"vmin", "vs<vu?va:vb"},
             {"vceq", "-(va==vb)"},
             {"vcgt", "-(vs>vu)"},
             {"vcge", "-(vs>=vu)"},
             {"vcle", "-(vs<=vu)"},
             {"vclt", "-(vs<vu)"},
             {"vhadd", "(vs+vu)>>1"},
             {"vrhadd", "(vs+vu+1)>>1"},
             {"vhsub", "(vs-vu)>>1"},
             {"vtst", "-((va&vb)!=0)"},
             {"vabd", "vs>vu?va-vb:vb-va"},
             {"vaba", "D[vi]+(vs>vu?va-vb:vb-va)"}};

  const char *expr = NULL;
  for (size_t i = 0; i < sizeof ops / sizeof *ops; i++) {
    if (!strcmp(op, ops[i].name)) {
      expr = ops[i].integer;
    }
  }
  A32_OUT("for(vi=0;vi<%d;vi++){", d.size / w);
  if (compare && fp) {
    A32_OUT(
        "a64_fpcr=0x3000000U;a64_fpsr=0;va=a64_input(A[vi],32);vb=a64_input(B[vi],32);"
        "fpscr|=a64_fpsr;vp=real_value(va,32);vq=real_value(vb,32);");
    if (!a32_nan_flag(s, 32, strcmp(op, "vceq") != 0)) {
      return 0;
    }
    if (absolute) {
      A32_OUT("vp=fabs(vp);vq=fabs(vq);");
    }
    const char *cond = op + strlen(op) - 2;
    A32_OUT("R[vi]=-(vp%s vq);", !strcmp(cond, "eq")   ? "=="
                                 : !strcmp(cond, "ge") ? ">="
                                 : !strcmp(cond, "gt") ? ">"
                                 : !strcmp(cond, "le") ? "<="
                                                       : "<");
  } else if (fp && a32_in("vabs vneg", op)) {
    A32_OUT("R[vi]=A[vi]%s(1ULL<<%d);", !strcmp(op, "vabs") ? "&~" : "^", w - 1);
  } else if (fp) {
    A32_OUT("va=A[vi];vb=B[vi];");
    if (!a32_neon_fp_lane(s, op)) {
      return 0;
    }
  } else if (!expr) {
    return 0;
  } else {
    A32_OUT("va=A[vi];vb=B[vi];");
    if (kind == 's') {
      A32_OUT("vs=(long long)(va<<%d)>>%d;vu=(long long)(vb<<%d)>>%d;", 64 - w, 64 - w,
              64 - w, 64 - w);
    } else {
      A32_OUT("vs=va;vu=vb;");
    }
    if (a32_in("vhadd vhsub vrhadd", op) && (w > 32 || (kind != 's' && kind != 'u'))) {
      return 0;
    }
    A32_OUT("R[vi]=%s;", expr);
  }
  A32_OUT("}");
  return a32_vwrite(s, d, w);
}

static int a32_vector(a32_state *s, char *op, char **a, int count) {
  char *type = strchr(op, '.');
  if (type) {
    *type++ = 0;
  } else {
    type = op + strlen(op);
  }
  size_t len = strlen(op);
  int cc =
      len > 4 && !a32_in("vacge vacgt vacle vaclt vmlal vqdmlal vabal vpadal vnmls", op)
          ? a32_condition(op + len - 2)
          : -1;
  if (s->left && s->it[--s->left] != (cc < 0 ? 14 : cc)) {
    return 0;
  }
  if (cc >= 0) {
    op[len - 2] = 0;
    A32_OUT("if(%s){", a32_cc[cc]);
  }
  if (!a32_vecop(s, op, type, a, count)) {
    return 0;
  }
  if (cc >= 0) {
    A32_OUT("}");
  }
  return 1;
}
