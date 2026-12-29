/* Standalone C99 vectors for EVEX selection, tuple sizes and fixups. */
#include "../encoding.inc"
#include "../evex.inc"
#include <assert.h>

static Operand vec(int id, int width) {
  return (Operand){.kind = XMM, .reg = id, .width = width};
}

static Operand zmm(int id) {
  return vec(id, 512);
}

static Operand mask(int id) {
  return (Operand){.kind = KREG, .width = 64, .reg = id};
}

static Operand masked(Operand a, int k, int zero) {
  a.mask = k;
  a.zero = zero;
  return a;
}

static Operand mem(int base, int offset) {
  return (Operand){.kind = MEM, .base = base, .index = -1, .scale = 1, .value = offset};
}

static Operand indexed(int offset) {
  Operand a = mem(13, offset);
  a.index = 14;
  a.scale = 4;
  return a;
}

static Operand broadcast(int offset, int count) {
  Operand a = mem(12, offset);
  a.broadcast = count;
  return a;
}

static Operand imm8(int v) {
  return (Operand){.kind = IMM, .value = v};
}

#define CHECK(op, d, s, t, u, expected, disp, imm)                                     \
  do {                                                                                 \
    unsigned char bytes[16];                                                           \
    int displacement = -2, immediate = -2;                                             \
    int n = encode_x86(64, 1, op, d, s, t, u, bytes, &displacement, &immediate);       \
    assert(n == (int)sizeof(expected) - 1);                                            \
    assert(!memcmp(bytes, expected, (size_t)n));                                       \
    assert(displacement == (disp) && immediate == (imm));                              \
  } while (0)
#define INVALID(op, d, s, t, u) CHECK(op, d, s, t, u, "", -1, -1)

int main(void) {
  Operand none = {0}, dst = masked(zmm(9), 5, 0);
  assert(x86_evex_only("vmovdqu32") && x86_evex_only("vpternlogq"));
  assert(!x86_evex_only("vmovdqu") && !x86_evex_only("vaddps"));
  CHECK("vaddps", masked(zmm(31), 3, 1), zmm(18), zmm(23), none,
        "\x62\x21\x6c\xc3\x58\xff", -1, -1);
  CHECK("vmulpd", masked(vec(17, 256), 6, 0), vec(3, 256), vec(26, 256), none,
        "\x62\x81\xe5\x2e\x59\xca", -1, -1);
  CHECK("vmovdqa32", vec(1, 128), vec(5, 128), none, none, "\x62\xf1\x7d\x08\x6f\xcd",
        -1, -1);
  CHECK("vmovdqu8", masked(mem(13, 64), 7, 0), zmm(29), none, none,
        "\x62\x41\x7f\x4f\x7f\x6d\x01", 6, -1);
  CHECK("vmovdqu32", masked(vec(3, 128), 5, 1), mem(13, 0), none, none,
        "\x62\xd1\x7e\x8d\x6f\x5d\0", 6, -1);

  /* Both endpoints of disp8*64 and two reasons to require disp32. */
  CHECK("vpaddd", dst, zmm(28), indexed(8128), none, "\x62\x11\x1d\x45\xfe\x4c\xb5\x7f",
        7, -1);
  CHECK("vpaddd", dst, zmm(28), indexed(-8192), none,
        "\x62\x11\x1d\x45\xfe\x4c\xb5\x80", 7, -1);
  CHECK("vpaddd", dst, zmm(28), indexed(8192), none,
        "\x62\x11\x1d\x45\xfe\x8c\xb5\0\x20\0\0", 7, -1);
  CHECK("vpaddd", dst, zmm(28), indexed(1), none,
        "\x62\x11\x1d\x45\xfe\x8c\xb5\1\0\0\0", 7, -1);
  CHECK("vaddps", masked(zmm(23), 5, 1), zmm(17), broadcast(508, 16), none,
        "\x62\xc1\x74\xd5\x58\x7c\x24\x7f", 7, -1);
  CHECK("vaddpd", masked(vec(11, 256), 2, 0), vec(4, 256), broadcast(-1024, 4), none,
        "\x62\x51\xdd\x3a\x58\x5c\x24\x80", 7, -1);
  Operand rip = mem(16, 0);
  rip.symbol = "table";
  CHECK("vpternlogq", masked(zmm(17), 2, 0), zmm(18), rip, imm8(165),
        "\x62\xe3\xed\x42\x25\x0d\0\0\0\0\xa5", 6, 10);
  Operand addr = mem(0, 64);
  addr.address = 32;
  CHECK("vaddps", zmm(0), zmm(3), addr, none, "\x67\x62\xf1\x64\x48\x58\x40\1", 7, -1);
  addr.address = 64;
  addr.symbol = "offset";
  CHECK("vaddps", zmm(0), zmm(3), addr, none, "\x62\xf1\x64\x48\x58\x80\x40\0\0\0", 6,
        -1);

  CHECK("vpsllq", masked(zmm(19), 5, 1), zmm(20), imm8(4), none,
        "\x62\xb1\xe5\xc5\x73\xf4\4", -1, 6);
  CHECK("vpsrlw", zmm(20), zmm(16), mem(13, 64), none, "\x62\xc1\x7d\x40\xd1\x65\4", 6,
        -1);
  CHECK("vpmovzxbd", zmm(17), mem(12, 64), none, none, "\x62\xc2\x7d\x48\x31\x4c\x24\4",
        7, -1);
  CHECK("vpmovusdb", masked(mem(12, 64), 2, 0), zmm(31), none, none,
        "\x62\x42\x7e\x4a\x11\x7c\x24\4", 7, -1);
  CHECK("vpcmpeqb", masked(mask(2), 4, 0), zmm(20), zmm(19), none,
        "\x62\xb1\x5d\x44\x74\xd3", -1, -1);
  CHECK("vpcmpud", masked(mask(4), 1, 0), zmm(28), broadcast(64, 16), imm8(3),
        "\x62\xd3\x1d\x51\x1e\x64\x24\x10\3", 7, 8);
  CHECK("vfmadd231ps", masked(zmm(8), 4, 0), zmm(30), zmm(21), none,
        "\x62\x32\x0d\x44\xb8\xc5", -1, -1);
  CHECK("vcompressps", masked(mem(0, 128), 6, 0), zmm(31), none, none,
        "\x62\x62\x7d\x4e\x8a\x78\x20", 6, -1);
  CHECK("vrndscalepd", masked(zmm(2), 3, 0), zmm(3), imm8(165), none,
        "\x62\xf3\xfd\x4b\x09\xd3\xa5", -1, 6);
  CHECK("vextracti32x4", vec(17, 128), zmm(30), imm8(2), none,
        "\x62\x23\x7d\x48\x39\xf1\2", -1, 6);
  CHECK("vpermt2q", zmm(31), zmm(18), zmm(17), none, "\x62\x22\xed\x40\x7e\xf9", -1,
        -1);
  Operand r8d = {.kind = REG, .reg = 8, .width = 32};
  CHECK("vpbroadcastd", zmm(19), r8d, none, none, "\x62\xc2\x7d\x48\x7c\xd8", -1, -1);

  INVALID("vaddps", masked(zmm(1), 0, 1), zmm(2), zmm(3), none);
  INVALID("vaddps", masked(zmm(1), 8, 0), zmm(2), zmm(3), none);
  INVALID("vaddps", dst, masked(zmm(2), 1, 0), zmm(3), none);
  INVALID("vaddps", dst, zmm(2), broadcast(64, 8), none);
  INVALID("vpaddb", dst, zmm(2), broadcast(64, 64), none);
  INVALID("vaddps", dst, zmm(2), vec(3, 256), none);
  INVALID("vaddps", dst, zmm(32), zmm(3), none);
  INVALID("vmovdqa64", masked(mem(3, 64), 2, 1), zmm(2), none, none);
  INVALID("vmovups", dst, broadcast(0, 16), none, none);
  INVALID("vpternlogd", dst, zmm(2), zmm(3), imm8(256));
  INVALID("vpcmpeqb", masked(mask(1), 2, 1), zmm(2), zmm(3), none);
  INVALID("vpsadbw", dst, zmm(2), zmm(3), none);
  INVALID("vfpclassps", mask(1), mem(0, 0), imm8(1), none);
  INVALID("vpslldq", dst, zmm(2), imm8(1), none);
  INVALID("vpand", dst, zmm(2), zmm(3), none);
  INVALID("vaddss", dst, zmm(2), zmm(3), none);
  return 0;
}
