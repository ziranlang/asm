/* Standalone EVEX FP16 tests. Reference encodings from GNU as and iced. */
#include "../encoding.inc"
#include <assert.h>

static Operand vec(int id, int width) {
  return (Operand){.kind = XMM, .reg = id, .width = width};
}

static Operand mem(int base, int displacement, int bits, int count) {
  return (Operand){.kind = MEM,
                   .base = base,
                   .index = -1,
                   .scale = 1,
                   .value = displacement,
                   .width = bits,
                   .broadcast = count};
}

#define CHECK(op, d, s, t, u, expected)                                                \
  do {                                                                                 \
    unsigned char bytes[16];                                                           \
    int disp, imm;                                                                     \
    int n = encode_x86(mode, 1, op, d, s, t, u, bytes, &disp, &imm);                   \
    assert(n == (int)sizeof(expected) - 1);                                            \
    assert(!memcmp(bytes, expected, (size_t)n));                                       \
  } while (0)
#define BAD(op, d, s, t, u) CHECK(op, d, s, t, u, "")

static void check_mode(int mode) {
  Operand a = {0}, x = vec(2, 128), y = vec(2, 256), z = vec(2, 512), s = vec(6, 128);
  Operand k = {.kind = KREG, .reg = 2, .width = 64, .mask = 3},
          i = {.kind = IMM, .value = 165};
  Operand g = {.kind = REG, .reg = 2, .width = 32};
  Operand m = mem(0, 2, 16, 0);
  if (mode == 16) {
    m.base = 3;
    m.index = 6;
  }
  CHECK("vmovsh", x, m, a, a, "\x62\xf5\x7e\x08\x10\x50\x01");
  CHECK("vmovsh", m, x, a, a, "\x62\xf5\x7e\x08\x11\x50\x01");
  CHECK("vmovw", x, g, a, a, "\x62\xf5\x7d\x08\x6e\xd2");
  CHECK("vcvttsh2usi", g, m, a, a, "\x62\xf5\x7e\x08\x78\x50\x01");
  CHECK("vcvtsi2sh", x, s, g, a, "\x62\xf5\x4e\x08\x2a\xd2");
  CHECK("vcmpsh", k, s, m, i, "\x62\xf3\x4e\x0b\xc2\x50\x01\xa5");
  CHECK("vfnmsub213sh", vec(7, 128), vec(1, 128), vec(0, 128), a,
        "\x62\xf6\x75\x08\xaf\xf8");
  CHECK("vcvtph2psx", z, y, a, a, "\x62\xf6\x7d\x48\x13\xd2");
  CHECK("vcvtpd2ph", x, z, a, a, "\x62\xf5\xfd\x48\x5a\xd2");
  m.broadcast = 32;
  CHECK("vaddph", z, vec(6, 512), m, a, "\x62\xf5\x4c\x58\x58\x50\x01");
  BAD("vaddph", y, vec(6, 256), m, a);
  BAD("vaddsh", x, s, m, a);
  BAD("vcvtph2pd", z, m, a, a);
  BAD("vfmaddcph", x, x, s, a);
  BAD("vfcmulcsh", x, s, x, a);
  BAD("vfmaddsub132sh", x, s, x, a);
  BAD("vcvtpd2ph", y, z, a, a);
  BAD("vcvtps2phx", x, z, a, a);
  BAD("vcvtph2qq", z, y, a, a);
  BAD("vcmpph", x, s, x, i);
  BAD("vgetmantsh", x, s, x, a);
  BAD("vmovsh", x, s, a, a);
  BAD("vmovw", x, x, a, a);
  x.mask = 2;
  BAD("vcomish", x, s, a, a);
  BAD("vcvtusi2sh", x, s, g, a);
  BAD("vmovw", x, g, a, a);
}

int main(void) {
  check_mode(16);
  check_mode(32);
  check_mode(64);
  int mode = 64;
  Operand a = {0}, d = vec(31, 512),
          k = {.kind = KREG, .reg = 1, .width = 64, .mask = 2},
          i = {.kind = IMM, .value = 3};
  d.mask = 3;
  d.zero = 1;
  CHECK("vaddph", d, vec(18, 512), mem(13, 254, 16, 32), a,
        "\x62\x45\x6c\xd3\x58\x7d\x7f");
  CHECK("vcvtph2pd", vec(1, 512), mem(0, -256, 16, 8), a, a,
        "\x62\xf5\x7c\x58\x5a\x48\x80");
  CHECK("vfcmulcph", vec(3, 256), vec(4, 256), mem(3, 4, 32, 8), a,
        "\x62\xf6\x5f\x38\xd6\x5b\x01");
  CHECK("vcvtps2phx", vec(3, 256), vec(21, 512), a, a, "\x62\xb5\x7d\x48\x1d\xdd");
  CHECK("vfpclassph", k, mem(0, 6, 16, 32), i, a, "\x62\xf3\x7c\x5a\x66\x48\x03\x03");
  CHECK("vcvtqq2ph", vec(2, 128), mem(0, 8, 64, 8), a, a,
        "\x62\xf5\xfc\x58\x5b\x50\x01");
  BAD("vcvtqq2ph", vec(2, 128), mem(0, 8, 0, 0), a, a);
  BAD("vcvtph2pd", vec(1, 512), mem(0, 16, 32, 8), a, a);
  return 0;
}
