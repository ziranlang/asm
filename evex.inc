#ifndef ZIRAN_ASM_EVEX_INC
#define ZIRAN_ASM_EVEX_INC

/* EVEX disp8 encodes a signed multiple of the memory tuple size. Absolute,
 * RIP-relative and relocatable addresses always keep the full displacement. */
static int evex_address(X86Output *o, Operand reg, Operand rm, int tuple) {
  if (rm.kind != MEM || rm.symbol || rm.base == 16 ||
      (rm.base < 0 && (o->address != 16 || rm.index < 0))) {
    return x86_address(o, reg, rm);
  }
  int64_t scaled = rm.value / tuple;
  if (rm.value % tuple == 0 && scaled >= -128 && scaled <= 127) {
    rm.value = scaled;
    return x86_address(o, reg, rm);
  }
  /* A small unaligned byte offset cannot use mod=01. Keep the shared
   * address writer's SIB and replace just the mode and displacement. */
  int modrm = o->n;
  if (!x86_address(o, reg, rm)) {
    return 0;
  }
  if ((o->bytes[modrm] & 0xc0) == 0x40) {
    o->bytes[modrm] += 0x40;
    o->n = o->disp;
    x86_little(o, rm.value, o->address == 16 ? 2 : 4);
  }
  return 1;
}

/* P0.X encodes bit 4 of a register r/m or bit 3 of a SIB index. All
 * extension bits (including V') are inverted on the wire. */
static int evex_emit(X86Output *o, unsigned prefix, unsigned code, int w, int width,
                     int v, Operand reg, Operand rm, Operand dst, int tuple) {
  int map = code < 256 ? 1 : code >> 8 == 0x38 ? 2 : code >> 8 == 0x3a ? 3 : code >> 8;
  int pp = prefix == 0x66 ? 1 : prefix == 0xf3 ? 2 : prefix == 0xf2 ? 3 : 0;
  int ll = width == 512 ? 2 : width == 256 ? 1 : 0;
  /* For a register source EVEX.b repurposes L'L as the rounding mode.
   * SAE-only forms use the canonical zero L'L encoding. */
  if (dst.rounding) ll = dst.rounding == RC_SAE ? 0 : dst.rounding - RC_RN;
  int b = rm.kind == MEM ? rm.base >= 8 && rm.base < 16 : !!(rm.reg & 8);
  int x = rm.kind == MEM ? rm.index >= 8 : !!(rm.reg & 16);
  int extensions = ((reg.reg & 8) << 4) | (x << 6) | (b << 5) | (reg.reg & 16);
  o->bytes[o->n++] = 0x62;
  o->bytes[o->n++] = (0xf0 ^ extensions) | map;
  o->bytes[o->n++] = (w << 7) | ((15 - (v & 15)) << 3) | 4 | pp;
  o->bytes[o->n++] =
      (dst.zero << 7) | (ll << 5) | ((rm.broadcast || dst.rounding) << 4) |
      ((v < 16) << 3) | dst.mask;
  o->bytes[o->n++] = (unsigned char)code;
  return evex_address(o, reg, rm, tuple);
}

enum {
  E_BCAST = 1 << 12, /* Memory is a full vector or a W-selected element. */
  E_MASK_RESULT = 1 << 13,
  E_NO_MASK = 1 << 14,
  E_512 = 1 << 15,
  E_ER = 1 << 22,
  E_SAE = 1 << 23
};

/* Only the shared forms with an EVEX encoding are eligible. In particular,
 * VEX.WIG is often a mandatory element-size selector under EVEX. */
static int evex_shared(X86VectorForm *f) {
  static const struct {
    unsigned first, last, flags;
  } ranges[] = {/* Packed integer compares write a mask instead of a vector. */
                {0x64, 0x65, E_MASK_RESULT},
                {0x74, 0x75, E_MASK_RESULT},
                {0x66, 0x66, E_MASK_RESULT | E_BCAST},
                {0x76, 0x76, E_MASK_RESULT | E_BCAST},
                {0x3829, 0x3829, E_MASK_RESULT | V_W | E_BCAST},
                {0x3837, 0x3837, E_MASK_RESULT | V_W | E_BCAST},
                /* Full vectors and optional dword/qword broadcasts. */
                {0x6c, 0x6d, V_W | E_BCAST},
                {0xd4, 0xd4, V_W | E_BCAST},
                {0xf4, 0xf4, V_W | E_BCAST},
                {0xfb, 0xfb, V_W | E_BCAST},
                {0x380d, 0x380d, V_W | E_BCAST},
                {0x3828, 0x3828, V_W | E_BCAST},
                {0x3a00, 0x3a01, V_W | E_BCAST},
                {0x5b, 0x5b, E_BCAST},
                {0x62, 0x62, E_BCAST},
                {0x6a, 0x6b, E_BCAST},
                {0xfa, 0xfa, E_BCAST},
                {0xfe, 0xfe, E_BCAST},
                {0x380c, 0x380c, E_BCAST},
                {0x3816, 0x3816, E_BCAST},
                {0x381e, 0x381e, E_BCAST},
                {0x382b, 0x382b, E_BCAST},
                {0x3836, 0x3836, E_BCAST},
                {0x3839, 0x3839, E_BCAST},
                {0x383b, 0x383b, E_BCAST},
                {0x383d, 0x383d, E_BCAST},
                {0x383f, 0x3840, E_BCAST},
                {0x3845, 0x3847, E_BCAST},
                /* Byte/word operations and fixed-size tuples do not use EVEX.b. */
                {0x3819, 0x3819, V_W},
                {0x3859, 0x3859, V_W},
                {0xf6, 0xf6, E_NO_MASK},
                {0x382a, 0x382a, E_NO_MASK},
                {0x60, 0x61, 0},
                {0x63, 0x63, 0},
                {0x67, 0x69, 0},
                {0xd5, 0xd5, 0},
                {0xd8, 0xda, 0},
                {0xdc, 0xde, 0},
                {0xe0, 0xe0, 0},
                {0xe3, 0xe5, 0},
                {0xe8, 0xea, 0},
                {0xec, 0xee, 0},
                {0xf5, 0xf5, 0},
                {0xf8, 0xf9, 0},
                {0xfc, 0xfd, 0},
                {0x3800, 0x3800, 0},
                {0x3804, 0x3804, 0},
                {0x380b, 0x380b, 0},
                {0x3813, 0x3813, 0},
                {0x3818, 0x3818, 0},
                {0x381c, 0x381d, 0},
                {0x3820, 0x3825, 0},
                {0x3830, 0x3835, 0},
                {0x3838, 0x3838, 0},
                {0x383a, 0x383a, 0},
                {0x383c, 0x383c, 0},
                {0x383e, 0x383e, 0},
                {0x3858, 0x3858, 0},
                {0x3878, 0x3879, 0},
                {0x3a0f, 0x3a0f, 0}};

  unsigned code = f->code;
  switch (code) {
  case 0x51: case 0x58: case 0x59: case 0x5c: case 0x5e:
    f->flags |= E_ER;
    break;
  case 0x2e: case 0x2f: case 0x5d: case 0x5f: case 0xc2: case 0x3813:
    f->flags |= E_SAE;
    break;
  case 0x5a: /* Widening float conversions only suppress exceptions. */
    f->flags |= f->prefix == 0 || f->prefix == 0xf3 ? E_SAE : E_ER;
    break;
  case 0x5b:
    f->flags |= f->prefix == 0xf3 ? E_SAE : E_ER;
    break;
  case 0xe6: /* Signed dword to double is exact. */
    if (f->prefix != 0xf3) f->flags |= f->prefix == 0x66 ? E_SAE : E_ER;
    break;
  }
  if (code == 0x14 || code == 0x15 || code == 0x51 || (code >= 0x54 && code <= 0x5a) ||
      (code >= 0x5c && code <= 0x5f) || code == 0xc2 || code == 0xc6) {
    if (f->prefix == 0x66 || f->prefix == 0xf2) {
      f->flags |= V_W;
    }
    if (!(f->flags & V_128)) {
      f->flags |= E_BCAST;
    }
    if (code == 0xc2) {
      f->flags |= E_MASK_RESULT;
    }
    return 1;
  }
  if (code == 0x2e || code == 0x2f || code == 0x3a21) {
    f->flags |= E_NO_MASK | (f->bits == 64 ? V_W : 0);
    return 1;
  }
  if (code == 0xe6) {
    f->flags |= E_BCAST | (f->prefix == 0xf3 ? 0 : V_W);
    return 1;
  }
  if (code == 0x70) {
    if (f->prefix == 0x66) {
      f->flags |= E_BCAST;
    }
    return 1;
  }
  if (code == 0x12 || code == 0x16) {
    if (f->flags & V_REG) {
      f->flags |= E_NO_MASK;
      return 1;
    }
    return f->prefix == 0xf3;
  }
  for (size_t i = 0; i < sizeof ranges / sizeof *ranges; i++) {
    if (code >= ranges[i].first && code <= ranges[i].last) {
      f->flags |= ranges[i].flags;
      return 1;
    }
  }
  return 0;
}

/* Additional EVEX-only families use the same descriptor as vector.inc. */
#define E_FORM(name, code, flags) {#name, 0x66, code, flags, 0}
#define E_PAIR(a, b, code, flags)                                                      \
  E_FORM(a, code, (flags) | E_BCAST), E_FORM(b, code, (flags) | E_BCAST | V_W)
#define E_WORD(a, b, code, flags) E_FORM(a, code, flags), E_FORM(b, code, (flags) | V_W)
#define E_CMP(a, b, code, flags)                                                       \
  E_WORD(a, b, code, V_SRC | V_IMM | E_MASK_RESULT | (flags))
#define E_NARROW(name, code, divisor) {#name, 0xf3, code, E_REVERSE, divisor}
#define E_PACK(name, code)                                                             \
  E_NARROW(name##wb, code, 2), E_NARROW(name##db, code + 1, 4),                        \
      E_NARROW(name##qb, code + 2, 8), E_NARROW(name##dw, code + 3, 2),                \
      E_NARROW(name##qw, code + 4, 4), E_NARROW(name##qd, code + 5, 2)
#define E_LANES(type, code)                                                            \
  {"insert" #type "32x4", 0x66, code, V_SRC | V_256 | V_IMM | E_LANE, 128},            \
      {"insert" #type "64x2", 0x66, code, V_SRC | V_256 | V_IMM | E_LANE | V_W, 128},  \
      {"insert" #type "32x8", 0x66, code + 2, V_SRC | E_512 | V_IMM | E_LANE, 256},    \
      {"insert" #type "64x4", 0x66, code + 2, V_SRC | E_512 | V_IMM | E_LANE | V_W,    \
       256},                                                                           \
      {"extract" #type "32x4", 0x66, code + 1, V_256 | V_IMM | E_REVERSE | E_LANE,     \
       128},                                                                           \
      {"extract" #type "64x2", 0x66, code + 1,                                         \
       V_256 | V_IMM | E_REVERSE | E_LANE | V_W, 128},                                 \
      {"extract" #type "32x8", 0x66, code + 3, E_512 | V_IMM | E_REVERSE | E_LANE,     \
       256},                                                                           \
      {"extract" #type "64x4", 0x66, code + 3,                                         \
       E_512 | V_IMM | E_REVERSE | E_LANE | V_W, 256}

enum {
  E_REVERSE = 1 << 16,
  E_LANE = 1 << 17,
  E_ELEMENT = 1 << 18,
  E_KSRC = 1 << 19,
  E_HALF = 1 << 20, /* The smaller element is 16 bits, including 4:1 narrowing. */
  E_COMPLEX = 1 << 21
};

/* FP16 map 5/6 opcodes use the map number in the high byte. Packed
 * arithmetic broadcasts one half, complex arithmetic a pair of halves. */
#define H_PAIR(name, pp, packed, scalar, flags)                                        \
  {#name "ph", pp, packed, E_HALF | E_BCAST | (flags), 0},                             \
      {#name "sh", pp, scalar, V_SRC | V_128 | (flags), 16}
#define H_ARITH(name, code, flags)                                                     \
  {#name "ph", 0, code, E_HALF | E_BCAST | (flags), 0},                                \
      {#name "sh", 0xf3, code, V_SRC | V_128 | (flags), 16}
#define H_COMPLEX(name, pp, code)                                                      \
  {#name "ph", pp, code, E_COMPLEX | E_ER | V_SRC | E_BCAST, 0},                              \
      {#name "sh", pp, code + 1, E_COMPLEX | E_ER | V_SRC | V_128, 32}
#define H_WIDEN(name, pp, code, bits, rc)                                                  \
  {#name, pp, code, E_HALF | E_BCAST | V_WIDEN | rc, bits}
#define H_WORD(name, pp, code, rc) {#name, pp, code, E_HALF | E_BCAST | rc, 0}

#define E_SCALAR(name, code, flags)                                                    \
  {#name "ss", 0x66, code, V_128 | V_SRC | (flags), 32},                               \
      {#name "sd", 0x66, code, V_128 | V_SRC | V_W | (flags), 64}
#define E_GROUP(name, code, length) {#name, 0xf2, code, V_SRC | V_MEM | length, 128}

static const X86VectorForm evex_forms[] = {
    E_SCALAR(scalef, 0x382d, E_ER),
    E_SCALAR(getexp, 0x3843, E_SAE),
    E_SCALAR(rcp14, 0x384d, 0),
    E_SCALAR(rsqrt14, 0x384f, 0),
    E_SCALAR(rcp28, 0x38cb, E_SAE),
    E_SCALAR(rsqrt28, 0x38cd, E_SAE),
    E_SCALAR(getmant, 0x3a27, V_IMM | E_SAE),
    E_SCALAR(range, 0x3a51, V_IMM | E_SAE),
    E_SCALAR(fixupimm, 0x3a55, V_IMM | E_SAE),
    E_SCALAR(reduce, 0x3a57, V_IMM | E_SAE),
    {"rndscaless", 0x66, 0x3a0a, V_128 | V_SRC | V_IMM | E_SAE, 32},
    {"rndscalesd", 0x66, 0x3a0b, V_128 | V_SRC | V_IMM | V_W | E_SAE, 64},
    {"fpclassss", 0x66, 0x3a67, V_128 | E_MASK_RESULT | V_IMM, 32},
    {"fpclasssd", 0x66, 0x3a67, V_128 | E_MASK_RESULT | V_IMM | V_W, 64},
    E_PAIR(exp2ps, exp2pd, 0x38c8, E_512 | E_SAE),
    E_PAIR(rcp28ps, rcp28pd, 0x38ca, E_512 | E_SAE),
    E_PAIR(rsqrt28ps, rsqrt28pd, 0x38cc, E_512 | E_SAE),
    E_GROUP(p4dpwssd, 0x3852, E_512),
    E_GROUP(p4dpwssds, 0x3853, E_512),
    E_GROUP(4fmaddps, 0x389a, E_512),
    E_GROUP(4fmaddss, 0x389b, V_128),
    E_GROUP(4fnmaddps, 0x38aa, E_512),
    E_GROUP(4fnmaddss, 0x38ab, V_128),
    {"p2intersectd", 0xf2, 0x3868, V_SRC | E_MASK_RESULT | E_NO_MASK | E_BCAST, 0},
    {"p2intersectq", 0xf2, 0x3868, V_SRC | E_MASK_RESULT | E_NO_MASK | E_BCAST | V_W,
     0},
    {"dpbf16ps", 0xf3, 0x3852, V_SRC | E_BCAST, 0},
    {"cvtne2ps2bf16", 0xf2, 0x3872, V_SRC | E_BCAST, 0},
    H_ARITH(add, 0x558, V_SRC | E_ER),
    H_ARITH(sub, 0x55c, V_SRC | E_ER),
    H_ARITH(mul, 0x559, V_SRC | E_ER),
    H_ARITH(div, 0x55e, V_SRC | E_ER),
    H_ARITH(min, 0x55d, V_SRC | E_SAE),
    H_ARITH(max, 0x55f, V_SRC | E_SAE),
    H_ARITH(sqrt, 0x551, E_ER),
    H_ARITH(cmp, 0x3ac2, V_SRC | E_MASK_RESULT | V_IMM | E_SAE),
    H_PAIR(getexp, 0x66, 0x642, 0x643, E_SAE),
    H_PAIR(rcp, 0x66, 0x64c, 0x64d, 0),
    H_PAIR(rsqrt, 0x66, 0x64e, 0x64f, 0),
    H_PAIR(scalef, 0x66, 0x62c, 0x62d, V_SRC | E_ER),
    H_PAIR(getmant, 0, 0x3a26, 0x3a27, V_IMM | E_SAE),
    H_PAIR(reduce, 0, 0x3a56, 0x3a57, V_IMM | E_SAE),
    H_PAIR(rndscale, 0, 0x3a08, 0x3a0a, V_IMM | E_SAE),
    H_COMPLEX(fmaddc, 0xf3, 0x656),
    H_COMPLEX(fcmaddc, 0xf2, 0x656),
    H_COMPLEX(fmulc, 0xf3, 0x6d6),
    H_COMPLEX(fcmulc, 0xf2, 0x6d6),
    {"fpclassph", 0, 0x3a66, E_HALF | E_BCAST | E_MASK_RESULT | V_IMM, 0},
    {"fpclasssh", 0, 0x3a67, V_128 | E_MASK_RESULT | V_IMM, 16},
    {"comish", 0, 0x52f, V_128 | E_NO_MASK | E_SAE, 16},
    {"ucomish", 0, 0x52e, V_128 | E_NO_MASK | E_SAE, 16},
    {"cvtsd2sh", 0xf2, 0x55a, V_SRC | V_128 | V_W | E_ER, 64},
    {"cvtsh2sd", 0xf3, 0x55a, V_SRC | V_128 | E_SAE, 16},
    {"cvtss2sh", 0, 0x51d, V_SRC | V_128 | E_ER, 32},
    {"cvtsh2ss", 0, 0x613, V_SRC | V_128 | E_SAE, 16},
    H_WIDEN(cvtph2psx, 0x66, 0x613, 64, E_SAE),
    H_WIDEN(cvtph2pd, 0, 0x55a, 32, E_SAE),
    H_WIDEN(cvtph2dq, 0x66, 0x55b, 64, E_ER),
    H_WIDEN(cvttph2dq, 0xf3, 0x55b, 64, E_SAE),
    H_WIDEN(cvtph2udq, 0, 0x579, 64, E_ER),
    H_WIDEN(cvttph2udq, 0, 0x578, 64, E_SAE),
    H_WIDEN(cvtph2qq, 0x66, 0x57b, 32, E_ER),
    H_WIDEN(cvttph2qq, 0x66, 0x57a, 32, E_SAE),
    H_WIDEN(cvtph2uqq, 0x66, 0x579, 32, E_ER),
    H_WIDEN(cvttph2uqq, 0x66, 0x578, 32, E_SAE),
    H_WORD(cvtph2w, 0x66, 0x57d, E_ER),
    H_WORD(cvtph2uw, 0, 0x57d, E_ER),
    H_WORD(cvttph2w, 0x66, 0x57c, E_SAE),
    H_WORD(cvttph2uw, 0, 0x57c, E_SAE),
    H_WORD(cvtw2ph, 0xf3, 0x57d, E_ER),
    H_WORD(cvtuw2ph, 0xf2, 0x57d, E_ER),
    {"cvtdq2ph", 0, 0x55b, E_BCAST | V_NARROW | E_ER, 0},
    {"cvtudq2ph", 0xf2, 0x57a, E_BCAST | V_NARROW | E_ER, 0},
    {"cvtps2phx", 0x66, 0x51d, E_BCAST | V_NARROW | E_ER, 0},
    {"cvtpd2ph", 0x66, 0x55a, E_BCAST | V_NARROW | V_W | E_HALF | E_ER, 0},
    {"cvtqq2ph", 0, 0x55b, E_BCAST | V_NARROW | V_W | E_HALF | E_ER, 0},
    {"cvtuqq2ph", 0xf2, 0x57a, E_BCAST | V_NARROW | V_W | E_HALF | E_ER, 0},
    {"cvtps2udq", 0, 0x79, E_BCAST | E_ER, 0},
    {"cvttps2udq", 0, 0x78, E_BCAST | E_SAE, 0},
    {"cvtpd2udq", 0, 0x79, E_BCAST | V_W | V_NARROW | E_ER, 0},
    {"cvttpd2udq", 0, 0x78, E_BCAST | V_W | V_NARROW | E_SAE, 0},
    {"cvtudq2ps", 0xf2, 0x7a, E_BCAST | E_ER, 0},
    {"cvtudq2pd", 0xf3, 0x7a, E_BCAST | V_WIDEN, 64},
    {"cvtqq2ps", 0, 0x5b, E_BCAST | V_W | V_NARROW | E_ER, 0},
    {"cvtqq2pd", 0xf3, 0xe6, E_BCAST | V_W | E_ER, 0},
    {"cvtuqq2ps", 0xf2, 0x7a, E_BCAST | V_W | V_NARROW | E_ER, 0},
    {"cvtuqq2pd", 0xf3, 0x7a, E_BCAST | V_W | E_ER, 0},
    {"cvtps2qq", 0x66, 0x7b, E_BCAST | V_WIDEN | E_ER, 64},
    {"cvttps2qq", 0x66, 0x7a, E_BCAST | V_WIDEN | E_SAE, 64},
    {"cvtps2uqq", 0x66, 0x79, E_BCAST | V_WIDEN | E_ER, 64},
    {"cvttps2uqq", 0x66, 0x78, E_BCAST | V_WIDEN | E_SAE, 64},
    E_FORM(cvtpd2qq, 0x7b, V_W | E_BCAST | E_ER),
    E_FORM(cvttpd2qq, 0x7a, V_W | E_BCAST | E_SAE),
    E_FORM(cvtpd2uqq, 0x79, V_W | E_BCAST | E_ER),
    E_FORM(cvttpd2uqq, 0x78, V_W | E_BCAST | E_SAE),
    E_PAIR(pandd, pandq, 0xdb, V_SRC),
    E_PAIR(pandnd, pandnq, 0xdf, V_SRC),
    E_PAIR(pord, porq, 0xeb, V_SRC),
    E_PAIR(pxord, pxorq, 0xef, V_SRC),
    E_FORM(pabsq, 0x381f, V_W | E_BCAST),
    E_FORM(pmullq, 0x3840, V_SRC | V_W | E_BCAST),
    E_FORM(pminsq, 0x3839, V_SRC | V_W | E_BCAST),
    E_FORM(pminuq, 0x383b, V_SRC | V_W | E_BCAST),
    E_FORM(pmaxsq, 0x383d, V_SRC | V_W | E_BCAST),
    E_FORM(pmaxuq, 0x383f, V_SRC | V_W | E_BCAST),
    E_FORM(psravq, 0x3846, V_SRC | V_W | E_BCAST),
    E_FORM(psrlvw, 0x3810, V_SRC | V_W),
    E_FORM(psravw, 0x3811, V_SRC | V_W),
    E_FORM(psllvw, 0x3812, V_SRC | V_W),
    E_PAIR(prorvd, prorvq, 0x3814, V_SRC),
    E_PAIR(prolvd, prolvq, 0x3815, V_SRC),
    E_PAIR(pshldvd, pshldvq, 0x3871, V_SRC),
    E_PAIR(pshrdvd, pshrdvq, 0x3873, V_SRC),
    E_FORM(pshldvw, 0x3870, V_SRC | V_W),
    E_FORM(pshrdvw, 0x3872, V_SRC | V_W),
    E_PAIR(pshldd, pshldq, 0x3a71, V_SRC | V_IMM),
    E_PAIR(pshrdd, pshrdq, 0x3a73, V_SRC | V_IMM),
    E_FORM(pshldw, 0x3a70, V_SRC | V_IMM | V_W),
    E_FORM(pshrdw, 0x3a72, V_SRC | V_IMM | V_W),
    E_WORD(popcntb, popcntw, 0x3854, 0),
    E_PAIR(popcntd, popcntq, 0x3855, 0),
    E_PAIR(plzcntd, plzcntq, 0x3844, 0),
    E_PAIR(pconflictd, pconflictq, 0x38c4, 0),
    E_PAIR(pternlogd, pternlogq, 0x3a25, V_SRC | V_IMM),
    E_PAIR(alignd, alignq, 0x3a03, V_SRC | V_IMM),
    E_PAIR(shuff32x4, shuff64x2, 0x3a23, V_SRC | V_IMM | V_256),
    E_PAIR(shufi32x4, shufi64x2, 0x3a43, V_SRC | V_IMM | V_256),
    E_WORD(pblendmb, pblendmw, 0x3866, V_SRC),
    E_PAIR(pblendmd, pblendmq, 0x3864, V_SRC),
    E_PAIR(blendmps, blendmpd, 0x3865, V_SRC),
    E_WORD(permb, permw, 0x388d, V_SRC),
    E_WORD(permi2b, permi2w, 0x3875, V_SRC),
    E_PAIR(permi2d, permi2q, 0x3876, V_SRC),
    E_PAIR(permi2ps, permi2pd, 0x3877, V_SRC),
    E_WORD(permt2b, permt2w, 0x387d, V_SRC),
    E_PAIR(permt2d, permt2q, 0x387e, V_SRC),
    E_PAIR(permt2ps, permt2pd, 0x387f, V_SRC),
    E_FORM(pmultishiftqb, 0x3883, V_SRC | V_W | E_BCAST),
    E_FORM(dbpsadbw, 0x3a42, V_SRC | V_IMM),
    E_FORM(pdpbusd, 0x3850, V_SRC | E_BCAST),
    E_FORM(pdpbusds, 0x3851, V_SRC | E_BCAST),
    E_FORM(pdpwssd, 0x3852, V_SRC | E_BCAST),
    E_FORM(pdpwssds, 0x3853, V_SRC | E_BCAST),
    E_FORM(pmadd52luq, 0x38b4, V_SRC | V_W | E_BCAST),
    E_FORM(pmadd52huq, 0x38b5, V_SRC | V_W | E_BCAST),
    E_PAIR(scalefps, scalefpd, 0x382c, V_SRC | E_ER),
    E_PAIR(getexpps, getexppd, 0x3842, E_SAE),
    E_PAIR(rcp14ps, rcp14pd, 0x384c, 0),
    E_PAIR(rsqrt14ps, rsqrt14pd, 0x384e, 0),
    E_FORM(rndscaleps, 0x3a08, V_IMM | E_BCAST | E_SAE),
    E_FORM(rndscalepd, 0x3a09, V_IMM | E_BCAST | V_W | E_SAE),
    E_PAIR(getmantps, getmantpd, 0x3a26, V_IMM | E_SAE),
    E_PAIR(rangeps, rangepd, 0x3a50, V_SRC | V_IMM | E_SAE),
    E_PAIR(fixupimmps, fixupimmpd, 0x3a54, V_SRC | V_IMM | E_SAE),
    E_PAIR(reduceps, reducepd, 0x3a56, V_IMM | E_SAE),
    E_PAIR(fpclassps, fpclasspd, 0x3a66, E_MASK_RESULT | V_IMM),
    E_CMP(pcmpub, pcmpuw, 0x3a3e, 0),
    E_CMP(pcmpb, pcmpw, 0x3a3f, 0),
    E_CMP(pcmpud, pcmpuq, 0x3a1e, E_BCAST),
    E_CMP(pcmpd, pcmpq, 0x3a1f, E_BCAST),
    E_WORD(ptestmb, ptestmw, 0x3826, V_SRC | E_MASK_RESULT),
    E_PAIR(ptestmd, ptestmq, 0x3827, V_SRC | E_MASK_RESULT),
    {"ptestnmb", 0xf3, 0x3826, V_SRC | E_MASK_RESULT, 0},
    {"ptestnmw", 0xf3, 0x3826, V_SRC | E_MASK_RESULT | V_W, 0},
    {"ptestnmd", 0xf3, 0x3827, V_SRC | E_MASK_RESULT | E_BCAST, 0},
    {"ptestnmq", 0xf3, 0x3827, V_SRC | E_MASK_RESULT | E_BCAST | V_W, 0},
    E_FORM(pshufbitqmb, 0x388f, V_SRC | E_MASK_RESULT),
    E_WORD(pexpandb, pexpandw, 0x3862, E_ELEMENT),
    E_WORD(pexpandd, pexpandq, 0x3889, E_ELEMENT),
    E_WORD(expandps, expandpd, 0x3888, E_ELEMENT),
    E_WORD(pcompressb, pcompressw, 0x3863, E_ELEMENT | E_REVERSE),
    E_WORD(pcompressd, pcompressq, 0x388b, E_ELEMENT | E_REVERSE),
    E_WORD(compressps, compresspd, 0x388a, E_ELEMENT | E_REVERSE),
    E_PACK(pmovus, 0x3810),
    E_PACK(pmovs, 0x3820),
    E_PACK(pmov, 0x3830),
    E_LANES(f, 0x3a18),
    E_LANES(i, 0x3a38),
    {"broadcastf32x2", 0x66, 0x3819, V_256 | V_XMM_SRC, 64},
    {"broadcasti32x2", 0x66, 0x3859, V_XMM_SRC, 64},
    {"broadcastf32x4", 0x66, 0x381a, V_MEM | V_256, 128},
    {"broadcasti32x4", 0x66, 0x385a, V_MEM | V_256, 128},
    {"broadcastf64x2", 0x66, 0x381a, V_MEM | V_256 | V_W, 128},
    {"broadcasti64x2", 0x66, 0x385a, V_MEM | V_256 | V_W, 128},
    {"broadcastf32x8", 0x66, 0x381b, V_MEM | E_512, 256},
    {"broadcasti32x8", 0x66, 0x385b, V_MEM | E_512, 256},
    {"broadcastf64x4", 0x66, 0x381b, V_MEM | E_512 | V_W, 256},
    {"broadcasti64x4", 0x66, 0x385b, V_MEM | E_512 | V_W, 256},
    {"pmovb2m", 0xf3, 0x3829, E_MASK_RESULT | E_NO_MASK | V_REG, 0},
    {"pmovw2m", 0xf3, 0x3829, E_MASK_RESULT | E_NO_MASK | V_REG | V_W, 0},
    {"pmovd2m", 0xf3, 0x3839, E_MASK_RESULT | E_NO_MASK | V_REG, 0},
    {"pmovq2m", 0xf3, 0x3839, E_MASK_RESULT | E_NO_MASK | V_REG | V_W, 0},
    {"pmovm2b", 0xf3, 0x3828, E_KSRC | E_NO_MASK, 0},
    {"pmovm2w", 0xf3, 0x3828, E_KSRC | E_NO_MASK | V_W, 0},
    {"pmovm2d", 0xf3, 0x3838, E_KSRC | E_NO_MASK, 0},
    {"pmovm2q", 0xf3, 0x3838, E_KSRC | E_NO_MASK | V_W, 0},
    {"pbroadcastmb2q", 0xf3, 0x382a, E_KSRC | E_NO_MASK | V_W, 0},
    {"pbroadcastmw2d", 0xf3, 0x383a, E_KSRC | E_NO_MASK, 0}};
#undef E_SCALAR
#undef E_GROUP
#undef H_PAIR
#undef H_ARITH
#undef H_COMPLEX
#undef H_WIDEN
#undef H_WORD
#undef E_FORM
#undef E_PAIR
#undef E_WORD
#undef E_CMP
#undef E_PACK
#undef E_NARROW
#undef E_LANES

static int evex_form(X86Output *o, X86VectorForm f, Operand d, Operand s, Operand t,
                     Operand u) {
  unsigned flags = f.flags;
  int merge = !!(flags & V_SRC), w = !!(flags & V_W), reverse = !!(flags & E_REVERSE);
  Operand reg = reverse ? s : d, rm = reverse ? d : merge ? t : s, imm = merge ? u : t;
  if ((!merge && u.kind != NONE) || imm.kind != ((flags & V_IMM) ? IMM : NONE) ||
      ((flags & E_NO_MASK) && d.mask)) {
    return 0;
  }
  if ((flags & E_COMPLEX) && (d.reg == s.reg || (rm.kind == XMM && d.reg == rm.reg))) {
    return 0;
  }
  int element = w ? 64 : (flags & E_HALF) ? 16 : 32;
  int width = reg.width;
  if (flags & E_MASK_RESULT) {
    if (d.kind != KREG) {
      return 0;
    }
    width = merge ? s.width : rm.width;
    if (flags & V_128) {
      width = 128;
    }
    if (!merge && rm.broadcast) {
      width = rm.broadcast * element;
    }
  } else if (reg.kind != XMM) {
    return 0;
  }
  if (flags & V_NARROW) {
    width = rm.broadcast ? rm.broadcast * element : rm.width;
    if (width <= 0 && d.width == 256) {
      width = 512;
    }
    if (d.width != (width == 512 && !(flags & E_HALF) ? 256 : 128)) {
      return 0;
    }
  }
  if ((width != 128 && width != 256 && width != 512) ||
      ((flags & V_128) && width != 128) || ((flags & V_256) && width < 256) ||
      ((flags & E_512) && width != 512) || (merge && !x86_vec(s, width))) {
    return 0;
  }
  if (d.rounding && (rm.kind != XMM || (!(flags & V_128) && width != 512) ||
                     !(flags & (d.rounding == RC_SAE ? E_SAE : E_ER)))) {
    return 0;
  }
  int bits = f.bits ? (int)f.bits : width;
  if (flags & V_WIDEN) {
    bits *= width / 128;
  }
  if (reverse && !(flags & (E_LANE | E_ELEMENT))) {
    bits = width / (int)f.bits;
  }
  int source = width;
  if ((flags & (V_WIDEN | E_LANE)) || (reverse && !(flags & E_ELEMENT))) {
    source = bits < 128 ? 128 : bits;
  }
  if (flags & V_XMM_SRC) {
    source = 128;
  }
  if (rm.broadcast) {
    if (!(flags & E_BCAST) || rm.kind != MEM || rm.broadcast != bits / element) {
      return 0;
    }
    bits = element;
  }
  if (flags & E_KSRC) {
    if (rm.kind != KREG) {
      return 0;
    }
  } else if (!((!(flags & V_MEM) && x86_vec(rm, source)) ||
               (!(flags & V_REG) && x86_mem(rm, bits)))) {
    return 0;
  }
  int tuple = bits / 8;
  if (flags & E_ELEMENT) {
    tuple = (f.code == 0x3862 || f.code == 0x3863 ? 1 : 4) << w;
  }
  return evex_emit(o, f.prefix, f.code, w, width, merge ? s.reg : 0, reg, rm, d,
                   tuple) &&
         (!(flags & V_IMM) || x86_immediate(o, imm, 1, 8));
}

typedef struct {
  const char *name;
  int prefix, load, store, w;
} EvexMove;

static const EvexMove evex_moves[] = {
    {"movdqa32", 0x66, 0x6f, 0x7f, 0}, {"movdqa64", 0x66, 0x6f, 0x7f, 1},
    {"movdqu8", 0xf2, 0x6f, 0x7f, 0},  {"movdqu16", 0xf2, 0x6f, 0x7f, 1},
    {"movdqu32", 0xf3, 0x6f, 0x7f, 0}, {"movdqu64", 0xf3, 0x6f, 0x7f, 1},
    {"movups", 0, 0x10, 0x11, 0},      {"movupd", 0x66, 0x10, 0x11, 1},
    {"movaps", 0, 0x28, 0x29, 0},      {"movapd", 0x66, 0x28, 0x29, 1},
    {"movntps", 0, 0, 0x2b, 0},        {"movntpd", 0x66, 0, 0x2b, 1},
    {"movntdq", 0x66, 0, 0xe7, 0}};

static int evex_move(X86Output *o, const EvexMove *m, Operand d, Operand s) {
  int store = d.kind == MEM;
  Operand reg = store ? s : d, rm = store ? d : s;
  int code = store ? m->store : m->load;
  if (!code || (!m->load && d.mask) || reg.kind != XMM || rm.broadcast ||
      !(x86_mem(rm, reg.width) || x86_vec(rm, reg.width))) {
    return 0;
  }
  return evex_emit(o, m->prefix, code, m->w, reg.width, 0, reg, rm, d, reg.width / 8);
}

typedef struct {
  const char *name;
  int code, digit, variable, w, broadcast;
} EvexShift;

static const EvexShift evex_shifts[] = {
    {"psrlw", 0x71, 2, 0xd1, 0, 0}, {"psraw", 0x71, 4, 0xe1, 0, 0},
    {"psllw", 0x71, 6, 0xf1, 0, 0}, {"psrld", 0x72, 2, 0xd2, 0, 1},
    {"psrad", 0x72, 4, 0xe2, 0, 1}, {"pslld", 0x72, 6, 0xf2, 0, 1},
    {"psrlq", 0x73, 2, 0xd3, 1, 1}, {"psraq", 0x72, 4, 0xe2, 1, 1},
    {"psllq", 0x73, 6, 0xf3, 1, 1}, {"psrldq", 0x73, 3, 0, 0, 0},
    {"pslldq", 0x73, 7, 0, 0, 0},   {"prord", 0x72, 0, 0, 0, 1},
    {"prorq", 0x72, 0, 0, 1, 1},    {"prold", 0x72, 1, 0, 0, 1},
    {"prolq", 0x72, 1, 0, 1, 1}};

static int evex_shift(X86Output *o, const EvexShift *form, Operand d, Operand s,
                      Operand t) {
  if (d.kind != XMM || t.broadcast) {
    return 0;
  }
  if (t.kind != IMM) {
    return form->variable && x86_vec(s, d.width) &&
           (x86_vec(t, 128) || x86_mem(t, 128)) &&
           evex_emit(o, 0x66, form->variable, form->w, d.width, s.reg, d, t, d, 16);
  }
  if (!form->variable && !form->broadcast && d.mask) {
    return 0;
  }
  int bits = d.width;
  if (s.broadcast) {
    bits = form->w ? 64 : 32;
    if (!form->broadcast || s.broadcast != d.width / bits) {
      return 0;
    }
  }
  /* In the immediate group, vvvv is the destination and reg is /digit. */
  return (x86_vec(s, d.width) || x86_mem(s, bits)) &&
         evex_emit(o, 0x66, form->code, form->w, d.width, d.reg,
                   (Operand){.reg = form->digit}, s, d, bits / 8) &&
         x86_immediate(o, t, 1, 8);
}

static int evex_fma_form(const char *op, X86VectorForm *form) {
  static const struct {
    const char *name;
    unsigned code;
  } families[] = {{"fmaddsub", 0x96}, {"fmsubadd", 0x97}, {"fmadd", 0x98},
                  {"fmsub", 0x9a},    {"fnmadd", 0x9c},   {"fnmsub", 0x9e}};

  for (size_t i = 0; i < sizeof families / sizeof *families; i++) {
    size_t n = strlen(families[i].name);
    if (strncmp(op, families[i].name, n) || strlen(op + n) != 5) {
      continue;
    }
    const char *suffix = op + n;
    int order = !strncmp(suffix, "132", 3)   ? 0
                : !strncmp(suffix, "213", 3) ? 16
                : !strncmp(suffix, "231", 3) ? 32
                                             : -1;
    int scalar = suffix[3] == 's', w = suffix[4] == 'd';
    int half = suffix[4] == 'h';
    if (order < 0 || (!w && !half && suffix[4] != 's') ||
        (!scalar && suffix[3] != 'p') || (scalar && families[i].code < 0x98)) {
      return 0;
    }
    unsigned map = half ? 0x600 : 0x3800;
    unsigned bits = half ? 16 : w ? 64 : 32;
    *form = (X86VectorForm){op, 0x66, map + families[i].code + order + scalar,
                            E_ER | V_SRC | (w ? V_W : 0) | (half ? E_HALF : 0) |
                                (scalar ? V_128 : E_BCAST),
                            scalar ? bits : 0};
    return 1;
  }
  return 0;
}

static const X86VectorForm *evex_find(const char *name) {
  for (size_t i = 0; i < sizeof evex_forms / sizeof *evex_forms; i++) {
    if (!strcmp(name, evex_forms[i].name)) {
      return evex_forms + i;
    }
  }
  return NULL;
}

/* W selects integer size. A floating memory source uses its own tuple. */
typedef struct {
  const char *name;
  int code, bits, to_float, evex_only;
} EvexConversion;

#define E_CONVERT(type, map, bits, only)                                               \
  {"cvtsi2" #type, map + 0x2a, bits, 1, only},                                         \
      {"cvtusi2" #type, map + 0x7b, bits, 1, 1},                                       \
      {"cvt" #type "2si", map + 0x2d, bits, 0, only},                                  \
      {"cvtt" #type "2si", map + 0x2c, bits, 0, only},                                 \
      {"cvt" #type "2usi", map + 0x79, bits, 0, 1},                                    \
      {"cvtt" #type "2usi", map + 0x78, bits, 0, 1}

static const EvexConversion *evex_conversion(const char *op) {
  static const EvexConversion forms[] = {
      E_CONVERT(sh, 0x500, 16, 1), E_CONVERT(ss, 0, 32, 0), E_CONVERT(sd, 0, 64, 0)};
  for (size_t i = 0; i < sizeof forms / sizeof *forms; i++) {
    if (!strcmp(op, forms[i].name)) {
      return forms + i;
    }
  }
  return NULL;
}

#undef E_CONVERT

static int evex_integer_lane(X86Output *o, const char *op, Operand d, Operand s,
                             Operand t, Operand u, int sel) {
  int insert = !strncmp(op, "pinsr", 5), extractps = !strcmp(op, "extractps");
  if (d.mask || !x86_vec(s, 128) || (!extractps && strlen(op) != 6)) {
    return 0;
  }
  char lane = extractps ? 'd' : op[5];
  int bits = lane == 'b'   ? 8
             : lane == 'w' ? 16
             : lane == 'd' ? 32
             : lane == 'q' ? 64
                           : 0;
  Operand rm = insert ? t : d;
  int wide =
      bits == 64 || ((bits < 32 || extractps) && rm.kind == REG && rm.width == 64);
  if (!bits || rm.broadcast || (wide && o->mode != 64) ||
      !(x86_mem(rm, bits) || (rm.kind == REG && rm.width == (wide ? 64 : 32)))) {
    return 0;
  }
  wide |= sel & SIMD_W1;
  if (insert) {
    int code = bits == 16 ? 0xc4 : bits == 8 ? 0x3a20 : 0x3a22;
    return x86_vec(d, 128) && u.kind == IMM &&
           evex_emit(o, 0x66, code, wide, 128, s.reg, d, rm, d, bits / 8) &&
           x86_immediate(o, u, 1, 8);
  }
  int short_form = bits == 16 && rm.kind == REG && !(sel & SIMD_LONG);
  int code = short_form   ? 0xc5
             : extractps  ? 0x3a17
             : bits == 8  ? 0x3a14
             : bits == 16 ? 0x3a15
                          : 0x3a16;
  return u.kind == NONE && t.kind == IMM &&
         evex_emit(o, 0x66, code, wide, 128, 0, short_form ? d : s, short_form ? s : d,
                   d, bits / 8) &&
         x86_immediate(o, t, 1, 8);
}

static int x86_evex_only(const char *op) {
  if (*op != 'v') {
    return 0;
  }
  ++op;
  if (!strcmp(op, "movw.w1") || !strcmp(op, "movsh.load") ||
      !strcmp(op, "movsh.store")) {
    return 1;
  }
  if (!strncmp(op, "movdq", 5)) {
    for (size_t i = 0; i < sizeof evex_moves / sizeof *evex_moves; i++) {
      if (!strcmp(op, evex_moves[i].name)) {
        return 1;
      }
    }
    return 0;
  }
  /* Low, unmasked operands also have VEX encodings for these forms. */
  if (!strncmp(op, "pdp", 3) || !strncmp(op, "pmadd52", 7)) {
    return 0;
  }
  X86VectorForm f;
  const EvexConversion *cv = evex_conversion(op);
  if (!strcmp(op, "movsh") || !strcmp(op, "movw") || (cv && cv->evex_only) ||
      (*op == 'f' && evex_fma_form(op, &f) && (f.flags & E_HALF))) {
    return 1;
  }
  return evex_find(op) != NULL || !strcmp(op, "psraq") || !strcmp(op, "prord") ||
         !strcmp(op, "prorq") || !strcmp(op, "prold") || !strcmp(op, "prolq");
}

static int x86_evex(X86Output *o, const char *op, Operand d, Operand s, Operand t,
                    Operand u) {
  if (*op != 'v' || d.mask < 0 || d.mask > 7 ||
      (d.zero && (d.zero != 1 || !d.mask || d.kind != XMM)) || d.broadcast) {
    return 0;
  }
  ++op;
  int sel = x86_simd_selector(&op, o->mode);
  if (sel < 0 || (d.rounding && sel) || d.rounding > RC_SAE) return 0;
  Operand args[] = {d, s, t, u};
  for (int i = 0; i < 4; i++) {
    Operand a = args[i];
    if (i && (a.mask || a.zero || a.rounding)) {
      return 0;
    }
    if (a.broadcast && (a.kind != MEM || a.broadcast < 2 || a.broadcast > 64)) {
      return 0;
    }
    if (!x86_valid(a, o->mode)) {
      return 0;
    }
  }
  if (!strncmp(op, "pinsr", 5) || !strncmp(op, "pextr", 5) ||
      !strcmp(op, "extractps")) {
    return !d.rounding && evex_integer_lane(o, op, d, s, t, u, sel);
  }
  /* Low unmasked operands can use VEX, so these forms must stay out
   * of the EVEX-only selection table. */
  static const X86VectorForm shared[] = {
      {"gf2p8mulb", 0x66, 0x38cf, V_SRC, 0},
      {"gf2p8affineqb", 0x66, 0x3ace, V_SRC | V_IMM | V_W | E_BCAST, 0},
      {"gf2p8affineinvqb", 0x66, 0x3acf, V_SRC | V_IMM | V_W | E_BCAST, 0},
      {"aesenc", 0x66, 0x38dc, V_SRC | E_NO_MASK, 0},
      {"aesenclast", 0x66, 0x38dd, V_SRC | E_NO_MASK, 0},
      {"aesdec", 0x66, 0x38de, V_SRC | E_NO_MASK, 0},
      {"aesdeclast", 0x66, 0x38df, V_SRC | E_NO_MASK, 0},
      {"pclmulqdq", 0x66, 0x3a44, V_SRC | V_IMM | E_NO_MASK, 0},
      {"cvtneps2bf16", 0xf3, 0x3872, V_NARROW | E_BCAST, 0},
  };
  for (size_t i = 0; i < sizeof shared / sizeof *shared; i++) {
    if (!strcmp(op, shared[i].name)) {
      return evex_form(o, shared[i], d, s, t, u);
    }
  }
  const X86VectorForm *extra = evex_find(op);
  if (extra) {
    return evex_form(o, *extra, d, s, t, u);
  }
  if (!d.rounding && t.kind == NONE && u.kind == NONE) {
    for (size_t i = 0; i < sizeof evex_moves / sizeof *evex_moves; i++) {
      if (!strcmp(op, evex_moves[i].name)) {
        return evex_move(o, evex_moves + i, d, s);
      }
    }
    if (!strcmp(op, "movddup")) {
      X86VectorForm f = {op, 0xf2, 0x12, V_W, d.width == 128 ? 64 : 0};
      return evex_form(o, f, d, s, t, u);
    }
    if (!strncmp(op, "pbroadcast", 10) && s.kind == REG && strlen(op) == 11) {
      int w = op[10] == 'q';
      int code = op[10] == 'b'        ? 0x387a
                 : op[10] == 'w'      ? 0x387b
                 : op[10] == 'd' || w ? 0x387c
                                      : 0;
      return code && d.kind == XMM && s.width == (w ? 64 : 32) &&
             evex_emit(o, 0x66, code, w, d.width, 0, d, s, d, 1);
    }
  }
  if (u.kind == NONE) {
    const EvexConversion *cv = evex_conversion(op);
    if (cv) {
      int bits = cv->to_float ? t.width : d.width;
      int pp = cv->bits == 64 ? 0xf2 : 0xf3;
      if (d.mask || (bits != 32 && !(bits == 64 && o->mode == 64))) {
        return 0;
      }
      if (d.rounding) {
        int truncate = !strncmp(op, "cvtt", 4);
        if ((d.rounding == RC_SAE) != truncate ||
            (cv->to_float ? t.kind != REG || (cv->bits == 64 && bits == 32)
                          : s.kind != XMM)) return 0;
      }
      if (cv->to_float) {
        return x86_vec(d, 128) && x86_vec(s, 128) && x86_rm(t, bits) && !t.broadcast &&
               evex_emit(o, pp, cv->code, bits == 64, 128, s.reg, d, t, d, bits / 8);
      }
      return d.kind == REG && t.kind == NONE && !s.broadcast &&
             (x86_vec(s, 128) || x86_mem(s, cv->bits)) &&
             evex_emit(o, pp, cv->code, bits == 64, 128, 0, d, s, d, cv->bits / 8);
    }
    if (!strcmp(op, "cvtps2ph")) {
      X86VectorForm f = {op, 0x66, 0x3a1d, E_REVERSE | V_IMM | E_SAE, 2};
      return evex_form(o, f, d, s, t, u);
    }
  }
  if (!d.rounding && u.kind == NONE) {
    if (!strcmp(op, "movhps") || !strcmp(op, "movhpd") || !strcmp(op, "movlps") ||
        !strcmp(op, "movlpd")) {
      int store = d.kind == MEM, w = op[5] == 'd';
      Operand rm = store ? d : t;
      return !d.mask && !rm.broadcast && x86_mem(rm, 64) && x86_vec(s, 128) &&
             (store ? t.kind == NONE : x86_vec(d, 128)) &&
             evex_emit(o, w ? 0x66 : 0, (op[3] == 'h' ? 0x16 : 0x12) + store, w, 128,
                       store ? 0 : s.reg, store ? s : d, rm, d, 8);
    }
    if (t.kind == NONE && (!strcmp(op, "movq") || !strcmp(op, "movd"))) {
      int q = op[3] == 'q', store = d.kind != XMM || sel == SIMD_STORE;
      if ((sel == SIMD_STORE || sel == SIMD_LOAD) &&
          (!x86_vec(d, 128) || !x86_vec(s, 128)))
        return 0;
      Operand reg = store ? s : d, rm = store ? d : s;
      if (d.mask || rm.broadcast || !x86_vec(reg, 128)) {
        return 0;
      }
      if (q && sel != SIMD_RM64 && rm.kind != REG) {
        return (x86_mem(rm, 64) || x86_vec(rm, 128)) &&
               evex_emit(o, store ? 0x66 : 0xf3, store ? 0xd6 : 0x7e, 1, 128, 0, reg,
                         rm, d, 8);
      }
      return x86_rm(rm, q ? 64 : 32) &&
             evex_emit(o, 0x66, store ? 0x7e : 0x6e, q, 128, 0, reg, rm, d, q ? 8 : 4);
    }
    if (!strcmp(op, "movw") && t.kind == NONE) {
      int store = s.kind == XMM;
      Operand reg = store ? s : d, rm = store ? d : s;
      return !d.mask && !rm.broadcast && x86_vec(reg, 128) &&
             (x86_mem(rm, 16) ||
              (rm.kind == REG && (rm.width == 32 || rm.width == 64))) &&
             evex_emit(o, 0x66, store ? 0x57e : 0x56e,
                       sel == SIMD_W1 || (rm.kind == REG && rm.width == 64), 128, 0,
                       reg, rm, d, 2);
    }
    if (!strcmp(op, "movss") || !strcmp(op, "movsd") || !strcmp(op, "movsh")) {
      int half = op[4] == 'h';
      int w = op[4] == 'd', store = d.kind == MEM;
      Operand reg = store ? s : d, rm = store ? d : s;
      int bits = half ? 16 : w ? 64 : 32;
      int v = 0;
      if (t.kind != NONE) {
        if (!x86_vec(s, 128) || !x86_vec(t, 128) || store) {
          return 0;
        }
        v = s.reg;
        rm = t;
        if (sel == SIMD_STORE) {
          store = 1;
          reg = t;
          rm = d;
          if (!x86_vec(d, 128)) return 0;
        }
      } else if (sel || !x86_mem(rm, bits) || rm.broadcast) {
        return 0;
      }
      return x86_vec(reg, 128) &&
             evex_emit(o, w ? 0xf2 : 0xf3, (half ? 0x510 : 0x10) + store, w, 128, v,
                       reg, rm, d, bits / 8);
    }
    for (size_t i = 0; i < sizeof evex_shifts / sizeof *evex_shifts; i++) {
      if (!strcmp(op, evex_shifts[i].name)) {
        return evex_shift(o, evex_shifts + i, d, s, t);
      }
    }
  }
  for (size_t i = 0; i < sizeof x86_forms / sizeof *x86_forms; i++) {
    X86VectorForm f = x86_forms[i];
    if (strcmp(op, f.name)) {
      continue;
    }
    if (!evex_shared(&f)) {
      return 0;
    }
    if ((f.code == 0x380c || f.code == 0x380d) && t.kind == IMM) {
      f.flags = (f.flags & ~V_SRC) | V_IMM;
      f.code = 0x3a04 + (f.code == 0x380d);
    } else if ((f.code == 0x3a00 || f.code == 0x3a01) && t.kind != IMM) {
      f.flags = (f.flags & ~V_IMM) | V_SRC;
      f.code = f.code == 0x3a00 ? 0x3836 : 0x3816;
    }
    return evex_form(o, f, d, s, t, u);
  }
  X86VectorForm f;
  return *op == 'f' && evex_fma_form(op, &f) && evex_form(o, f, d, s, t, u);
}
#endif
