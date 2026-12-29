/* SDK MPX cases and GNU as .arch .mpx byte checks. Never execute the output. */
#include "../encoding.inc"
#include <assert.h>

static void check(int mode, const char *op, Operand d, Operand s, const char *bytes,
                  int n, int disp) {
  for (int intel = 0; intel <= 1; ++intel) {
    unsigned char out[16];
    int offset, imm;
    Operand none = {0};
    int len = encode_x86(mode, intel, op, d, s, none, none, out, &offset, &imm);
    assert(len == n && !memcmp(out, bytes, n));
    assert(!n || (offset == disp && imm == -1));
  }
}

#define CHECK(op, d, s, bytes) check(mode, op, d, s, bytes, sizeof(bytes) - 1, -1)
#define BAD(op, d, s) CHECK(op, d, s, "")
#define MEMORY(op, d, s, bytes)                  \
  do {                                           \
    if (mode == 16) {                            \
      CHECK(op, d, s, "\x67" bytes);             \
    } else {                                     \
      CHECK(op, d, s, bytes);                    \
    }                                            \
  } while (0)

int main(void) {
  Operand b = {.kind = BNDREG, .width = 128, .reg = 1}, other = b;
  for (int mode = 16; mode <= 64; mode *= 2) {
    int bits = mode == 64 ? 64 : 32;
    Operand m = {.kind = MEM, .address = bits, .index = -1, .scale = 1};
    Operand pair = m, r = {.kind = REG, .width = bits};
    pair.width = 2 * bits;
    MEMORY("bndldx", b, m, "\x0f\x1a\x08");
    MEMORY("bndstx", m, b, "\x0f\x1b\x08");
    MEMORY("bndmov", b, pair, "\x66\x0f\x1a\x08");
    MEMORY("bndmov", pair, b, "\x66\x0f\x1b\x08");
    MEMORY("bndmk", b, m, "\xf3\x0f\x1b\x08");
    MEMORY("bndcl", b, m, "\xf3\x0f\x1a\x08");
    MEMORY("bndcu", b, m, "\xf2\x0f\x1a\x08");
    MEMORY("bndcn", b, m, "\xf2\x0f\x1b\x08");
    other.reg = 2;
    CHECK("bndmov", other, b, "\x66\x0f\x1a\xd1");
    CHECK("bndcl", b, r, "\xf3\x0f\x1a\xc8");
    CHECK("bndcu", b, r, "\xf2\x0f\x1a\xc8");
    CHECK("bndcn", b, r, "\xf2\x0f\x1b\xc8");
    BAD("bndmk", b, r);
    BAD("bndmov", b, r);
    BAD("bndcl", b, pair);
    BAD("bndcu", m, b);
    BAD("bndcn", r, b);
    BAD("bndldx", m, b);
    BAD("bndstx", b, m);
    BAD("bndldx", b, other);
    other.reg = 4;
    BAD("bndmov", b, other);
    r.width = bits / 2;
    BAD("bndcl", b, r);
    m.width = bits;
    BAD("bndmov", b, m);
    m.address = bits / 2;
    m.base = 3;
    BAD("bndmk", b, m);
    BAD("bndstx", m, b);
  }
  int mode = 64;
  Operand m = {.kind = MEM, .base = 16, .index = -1};
  BAD("bndmk", b, m);
  BAD("bndldx", b, m);
  BAD("bndstx", m, b);
  check(mode, "bndcu", b, m, "\xf2\x0f\x1a\x0d\0\0\0\0", 8, 4);
  m = (Operand){.kind = MEM, .base = 12, .index = 9, .scale = 4, .value = 8};
  check(mode, "bndmk", b, m, "\xf3\x43\x0f\x1b\x4c\x8c\x08", 7, 6);
  m = (Operand){.kind = MEM, .base = 13, .index = 12, .scale = 1, .value = -8};
  other.reg = 3;
  check(mode, "bndstx", m, other, "\x43\x0f\x1b\x5c\x25\xf8", 6, 5);
  Operand r = {.kind = REG, .width = 64, .reg = 11};
  other.reg = 2;
  CHECK("bndcn", other, r, "\xf2\x41\x0f\x1b\xd3");
  return 0;
}
