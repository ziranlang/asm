/* KNC byte vectors checked with Iced 1.21, DecoderOptions.KNC. */
#include "../encoding.inc"
#include "../ziran_asm.h"
#include <assert.h>
#include <stdlib.h>

static Operand z(int id) {
  return (Operand){.kind = XMM, .width = 512, .reg = id};
}

static Operand knc(Operand d, int mask) {
  d.evex = 2;
  d.mask = mask;
  return d;
}

#define CHECK(op, d, s, t, u, expected, disp, imm)                                     \
  do {                                                                                 \
    unsigned char bytes[16];                                                           \
    int off, pos;                                                                      \
    int n = encode_x86(64, 1, op, d, s, t, u, bytes, &off, &pos);                      \
    assert(n == (int)sizeof(expected) - 1 && !memcmp(bytes, expected, (size_t)n));     \
    assert(off == (disp) && pos == (imm));                                             \
  } while (0)
#define BAD(op, d, s, t, u) CHECK(op, d, s, t, u, "", -1, -1)

static size_t read64(const unsigned char *p) {
  size_t n = 0;
  for (int i = 7; i >= 0; --i) {
    n = n * 256 + p[i];
  }
  return n;
}

static void gathers(void) {
  const char source[] = "{mvex} vgatherdps 4(%rcx,%zmm4,4),%zmm2{%k3}\n"
                        ".intel_syntax noprefix\n"
                        "{mvex} vgatherdps zmm2{k3},[rcx+zmm4*4+4]\n";
  const char bytes[] = "\x62\xf2\x79\x0b\x92\x54\xa1\x01";
  unsigned char *obj;
  char error[128];
  size_t n;
  assert(ziran_asm_x86_64(source, sizeof source - 1, &obj, &n, error, sizeof error));
  assert(n >= 128 && read64(obj + 40) <= n - 128);
  const unsigned char *section = obj + read64(obj + 40) + 64;
  size_t offset = read64(section + 24);
  assert(read64(section + 32) == 16 && offset <= n - 16);
  assert(!memcmp(obj + offset, bytes, 8) && !memcmp(obj + offset + 8, bytes, 8));
  free(obj);
}

int main(void) {
  gathers();
  Operand a = {0}, m = {.kind = MEM, .base = 0, .index = -1, .scale = 1, .value = 64};
  Operand k = {.kind = KREG, .width = 64, .reg = 2}, i = {.kind = IMM, .value = 90};
  Operand vs = {.kind = MEM, .base = 1, .index = 36, .scale = 4, .value = 4};
  Operand d = knc(z(2), 3);
  CHECK("vaddps", knc(z(31), 3), z(18), z(23), a, "\x62\x21\x68\x03\x58\xff", -1, -1);
  CHECK("vaddnps", z(2), z(6), m, a, "\x62\xf2\x49\x08\x50\x50\x01", 6, -1);
  CHECK("vpadcd", d, k, m, a, "\x62\xf2\x69\x0b\x5c\x50\x01", 6, -1);
  CHECK("vpcmpd", knc(k, 1), z(6), m, i, "\x62\xf3\x49\x09\x1f\x50\x01\x5a", 6, 7);
  CHECK("vpslld", knc(z(6), 0), m, i, a, "\x62\xf1\x49\x08\x72\x70\x01\x5a", 6, 7);
  CHECK("vmovnrngoaps", m, z(2), a, a, "\x62\xf1\x7b\x88\x29\x50\x01", 6, -1);
  CHECK("clevict0", m, a, a, a, "\x62\xf1\x7b\x08\xae\x78\x01", 6, -1);
  CHECK("clevict1", m, a, a, a, "\x62\xf1\x7a\x08\xae\x78\x01", 6, -1);
  CHECK("vundoc_66_0f38_w1_94", d, z(6), m, a, "\x62\xf2\xc9\x0b\x94\x50\x01", 6, -1);
  CHECK("vgatherdps", d, vs, a, a, "\x62\xf2\x79\x0b\x92\x54\xa1\x01", 7, -1);
  vs.index = 60;
  vs.value = -1024;
  CHECK("vscatterdpd", knc(vs, 3), z(2), a, a, "\x62\xb2\xf9\x03\xa2\x54\xa1\x80", 7,
        -1);
  m.value = 7;
  CHECK("vmovaps", d, m, a, a, "\x62\xf1\x78\x0b\x28\x90\x07\0\0\0", 6, -1);
  BAD("vgatherdps", knc(z(1), 0), vs, a, a);
  BAD("vgatherdps", d, m, a, a);
  BAD("vaddps", d, z(2), vs, a);
  BAD("vaddps", z(1), z(2), vs, a);
  BAD("vpadcd", d, z(1), m, a);
  BAD("vaddsetsps", z(2), z(1), m, a);
  BAD("vpcmpd", d, z(6), m, i);
  BAD("vaddps", d, z(6), m, i);
  BAD("vpslld", d, m, a, a);
  BAD("vdivps", d, z(1), m, a);
  BAD("vprefetch0", knc(m, 1), a, a, a);
  m.width = 128;
  BAD("vmovaps", d, m, a, a);
  d.zero = 1;
  BAD("vaddps", d, z(1), z(2), a);
  return 0;
}
