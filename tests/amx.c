/* SDK x86-64 decoder vectors and LLVM MC addressing cases. Byte checks only. */
#include "../encoding.inc"
#include <assert.h>
#include <stdio.h>

static Operand tile(int id) {
  return (Operand){.kind = TMM, .width = 8192, .reg = id};
}

static void check(int mode, const char *op, Operand d, Operand s, Operand t,
                  const char *hex, int displacement) {
  unsigned char bytes[16];
  int disp, imm;
  int n = encode_x86(mode, 1, op, d, s, t, (Operand){0}, bytes, &disp, &imm);
  char actual[33] = {0};
  for (int i = 0; i < n; ++i) {
    sprintf(actual + 2 * i, "%02x", bytes[i]);
  }
  if (strcmp(actual, hex)) {
    fprintf(stderr, "%s expected '%s', got '%s'\n", op, hex, actual);
  }
  assert(!strcmp(actual, hex) && disp == displacement && imm == -1);
#ifdef DUMP_BYTES
  fwrite(bytes, 1, n, stdout);
#endif
}

int main(void) {
  Operand z = {0}, a = tile(2), b = tile(3), c = tile(4);
  Operand m = {.kind = MEM, .index = -1, .scale = 1};
  Operand sib = {.kind = MEM, .base = 1, .index = 2, .scale = 4};
  check(64, "ldtilecfg", m, z, z, "c4e2784900", -1);
  check(64, "tilerelease", z, z, z, "c4e27849c0", -1);
  check(64, "sttilecfg", m, z, z, "c4e2794900", -1);
  check(64, "tilezero", a, z, z, "c4e27b49d0", -1);
  check(64, "tileloaddt1", a, sib, z, "c4e2794b1491", -1);
  check(64, "tilestored", sib, a, z, "c4e27a4b1491", -1);
  check(64, "tileloadd", a, sib, z, "c4e27b4b1491", -1);
  check(64, "tdpbf16ps", a, b, c, "c4e25a5cd3", -1);
  check(64, "tdpbuud", a, b, c, "c4e2585ed3", -1);
  check(64, "tdpbusd", a, b, c, "c4e2595ed3", -1);
  check(64, "tdpbsud", a, b, c, "c4e25a5ed3", -1);
  check(64, "tdpbssd", a, b, c, "c4e25b5ed3", -1);
  check(64, "tdpfp16ps", a, b, c, "c4e25b5cd3", -1);
  check(64, "tcmmrlfp16ps", a, b, c, "c4e2586cd3", -1);
  check(64, "tcmmimfp16ps", a, b, c, "c4e2596cd3", -1);
  check(64, "tilezero", tile(7), z, z, "c4e27b49f8", -1);
  check(64, "tileloadd", tile(0), m, z, "c4e27b4b0420", -1);
  sib.base = 13;
  sib.index = 12;
  sib.value = -16;
  check(64, "tileloadd", tile(1), sib, z, "c4827b4b4ca5f0", 6);
  sib.base = 3;
  sib.index = 9;
  sib.scale = 2;
  sib.value = 512;
  check(64, "tilestored", sib, b, z, "c4a27a4b9c4b00020000", 6);
  m.base = 16;
  m.value = 32;
  check(64, "ldtilecfg", m, z, z, "c4e278490520000000", 5);
  check(64, "tileloadd", a, m, z, "", -1);
  check(64, "tilestored", a, sib, z, "", -1);
  check(64, "tileloadd", a, sib, b, "", -1);
  check(64, "tilerelease", a, z, z, "", -1);
  check(64, "tilezero", tile(8), z, z, "", -1);
  check(64, "tilezero", a, b, z, "", -1);
  check(64, "tdpbf16ps", a, a, c, "", -1);
  check(64, "tdpbssd", a, b, a, "", -1);
  check(64, "tcmmimfp16ps", a, b, b, "", -1);
  check(64, "tdpfp16ps", a, b, sib, "", -1);
  check(32, "tilerelease", z, z, z, "", -1);
  check(32, "tilezero", a, z, z, "", -1);
  m.width = 64;
  check(64, "sttilecfg", m, z, z, "", -1);
  return 0;
}
