/* Standalone C99 regression vectors from the SDK x86 decoder corpus.
 * Define DUMP_BYTES to disassemble the successful cases as one binary stream. */
#include "../encoding.inc"
#include <assert.h>
#include <stdio.h>

static Operand reg(Kind kind, int width, int id) {
  return (Operand){.kind = kind, .width = width, .reg = id};
}

static Operand imm(int n) {
  return (Operand){.kind = IMM, .value = n};
}

static void check(const char *op, Operand d, Operand s, Operand t, Operand u,
                  Operand fifth, const char *hex) {
  unsigned char bytes[16];
  int disp, offset, n;
  if (fifth.kind != NONE) {
    X86Output out = {bytes, 0, -1, -1, 64, 64, 1};
    n = x86_vpermil2(&out, op, d, s, t, u, fifth) ? out.n : 0;
  } else {
    n = encode_x86(64, 1, op, d, s, t, u, bytes, &disp, &offset);
  }
  char actual[33] = {0};
  for (int i = 0; i < n; ++i) {
    sprintf(actual + 2 * i, "%02x", bytes[i]);
  }
  if (strcmp(hex, actual)) {
    fprintf(stderr, "%s expected %s, got %s\n", op, hex, actual);
  }
  assert(!strcmp(hex, actual));
#ifdef DUMP_BYTES
  fwrite(bytes, 1, n, stdout);
#endif
}

int main(void) {
  Operand z = {0}, m = {.kind = MEM, .index = -1, .scale = 1}, a = imm(0xa5);
  Operand x = reg(XMM, 128, 1), y = reg(XMM, 128, 2), v = reg(XMM, 128, 6);
  Operand mm = reg(MM, 64, 1), ecx = reg(REG, 32, 1), rcx = reg(REG, 64, 1);
#define TWO(op, d, s, hex) check(op, d, s, z, z, z, hex)
#define THREE(op, d, s, t, hex) check(op, d, s, t, z, z, hex)
  TWO("cvtpi2ps", x, m, "0f2a08");
  TWO("cvtpi2pd", x, mm, "660f2ac9");
  TWO("cvttps2pi", mm, m, "0f2c08");
  TWO("cvttpd2pi", mm, x, "660f2cc9");
  TWO("cvtps2pi", mm, m, "0f2d08");
  TWO("cvtpd2pi", mm, m, "660f2d08");
  TWO("movntss", m, x, "f30f2b08");
  TWO("movntsd", m, x, "f20f2b08");
  TWO("movntq", m, mm, "0fe708");
  TWO("movq2dq", x, reg(MM, 64, 5), "f30fd6cd");
  TWO("movdq2q", mm, reg(XMM, 128, 5), "f20fd6cd");
  TWO("maskmovq", reg(MM, 64, 2), reg(MM, 64, 3), "0ff7d3");
  TWO("maskmovdqu", y, reg(XMM, 128, 3), "660ff7d3");
  TWO("movmskps", rcx, reg(XMM, 128, 5), "480f50cd");
  TWO("movmskpd", rcx, reg(XMM, 128, 5), "66480f50cd");
  TWO("pmovmskb", rcx, reg(MM, 64, 5), "480fd7cd");
  TWO("vpmovmskb", rcx, reg(XMM, 256, 5), "c4e1fdd7cd");
  TWO("vmovmskps", reg(REG, 64, 2), reg(XMM, 256, 3), "c4e1fc50d3");
  TWO("vmovmskpd", reg(REG, 64, 2), reg(XMM, 128, 3), "c4e1f950d3");
  TWO("vmovq", y, reg(XMM, 128, 9), "c579d6ca");
  TWO("vmovntdq", y, reg(XMM, 128, 9), "");
  THREE("vmovss", y, v, reg(XMM, 128, 9), "c54a11ca");
  THREE("vmovsd", y, v, reg(XMM, 128, 9), "c54b11ca");
  THREE("pinsrw", mm, m, a, "0fc408a5");
  THREE("pinsrw", x, m, a, "660fc408a5");
  THREE("pinsrb", x, m, a, "660f3a2008a5");
  THREE("pinsrd", x, m, a, "660f3a2208a5");
  THREE("pinsrq", x, m, a, "66480f3a2208a5");
  THREE("pextrw", ecx, reg(MM, 64, 5), a, "0fc5cda5");
  THREE("pextrw", rcx, reg(XMM, 128, 5), a, "66480fc5cda5");
  THREE("vpextrw", reg(REG, 64, 2), reg(XMM, 128, 3), a, "c4e1f9c5d3a5");
  m.value = 1;
  THREE("pextrb", m, x, a, "660f3a144801a5");
  THREE("pextrw", m, x, a, "660f3a154801a5");
  THREE("pextrd", m, x, a, "660f3a164801a5");
  THREE("pextrq", m, x, a, "66480f3a164801a5");
  THREE("extractps", m, x, a, "660f3a174801a5");
  m.value = 0;
  THREE("extrq", x, a, imm(0xfd), "660f78c1a5fd");
  check("insertq", y, x, a, imm(0xfd), z, "f20f78d1a5fd");
  TWO("extrq", y, x, "660f79d1");
  TWO("insertq", y, x, "f20f79d1");
  Operand k = reg(XMM, 128, 4);
  check("vpermil2ps", y, v, m, k, imm(1), "c4e349481041");
  check("vpermil2pd", y, v, k, m, imm(1), "c4e3c9491041");
  check("vpermil2ps", y, v, x, k, imm(3), "c4e34948d143");
  check("vpermil2ps", y, v, x, k, imm(16), "");
  check("vpermil2pd", y, v, m, m, imm(1), "");
  check("vpermil2pd", y, v, x, reg(XMM, 256, 4), imm(1), "");
  y.width = v.width = 256;
  k = reg(XMM, 256, 5);
  check("vpermil2pd", y, v, m, k, imm(2), "c4e34d491052");
  check("vpermil2ps", y, v, k, m, imm(2), "c4e3cd481052");
  const char *cc[] = {"o", "no", "b", "ae", "e", "ne", "be", "a",
                      "s", "ns", "p", "np", "l", "ge", "le", "g"};
  for (int i = 0; i < 16; ++i) {
    char op[16], hex[16];
    sprintf(op, "cmp%sxadd", cc[i]);
    for (int w = 32; w <= 64; w += 32) {
      sprintf(hex, "c4e2%02x%02x10", w == 32 ? 0x49 : 0xc9, 0xe0 + i);
      THREE(op, m, reg(REG, w, 2), reg(REG, w, 6), hex);
    }
  }
  THREE("cmpoxadd", m, ecx, rcx, "");
  THREE("cmpoxadd", ecx, ecx, ecx, "");
  THREE("cmpbadxadd", m, ecx, ecx, "");
  THREE("pextrw", m, mm, a, "");
  THREE("pinsrb", mm, ecx, a, "");
  THREE("pinsrd", x, rcx, a, "");
  TWO("movntss", x, m, "");
  TWO("maskmovq", mm, x, "");
  TWO("vmovq2dq", x, mm, "");
  TWO("movmskps", ecx, y, "");
  m.width = 64;
  TWO("cvtpd2pi", mm, m, "");
  THREE("cmpoxadd", m, ecx, ecx, "");
  for (int mode = 16; mode <= 32; mode += 16) {
    unsigned char bytes[16];
    int disp, offset;
    assert(encode_x86(mode, 1, "pinsrw", mm, ecx, a, z, bytes, &disp, &offset) == 4);
    assert(!memcmp(bytes, "\x0f\xc4\xc9\xa5", 4) && offset == 3);
    assert(!encode_x86(mode, 1, "cmpoxadd",
                       (Operand){.kind = MEM, .base = 3, .index = -1, .scale = 1}, ecx,
                       ecx, z, bytes, &disp, &offset));
  }
  return 0;
}
