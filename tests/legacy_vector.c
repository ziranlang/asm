/* Decoder bytes from SDK x86-16/32/64, including Cyrix and KNC profiles.
 * Only assemble and compare bytes. Never execute the instructions. */
#include "../encoding.inc"
#include <assert.h>
#include <stdio.h>

static Operand r(Kind kind, int width, int id) {
  return (Operand){.kind = kind, .width = width, .reg = id};
}

static Operand mem(int bits) {
  return (Operand){.kind = MEM, .width = bits, .index = -1, .scale = 1};
}

static void check(int mode, int intel, const char *op, Operand d, Operand s, Operand t,
                  const char *hex) {
  unsigned char bytes[16];
  int disp, imm, n;
  if (!strncmp(op, "aesencwide", 10) || !strncmp(op, "aesdecwide", 10)) {
    X86Output out = {bytes, 0, -1, -1, mode, mode, intel};
    n = x86_vector(&out, op, d, s, t, (Operand){0}) ? out.n : 0;
  } else {
    n = encode_x86(mode, intel, op, d, s, t, (Operand){0}, bytes, &disp, &imm);
  }
  char actual[33] = {0};
  for (int i = 0; i < n; ++i) {
    sprintf(actual + 2 * i, "%02x", bytes[i]);
  }
  if (strcmp(hex, actual)) {
    fprintf(stderr, "%s expected %s, got %s\n", op, hex, actual);
  }
  assert(!strcmp(hex, actual));
}

int main(void) {
  Operand z = {0}, a = {.kind = IMM, .value = 0xa5}, b = {.kind = IMM, .value = 0x5a};
  Operand x0 = r(XMM, 128, 0), x = r(XMM, 128, 1), y = r(XMM, 128, 2), m = mem(0);
  Operand ebx = r(REG, 32, 3), rbx = r(REG, 64, 3), edx = r(REG, 32, 2);
#define C(op, d, s, t, hex) check(64, 1, op, d, s, t, hex)

  static const struct {
    const char *name, *bytes;
    int mask;
  } binary[] = {{"pblendvb", "660f381008", 1},   {"blendvps", "660f381408", 1},
                {"blendvpd", "660f381508", 1},   {"sha1nexte", "0f38c808", 0},
                {"sha1msg1", "0f38c908", 0},     {"sha1msg2", "0f38ca08", 0},
                {"sha256rnds2", "0f38cb08", 1},  {"sha256msg1", "0f38cc08", 0},
                {"sha256msg2", "0f38cd08", 0},   {"gf2p8mulb", "660f38cf08", 0},
                {"aesimc", "660f38db08", 0},     {"aesenc", "660f38dc08", 0},
                {"aesenclast", "660f38dd08", 0}, {"aesdec", "660f38de08", 0},
                {"aesdeclast", "660f38df08", 0}};

  for (size_t i = 0; i < sizeof binary / sizeof *binary; ++i) {
    const char *op = binary[i].name;
    C(op, x, m, z, binary[i].bytes);
    check(64, 0, op, x, m, x0, binary[i].mask ? binary[i].bytes : "");
    C(op, x, m, y, "");
    C(op, x, mem(64), z, "");
    C(op, r(XMM, 256, 1), r(XMM, 256, 2), z, "");
  }
  C("aesenc", r(XMM, 128, 9), r(XMM, 128, 10), z, "66450f38dcca");
  C("vaesenc", y, x, m, "c4e271dc10");
  C("pclmulqdq", x, m, a, "660f3a4408a5");
  C("pcmpestrm", x, m, a, "660f3a6008a5");
  C("pcmpestri", x, m, a, "660f3a6108a5");
  C("pcmpistrm", x, m, a, "660f3a6208a5");
  C("pcmpistri", x, m, a, "660f3a6308a5");
  C("pcmpestrm64", x, m, a, "66480f3a6008a5");
  C("pcmpestri64", x, m, a, "66480f3a6108a5");
  check(64, 0, "pcmpestriq", x, m, a, "66480f3a6108a5");
  check(32, 1, "pcmpestrm64", x, m, a, "");
  C("pcmpestrm", x, m, z, "");
  C("sha1rnds4", x, m, a, "0f3acc08a5");
  C("gf2p8affineqb", x, m, a, "660f3ace08a5");
  C("gf2p8affineinvqb", x, m, a, "660f3acf08a5");
  C("aeskeygenassist", x, m, b, "660f3adf085a");
  C("aesenc128kl", y, mem(384), z, "f30f38dc10");
  C("aesdec128kl", y, m, z, "f30f38dd10");
  C("aesenc256kl", y, mem(512), z, "f30f38de10");
  C("aesdec256kl", y, m, z, "f30f38df10");
  C("aesenc128kl", y, mem(512), z, "");
  C("aesenc256kl", y, x, z, "");
  C("loadiwkey", y, r(XMM, 128, 3), z, "f30f38dcd3");
  C("loadiwkey", y, m, z, "");
  C("encodekey128", edx, ebx, z, "f30f38fad3");
  C("encodekey256", edx, ebx, z, "f30f38fbd3");
  C("encodekey128", edx, rbx, z, "");
  C("aesencwide128kl", m, z, z, "f30f38d800");
  C("aesdecwide128kl", m, z, z, "f30f38d808");
  C("aesencwide256kl", m, z, z, "f30f38d810");
  C("aesdecwide256kl", m, z, z, "f30f38d818");
  C("aesdecwide256kl", mem(384), z, z, "");
  C("movbe", r(REG, 16, 3), m, z, "660f38f018");
  C("movbe", m, ebx, z, "0f38f118");
  C("movbe", rbx, m, z, "480f38f018");
  check(64, 0, "movbeq", m, rbx, z, "480f38f118");
  C("movbe", ebx, edx, z, "");
  C("crc32", ebx, mem(8), z, "f20f38f018");
  C("crc32", rbx, mem(8), z, "f2480f38f018");
  C("crc32", ebx, mem(16), z, "66f20f38f118");
  C("crc32", ebx, mem(32), z, "f20f38f118");
  C("crc32", rbx, mem(64), z, "f2480f38f118");
  C("crc32", ebx, rbx, z, "");
  C("crc32", rbx, ebx, z, "");
  C("crc32", ebx, m, z, "");
  check(64, 0, "crc32b", rbx, m, z, "f2480f38f018");
  check(64, 0, "crc32w", ebx, edx, z, "");
  Operand bxsi = {.kind = MEM, .base = 3, .index = 6, .scale = 1};
  check(16, 0, "crc32l", ebx, bxsi, z, "66f20f38f118");
  check(16, 0, "crc32w", ebx, bxsi, z, "f20f38f118");
  Operand mm = r(MM, 64, 1);
  static const char *const cyrix[] = {
      "paveb", "paddsiw",  "pmagw",  NULL,     "pdistib", "psubsiw",  NULL,      NULL,
      "pmvzb", "pmulhrwc", "pmvnzb", "pmvlzb", "pmvgezb", "pmulhriw", "pmachriw"};
  for (size_t i = 0; i < sizeof cyrix / sizeof *cyrix; ++i) {
    if (!cyrix[i]) {
      continue;
    }
    char hex[16];
    sprintf(hex, "0f%02x08", 0x50 + (unsigned)i);
    check(32, 1, cyrix[i], mm, m, z, hex);
    C(cyrix[i], mm, m, z, "");
  }
  check(32, 1, "pdistib", mm, mm, z, "");
  Operand k = r(KREG, 64, 2), l = r(KREG, 64, 3), h = r(KREG, 64, 5);
  C("kand", k, l, z, "c5f841d3");
  C("kandnr", k, l, z, "c5f843d3");
  C("kmerge2l1l", k, l, z, "c5f849d3");
  C("kmov", k, l, z, "c5f890d3");
  C("kmov", k, ebx, z, "c5f892d3");
  C("kmov", edx, l, z, "c5f893d3");
  C("kconcath", r(REG, 64, 2), h, l, "c5d095d3");
  C("kconcatl", r(REG, 64, 2), h, l, "c5d097d3");
  C("kortest", k, l, z, "c5f898d3");
  C("kextract", k, r(REG, 64, 11), b, "c4c3793ed35a");
  C("kextract", k, ebx, b, "");
  C("kand", k, l, h, "");
  check(32, 1, "kand", k, l, z, "");
  return 0;
}
