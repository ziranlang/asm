/* Standalone EVEX tests. Reference bytes from GNU as 2.44 and iced. */
#include "../encoding.inc"
#include <assert.h>

static Operand vec(int id, int width) {
  return (Operand){.kind = XMM, .width = width, .reg = id};
}

static Operand gpr(int id, int width) {
  return (Operand){.kind = REG, .width = width, .reg = id};
}

static Operand imm(int value) {
  return (Operand){.kind = IMM, .value = value};
}

static Operand mem(int base, int offset, int width, int count) {
  return (Operand){.kind = MEM,
                   .base = base,
                   .index = -1,
                   .scale = 1,
                   .width = width,
                   .value = offset,
                   .broadcast = count};
}

static Operand masked(Operand a, int k, int zero) {
  a.mask = k;
  a.zero = zero;
  return a;
}

/* Force the EVEX form even for low registers shared with VEX. */
#define CHECK(op, d, s, t, u, expected)                                                \
  do {                                                                                 \
    Operand dst = (d);                                                                 \
    dst.evex = 1;                                                                      \
    unsigned char bytes[16];                                                           \
    int disp, immediate;                                                               \
    int n = encode_x86(mode, 1, op, dst, s, t, u, bytes, &disp, &immediate);           \
    assert(n == (int)sizeof(expected) - 1);                                            \
    assert(!memcmp(bytes, expected, (size_t)n));                                       \
  } while (0)
#define BAD(op, d, s, t, u) CHECK(op, d, s, t, u, "")

static void check_mode(int mode) {
  Operand a = {0}, x = vec(2, 128), s = vec(6, 128), z = vec(2, 512), src = vec(6, 512),
          k = {.kind = KREG, .reg = 2, .width = 64};
  Operand m = mem(0, 8, 64, 0);
  if (mode == 16) {
    m.base = 3;
    m.index = 6;
  }
  CHECK("vmovlpd", x, s, m, a, "\x62\xf1\xcd\x08\x12\x50\x01");
  CHECK("vmovhpd", m, x, a, a, "\x62\xf1\xfd\x08\x17\x50\x01");
  CHECK("vmovlhps", x, s, vec(3, 128), a, "\x62\xf1\x4c\x08\x16\xd3");
  CHECK("vmovq", x, m, a, a, "\x62\xf1\xfe\x08\x7e\x50\x01");
  CHECK("vcomisd", x, m, a, a, "\x62\xf1\xfd\x08\x2f\x50\x01");
  CHECK("vcvttsd2si", gpr(2, 32), m, a, a, "\x62\xf1\x7f\x08\x2c\x50\x01");
  CHECK("vgetexpsd", masked(x, 3, 0), s, m, a, "\x62\xf2\xcd\x0b\x43\x50\x01");
  CHECK("vfpclasssd", masked(k, 3, 0), m, imm(165), a,
        "\x62\xf3\xfd\x0b\x67\x50\x01\xa5");
  BAD("vmovhps", x, s, x, a);
  BAD("vmovlpd", x, m, a, a);
  BAD("vmovhlps", x, s, m, a);
  BAD("vmovd", x, m, a, a);
  BAD("vcomiss", x, m, a, a);
  BAD("vcvtsi2ss", x, s, x, a);
  BAD("vcvttsd2usi", gpr(2, 16), m, a, a);
  BAD("vfpclasssd", x, m, imm(1), a);
  BAD("vgetmantss", x, s, x, imm(256));
  BAD("vrangess", x, s, x, a);
  BAD("vpextrq", m, x, imm(2), imm(3));
  if (mode != 64) {
    BAD("vpinsrq", x, s, m, imm(1));
    BAD("vcvtusi2sd", x, s, m, a);
  }
  m.width = 128;
  m.value = 16;
  CHECK("v4fmaddps", masked(z, 3, 0), src, m, a, "\x62\xf2\x4f\x4b\x9a\x50\x01");
  CHECK("vp4dpwssd", masked(z, 3, 0), src, m, a, "\x62\xf2\x4f\x4b\x52\x50\x01");
  CHECK("vaesenc", x, s, m, a, "\x62\xf2\x4d\x08\xdc\x50\x01");
  CHECK("vpclmulqdq", x, s, m, imm(165), "\x62\xf3\x4d\x08\x44\x50\x01\xa5");
  CHECK("vcvtne2ps2bf16", masked(x, 3, 0), s, m, a, "\x62\xf2\x4f\x0b\x72\x50\x01");
  BAD("vaesenc", masked(x, 1, 0), s, m, a);
  BAD("vpclmulqdq", masked(x, 1, 0), s, m, imm(0));
  BAD("v4fmaddps", x, s, m, a);
  BAD("vp4dpwssd", z, src, z, a);
  BAD("vrcp28ps", x, m, a, a);
  BAD("vp2intersectd", masked(k, 1, 0), s, m, a);
  BAD("vcvtneps2bf16", x, z, a, a);
  BAD("vdpbf16ps", z, src, m, a);
}

int main(void) {
  check_mode(16);
  check_mode(32);
  check_mode(64);
  int mode = 64;
  Operand a = {0}, x = vec(20, 128), s = vec(22, 128),
          k = {.kind = KREG, .width = 64, .reg = 3};
  assert(x86_evex_only("vcvtusi2ss") && !x86_evex_only("vcvtsi2ss"));
  assert(x86_evex_only("vdpbf16ps") && !x86_evex_only("vcvtneps2bf16"));
  CHECK("vcvtneps2bf16", masked(vec(17, 256), 3, 1), mem(12, 508, 32, 16), a, a,
        "\x62\xc2\x7e\xdb\x72\x4c\x24\x7f");
  CHECK("vdpbf16ps", masked(vec(31, 512), 5, 0), vec(18, 512), mem(13, -512, 32, 16), a,
        "\x62\x42\x6e\x55\x52\x7d\x80");
  CHECK("vp2intersectq", k, vec(4, 256), mem(0, 8, 64, 4), a,
        "\x62\xf2\xdf\x38\x68\x58\x01");
  CHECK("vfixupimmsd", masked(x, 4, 0), vec(21, 128), s, imm(123),
        "\x62\xa3\xd5\x04\x55\xe6\x7b");
  CHECK("vpinsrq", vec(19, 128), vec(18, 128), gpr(11, 64), imm(1),
        "\x62\xc3\xed\x00\x22\xdb\x01");
  CHECK("vpextrd", gpr(10, 32), s, imm(2), a, "\x62\xc3\x7d\x08\x16\xf2\x02");
  CHECK("vcvttsd2usi", gpr(9, 64), x, a, a, "\x62\x31\xff\x08\x78\xcc");
  CHECK("vcvtusi2ss", x, s, gpr(11, 64), a, "\x62\xc1\xce\x00\x7b\xe3");
  CHECK("vmovhpd", vec(21, 128), s, mem(13, 8, 64, 0), a,
        "\x62\xc1\xcd\x00\x16\x6d\x01");
  CHECK("vgf2p8affineqb", masked(vec(1, 512), 2, 0), vec(3, 512), mem(1, 8, 64, 8),
        imm(5), "\x62\xf3\xe5\x5a\xce\x49\x01\x05");
  BAD("vpinsrb", x, s, gpr(2, 8), imm(1));
  BAD("vpextrd", gpr(10, 64), s, imm(2), a);
  BAD("vcvtneps2bf16", x, mem(1, 4, 32, 16), a, a);
  BAD("vgf2p8affineqb", x, s, mem(1, 4, 32, 4), imm(1));
  return 0;
}
