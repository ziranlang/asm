/* Standalone byte-level tests for the x87 encoder. */
#include "../encoding.inc"
#include <assert.h>

static Operand st(int i) {
  return (Operand){.kind = ST, .width = 80, .reg = i};
}

/* [bx+si], [eax] and [rax] all use ModR/M r/m=0. */
static Operand memory(int mode, int width) {
  return (Operand){.kind = MEM,
                   .width = width,
                   .base = mode == 16 ? 3 : 0,
                   .index = mode == 16 ? 6 : -1,
                   .scale = 1};
}

static void check(int mode, int intel, const char *op, Operand d, Operand s,
                  const char *expected, size_t n, int displacement) {
  unsigned char bytes[16];
  int disp, imm;
  Operand none = {0};
  int length = encode_x86(mode, intel, op, d, s, none, none, bytes, &disp, &imm);
  assert(length == (int)n);
  assert(!memcmp(bytes, expected, n));
  assert(disp == displacement && imm == -1);
}

#define CHECK(intel, op, d, s, expected)                                               \
  check(mode, intel, op, d, s, expected, sizeof(expected) - 1, -1)

int main(void) {
  Operand none = {0}, ax = {.kind = REG, .width = 16, .reg = 0};
  for (int mode = 16; mode <= 64; mode *= 2) {
    Operand m = memory(mode, 0);
    CHECK(0, "fadds", m, none, "\xd8\x00");
    CHECK(1, "fadd", st(0), memory(mode, 32), "\xd8\x00");
    CHECK(0, "fdivrl", m, none, "\xdc\x38");
    CHECK(1, "fcomp", memory(mode, 64), none, "\xdc\x18");
    CHECK(0, "ficoms", m, none, "\xde\x10");
    CHECK(1, "fisubr", st(0), memory(mode, 32), "\xda\x28");
    CHECK(0, "fldt", m, none, "\xdb\x28");
    CHECK(1, "fld", st(0), memory(mode, 64), "\xdd\x00");
    CHECK(1, "fstp", memory(mode, 80), st(0), "\xdb\x38");
    CHECK(0, "fstps", m, none, "\xd9\x18");
    CHECK(0, "fildll", m, none, "\xdf\x28");
    CHECK(0, "fildq", m, none, "\xdf\x28");
    CHECK(0, "fists", m, none, "\xdf\x10");
    CHECK(1, "fisttp", memory(mode, 32), st(0), "\xdb\x08");
    CHECK(0, "fisttpll", m, none, "\xdd\x08");
    CHECK(0, "fistpq", m, none, "\xdf\x38");
    CHECK(1, "fbld", memory(mode, 80), none, "\xdf\x20");
    CHECK(0, "fbstp", m, none, "\xdf\x30");
    CHECK(0, "fldcww", m, none, "\xd9\x28");
    CHECK(1, "fstcw", m, none, "\x9b\xd9\x38");
    CHECK(0, "fnstsw", ax, none, "\xdf\xe0");
    CHECK(1, "fstsw", ax, none, "\x9b\xdf\xe0");
    CHECK(0, "fnstsww", m, none, "\xdd\x38");
    CHECK(1, "fldenv", m, none, "\xd9\x20");
    CHECK(0, "fxsave", m, none, "\x0f\xae\x00");
    if (mode == 16) {
      CHECK(0, "fstenvl", m, none, "\x9b\x66\xd9\x30");
      CHECK(1, "frstor", memory(mode, 864), none, "\x66\xdd\x20");
      CHECK(0, "fnsaves", m, none, "\xdd\x30");
    } else {
      CHECK(0, "fstenvs", m, none, "\x9b\x66\xd9\x30");
      CHECK(1, "frstor", memory(mode, 752), none, "\x66\xdd\x20");
      CHECK(0, "fnsavel", m, none, "\xdd\x30");
    }
    if (mode == 64) {
      CHECK(1, "fxrstor64", m, none, "\x48\x0f\xae\x08");
      CHECK(1, "fstdw", ax, none, "");
      Operand sib = {
          .kind = MEM, .width = 64, .base = 12, .index = 9, .scale = 4, .value = -8};
      check(mode, 1, "fmul", st(0), sib, "\x43\xdc\x4c\x8c\xf8", 5, 4);
      Operand rip = {
          .kind = MEM, .width = 32, .base = 16, .index = -1, .scale = 1, .symbol = "x"};
      check(mode, 1, "fld", rip, none, "\xd9\x05\0\0\0\0", 6, 2);
      m.address = 32;
      CHECK(1, "fstsw", m, none, "\x9b\x67\xdd\x38");
    } else {
      CHECK(1, "fxrstor64", m, none, "");
      CHECK(1, "fstdw", ax, none, "\x9b\xdf\xe1");
      CHECK(0, "fnstsg", ax, none, "\xdf\xe2");
    }
    CHECK(0, "fld", st(7), none, "\xd9\xc7");
    CHECK(1, "fstp", st(1), st(0), "\xdd\xd9");
    CHECK(0, "fxch", st(5), none, "\xd9\xcd");
    CHECK(1, "ffreep", st(3), none, "\xdf\xc3");
    CHECK(1, "fcmovnbe", st(0), st(3), "\xdb\xd3");
    CHECK(1, "fcomi", st(0), st(4), "\xdb\xf4");
    CHECK(0, "fucomip", st(0), st(7), "\xdf\xef");
    CHECK(0, "fcomp", st(3), none, "\xd8\xdb");
    CHECK(1, "fmulp", st(6), none, "\xde\xce");
    CHECK(0, "fsub", st(0), st(2), "\xd8\xe2");
    CHECK(1, "fsub", st(0), st(2), "\xd8\xe2");
    CHECK(0, "fsub", st(2), st(0), "\xdc\xe2");
    CHECK(1, "fsub", st(2), st(0), "\xdc\xea");
    CHECK(0, "fdivrp", st(3), st(0), "\xde\xfb");
    CHECK(1, "fdivrp", st(3), st(0), "\xde\xf3");
    CHECK(1, "fadd", st(2), st(1), "");
    CHECK(1, "faddp", st(0), st(3), "");
    CHECK(0, "fld", st(8), none, "");
    CHECK(0, "faddl", memory(mode, 32), none, "");
    CHECK(1, "fld", memory(mode, 0), none, "");
    CHECK(1, "fld", memory(mode, 32), st(0), "");
    CHECK(1, "fst", memory(mode, 80), none, "");
    CHECK(1, "fist", memory(mode, 64), none, "");
    CHECK(1, "fstp", memory(mode, 32), st(1), "");
    CHECK(1, "fnstsw", st(0), none, "");
    CHECK(1, "flds", memory(mode, 32), none, "");
  }
  return 0;
}
