/* iced 1.21 OpCodeInfos byte checks. Never execute the encoded instructions. */
#include "../encoding.inc"
#ifdef ZIRAN_ASM_HINTS_INC
#define CHECK_DISPATCH
#else
#include "../hints.inc"
#endif
#include <assert.h>
#include <stdio.h>

static void check(int mode, const char *op, Operand d, Operand s, const void *expected,
                  size_t n) {
  unsigned char bytes[16] = {0};
  X86Output o = {bytes, 0, -1, -1, mode, mode, 1};
  int ok = x86_valid(d, mode) && x86_valid(s, mode) && x86_hint(&o, op, d, s);
  assert(ok == (n != 0) && o.n == (int)n && !memcmp(bytes, expected, n));
#ifdef CHECK_DISPATCH
  for (int intel = 0; intel <= 1; ++intel) {
    int disp, imm;
    Operand none = {0};
    assert(encode_x86(mode, intel, op, d, s, none, none, bytes, &disp, &imm) == (int)n);
    assert(!memcmp(bytes, expected, n));
  }
#endif
}

#define CHECK(op, d, s, b) check(mode, op, d, s, b, sizeof(b) - 1)
#define BAD(op, d, s) CHECK(op, d, s, "")

int main(void) {
  Operand none = {0};
  for (int mode = 16; mode <= 64; mode *= 2) {
    Operand m = {.kind = MEM,
                 .base = mode == 16 ? 3 : 0,
                 .index = mode == 16 ? 6 : -1,
                 .scale = 1};
    Operand r = {.kind = REG, .reg = 1, .width = 32};
    char op[32];
    CHECK("ud0", none, none, "\x0f\xff");
    if (mode == 16) {
      CHECK("nopw", none, none, "\x90");
      CHECK("nopd", none, none, "\x66\x90");
    } else {
      CHECK("nopw", none, none, "\x66\x90");
      CHECK("nopd", none, none, "\x90");
    }
    if (mode == 64) {
      CHECK("nopq", none, none, "\x48\x90");
      Operand ext = {.kind = REG, .reg = 10, .width = 64};
      Operand sib = {.kind = MEM, .base = 12, .index = 9, .scale = 4, .value = 8};
      CHECK("reservednop_0f1f", sib, ext, "\x4f\x0f\x1f\x54\x8c\x08");
    } else {
      BAD("nopq", none, none);
    }
    for (int i = 3; i <= 7; ++i) {
      snprintf(op, sizeof op, "prefetchreserved%d", i);
      unsigned char bytes[] = {0x0f, 0x0d, i << 3};
      check(mode, op, m, none, bytes, sizeof bytes);
    }
    for (int i = 0xe9; i <= 0xff; ++i) {
      if (i == 0xf0 || i == 0xf8) {
        continue;
      }
      snprintf(op, sizeof op, "%cfence_%02x", i < 0xf0 ? 'l' : i < 0xf8 ? 'm' : 's', i);
      unsigned char bytes[] = {0x0f, 0xae, i};
      check(mode, op, none, none, bytes, sizeof bytes);
    }
    static const unsigned codes[] = {0x0d, 0x18, 0x19, 0x1a, 0x1b,
                                     0x1c, 0x1d, 0x1e, 0x1f};
    for (size_t i = 0; i < sizeof codes / sizeof *codes; ++i) {
      unsigned code = codes[i];
      snprintf(op, sizeof op, "reservednop_0f%02x", code);
      for (int w = 16; w <= (mode == 64 ? 64 : 32); w *= 2) {
        r.width = w;
        int skip = w == (mode == 16 ? 16 : 32);
        unsigned char bytes[] = {w == 64 ? 0x48 : 0x66, 0x0f, code, 0x08};
        check(mode, op, m, r, bytes + skip, sizeof bytes - skip);
        bytes[3] = 0xca;
        Operand dst = {.kind = REG, .reg = 2, .width = w};
        check(mode, op, dst, r, bytes + skip, sizeof bytes - skip);
      }
    }
    BAD("reservednop", m, r);
    BAD("reservednop_0f17", m, r);
    BAD("reservednop_0f19", r, m);
    BAD("prefetchreserved2", m, none);
    BAD("prefetchreserved8", m, none);
    BAD("prefetchreserved3", r, none);
    BAD("mfence_f9", none, none);
    BAD("sfence_f1", none, none);
    BAD("lfence_e90", none, none);
    BAD("lfence_e9", r, none);
    BAD("ud0", r, none);
    m.width = 16;
    BAD("prefetchreserved3", m, none);
    BAD("reservednop_0f18", m, r);
    r.width = 8;
    BAD("reservednop_0f1f", r, r);
  }
  return 0;
}
