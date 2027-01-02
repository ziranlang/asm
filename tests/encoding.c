/* Standalone instruction vectors. Compile this file alone with a C99 compiler. */
#include "../encoding.inc"
#include <assert.h>

static Operand reg(int id, int bits) {
  return (Operand){.kind = REG, .width = bits, .reg = id};
}

static Operand xmm(int id) {
  return (Operand){.kind = XMM, .width = 128, .reg = id};
}

static Operand ymm(int id) {
  return (Operand){.kind = XMM, .width = 256, .reg = id};
}

static Operand number(int64_t n) {
  return (Operand){.kind = IMM, .value = n};
}

static Operand mem(int base, int index, int scale, int64_t offset) {
  return (Operand){
      .kind = MEM, .base = base, .index = index, .scale = scale, .value = offset};
}

/* Byte strings may contain zeroes. An empty string expects rejection. */
#define CHECK(op, d, s, t, expected, disp, imm)                                        \
  CHECK4(op, d, s, t, none, expected, disp, imm)
#define CHECK4(op, d, s, t, u, expected, disp, imm)                                    \
  do {                                                                                 \
    unsigned char bytes[16];                                                           \
    int displacement = -2, immediate = -2;                                             \
    int n = encode_x86(64, 0, op, d, s, t, u, bytes, &displacement, &immediate);       \
    assert(n == (int)sizeof(expected) - 1);                                            \
    assert(!memcmp(bytes, expected, (size_t)n));                                       \
    assert(displacement == (disp) && immediate == (imm));                              \
  } while (0)

int main(void) {
  static const char *const conditions[16][3] = {
      {"o"},        {"no"},       {"b", "c", "nae"}, {"ae", "nb", "nc"},
      {"e", "z"},   {"ne", "nz"}, {"be", "na"},      {"a", "nbe"},
      {"s"},        {"ns"},       {"p", "pe"},       {"np", "po"},
      {"l", "nge"}, {"ge", "nl"}, {"le", "ng"},      {"g", "nle"}};
  for (int i = 0; i < 16; ++i) {
    for (int j = 0; j < 3 && conditions[i][j]; ++j) {
      assert(x86_condition(conditions[i][j]) == i);
    }
  }
  const char *invalid[] = {"",    "n",  "npe", "npo",  "nno",
                           "aex", "cX", "mp",  "rcxz", "\xff"};
  for (unsigned i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
    assert(x86_condition(invalid[i]) == -1);
  }
  Operand none = {0};
  Operand target = {.kind = IMM, .symbol = "label"};
  Operand rip = mem(16, -1, 1, 0);
  rip.symbol = "table";
  Operand mm1 = {.kind = MM, .width = 64, .reg = 1};
  Operand mm7 = {.kind = MM, .width = 64, .reg = 7};
  Operand narrow = mem(0, -1, 1, 0);
  narrow.width = 32;
  CHECK("pfadd", mm1, mm7, none, "\x0f\x0f\xcf\x9e", -1, -1);
  CHECK("pavgusb", mm7, rip, none, "\x0f\x0f\x3d\0\0\0\0\xbf", 3, -1);
  CHECK("pi2fw", mm1, mem(13, 12, 4, 8), none, "\x43\x0f\x0f\x4c\xa5\x08\x0c", 5, -1);
  CHECK("pfmul", mm1, narrow, none, "", -1, -1);
  CHECK("pfmul", xmm(1), mm7, none, "", -1, -1);
  CHECK("pfmul", mm1, mm7, number(1), "", -1, -1);
  CHECK("pfrcpv", mm1, mm7, none, "", -1, -1);
  CHECK("vpfmul", mm1, mm7, none, "", -1, -1);
  CHECK("jnz", target, none, none, "\x0f\x85\0\0\0\0", -1, 2);
  CHECK("call", target, none, none, "\xe8\0\0\0\0", -1, 1);
  CHECK("call", reg(9, 64), none, none, "\x41\xff\xd1", -1, -1);
  CHECK("lea", reg(9, 64), rip, none, "\x4c\x8d\x0d\0\0\0\0", 3, -1);
  CHECK("pshufd", xmm(10), rip, number(27), "\x66\x44\x0f\x70\x15\0\0\0\0\x1b", 5, 9);
  CHECK("mov", reg(8, 64), mem(13, 12, 4, 0), none, "\x4f\x8b\x44\xa5\0", 4, -1);
  CHECK("mov", mem(-1, 9, 8, -128), reg(2, 32), none,
        "\x42\x89\x14\xcd\x80\xff\xff\xff", 4, -1);
  CHECK("mov", reg(0, 8), reg(18, 8), none, "\x88\xf0", -1, -1);
  CHECK("movzx", reg(0, 32), reg(6, 8), none, "\x40\x0f\xb6\xc6", -1, -1);
  CHECK("shr", reg(10, 64), none, none, "\x49\xd1\xea", -1, -1);
  CHECK("shl", reg(10, 64), reg(1, 8), none, "\x49\xd3\xe2", -1, -1);
  CHECK("and", reg(9, 32), number(-2), none, "\x41\x83\xe1\xfe", -1, 3);
  CHECK("imul", reg(2, 64), reg(1, 64), number(128), "\x48\x69\xd1\x80\0\0\0", -1, 3);
  CHECK("movabs", reg(8, 64), number(1), none, "\x49\xb8\1\0\0\0\0\0\0\0", -1, 2);
  CHECK("rep movsb", none, none, none, "\xf3\xa4", -1, -1);
  CHECK("movq", xmm(0), mem(7, -1, 1, 0), none, "\xf3\x0f\x7e\x07", -1, -1);
  CHECK("movq", reg(8, 64), xmm(0), none, "\x66\x49\x0f\x7e\xc0", -1, -1);
  CHECK("pshufb", xmm(9), xmm(11), none, "\x66\x45\x0f\x38\0\xcb", -1, -1);
  CHECK("psrldq", xmm(9), number(8), none, "\x66\x41\x0f\x73\xd9\x08", -1, 5);
  CHECK("comisd", xmm(3), mem(4, -1, 1, 40), none, "\x66\x0f\x2f\x5c\x24\x28", 5, -1);

  CHECK("movsx", reg(2, 32), reg(16, 8), none, "\x0f\xbe\xd4", -1, -1);
  CHECK("shld", reg(12, 64), reg(10, 64), number(5), "\x4d\x0f\xa4\xd4\x05", -1, 4);
  CHECK("xadd", mem(0, -1, 1, 0), reg(11, 16), none, "\x66\x44\x0f\xc1\x18", -1, -1);
  CHECK("popcnt", reg(11, 64), reg(8, 64), none, "\xf3\x4d\x0f\xb8\xd8", -1, -1);
  CHECK("cvttsd2si", reg(2, 64), mem(0, -1, 1, 0), none, "\xf2\x48\x0f\x2c\x10", -1,
        -1);
  CHECK("psubusw", xmm(13), xmm(14), none, "\x66\x45\x0f\xd9\xee", -1, -1);
  CHECK("vaddps", ymm(1), ymm(2), ymm(3), "\xc5\xec\x58\xcb", -1, -1);
  CHECK("vaddps", ymm(13), ymm(10), ymm(9), "\xc4\x41\x2c\x58\xe9", -1, -1);
  CHECK4("vshufpd", ymm(10), ymm(11), mem(12, 9, 4, 32), number(5),
         "\xc4\x01\x25\xc6\x54\x8c\x20\x05", 6, 7);
  CHECK("vpsllq", ymm(14), ymm(12), number(17), "\xc4\xc1\x0d\x73\xf4\x11", -1, 5);
  CHECK("vfmadd231pd", ymm(8), ymm(7), ymm(13), "\xc4\x42\xc5\xb8\xc5", -1, -1);
  CHECK("vpmovsxbd", ymm(11), mem(8, -1, 1, 24), none, "\xc4\x42\x7d\x21\x58\x18", 5,
        -1);
  CHECK4("vperm2f128", ymm(2), ymm(15), ymm(7), number(1), "\xc4\xe3\x05\x06\xd7\x01",
         -1, 5);
  CHECK("vcvtsi2sd", xmm(12), xmm(3), reg(11, 64), "\xc4\x41\xe3\x2a\xe3", -1, -1);
  CHECK4("vroundsd", xmm(1), xmm(12), xmm(6), number(1), "\xc4\xe3\x19\x0b\xce\x01", -1,
         5);
  CHECK("vaddps", xmm(0), ymm(1), ymm(2), "", -1, -1);
  CHECK("vaddss", ymm(0), ymm(1), ymm(2), "", -1, -1);
  CHECK("vaddps", ymm(0), ymm(1), none, "", -1, -1);
  CHECK("vpslld", ymm(0), ymm(1), ymm(2), "", -1, -1);
  CHECK("psubb", ymm(1), ymm(2), none, "", -1, -1);
  CHECK("vshufpd", ymm(0), ymm(1), ymm(2), "", -1, -1);
  CHECK("vfmadd312pd", ymm(0), ymm(1), ymm(2), "", -1, -1);
  CHECK("mov", reg(16, 8), reg(8, 8), none, "", -1, -1);
  CHECK("mov", reg(4, 8), reg(16, 8), none, "", -1, -1);
  CHECK("mov", reg(0, 32), mem(16, 1, 2, 0), none, "", -1, -1);
  CHECK("mov", reg(0, 32), mem(0, 4, 1, 0), none, "", -1, -1);
  CHECK("mov", reg(0, 32), mem(0, 2, 3, 0), none, "", -1, -1);
  CHECK("mov", rip, rip, none, "", -1, -1);
  CHECK("mov", reg(0, 32), reg(2, 64), none, "", -1, -1);
  CHECK("add", reg(0, 64), number(INT64_MAX), none, "", -1, -1);
  CHECK("pshufd", xmm(0), rip, number(256), "", -1, -1);
  CHECK("pshufd", xmm(0), rip, none, "", -1, -1);
  CHECK("movq", reg(0, 32), xmm(0), none, "", -1, -1);
  CHECK("ret", number(1), none, none, "\xc2\x01\0", -1, 1);
  /* GNU as and Iced byte vectors. FMA4 can place memory in either slot. */
  Operand base = mem(0, -1, 1, 0), indexed = mem(13, 14, 4, 24), forced = xmm(2);
  forced.evex = 1;
  CHECK4("vfmaddps", ymm(9), ymm(10), indexed, ymm(12),
         "\xc4\x03\x2d\x68\x4c\xb5\x18\xc0", 6, -1);
  CHECK4("vfmaddps", ymm(9), ymm(10), ymm(12), indexed,
         "\xc4\x03\xad\x68\x4c\xb5\x18\xc0", 6, -1);
  CHECK4("vfnmsubsd", xmm(1), xmm(2), xmm(3), xmm(4), "\xc4\xe3\xe9\x7f\xcc\x30", -1,
         -1);
  CHECK4("vpblendvb", ymm(2), ymm(6), base, ymm(4), "\xc4\xe3\x4d\x4c\x10\x40", -1, -1);
  CHECK("vpermilpd", ymm(1), ymm(4), number(3), "\xc4\xe3\x7d\x05\xcc\x03", -1, 5);
  CHECK4("vpinsrq", xmm(9), xmm(6), reg(10, 64), number(2), "\xc4\x43\xc9\x22\xca\x02",
         -1, 5);
  CHECK("vpextrw", reg(2, 32), xmm(3), number(1), "\xc5\xf9\xc5\xd3\x01", -1, 4);
  CHECK("vpextrb", mem(11, -1, 1, 8), xmm(12), number(3),
        "\xc4\x43\x79\x14\x63\x08\x03", 5, 6);
  CHECK("vextractps", reg(0, 32), xmm(1), number(2), "\xc4\xe3\x79\x17\xc8\x02", -1, 5);
  CHECK("vpdpbusd", xmm(2), xmm(6), base, "\xc4\xe2\x49\x50\x10", -1, -1);
  CHECK("vpdpbusd", forced, xmm(6), base, "\x62\xf2\x4d\x08\x50\x10", -1, -1);
  CHECK("vpmadd52luq", ymm(1), ymm(2), ymm(3), "\xc4\xe2\xed\xb4\xcb", -1, -1);
  CHECK("vaesenc", ymm(2), ymm(6), base, "\xc4\xe2\x4d\xdc\x10", -1, -1);
  CHECK4("vgf2p8affineqb", xmm(2), xmm(6), base, number(5), "\xc4\xe3\xc9\xce\x10\x05",
         -1, 5);
  CHECK("vpcmpestriq", xmm(2), base, number(5), "\xc4\xe3\xf9\x61\x10\x05", -1, 5);
  CHECK("vldmxcsr", base, none, none, "\xc5\xf8\xae\x10", -1, -1);
  CHECK("vstmxcsr", base, none, none, "\xc5\xf8\xae\x18", -1, -1);
  CHECK("vsha512rnds2", ymm(2), ymm(6), xmm(3), "\xc4\xe2\x4f\xcb\xd3", -1, -1);
  CHECK4("vsm3rnds2", xmm(2), xmm(6), base, number(5), "\xc4\xe3\x49\xde\x10\x05", -1,
         5);
  CHECK("vcvtneps2bf16y", xmm(2), base, none, "\xc4\xe2\x7e\x72\x10", -1, -1);
  CHECK4("vfnmsubsd", ymm(1), ymm(2), ymm(3), ymm(4), "", -1, -1);
  CHECK4("vfmaddps", xmm(1), xmm(2), base, base, "", -1, -1);
  CHECK4("vblendvps", xmm(1), xmm(2), xmm(3), base, "", -1, -1);
  CHECK4("vpinsrq", xmm(1), xmm(2), reg(3, 32), number(1), "", -1, -1);
  CHECK("vpextrb", narrow, xmm(1), number(1), "", -1, -1);
  CHECK("vextractps", reg(0, 32), ymm(1), number(2), "", -1, -1);
  CHECK("vldmxcsr", xmm(1), none, none, "", -1, -1);
  CHECK("vsha512rnds2", ymm(2), ymm(6), base, "", -1, -1);
  CHECK("vcvtneeph2ps", xmm(1), xmm(2), none, "", -1, -1);
  CHECK("vaesimc", ymm(1), ymm(2), none, "", -1, -1);
  CHECK("vpcmpistri", xmm(1), base, number(256), "", -1, -1);
  return 0;
}
