/* Standalone instruction vectors. Compile this file alone with a C99 compiler. */
#include "../encoding.inc"
#include <assert.h>

static Operand reg(int id, int bits) {
  return (Operand){.kind = REG, .width = bits, .reg = id};
}

static Operand xmm(int id) {
  return (Operand){.kind = XMM, .width = 128, .reg = id};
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
  do {                                                                                 \
    unsigned char bytes[16];                                                           \
    int displacement = -2, immediate = -2;                                             \
    int n = encode_x86(op, d, s, t, bytes, &displacement, &immediate);                 \
    assert(n == (int)sizeof(expected) - 1);                                            \
    assert(!memcmp(bytes, expected, (size_t)n));                                       \
    assert(displacement == (disp) && immediate == (imm));                              \
  } while (0)

int main(void) {
  Operand none = {0};
  Operand target = {.kind = IMM, .symbol = "label"};
  Operand rip = mem(16, -1, 1, 0);
  rip.symbol = "table";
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
  CHECK("ret", number(1), none, none, "", -1, -1);
  return 0;
}
