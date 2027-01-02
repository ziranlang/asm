/* ARMv7 DSP operations use unsigned 64-bit temporaries. Keep the full product
 * until the add, and never read a source after writing an aliased result. */
#define A32_EXTEND_ADD "uxtab uxtah sxtab sxtah uxtab16 sxtab16 uxtb16 sxtb16"
#define A32_SATURATE "qadd qsub qdadd qdsub ssat usat ssat16 usat16"
#define A32_HALF_MULTIPLY                                                              \
  "smulbb smulbt smultb smultt smlabb smlabt smlatb smlatt smlalbb smlalbt smlaltb "   \
  "smlaltt smulwb smulwt smlawb smlawt"

static int a32_dsp_reg(const a32_state *s, const char *name) {
  int r = a32_reg(name);
  return r == 15 || (s->lines[s->index].thumb && r == 13) ? -1 : r;
}

static int a32_pack_shift(char **a, int count, int top, unsigned *shift) {
  *shift = 0;
  return count == 3 || (count == 5 && !strcmp(a[3], top ? "asr" : "lsl") &&
                        *a[4] != '=' && a32_number(a[4], shift) &&
                        *shift >= (unsigned)top && *shift <= (top ? 32u : 31u));
}

static int a32_pack(a32_state *s, const char *op, char **a, int count) {
  int top = op[3] == 't';
  unsigned shift;
  if (!a32_pack_shift(a, count, top, &shift)) {
    return 0;
  }
  int dst = a32_dsp_reg(s, a[0]), lhs = a32_dsp_reg(s, a[1]),
      rhs = a32_dsp_reg(s, a[2]);
  if (dst < 0 || lhs < 0 || rhs < 0) {
    return 0;
  }
  /* Without an ASR, PKHTB is PKHBT with its source operands exchanged. */
  if (top) {
    return a32_emit(s,
                    "y=(r%d^2147483648u)-2147483648u;"
                    "r%d=(r%d&4294901760u)|((y>>%u)&65535u);",
                    rhs, dst, lhs, shift);
  }
  return a32_emit(s, "r%d=(r%d&65535u)|((r%d<<%u)&4294901760u);", dst, lhs, rhs, shift);
}

#define A32_HIGH_MULTIPLY "smmul smmulr smmla smmlar smmls smmlsr umaal"

static int a32_high_multiply(a32_state *s, const char *op, char **a, int count) {
  int r[4];
  if (count != (op[3] == 'u' ? 3 : 4)) {
    return 0;
  }
  for (int i = 0; i < count; ++i) {
    if ((r[i] = a32_dsp_reg(s, a[i])) < 0) {
      return 0;
    }
  }
  if (*op == 'u') {
    /* UMAAL adds two independent words, including when they alias inputs. */
    return r[0] != r[1] && a32_emit(s, "t=r%d*r%d+r%d+r%d;r%d=t&4294967295u;r%d=t>>32;",
                                    r[2], r[3], r[0], r[1], r[0], r[1]);
  }
  A32_OUT("x=(r%d^2147483648u)-2147483648u;y=(r%d^2147483648u)-2147483648u;t=x*y;",
          r[1], r[2]);
  if (count == 4) {
    A32_OUT("t=(r%d<<32)%ct;", r[3], op[4] == 's' ? '-' : '+');
  }
  if (op[strlen(op) - 1] == 'r') {
    A32_OUT("t+=2147483648u;");
  }
  return a32_emit(s, "r%d=t>>32;", r[0]);
}

/* t is a sign-extended value. Bias the permitted interval to start at zero,
 * so that a single unsigned comparison detects overflow at either end. */
static int a32_clip(a32_state *s, int sign, unsigned bits) {
  unsigned bias = sign ? 1u << (bits - 1) : 0;
  unsigned max = sign ? bias - 1 : (1u << bits) - 1;
  return a32_emit(s, "if(t+%uu>%uu){q=1;t=(t>>63)?0ull-%uu:%uu;}", bias, bias + max,
                  bias, max);
}

/* Validate immediate widths and shift limits before either emitter runs. */
static int a32_sat_fields(char **a, int count, int thumb, unsigned lanes,
                          unsigned sign, unsigned *bits, unsigned *amount) {
  *amount = 0;
  if (*a[1] == '=' || !a32_number(a[1], bits) || *bits < sign ||
      *bits > 32 / lanes - 1 + sign) {
    return 0;
  }
  if (count == 3) {
    return 1;
  }
  int right = !strcmp(a[3], "asr");
  return lanes == 1 && (right || !strcmp(a[3], "lsl")) && *a[4] != '=' &&
         a32_number(a[4], amount) && (!right || *amount) &&
         *amount <= (right && !thumb ? 32u : 31u);
}

static int a32_saturate(a32_state *s, const char *op, char **a, int count) {
  if (count != 3 && count != 5) {
    return 0;
  }
  int dst = a32_dsp_reg(s, a[0]), src = a32_dsp_reg(s, a[2]);
  if (dst < 0 || src < 0) {
    return 0;
  }
  if (*op == 'q') {
    int lhs = a32_dsp_reg(s, a[1]);
    if (lhs < 0 || count != 3) {
      return 0;
    }
    A32_OUT("t=(r%d^2147483648u)-2147483648u;", src);
    if (op[1] == 'd') {
      /* QDADD/QDSUB saturate the doubled operand before the final sum. */
      A32_OUT("t+=t;");
      if (!a32_clip(s, 1, 32)) {
        return 0;
      }
    }
    A32_OUT("x=(r%d^2147483648u)-2147483648u;t=x%ct;", lhs,
            strstr(op, "sub") ? '-' : '+');
    if (!a32_clip(s, 1, 32)) {
      return 0;
    }
  } else {
    unsigned bits, amount, lanes = op[4] ? 2 : 1, sign = *op == 's';
    if (!a32_sat_fields(a, count, s->lines[s->index].thumb, lanes, sign, &bits, &amount)) {
      return 0;
    }
    A32_OUT("y=r%d;", src);
    if (count == 5 && !a32_shift(s, a[3], a + 4, 1)) {
      return 0;
    }
    if (lanes == 2) {
      A32_OUT("t=((y&65535)^32768)-32768;");
      if (!a32_clip(s, sign, bits)) {
        return 0;
      }
      A32_OUT("x=t&65535;t=((y>>16)^32768)-32768;");
    } else {
      A32_OUT("t=(y^2147483648u)-2147483648u;");
    }
    if (!a32_clip(s, sign, bits)) {
      return 0;
    }
    if (lanes == 2) {
      A32_OUT("t=(t<<16)|x;");
    }
  }
  A32_OUT("r%d=t&4294967295u;", dst);
  return 1;
}

static int a32_extend_add(a32_state *s, const char *op, char **a, int count) {
  int add = op[3] == 'a', n = 2 + add;
  unsigned rot = 0;
  if (count != n && (count != n + 2 || strcmp(a[n], "ror") || *a[n + 1] == '=' ||
                     !a32_number(a[n + 1], &rot) || rot > 24 || (rot & 7))) {
    return 0;
  }
  int d = a32_dsp_reg(s, a[0]), base = add ? a32_dsp_reg(s, a[1]) : 0;
  int src = a32_dsp_reg(s, a[n - 1]);
  if (d < 0 || base < 0 || src < 0) {
    return 0;
  }
  A32_OUT("y=r%d;", src);
  if (rot) {
    A32_OUT("y=(y>>%u)|(y<<%u);", rot, 32 - rot);
  }
  if (strstr(op, "16")) {
    /* The parallel form extends bytes zero and two independently. No carry
     * crosses from the bottom halfword into the top halfword. */
    A32_OUT("x=y&255;y=(y>>16)&255;");
    if (*op == 's') {
      A32_OUT("x=(x^128)-128;y=(y^128)-128;");
    }
    if (add) {
      A32_OUT("x+=r%d;y+=r%d>>16;", base, base);
    }
    A32_OUT("r%d=(x&65535)|((y&65535)<<16);", d);
  } else {
    unsigned sign = op[4] == 'b' ? 128 : 32768;
    A32_OUT("y&=%u;", sign * 2 - 1);
    if (*op == 's') {
      A32_OUT("y=(y^%u)-%u;", sign, sign);
    }
    A32_OUT("r%d=(r%d+y)&4294967295u;", d, base);
  }
  return 1;
}

static int a32_half_multiply(a32_state *s, const char *op, char **a, int count) {
  int add = op[2] == 'l', wide = add && op[4] == 'l', word = op[4] == 'w';
  int r[4];
  if (count != 3 + add) {
    return 0;
  }
  for (int i = 0; i < count; ++i) {
    r[i] = a32_dsp_reg(s, a[i]);
    if (r[i] < 0) {
      return 0;
    }
  }
  if (wide && r[0] == r[1]) {
    return 0;
  }
  if (word) {
    A32_OUT("x=(r%d^2147483648u)-2147483648u;", r[1]);
  } else {
    A32_OUT("x=(((r%d>>%d)&65535)^32768)-32768;", r[1 + wide],
            op[4 + wide] == 't' ? 16 : 0);
  }
  A32_OUT("y=(((r%d>>%d)&65535)^32768)-32768;t=x*y;", r[2 + wide],
          op[5 + wide] == 't' ? 16 : 0);
  if (word) {
    A32_OUT("t>>=16;");
  }
  if (wide) {
    A32_OUT("t+=r%d+(r%d<<32);r%d=t>>32;", r[0], r[1], r[1]);
  } else if (add) {
    /* Signed overflow sets sticky Q. These instructions leave NZCV alone. */
    A32_OUT("h=t+r%d;if((~(t^r%d)&(t^h))&2147483648u)q=1;t=h;", r[3], r[3]);
  }
  A32_OUT("r%d=t&4294967295u;", r[0]);
  return 1;
}

#define A32_DUAL_MULTIPLY                                                              \
  "smuad smuadx smusd smusdx smlad smladx smlsd smlsdx "                               \
  "smlald smlaldx smlsld smlsldx"

/* Reduce two signed halfword products or four unsigned byte distances.
 * Consume all sources before writing either half of an overlapping result. */
static int a32_packed_sum(a32_state *s, const char *op, char **a, int count) {
  int distance = *op == 'u';
  int accumulate = distance ? !strcmp(op, "usada8") : op[2] == 'l';
  int wide = op[4] == 'l';
  if (count != 3 + accumulate) {
    return 0;
  }
  int r[4];
  for (int i = 0; i < count; i++) {
    r[i] = a32_dsp_reg(s, a[i]);
    if (r[i] < 0) {
      return 0;
    }
  }
  if (wide && r[0] == r[1]) {
    return 0;
  }
  if (distance) {
    A32_OUT("t=0;");
    for (int shift = 0; shift < 32; shift += 8) {
      A32_OUT("x=(r%d>>%d)&255;y=(r%d>>%d)&255;t+=x>y?x-y:y-x;", r[1], shift, r[2],
              shift);
    }
    if (accumulate) {
      A32_OUT("t+=r%d;", r[3]);
    }
  } else {
    int swap = strchr(op, 'x') != NULL;
    for (int lane = 0; lane < 2; lane++) {
      A32_OUT("x=(((r%d>>%d)&65535)^32768)-32768;y=(((r%d>>%d)&65535)^32768)-32768;",
              r[1 + wide], 16 * lane, r[2 + wide], 16 * (lane ^ swap));
      A32_OUT("t%s=x*y;", !lane ? "" : op[3] == 's' ? "-" : "+");
    }
    if (wide) {
      A32_OUT("t+=r%d+(r%d<<32);r%d=t>>32;", r[0], r[1], r[1]);
    } else {
      if (accumulate) {
        A32_OUT("t+=(r%d^2147483648u)-2147483648u;", r[3]);
      }
      /* Only the final signed 32-bit result can set sticky Q. */
      A32_OUT("if(t+2147483648u>4294967295u)q=1;");
    }
  }
  return a32_emit(s, "r%d=t&4294967295u;", r[0]);
}

static unsigned a32_status_fields(const char *name) {
  if (a32_in("apsr_nzcvqg APSR_nzcvqg APSR_NZCVQG", name)) {
    return 3;
  }
  if (a32_in("apsr_nzcvq APSR_nzcvq APSR_NZCVQ", name)) {
    return 1;
  }
  return a32_in("apsr_g APSR_g APSR_G", name) ? 2 : 0;
}

static int a32_status(a32_state *s, const char *op, char **a, int count) {
  if (count != 2) {
    return 0;
  }
  int read = !strcmp(op, "mrs");
  int r = a32_dsp_reg(s, a[!read]);
  if (r < 0) {
    return 0;
  }
  if (read) {
    return a32_in("apsr APSR", a[1]) &&
           a32_emit(s, "r%d=(n<<31)|(z<<30)|(c<<29)|(v<<28)|(q<<27)|(ge<<16);", r);
  }
  unsigned fields = a32_status_fields(a[0]);
  int nzcvq = fields & 1, lanes = fields & 2;
  if (nzcvq) {
    A32_OUT("x=r%d;n=x>>31;z=(x>>30)&1;c=(x>>29)&1;v=(x>>28)&1;q=(x>>27)&1;", r);
  }
  if (lanes) {
    A32_OUT("ge=(r%d>>16)&15;", r);
  }
  return nzcvq || lanes;
}
