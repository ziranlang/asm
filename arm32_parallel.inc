/* ARMv7 parallel arithmetic. GE stores one bit per byte. Halfword results
 * set both bits together. Halving and saturating forms leave GE and Q alone. */
#define A32_LANES(prefix)                                                              \
  prefix "add8 " prefix "sub8 " prefix "add16 " prefix "sub16 " prefix "asx " prefix   \
         "sax "
#define A32_PARALLEL                                                                   \
  A32_LANES("s")                                                                       \
  A32_LANES("u") A32_LANES("sh") A32_LANES("uh") A32_LANES("q") A32_LANES("uq") "sel"

typedef struct {
  int sign, half, sat, width, cross, sub;
} a32_lanes;

/* Both emitters have already checked membership in A32_PARALLEL. */
static a32_lanes a32_lane_form(const char *op) {
  int half = op[1] == 'h';
  const char *kind = op + 1 + (half || op[1] == 'q');
  return (a32_lanes){op[0] != 'u', half, op[0] == 'q' || op[1] == 'q',
                     strchr(kind, '8') ? 8 : 16, a32_in("asx sax", kind),
                     !strncmp(kind, "sub", 3) || !strcmp(kind, "asx")};
}

static int a32_parallel(a32_state *s, const char *op, char **a, int count) {
  if (count != 3) {
    return 0;
  }
  int d = a32_dsp_reg(s, a[0]), lhs = a32_dsp_reg(s, a[1]), rhs = a32_dsp_reg(s, a[2]);
  if (d < 0 || lhs < 0 || rhs < 0) {
    return 0;
  }
  /* Accumulate before writing Rd, which may also be either source. */
  A32_OUT("h=0;");
  if (!strcmp(op, "sel")) {
    for (int i = 0; i < 4; i++) {
      A32_OUT("if(ge&%u)h|=r%d&%uu;else h|=r%d&%uu;", 1u << i, lhs, 255u << (8 * i),
              rhs, 255u << (8 * i));
    }
    return a32_emit(s, "r%d=h;", d);
  }
  a32_lanes form = a32_lane_form(op);
  int sign = form.sign, half = form.half, sat = form.sat, width = form.width;
  unsigned mask = (1u << width) - 1, bias = sign ? 1u << (width - 1) : 0;
  if (!half && !sat) {
    A32_OUT("ge=0;");
  }
  for (int shift = 0; shift < 32; shift += width) {
    int sub = form.sub ^ (form.cross && shift != 0);
    int other = form.cross ? 16 - shift : shift;
    A32_OUT("x=(((r%d>>%d)&%u)^%u)-%u;y=(((r%d>>%d)&%u)^%u)-%u;t=x%sy;", lhs, shift,
            mask, bias, bias, rhs, other, mask, bias, bias, sub ? "-" : "+");
    if (half) {
      /* The low width bits after shifting include the extra carry/sign bit. */
      A32_OUT("t>>=1;");
    } else if (sat) {
      A32_OUT("if(t+%u>%u)t=(t>>63)?%u:%u;", bias, mask, bias, mask - bias);
    } else {
      /* Test the untruncated sum/difference, including signed overflow. */
      unsigned bits = (width == 8 ? 1u : 3u) << (shift / 8);
      if (sign || sub) {
        A32_OUT("if(!(t>>63))ge|=%u;", bits);
      } else {
        A32_OUT("if(t>%u)ge|=%u;", mask, bits);
      }
    }
    A32_OUT("h|=(t&%u)<<%d;", mask, shift);
  }
  return a32_emit(s, "r%d=h;", d);
}
