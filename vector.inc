/* Legacy SIMD and VEX share the opcode maps and ModR/M addressing. The
 * instruction table stores 0F xx as xx and 0F 38/3A xx as 38xx/3Axx. */
static int x86_simd(X86Output *o, int vex, int prefix, unsigned code, int w, int length,
                    int v, Operand reg, Operand rm) {
  if (!vex) {
    return x86_modrm(o, prefix, w ? 64 : 0, (code > 255 ? 0x0f0000 : 0x0f00) | code,
                     reg, rm);
  }
  int map = code < 256 ? 1 : code >> 8 == 0x38 ? 2 : 3;
  int pp = prefix == 0x66 ? 1 : prefix == 0xf3 ? 2 : prefix == 0xf2 ? 3 : 0;
  int base = rm.kind == MEM ? rm.base : rm.reg;
  int r = reg.reg < 8, b = base < 8 || base == 16, x = rm.kind != MEM || rm.index < 8;
  int control = ((15 - v) << 3) | ((length == 256) << 2) | pp;
  if (map == 1 && !w && x && b) {
    o->bytes[o->n++] = 0xc5;
    o->bytes[o->n++] = (r << 7) | control;
  } else {
    o->bytes[o->n++] = 0xc4;
    o->bytes[o->n++] = (r << 7) | (x << 6) | (b << 5) | map;
    o->bytes[o->n++] = (w << 7) | control;
  }
  o->bytes[o->n++] = (unsigned char)code;
  return x86_address(o, reg, rm);
}

enum {
  V_SRC = 1, /* VEX.vvvv supplies an extra source register. */
  V_IMM = 2,
  V_MM = 4, /* Also defined on MMX without the 66 prefix. */
  V_128 = 8,
  V_MEM = 16,
  V_REG = 32,
  V_WIDEN = 64,   /* Source is XMM or a fraction of the destination width. */
  V_NARROW = 128, /* Destination is XMM. Source determines VEX.L. */
  V_ONLY = 256,
  V_W = 512,
  V_XMM_SRC = 2048,
  V_256 = 1024
};

typedef struct {
  const char *name;
  unsigned prefix, code, flags, bits;
} X86VectorForm;

/* A zero memory size follows the vector width. */
#define PACKED(op, code) {#op, 0x66, code, V_SRC | V_MM, 0}
#define INTEGER(op, code) {#op, 0x66, code, V_SRC, 0}
#define FLOATS(op, code) {#op "ps", 0, code, V_SRC, 0}, {#op "pd", 0x66, code, V_SRC, 0}
#define SCALARS(op, code)                                                              \
  {#op "ss", 0xf3, code, V_SRC | V_128, 32}, {#op "sd", 0xf2, code, V_SRC | V_128, 64}
#define ARITH(op, code) FLOATS(op, code), SCALARS(op, code)
#define WIDEN(op, code, bits) {#op, 0x66, code, V_WIDEN, bits}
#define PERMUTE(op, code) {#op, 0x66, code, V_SRC | V_IMM, 0}
static const X86VectorForm x86_forms[] = {
    FLOATS(unpckl, 0x14),
    FLOATS(unpckh, 0x15),
    FLOATS(and, 0x54),
    FLOATS(andn, 0x55),
    FLOATS(or, 0x56),
    FLOATS(xor, 0x57),
    ARITH(add, 0x58),
    ARITH(mul, 0x59),
    ARITH(sub, 0x5c),
    ARITH(min, 0x5d),
    ARITH(div, 0x5e),
    ARITH(max, 0x5f),
    {"sqrtps", 0, 0x51, 0, 0},
    {"sqrtpd", 0x66, 0x51, 0, 0},
    SCALARS(sqrt, 0x51),
    {"rsqrtps", 0, 0x52, 0, 0},
    {"rsqrtss", 0xf3, 0x52, V_SRC | V_128, 32},
    {"rcpps", 0, 0x53, 0, 0},
    {"rcpss", 0xf3, 0x53, V_SRC | V_128, 32},
    {"ucomiss", 0, 0x2e, V_128, 32},
    {"ucomisd", 0x66, 0x2e, V_128, 64},
    {"comiss", 0, 0x2f, V_128, 32},
    {"comisd", 0x66, 0x2f, V_128, 64},
    {"cmpps", 0, 0xc2, V_SRC | V_IMM, 0},
    PERMUTE(cmppd, 0xc2),
    {"cmpss", 0xf3, 0xc2, V_SRC | V_128 | V_IMM, 32},
    {"cmpsd", 0xf2, 0xc2, V_SRC | V_128 | V_IMM, 64},
    {"shufps", 0, 0xc6, V_SRC | V_IMM, 0},
    PERMUTE(shufpd, 0xc6),
    {"movhlps", 0, 0x12, V_SRC | V_REG | V_128, 0},
    {"movlhps", 0, 0x16, V_SRC | V_REG | V_128, 0},
    {"movsldup", 0xf3, 0x12, 0, 0},
    {"movshdup", 0xf3, 0x16, 0, 0},
    {"lddqu", 0xf2, 0xf0, V_MEM, 0},
    {"movntdqa", 0x66, 0x382a, V_MEM, 0},
    {"cvtps2pd", 0, 0x5a, V_WIDEN, 64},
    {"cvtpd2ps", 0x66, 0x5a, V_NARROW, 0},
    {"cvtss2sd", 0xf3, 0x5a, V_SRC | V_128, 32},
    {"cvtsd2ss", 0xf2, 0x5a, V_SRC | V_128, 64},
    {"cvtdq2ps", 0, 0x5b, 0, 0},
    {"cvtps2dq", 0x66, 0x5b, 0, 0},
    {"cvttps2dq", 0xf3, 0x5b, 0, 0},
    {"cvtdq2pd", 0xf3, 0xe6, V_WIDEN, 64},
    {"cvttpd2dq", 0x66, 0xe6, V_NARROW, 0},
    {"cvtpd2dq", 0xf2, 0xe6, V_NARROW, 0},
    {"haddps", 0xf2, 0x7c, V_SRC, 0},
    INTEGER(haddpd, 0x7c),
    {"hsubps", 0xf2, 0x7d, V_SRC, 0},
    INTEGER(hsubpd, 0x7d),
    {"addsubps", 0xf2, 0xd0, V_SRC, 0},
    INTEGER(addsubpd, 0xd0),
    PACKED(punpcklbw, 0x60),
    PACKED(punpcklwd, 0x61),
    PACKED(punpckldq, 0x62),
    PACKED(packsswb, 0x63),
    PACKED(pcmpgtb, 0x64),
    PACKED(pcmpgtw, 0x65),
    PACKED(pcmpgtd, 0x66),
    PACKED(packuswb, 0x67),
    PACKED(punpckhbw, 0x68),
    PACKED(punpckhwd, 0x69),
    PACKED(punpckhdq, 0x6a),
    PACKED(packssdw, 0x6b),
    INTEGER(punpcklqdq, 0x6c),
    INTEGER(punpckhqdq, 0x6d),
    {"pshufd", 0x66, 0x70, V_IMM, 0},
    {"pshufhw", 0xf3, 0x70, V_IMM, 0},
    {"pshuflw", 0xf2, 0x70, V_IMM, 0},
    PACKED(pcmpeqb, 0x74),
    PACKED(pcmpeqw, 0x75),
    PACKED(pcmpeqd, 0x76),
    PACKED(paddq, 0xd4),
    PACKED(pmullw, 0xd5),
    PACKED(psubusb, 0xd8),
    PACKED(psubusw, 0xd9),
    PACKED(pminub, 0xda),
    PACKED(pand, 0xdb),
    PACKED(paddusb, 0xdc),
    PACKED(paddusw, 0xdd),
    PACKED(pmaxub, 0xde),
    PACKED(pandn, 0xdf),
    PACKED(pavgb, 0xe0),
    PACKED(pavgw, 0xe3),
    PACKED(pmulhuw, 0xe4),
    PACKED(pmulhw, 0xe5),
    PACKED(psubsb, 0xe8),
    PACKED(psubsw, 0xe9),
    PACKED(pminsw, 0xea),
    PACKED(por, 0xeb),
    PACKED(paddsb, 0xec),
    PACKED(paddsw, 0xed),
    PACKED(pmaxsw, 0xee),
    PACKED(pxor, 0xef),
    PACKED(pmuludq, 0xf4),
    PACKED(pmaddwd, 0xf5),
    PACKED(psadbw, 0xf6),
    PACKED(psubb, 0xf8),
    PACKED(psubw, 0xf9),
    PACKED(psubd, 0xfa),
    PACKED(psubq, 0xfb),
    PACKED(paddb, 0xfc),
    PACKED(paddw, 0xfd),
    PACKED(paddd, 0xfe),
    PACKED(pshufb, 0x3800),
    PACKED(phaddw, 0x3801),
    PACKED(phaddd, 0x3802),
    PACKED(phaddsw, 0x3803),
    PACKED(pmaddubsw, 0x3804),
    PACKED(phsubw, 0x3805),
    PACKED(phsubd, 0x3806),
    PACKED(phsubsw, 0x3807),
    PACKED(psignb, 0x3808),
    PACKED(psignw, 0x3809),
    PACKED(psignd, 0x380a),
    PACKED(pmulhrsw, 0x380b),
    {"ptest", 0x66, 0x3817, 0, 0},
    {"pabsb", 0x66, 0x381c, V_MM, 0},
    {"pabsw", 0x66, 0x381d, V_MM, 0},
    {"pabsd", 0x66, 0x381e, V_MM, 0},
    WIDEN(pmovsxbw, 0x3820, 64),
    WIDEN(pmovsxbd, 0x3821, 32),
    WIDEN(pmovsxbq, 0x3822, 16),
    WIDEN(pmovsxwd, 0x3823, 64),
    WIDEN(pmovsxwq, 0x3824, 32),
    WIDEN(pmovsxdq, 0x3825, 64),
    INTEGER(pmuldq, 0x3828),
    INTEGER(pcmpeqq, 0x3829),
    INTEGER(packusdw, 0x382b),
    WIDEN(pmovzxbw, 0x3830, 64),
    WIDEN(pmovzxbd, 0x3831, 32),
    WIDEN(pmovzxbq, 0x3832, 16),
    WIDEN(pmovzxwd, 0x3833, 64),
    WIDEN(pmovzxwq, 0x3834, 32),
    WIDEN(pmovzxdq, 0x3835, 64),
    INTEGER(pcmpgtq, 0x3837),
    INTEGER(pminsb, 0x3838),
    INTEGER(pminsd, 0x3839),
    INTEGER(pminuw, 0x383a),
    INTEGER(pminud, 0x383b),
    INTEGER(pmaxsb, 0x383c),
    INTEGER(pmaxsd, 0x383d),
    INTEGER(pmaxuw, 0x383e),
    INTEGER(pmaxud, 0x383f),
    INTEGER(pmulld, 0x3840),
    {"phminposuw", 0x66, 0x3841, V_128, 0},
    {"roundps", 0x66, 0x3a08, V_IMM, 0},
    {"roundpd", 0x66, 0x3a09, V_IMM, 0},
    {"roundss", 0x66, 0x3a0a, V_SRC | V_IMM | V_128, 32},
    {"roundsd", 0x66, 0x3a0b, V_SRC | V_IMM | V_128, 64},
    PERMUTE(blendps, 0x3a0c),
    PERMUTE(blendpd, 0x3a0d),
    PERMUTE(pblendw, 0x3a0e),
    {"palignr", 0x66, 0x3a0f, V_SRC | V_IMM | V_MM, 0},
    PERMUTE(dpps, 0x3a40),
    {"dppd", 0x66, 0x3a41, V_SRC | V_IMM | V_128, 0},
    PERMUTE(mpsadbw, 0x3a42),
    {"cvtph2ps", 0x66, 0x3813, V_ONLY | V_WIDEN, 64},
    {"broadcastss", 0x66, 0x3818, V_ONLY | V_XMM_SRC, 32},
    {"broadcastsd", 0x66, 0x3819, V_ONLY | V_256 | V_XMM_SRC, 64},
    {"broadcastf128", 0x66, 0x381a, V_ONLY | V_256 | V_MEM, 128},
    {"broadcasti128", 0x66, 0x385a, V_ONLY | V_256 | V_MEM, 128},
    {"pbroadcastb", 0x66, 0x3878, V_ONLY | V_XMM_SRC, 8},
    {"pbroadcastw", 0x66, 0x3879, V_ONLY | V_XMM_SRC, 16},
    {"pbroadcastd", 0x66, 0x3858, V_ONLY | V_XMM_SRC, 32},
    {"pbroadcastq", 0x66, 0x3859, V_ONLY | V_XMM_SRC, 64},
    {"insertf128", 0x66, 0x3a18, V_ONLY | V_256 | V_XMM_SRC | V_SRC | V_IMM, 128},
    {"inserti128", 0x66, 0x3a38, V_ONLY | V_256 | V_XMM_SRC | V_SRC | V_IMM, 128},
    {"insertps", 0x66, 0x3a21, V_128 | V_SRC | V_IMM, 32},
    {"testps", 0x66, 0x380e, V_ONLY, 0},
    {"testpd", 0x66, 0x380f, V_ONLY, 0},
    {"permilps", 0x66, 0x380c, V_ONLY | V_SRC, 0},
    {"permilpd", 0x66, 0x380d, V_ONLY | V_SRC, 0},
    {"permd", 0x66, 0x3836, V_ONLY | V_SRC | V_256, 0},
    {"permps", 0x66, 0x3816, V_ONLY | V_SRC | V_256, 0},
    {"permpd", 0x66, 0x3a01, V_ONLY | V_W | V_IMM | V_256, 0},
    {"permq", 0x66, 0x3a00, V_ONLY | V_W | V_IMM | V_256, 0},
    {"perm2f128", 0x66, 0x3a06, V_ONLY | V_SRC | V_IMM | V_256, 0},
    {"perm2i128", 0x66, 0x3a46, V_ONLY | V_SRC | V_IMM | V_256, 0},
    {"pblendd", 0x66, 0x3a02, V_ONLY | V_SRC | V_IMM, 0},
    {"psrlvd", 0x66, 0x3845, V_ONLY | V_SRC, 0},
    {"psrlvq", 0x66, 0x3845, V_ONLY | V_SRC | V_W, 0},
    {"psravd", 0x66, 0x3846, V_ONLY | V_SRC, 0},
    {"psllvd", 0x66, 0x3847, V_ONLY | V_SRC, 0},
    {"psllvq", 0x66, 0x3847, V_ONLY | V_SRC | V_W, 0}};
#undef PACKED
#undef INTEGER
#undef FLOATS
#undef SCALARS
#undef ARITH
#undef WIDEN
#undef PERMUTE

static int x86_vec(Operand a, int width) {
  return a.kind == (width == 64 ? MM : XMM) && a.width == width;
}

static int x86_form(X86Output *o, int vex, const X86VectorForm *f, Operand d, Operand s,
                    Operand t, Operand u) {
  int flags = f->flags, width = d.width, mm = d.kind == MM;
  if ((mm && !(flags & V_MM)) || (d.kind != XMM && !mm) || (!vex && (flags & V_ONLY)) ||
      ((flags & V_128) && width != 128) || ((flags & V_256) && width != 256)) {
    return 0;
  }
  int merge = vex && (flags & V_SRC);
  Operand rm = merge ? t : s, imm = merge ? u : t;
  if ((merge && !x86_vec(s, width)) || (!merge && u.kind != NONE) ||
      imm.kind != ((flags & V_IMM) ? IMM : NONE)) {
    return 0;
  }
  if (flags & V_NARROW) {
    if (width != 128) {
      return 0;
    }
    if (rm.width == 256) {
      width = 256;
    }
  }
  int bits = f->bits ? (int)f->bits : width;
  if (flags & V_WIDEN) {
    bits *= width / 128;
  }
  if (mm && f->code >= 0x60 && f->code <= 0x62) {
    bits = 32;
  }
  int source = (flags & (V_WIDEN | V_XMM_SRC)) ? 128 : width;
  if (!((!(flags & V_MEM) && x86_vec(rm, source)) ||
        (!(flags & V_REG) && x86_mem(rm, bits)))) {
    return 0;
  }
  return x86_simd(o, vex, mm ? 0 : f->prefix, f->code, !!(flags & V_W), width,
                  merge ? s.reg : 0, d, rm) &&
         (!(flags & V_IMM) || x86_immediate(o, imm, 1, 8));
}

/* Packed shifts encode the immediate form with an opcode extension. The
 * variable count is always an MMX/XMM register or a matching memory field. */
static int x86_packed_shift(X86Output *o, int vex, const char *op, Operand d, Operand s,
                            Operand t) {
  static const struct {
    const char *name;
    int code, digit, variable;
  } shifts[] = {{"psrlw", 0x71, 2, 0xd1}, {"psraw", 0x71, 4, 0xe1},
                {"psllw", 0x71, 6, 0xf1}, {"psrld", 0x72, 2, 0xd2},
                {"psrad", 0x72, 4, 0xe2}, {"pslld", 0x72, 6, 0xf2},
                {"psrlq", 0x73, 2, 0xd3}, {"psllq", 0x73, 6, 0xf3},
                {"psrldq", 0x73, 3, 0},   {"pslldq", 0x73, 7, 0}};

  Operand count = vex ? t : s, src = vex ? s : d;
  if ((d.kind != MM && d.kind != XMM) || !x86_vec(src, d.width) ||
      (!vex && t.kind != NONE)) {
    return 0;
  }
  int bits = d.kind == MM ? 64 : 128, prefix = d.kind == MM ? 0 : 0x66;
  for (size_t i = 0; i < sizeof shifts / sizeof *shifts; i++) {
    if (strcmp(op, shifts[i].name)) {
      continue;
    }
    if (count.kind == IMM) {
      return (d.kind != MM || shifts[i].variable) &&
             x86_simd(o, vex, prefix, shifts[i].code, 0, d.width, vex ? d.reg : 0,
                      (Operand){.reg = shifts[i].digit}, src) &&
             x86_immediate(o, count, 1, 8);
    }
    return shifts[i].variable && (x86_vec(count, bits) || x86_mem(count, bits)) &&
           x86_simd(o, vex, prefix, shifts[i].variable, 0, d.width, vex ? s.reg : 0, d,
                    count);
  }
  return 0;
}

/* Disassemblers can omit the opcode direction and print a 32-bit GPR
 * even for W=1. Keep selectors on the mnemonic so operand sizes (especially
 * the EVEX memory tuple) still describe the actual transfer. */
enum { SIMD_W1 = 1, SIMD_RM64 = 2, SIMD_STORE = 4, SIMD_LOAD = 8, SIMD_LONG = 16 };

static int x86_simd_selector(const char **op, int mode) {
  const char *dot = strchr(*op, '.');
  if (!dot)
    return 0;
  static const struct {
    const char *name;
    int choices;
  } forms[] = {{"movq", SIMD_RM64 | SIMD_STORE | SIMD_LOAD},
               {"movss", SIMD_STORE | SIMD_LOAD},
               {"movsd", SIMD_STORE | SIMD_LOAD},
               {"movsh", SIMD_STORE | SIMD_LOAD},
               {"movw", SIMD_W1},
               {"movmskps", SIMD_W1},
               {"movmskpd", SIMD_W1},
               {"pmovmskb", SIMD_W1},
               {"pextrb", SIMD_W1},
               {"pextrw", SIMD_W1 | SIMD_LONG},
               {"pinsrb", SIMD_W1},
               {"pinsrw", SIMD_W1},
               {"extractps", SIMD_W1}};
  int sel = !strcmp(dot, ".w1")        ? SIMD_W1
            : !strcmp(dot, ".rm64")    ? SIMD_RM64
            : !strcmp(dot, ".store")   ? SIMD_STORE
            : !strcmp(dot, ".load")    ? SIMD_LOAD
            : !strcmp(dot, ".long")    ? SIMD_LONG
            : !strcmp(dot, ".long.w1") ? SIMD_LONG | SIMD_W1
                                       : 0;
  if (!sel || (mode != 64 && (sel & (SIMD_W1 | SIMD_RM64))))
    return -1;
  size_t n = (size_t)(dot - *op);
  for (size_t i = 0; i < sizeof forms / sizeof *forms; ++i) {
    if ((forms[i].choices & sel) == sel && strlen(forms[i].name) == n &&
        !strncmp(*op, forms[i].name, n)) {
      *op = forms[i].name;
      return sel;
    }
  }
  return -1;
}

static int x86_vec_move(X86Output *o, int vex, const char *op, Operand d, Operand s,
                        Operand t, int sel) {
  static const struct {
    const char *name;
    int prefix, load, store, bits;
  } moves[] = {{"movdqa", 0x66, 0x6f, 0x7f, 0},  {"movdqu", 0xf3, 0x6f, 0x7f, 0},
               {"movapd", 0x66, 0x28, 0x29, 0},  {"movaps", 0, 0x28, 0x29, 0},
               {"movupd", 0x66, 0x10, 0x11, 0},  {"movups", 0, 0x10, 0x11, 0},
               {"movsd", 0xf2, 0x10, 0x11, 64},  {"movss", 0xf3, 0x10, 0x11, 32},
               {"movhps", 0, 0x16, 0x17, 64},    {"movlps", 0, 0x12, 0x13, 64},
               {"movhpd", 0x66, 0x16, 0x17, 64}, {"movlpd", 0x66, 0x12, 0x13, 64},
               {"movntps", 0, 0, 0x2b, 0},       {"movntpd", 0x66, 0, 0x2b, 0},
               {"movntdq", 0x66, 0, 0xe7, 0}};

  for (size_t i = 0; i < sizeof moves / sizeof *moves; i++) {
    if (strcmp(op, moves[i].name)) {
      continue;
    }
    int store = d.kind == MEM, scalar = moves[i].bits != 0;
    Operand vec = store ? s : d, rm = store ? d : s;
    if (vec.kind != XMM || (scalar && vec.width != 128)) {
      return 0;
    }
    int bits = scalar ? moves[i].bits : vec.width, v = 0;
    int partial = moves[i].load == 0x16 || moves[i].load == 0x12;
    if (vex && partial && !store && s.kind != XMM) {
      return 0;
    }
    if (vex && scalar && !store && s.kind == XMM) {
      if (s.width != 128 || !(partial ? x86_mem(t, bits) : x86_vec(t, 128))) {
        return 0;
      }
      v = s.reg;
      rm = t;
    } else if (t.kind != NONE ||
               !(x86_mem(rm, bits) || (!partial && x86_vec(rm, vec.width)))) {
      return 0;
    }
    /* Reverse register operands when that permits a two-byte VEX prefix. */
    if (sel && rm.kind != XMM)
      return 0;
    if (sel == SIMD_STORE || (!sel && vex && moves[i].load && rm.kind == XMM &&
                              rm.reg >= 8 && vec.reg < 8)) {
      return x86_simd(o, vex, moves[i].prefix, moves[i].store, 0, vec.width, v, rm,
                      vec);
    }
    int code = store ? moves[i].store : moves[i].load;
    return code && x86_simd(o, vex, moves[i].prefix, code, 0, vec.width, v, vec, rm);
  }
  return 0;
}

/* FMA3 uses the operand ordering to choose the opcode range. */
static int x86_fma(X86Output *o, const char *op, Operand d, Operand s, Operand t) {
  static const struct {
    const char *name;
    int code;
  } ops[] = {{"fmaddsub", 0x96}, {"fmsubadd", 0x97}, {"fmadd", 0x98},
             {"fmsub", 0x9a},    {"fnmadd", 0x9c},   {"fnmsub", 0x9e}};

  if (d.kind != XMM || !x86_vec(s, d.width)) {
    return 0;
  }
  for (size_t i = 0; i < sizeof ops / sizeof *ops; i++) {
    size_t n = strlen(ops[i].name);
    if (strncmp(op, ops[i].name, n) || strlen(op + n) != 5) {
      continue;
    }
    const char *m = op + n;
    int order = !strncmp(m, "132", 3)   ? 0
                : !strncmp(m, "213", 3) ? 16
                : !strncmp(m, "231", 3) ? 32
                                        : -1;
    int scalar = m[3] == 's', wide = m[4] == 'd';
    if (order < 0 || (!scalar && m[3] != 'p') || (!wide && m[4] != 's') ||
        (scalar && (d.width != 128 || ops[i].code < 0x98))) {
      return 0;
    }
    int bits = scalar ? (wide ? 64 : 32) : d.width;
    return (x86_vec(t, d.width) || x86_mem(t, bits)) &&
           x86_simd(o, 1, 0x66, 0x3800 + ops[i].code + order + scalar, wide, d.width,
                    s.reg, d, t);
  }
  return 0;
}

/* Shared legacy/VEX opcodes that are independent of the EVEX table. */
static const X86VectorForm simd_extra[] = {
    {"maskmovdqu", 0x66, 0xf7, V_128 | V_REG, 0},
    {"gf2p8mulb", 0x66, 0x38cf, V_SRC, 0},
    {"gf2p8affineqb", 0x66, 0x3ace, V_SRC | V_IMM | V_W, 0},
    {"gf2p8affineinvqb", 0x66, 0x3acf, V_SRC | V_IMM | V_W, 0},
    {"aesimc", 0x66, 0x38db, V_128, 0},
    {"aesenc", 0x66, 0x38dc, V_SRC, 0},
    {"aesenclast", 0x66, 0x38dd, V_SRC, 0},
    {"aesdec", 0x66, 0x38de, V_SRC, 0},
    {"aesdeclast", 0x66, 0x38df, V_SRC, 0},
    {"aeskeygenassist", 0x66, 0x3adf, V_128 | V_IMM, 0},
    {"pclmulqdq", 0x66, 0x3a44, V_SRC | V_IMM, 0},
    {"pcmpestrm", 0x66, 0x3a60, V_128 | V_IMM, 0},
    {"pcmpestri", 0x66, 0x3a61, V_128 | V_IMM, 0},
    {"pcmpestrm64", 0x66, 0x3a60, V_128 | V_IMM | V_W, 0},
    {"pcmpestri64", 0x66, 0x3a61, V_128 | V_IMM | V_W, 0},
    {"pcmpistrm", 0x66, 0x3a62, V_128 | V_IMM, 0},
    {"pcmpistri", 0x66, 0x3a63, V_128 | V_IMM, 0},
};

static const X86VectorForm vex_extra[] = {
    {"cvtneps2bf16", 0xf3, 0x3872, V_NARROW, 0},
    {"cvtneoph2ps", 0, 0x38b0, V_MEM, 0},
    {"cvtneeph2ps", 0x66, 0x38b0, V_MEM, 0},
    {"cvtneebf162ps", 0xf3, 0x38b0, V_MEM, 0},
    {"cvtneobf162ps", 0xf2, 0x38b0, V_MEM, 0},
    {"bcstnesh2ps", 0x66, 0x38b1, V_MEM, 16},
    {"bcstnebf162ps", 0xf3, 0x38b1, V_MEM, 16},
    {"pmadd52luq", 0x66, 0x38b4, V_SRC | V_W, 0},
    {"pmadd52huq", 0x66, 0x38b5, V_SRC | V_W, 0},
    {"sha512rnds2", 0xf2, 0x38cb, V_SRC | V_256 | V_XMM_SRC | V_REG, 0},
    {"sha512msg1", 0xf2, 0x38cc, V_256 | V_XMM_SRC | V_REG, 0},
    {"sha512msg2", 0xf2, 0x38cd, V_256 | V_REG, 0},
    {"sm3msg1", 0, 0x38da, V_128 | V_SRC, 0},
    {"sm3msg2", 0x66, 0x38da, V_128 | V_SRC, 0},
    {"sm3rnds2", 0x66, 0x3ade, V_128 | V_SRC | V_IMM, 0},
    {"sm4key4", 0xf3, 0x38da, V_SRC, 0},
    {"sm4rnds4", 0xf2, 0x38da, V_SRC, 0},
    {"pdpbuud", 0, 0x3850, V_SRC, 0},
    {"pdpbuuds", 0, 0x3851, V_SRC, 0},
    {"pdpwuud", 0, 0x38d2, V_SRC, 0},
    {"pdpwuuds", 0, 0x38d3, V_SRC, 0},
    {"pdpbusd", 0x66, 0x3850, V_SRC, 0},
    {"pdpbusds", 0x66, 0x3851, V_SRC, 0},
    {"pdpwusd", 0x66, 0x38d2, V_SRC, 0},
    {"pdpwusds", 0x66, 0x38d3, V_SRC, 0},
    {"pdpbsud", 0xf3, 0x3850, V_SRC, 0},
    {"pdpbsuds", 0xf3, 0x3851, V_SRC, 0},
    {"pdpwsud", 0xf3, 0x38d2, V_SRC, 0},
    {"pdpwsuds", 0xf3, 0x38d3, V_SRC, 0},
    {"pdpbssd", 0xf2, 0x3850, V_SRC, 0},
    {"pdpbssds", 0xf2, 0x3851, V_SRC, 0},
    {"pdpwssd", 0x66, 0x3852, V_SRC, 0},
    {"pdpwssds", 0x66, 0x3853, V_SRC, 0},
};

/* FMA4 uses W to choose which source is encoded in the high nibble of
 * the trailing byte. Variable blends always use the last operand there. */
static int vex_four(X86Output *o, const char *op, Operand d, Operand s, Operand t,
                    Operand u) {
  static const struct {
    const char *name;
    int code, bits;
  } forms[] = {
      {"blendvps", 0x4a, 0},   {"blendvpd", 0x4b, 0},   {"pblendvb", 0x4c, 0},
      {"fmaddsubps", 0x5c, 0}, {"fmaddsubpd", 0x5d, 0}, {"fmsubaddps", 0x5e, 0},
      {"fmsubaddpd", 0x5f, 0},

#define FMA4(name, code)                                                               \
  {#name "ps", code, 0}, {#name "pd", code + 1, 0}, {#name "ss", code + 2, 32},        \
      {#name "sd", code + 3, 64}
      FMA4(fmadd, 0x68),       FMA4(fmsub, 0x6c),       FMA4(fnmadd, 0x78),
      FMA4(fnmsub, 0x7c)
#undef FMA4
  };
  for (size_t i = 0; i < sizeof forms / sizeof *forms; i++) {
    if (strcmp(op, forms[i].name)) {
      continue;
    }
    int code = forms[i].code, bits = forms[i].bits, width = d.width;
    int w = code >= 0x5c && t.kind != MEM;
    Operand rm = w ? u : t, last = w ? t : u;
    if (d.kind != XMM || (bits && width != 128) || !x86_vec(s, width) ||
        !x86_vec(last, width) ||
        !(x86_vec(rm, width) || x86_mem(rm, bits ? bits : width)) ||
        !x86_simd(o, 1, 0x66, 0x3a00 | code, w, width, s.reg, d, rm)) {
      return 0;
    }
    o->bytes[o->n++] = last.reg << 4;
    return 1;
  }
  return 0;
}

/* /is4 shares the final byte with the immediate. W selects the memory slot. */
static inline int x86_vpermil2(X86Output *o, const char *op, Operand d, Operand s,
                               Operand t, Operand u, Operand imm) {
  int w = u.kind == MEM, pd = !strcmp(op, "vpermil2pd");
  Operand rm = w ? u : t, last = w ? t : u;
  if ((!pd && strcmp(op, "vpermil2ps")) || d.kind != XMM ||
      (d.width != 128 && d.width != 256) || !x86_vec(s, d.width) ||
      !x86_vec(last, d.width) || !(x86_vec(rm, d.width) || x86_mem(rm, d.width)) ||
      d.reg >= 16 || s.reg >= 16 || last.reg >= 16 ||
      (rm.kind == XMM && rm.reg >= 16) || imm.kind != IMM || imm.symbol ||
      imm.value < 0 || imm.value > 15 ||
      !x86_simd(o, 1, 0x66, 0x3a48 + pd, w, d.width, s.reg, d, rm)) {
    return 0;
  }
  o->bytes[o->n++] = (last.reg << 4) | imm.value;
  return 1;
}

static int x86_lane(X86Output *o, int vex, const char *op, Operand d, Operand s,
                    Operand t, Operand u, int sel) {
  int insert = !strncmp(op, "pinsr", 5), extractps = !strcmp(op, "extractps");
  char lane = extractps ? 'd' : op[5];
  int bits = lane == 'b'   ? 8
             : lane == 'w' ? 16
             : lane == 'd' ? 32
             : lane == 'q' ? 64
                           : 0;
  if (!vex && insert) {
    if (u.kind != NONE) {
      return 0;
    }
    u = t;
    t = s;
    s = d;
  }
  Operand rm = insert ? t : d;
  int mm = !vex && bits == 16 && s.kind == MM && (insert || rm.kind == REG);
  int wide =
      bits == 64 || ((bits < 32 || extractps) && rm.kind == REG && rm.width == 64);
  if ((mm && (sel & SIMD_LONG)) || !bits || (!extractps && op[6]) ||
      (!mm && !x86_vec(s, 128)) || (wide && o->mode != 64) ||
      !(x86_mem(rm, bits) || (rm.kind == REG && rm.width == (wide ? 64 : 32)))) {
    return 0;
  }
  wide |= sel & SIMD_W1;
  if (insert) {
    int code = bits == 16 ? 0xc4 : bits == 8 ? 0x3a20 : 0x3a22;
    return (mm || x86_vec(d, 128)) &&
           x86_simd(o, vex, mm ? 0 : 0x66, code, wide, 128, vex ? s.reg : 0, d, rm) &&
           x86_immediate(o, u, 1, 8);
  }
  int short_form = bits == 16 && rm.kind == REG && !(sel & SIMD_LONG);
  int code = short_form   ? 0xc5
             : extractps  ? 0x3a17
             : bits == 8  ? 0x3a14
             : bits == 16 ? 0x3a15
                          : 0x3a16;
  return u.kind == NONE &&
         x86_simd(o, vex, mm ? 0 : 0x66, code, wide, 128, 0, short_form ? d : s,
                  short_form ? s : d) &&
         x86_immediate(o, t, 1, 8);
}

/* Legacy blends and SHA256RNDS2 may spell out the implicit XMM0 input. */
static int x86_legacy_simd(X86Output *o, const char *op, Operand d, Operand s,
                           Operand t, Operand u) {
  static const X86VectorForm forms[] = {
      {"pblendvb", 0x66, 0x3810, V_128, 0},
      {"blendvps", 0x66, 0x3814, V_128, 0},
      {"blendvpd", 0x66, 0x3815, V_128, 0},
      {"sha1nexte", 0, 0x38c8, V_128, 0},
      {"sha1msg1", 0, 0x38c9, V_128, 0},
      {"sha1msg2", 0, 0x38ca, V_128, 0},
      {"sha256rnds2", 0, 0x38cb, V_128, 0},
      {"sha256msg1", 0, 0x38cc, V_128, 0},
      {"sha256msg2", 0, 0x38cd, V_128, 0},
      {"sha1rnds4", 0, 0x3acc, V_128 | V_IMM, 0},
      {"loadiwkey", 0xf3, 0x38dc, V_128 | V_REG, 0},
      {"aesenc128kl", 0xf3, 0x38dc, V_128 | V_MEM, 384},
      {"aesdec128kl", 0xf3, 0x38dd, V_128 | V_MEM, 384},
      {"aesenc256kl", 0xf3, 0x38de, V_128 | V_MEM, 512},
      {"aesdec256kl", 0xf3, 0x38df, V_128 | V_MEM, 512},
  };
  for (size_t i = 0; i < sizeof forms / sizeof *forms; ++i) {
    const X86VectorForm *f = forms + i;
    if (!strcmp(op, f->name)) {
      if ((f->code == 0x3810 || f->code == 0x3814 || f->code == 0x3815 ||
           f->code == 0x38cb) &&
          x86_vec(t, 128) && t.reg == 0) {
        t = (Operand){0};
      }
      return x86_form(o, 0, f, d, s, t, u);
    }
  }
  if (s.kind != NONE || t.kind != NONE || u.kind != NONE) {
    return 0;
  }
  static const char *const wide[] = {"aesencwide128kl", "aesdecwide128kl",
                                     "aesencwide256kl", "aesdecwide256kl"};
  for (int i = 0; i < 4; ++i) {
    if (!strcmp(op, wide[i])) {
      return x86_mem(d, i < 2 ? 384 : 512) &&
             x86_modrm(o, 0xf3, 0, 0x0f38d8, (Operand){.reg = i}, d);
    }
  }
  return 0;
}

static int x86_vector(X86Output *o, const char *op, Operand d, Operand s, Operand t,
                      Operand u) {
  int vex = *op == 'v';
  if (vex) {
    op++;
  }
  int sel = x86_simd_selector(&op, o->mode);
  if (sel < 0) return 0;
  Operand operands[] = {d, s, t, u};
  for (int i = 0; i < 4; ++i) {
    if ((vex && operands[i].kind == MM) || (!vex && operands[i].width == 256)) {
      return 0;
    }
  }
  if (!o->intel) {
    if (!strcmp(op, "pcmpestrmq")) {
      op = "pcmpestrm64";
    }
    if (!strcmp(op, "pcmpestriq")) {
      op = "pcmpestri64";
    }
  }
  /* Scalar loads and stores use the same move table for legacy and VEX.
   * They cannot match any of the arithmetic or extension forms below. */
  if (!strcmp(op, "movsd") || !strcmp(op, "movss")) {
    return u.kind == NONE && x86_vec_move(o, vex, op, d, s, t, sel);
  }
  for (size_t i = 0; i < sizeof simd_extra / sizeof *simd_extra; ++i) {
    if (*op == *simd_extra[i].name && !strcmp(op, simd_extra[i].name)) {
      X86VectorForm f = simd_extra[i];
      /* GFNI affine transforms require VEX.W=1 but no legacy REX.W. */
      if (!vex && (f.code == 0x3ace || f.code == 0x3acf)) {
        f.flags &= ~V_W;
      }
      if (o->mode != 64 && (f.flags & V_W) && !strncmp(op, "pcmpestr", 8)) {
        return 0;
      }
      return x86_form(o, vex, &f, d, s, t, u);
    }
  }
  if (!strncmp(op, "pinsr", 5) || !strncmp(op, "pextr", 5) ||
      !strcmp(op, "extractps")) {
    return x86_lane(o, vex, op, d, s, t, u, sel);
  }
  if (!vex && (!strcmp(op, "extrq") || !strcmp(op, "insertq"))) {
    int insert = op[0] == 'i', prefix = insert ? 0xf2 : 0x66;
    if (!x86_vec(d, 128)) {
      return 0;
    }
    if (t.kind == NONE && u.kind == NONE) {
      return x86_vec(s, 128) && x86_modrm(o, prefix, 0, 0x0f79, d, s);
    }
    return (insert ? x86_vec(s, 128) : u.kind == NONE) &&
           x86_modrm(o, prefix, 0, 0x0f78, insert ? d : (Operand){0}, insert ? s : d) &&
           x86_immediate(o, insert ? t : s, 1, 8) &&
           x86_immediate(o, insert ? u : t, 1, 8);
  }
  if (!vex && t.kind == NONE && u.kind == NONE) {
    if (!strcmp(op, "movntq")) {
      return x86_mem(d, 64) && s.kind == MM && x86_modrm(o, 0, 0, 0x0fe7, s, d);
    }
    if (!strcmp(op, "movntss") || !strcmp(op, "movntsd")) {
      int sd = op[6] == 'd';
      return x86_mem(d, sd ? 64 : 32) && x86_vec(s, 128) &&
             x86_modrm(o, sd ? 0xf2 : 0xf3, 0, 0x0f2b, s, d);
    }
    if (!strcmp(op, "maskmovq")) {
      return d.kind == MM && s.kind == MM && x86_modrm(o, 0, 0, 0x0ff7, d, s);
    }
    if (!strcmp(op, "movq2dq") || !strcmp(op, "movdq2q")) {
      int to_mm = op[3] == 'd';
      return x86_vec(d, to_mm ? 64 : 128) && x86_vec(s, to_mm ? 128 : 64) &&
             x86_modrm(o, to_mm ? 0xf2 : 0xf3, 0, 0x0fd6, d, s);
    }
    if (!strcmp(op, "cvtpi2ps") || !strcmp(op, "cvtpi2pd")) {
      return x86_vec(d, 128) && (s.kind == MM || x86_mem(s, 64)) &&
             x86_modrm(o, op[7] == 'd' ? 0x66 : 0, 0, 0x0f2a, d, s);
    }
    if (!strcmp(op, "cvtps2pi") || !strcmp(op, "cvtpd2pi") ||
        !strcmp(op, "cvttps2pi") || !strcmp(op, "cvttpd2pi")) {
      int trunc = op[3] == 't', pd = op[4 + trunc] == 'd';
      return d.kind == MM && (x86_vec(s, 128) || x86_mem(s, pd ? 128 : 64)) &&
             x86_modrm(o, pd ? 0x66 : 0, 0, trunc ? 0x0f2c : 0x0f2d, d, s);
    }
  }
  if (vex) {
    if (!strcmp(op, "ldmxcsr") || !strcmp(op, "stmxcsr")) {
      Operand group = {.reg = op[0] == 'l' ? 2 : 3};
      return x86_mem(d, 32) && s.kind == NONE && t.kind == NONE && u.kind == NONE &&
             x86_simd(o, 1, 0, 0xae, 0, 128, 0, group, d);
    }
    if (u.kind == XMM || u.kind == MEM) {
      return vex_four(o, op, d, s, t, u);
    }
    if (!o->intel) {
      if (!strcmp(op, "cvtneps2bf16x") || !strcmp(op, "cvtneps2bf16y")) {
        int width = op[strlen(op) - 1] == 'x' ? 128 : 256;
        if (!x86_mem(s, width)) {
          return 0;
        }
        s.width = width;
        op = "cvtneps2bf16";
      }
    }
    for (size_t i = 0; i < sizeof vex_extra / sizeof *vex_extra; i++) {
      const X86VectorForm *f = vex_extra + i;
      if (!strcmp(op, f->name)) {
        return x86_form(o, 1, f, d, s, t, u);
      }
    }
  }
  /* 3DNow! uses one shared opcode. The final selector follows the entire
   * ModR/M address, including any SIB and displacement, and is never a fixup. */
  if (d.kind == MM && t.kind == NONE && u.kind == NONE &&
      (s.kind == MM || x86_mem(s, 64))) {
    /* Cyrix extensions overlap SSE in long mode. PMULHRWC disambiguates
     * the Cyrix opcode from the identically named 3DNow! PMULHRW. */
    static const struct {
      const char *name;
      int code, memory;
    } cyrix[] = {{"paveb", 0x50, 0},    {"paddsiw", 0x51, 0},  {"pmagw", 0x52, 0},
                 {"pdistib", 0x54, 1},  {"psubsiw", 0x55, 0},  {"pmvzb", 0x58, 1},
                 {"pmulhrwc", 0x59, 0}, {"pmvnzb", 0x5a, 1},   {"pmvlzb", 0x5b, 1},
                 {"pmvgezb", 0x5c, 1},  {"pmulhriw", 0x5d, 0}, {"pmachriw", 0x5e, 1}};

    for (size_t i = 0; i < sizeof cyrix / sizeof *cyrix; ++i) {
      if (!strcmp(op, cyrix[i].name)) {
        return o->mode != 64 && (!cyrix[i].memory || s.kind == MEM) &&
               x86_modrm(o, 0, 0, 0x0f00 | cyrix[i].code, d, s);
      }
    }

    static const struct {
      const char *name;
      unsigned char selector;
    } packed[] = {
        {"pi2fw", 0x0c},    {"pi2fd", 0x0d},    {"pf2iw", 0x1c},    {"pf2id", 0x1d},
        {"pfrcpv", 0x86},   {"pfrsqrtv", 0x87}, {"pfnacc", 0x8a},   {"pfpnacc", 0x8e},
        {"pfcmpge", 0x90},  {"pfmin", 0x94},    {"pfrcp", 0x96},    {"pfrsqrt", 0x97},
        {"pfsub", 0x9a},    {"pfadd", 0x9e},    {"pfcmpgt", 0xa0},  {"pfmax", 0xa4},
        {"pfrcpit1", 0xa6}, {"pfrsqit1", 0xa7}, {"pfsubr", 0xaa},   {"pfacc", 0xae},
        {"pfcmpeq", 0xb0},  {"pfmul", 0xb4},    {"pfrcpit2", 0xb6}, {"pmulhrw", 0xb7},
        {"pswapd", 0xbb},   {"pavgusb", 0xbf}};

    for (size_t i = 0; i < sizeof packed / sizeof *packed; i++) {
      if (!strcmp(op, packed[i].name)) {
        /* The two Cyrix extensions have no long-mode encoding. */
        if (o->mode == 64 &&
            (packed[i].selector == 0x86 || packed[i].selector == 0x87)) {
          return 0;
        }
        if (!x86_modrm(o, 0, 0, 0x0f0f, d, s)) {
          return 0;
        }
        o->bytes[o->n++] = packed[i].selector;
        return 1;
      }
    }
  }
  if (!strcmp(op, "movddup")) {
    return d.kind == XMM && t.kind == NONE && u.kind == NONE &&
           (x86_vec(s, d.width) || x86_mem(s, d.width == 128 ? 64 : 256)) &&
           x86_simd(o, vex, 0xf2, 0x12, 0, d.width, 0, d, s);
  }
  for (size_t i = 0; i < sizeof x86_forms / sizeof *x86_forms; ++i) {
    const X86VectorForm *f = x86_forms + i;
    if (*op == *f->name && !strcmp(op, f->name)) {
      if (vex && (f->code == 0x380c || f->code == 0x380d) && t.kind == IMM) {
        X86VectorForm alternate = {op, 0x66, 0x3a04 | (f->code & 1), V_IMM, 0};
        return x86_form(o, vex, &alternate, d, s, t, u);
      }
      return x86_form(o, vex, f, d, s, t, u);
    }
  }
  if (!vex && x86_legacy_simd(o, op, d, s, t, u)) {
    return 1;
  }
  if (u.kind != NONE) {
    return 0;
  }
  if (vex && (!strcmp(op, "extractf128") || !strcmp(op, "extracti128") ||
              !strcmp(op, "cvtps2ph"))) {
    int convert = op[0] == 'c';
    return s.kind == XMM && (convert || s.width == 256) &&
           (x86_vec(d, 128) || x86_mem(d, convert ? s.width / 2 : 128)) &&
           x86_simd(o, 1, 0x66,
                    convert        ? 0x3a1d
                    : op[7] == 'f' ? 0x3a19
                                   : 0x3a39,
                    0, s.width, 0, s, d) &&
           x86_immediate(o, t, 1, 8);
  }
  if (vex && (!strcmp(op, "maskmovps") || !strcmp(op, "maskmovpd") ||
              !strcmp(op, "pmaskmovd") || !strcmp(op, "pmaskmovq"))) {
    int store = d.kind == MEM, integer = op[0] == 'p';
    Operand reg = store ? t : d, rm = store ? d : t;
    int code = integer ? 0x388c + 2 * store : 0x382c + (op[8] == 'd') + 2 * store;
    return reg.kind == XMM && x86_vec(s, reg.width) && x86_mem(rm, reg.width) &&
           x86_simd(o, 1, 0x66, code, op[8] == 'q', reg.width, s.reg, reg, rm);
  }
  if (vex && *op == 'f') {
    return x86_fma(o, op, d, s, t);
  }
  if (!strncmp(op, "ps", 2) && strcmp(op, "pshufw")) {
    return x86_packed_shift(o, vex, op, d, s, t);
  }
  if (!strcmp(op, "pshufw")) {
    return d.kind == MM && (s.kind == MM || x86_mem(s, 64)) &&
           x86_simd(o, 0, 0, 0x70, 0, 64, 0, d, s) && x86_immediate(o, t, 1, 8);
  }
  if (!strcmp(op, "cvtsi2sd") || !strcmp(op, "cvtsi2ss")) {
    Operand rm = vex ? t : s;
    return x86_vec(d, 128) && (vex ? x86_vec(s, 128) : t.kind == NONE) &&
           (rm.width == 32 || (o->mode == 64 && rm.width == 64)) &&
           x86_rm(rm, rm.width) &&
           x86_simd(o, vex, op[7] == 'd' ? 0xf2 : 0xf3, 0x2a, rm.width == 64, 128,
                    vex ? s.reg : 0, d, rm);
  }
  if (!strcmp(op, "movd") || !strcmp(op, "movq")) {
    int w = op[3] == 'q' ? 64 : 32;
    if (t.kind != NONE || u.kind != NONE || d.width == 256 || s.width == 256) {
      return 0;
    }
    if (sel == SIMD_STORE || sel == SIMD_LOAD) {
      if (d.kind != s.kind || (d.kind != MM && d.kind != XMM)) return 0;
      if (sel == SIMD_STORE) {
        return x86_simd(o, vex, d.kind == MM ? 0 : 0x66,
                        d.kind == MM ? 0x7f : 0xd6, 0, 128, 0, s, d);
      }
    }
    if (w == 64 && sel != SIMD_RM64) {
      if (d.kind == MM && (s.kind == MM || x86_mem(s, 64))) {
        return x86_simd(o, 0, 0, 0x6f, 0, 64, 0, d, s);
      }
      if (s.kind == MM && x86_mem(d, 64)) {
        return x86_simd(o, 0, 0, 0x7f, 0, 64, 0, s, d);
      }
      if (!sel && vex && d.kind == XMM && s.kind == XMM && d.reg < 8 && s.reg >= 8) {
        return x86_simd(o, 1, 0x66, 0xd6, 0, 128, 0, s, d);
      }
      if (d.kind == XMM && (s.kind == XMM || x86_mem(s, 64))) {
        return x86_simd(o, vex, 0xf3, 0x7e, 0, 128, 0, d, s);
      }
      if (s.kind == XMM && x86_mem(d, 64)) {
        return x86_simd(o, vex, 0x66, 0xd6, 0, 128, 0, s, d);
      }
    }
    int store = s.kind == XMM || s.kind == MM;
    Operand reg = store ? s : d, rm = store ? d : s;
    return (reg.kind == MM || reg.kind == XMM) && x86_rm(rm, w) &&
           x86_simd(o, vex, reg.kind == MM ? 0 : 0x66, store ? 0x7e : 0x6e, w == 64,
                    128, 0, reg, rm);
  }
  if (!strcmp(op, "movmskps") || !strcmp(op, "movmskpd") || !strcmp(op, "pmovmskb")) {
    int packed = op[0] == 'p';
    return t.kind == NONE && u.kind == NONE && d.kind == REG && d.width >= 32 &&
           (s.kind == XMM || (packed && s.kind == MM)) &&
           x86_simd(o, vex, (packed ? s.kind == XMM : op[7] == 'd') ? 0x66 : 0,
                    packed ? 0xd7 : 0x50, sel == SIMD_W1 || d.width == 64, s.width, 0,
                    d, s);
  }
  if (!strcmp(op, "cvtss2si") || !strcmp(op, "cvtsd2si") || !strcmp(op, "cvttss2si") ||
      !strcmp(op, "cvttsd2si")) {
    int trunc = op[3] == 't', wide = op[4 + trunc] == 'd';
    return t.kind == NONE && d.kind == REG && d.width >= 32 &&
           (x86_vec(s, 128) || x86_mem(s, wide ? 64 : 32)) &&
           x86_simd(o, vex, wide ? 0xf2 : 0xf3, trunc ? 0x2c : 0x2d, d.width == 64, 128,
                    0, d, s);
  }
  return u.kind == NONE && x86_vec_move(o, vex, op, d, s, t, sel);
}

/* BMI reuses VEX with L=0 and W selecting the general-purpose register size. */
static int x86_bmi(X86Output *o, const char *op, Operand d, Operand s, Operand t) {
  if (t.kind == NONE && (!strncmp(op, "crc32", 5) || !strncmp(op, "movbe", 5))) {
    int crc = *op == 'c', store = !crc && d.kind == MEM;
    Operand reg = store ? s : d, rm = store ? d : s;
    int bits = crc ? rm.width : reg.width;
    if (op[5]) {
      if (o->intel || op[6]) {
        return 0;
      }
      int width = op[5] == 'b'   ? 8
                  : op[5] == 'w' ? 16
                  : op[5] == 'l' ? 32
                  : op[5] == 'q' ? 64
                                 : 0;
      if (!width || (bits > 0 && bits != width)) {
        return 0;
      }
      bits = width;
    }
    if (reg.kind != REG) {
      return 0;
    }
    if (!crc) {
      return bits >= 16 && x86_mem(rm, bits) &&
             x86_modrm(o, 0, bits, 0x0f38f0 + store, reg, rm);
    }
    if ((reg.width != 32 && reg.width != 64) || !x86_rm(rm, bits) ||
        !(bits == 8 || bits == reg.width || (bits == 16 && reg.width == 32))) {
      return 0;
    }
    /* CRC32 selects the source width with 66 before the mandatory F2. */
    if ((bits == 16 && o->mode != 16) || (bits == 32 && o->mode == 16)) {
      o->bytes[o->n++] = 0x66;
    }
    return x86_modrm(o, 0xf2, reg.width == 64 ? 64 : 0, bits == 8 ? 0x0f38f0 : 0x0f38f1,
                     reg, rm);
  }
  if (!strcmp(op, "encodekey128") || !strcmp(op, "encodekey256")) {
    return t.kind == NONE && d.kind == REG && s.kind == REG && d.width == 32 &&
           s.width == 32 &&
           x86_modrm(o, 0xf3, 0, op[9] == '1' ? 0x0f38fa : 0x0f38fb, d, s);
  }
  if (o->mode == 64 && !strncmp(op, "cmp", 3)) {
    size_t n = strlen(op);
    if (n < 8 || n > 10 || strcmp(op + n - 4, "xadd")) {
      return 0;
    }
    char suffix[4] = {0};
    memcpy(suffix, op + 3, n - 7);
    int cc = x86_condition(suffix);
    return cc >= 0 && s.kind == REG && (s.width == 32 || s.width == 64) &&
           t.kind == REG && t.width == s.width && x86_mem(d, s.width) &&
           x86_simd(o, 1, 0x66, 0x38e0 + cc, s.width == 64, 128, t.reg, s, d);
  }
  int w = d.width;
  if (d.kind != REG || w < 32) {
    return 0;
  }

  static const struct {
    const char *name;
    int prefix, code, swap;
  } forms[] = {
      {"andn", 0, 0x38f2, 0},    {"bzhi", 0, 0x38f5, 1},    {"pdep", 0xf2, 0x38f5, 0},
      {"pext", 0xf3, 0x38f5, 0}, {"mulx", 0xf2, 0x38f6, 0}, {"bextr", 0, 0x38f7, 1},
      {"shlx", 0x66, 0x38f7, 1}, {"sarx", 0xf3, 0x38f7, 1}, {"shrx", 0xf2, 0x38f7, 1}};

  if (!strcmp(op, "rorx")) {
    return x86_rm(s, w) && x86_simd(o, 1, 0xf2, 0x3af0, w == 64, 128, 0, d, s) &&
           x86_immediate(o, t, 1, 8);
  }
  int digit = !strcmp(op, "blsr")     ? 1
              : !strcmp(op, "blsmsk") ? 2
              : !strcmp(op, "blsi")   ? 3
                                      : 0;
  if (digit) {
    return t.kind == NONE && x86_rm(s, w) &&
           x86_simd(o, 1, 0, 0x38f3, w == 64, 128, d.reg, (Operand){.reg = digit}, s);
  }
  for (size_t i = 0; i < sizeof forms / sizeof *forms; i++) {
    if (!strcmp(op, forms[i].name)) {
      Operand v = forms[i].swap ? t : s, rm = forms[i].swap ? s : t;
      return v.kind == REG && v.width == w && x86_rm(rm, w) &&
             x86_simd(o, 1, forms[i].prefix, forms[i].code, w == 64, 128, v.reg, d, rm);
    }
  }
  return 0;
}

/* Opmask instructions use VEX. L encodes the presence of the third mask
 * register, while W and pp select the element size. */
static int x86_mask(X86Output *o, const char *op, Operand d, Operand s, Operand t) {
  /* Knights Corner uses unsuffixed two-operand masks with VEX.L=0. */
  if (o->mode == 64) {
    static const char *const knc[] = {"kand", "kandn",      "kandnr",
                                      "knot", "kor",        "kxnor",
                                      "kxor", "kmerge2l1h", "kmerge2l1l"};
    if (d.kind == KREG && s.kind == KREG && t.kind == NONE) {
      for (size_t i = 0; i < sizeof knc / sizeof *knc; ++i) {
        if (!strcmp(op, knc[i])) {
          return x86_simd(o, 1, 0, 0x41 + i, 0, 128, 0, d, s);
        }
      }
      if (!strcmp(op, "kortest")) {
        return x86_simd(o, 1, 0, 0x98, 0, 128, 0, d, s);
      }
    }
    if (!strcmp(op, "kmov") && d.kind != MEM && s.kind != MEM) {
      op = "kmovw";
    }
    if (!strcmp(op, "kconcath") || !strcmp(op, "kconcatl")) {
      return d.kind == REG && d.width == 64 && s.kind == KREG && t.kind == KREG &&
             x86_simd(o, 1, 0, op[7] == 'h' ? 0x95 : 0x97, 0, 128, s.reg, d, t);
    }
    if (!strcmp(op, "kextract")) {
      return d.kind == KREG && s.kind == REG && s.width == 64 &&
             x86_simd(o, 1, 0x66, 0x3a3e, 0, 128, 0, d, s) && x86_immediate(o, t, 1, 8);
    }
  }
  size_t n = strlen(op);
  if (n < 4) {
    return 0;
  }
  char suffix = op[n - 1];
  int bits = suffix == 'b'   ? 8
             : suffix == 'w' ? 16
             : suffix == 'd' ? 32
             : suffix == 'q' ? 64
                             : 0;
  if (!bits) {
    return 0;
  }
  int prefix = bits == 8 || bits == 32 ? 0x66 : 0, w = bits >= 32;
  if (n == 5 && !strncmp(op, "kmov", 4)) {
    if (t.kind != NONE) {
      return 0;
    }
    if (d.kind == REG || s.kind == REG) {
      int store = d.kind == REG;
      Operand gpr = store ? d : s, mask = store ? s : d;
      if (mask.kind != KREG || gpr.width != (bits == 64 ? 64 : 32)) {
        return 0;
      }
      return x86_simd(o, 1, w ? 0xf2 : prefix, store ? 0x93 : 0x92, bits == 64, 128, 0,
                      d, s);
    }
    int store = d.kind == MEM;
    Operand reg = store ? s : d, rm = store ? d : s;
    return reg.kind == KREG && (rm.kind == KREG || x86_mem(rm, bits)) &&
           x86_simd(o, 1, prefix, store ? 0x91 : 0x90, w, 128, 0, reg, rm);
  }
  if (d.kind != KREG || s.kind != KREG) {
    return 0;
  }
  if (n == 8 && (!strncmp(op, "kshiftl", 7) || !strncmp(op, "kshiftr", 7))) {
    int code = 0x3a30 + (op[6] == 'l' ? 2 : 0) + (bits >= 32);
    return x86_simd(o, 1, 0x66, code, bits == 16 || bits == 64, 128, 0, d, s) &&
           x86_immediate(o, t, 1, 8);
  }
  if (!strcmp(op, "kunpckbw") || !strcmp(op, "kunpckwd") || !strcmp(op, "kunpckdq")) {
    return t.kind == KREG &&
           x86_simd(o, 1, bits == 16 ? 0x66 : 0, 0x4b, bits == 64, 256, s.reg, d, t);
  }

  static const struct {
    const char *name;
    int code, binary;
  } forms[] = {{"kand", 0x41, 1}, {"kandn", 0x42, 1},   {"knot", 0x44, 0},
               {"kor", 0x45, 1},  {"kxnor", 0x46, 1},   {"kxor", 0x47, 1},
               {"kadd", 0x4a, 1}, {"kortest", 0x98, 0}, {"ktest", 0x99, 0}};

  for (size_t i = 0; i < sizeof forms / sizeof *forms; ++i) {
    if (strlen(forms[i].name) != n - 1 || strncmp(op, forms[i].name, n - 1)) {
      continue;
    }
    int binary = forms[i].binary;
    return t.kind == (binary ? KREG : NONE) &&
           x86_simd(o, 1, prefix, forms[i].code, w, binary ? 256 : 128,
                    binary ? s.reg : 0, d, binary ? t : s);
  }
  return 0;
}
