/* GNU as register and stack encodings plus iced POP CS and TR vectors.
 * Only compare bytes. No generated instructions are executed. */
#include "../encoding.inc"
#ifdef ZIRAN_ASM_SPECIAL_INC
#define CHECK_SPECIAL_DISPATCH
#else
#include "../special.inc"
#endif
#include <assert.h>
#include <stdio.h>

static Operand reg(Kind kind, int id, int bits) {
  return (Operand){.kind = kind, .reg = id, .width = bits};
}

static void check(int mode, const char *op, Operand d, Operand s, const char *expected,
                  int n) {
  unsigned char bytes[16] = {0};
  X86Output o = {bytes, 0, -1, -1, mode, mode, 0};
  int ok = x86_valid(d, mode) && x86_valid(s, mode) && x86_special(&o, op, d, s);
  if (ok != !!n || o.n != n || memcmp(bytes, expected, n)) {
    fprintf(stderr, "%d-bit %s: expected %d bytes, got %d\n", mode, op, n, o.n);
    assert(0);
  }
#ifdef CHECK_SPECIAL_DISPATCH
  int disp, imm;
  Operand none = {0};
  assert(encode_x86(mode, 0, op, d, s, none, none, bytes, &disp, &imm) == n);
  assert(!memcmp(bytes, expected, n));
#endif
}

#define CHECK(op, d, s, b) check(mode, op, d, s, b, sizeof(b) - 1)
#define BAD(op, d, s) CHECK(op, d, s, "")

int main(void) {
  Operand none = {0}, es = reg(SEG, 0, 16), cs = reg(SEG, 1, 16);
  Operand ss = reg(SEG, 2, 16), ds = reg(SEG, 3, 16);
  Operand fs = reg(SEG, 4, 16), gs = reg(SEG, 5, 16);
  Operand ax = reg(REG, 0, 16), eax = reg(REG, 0, 32);
  for (int mode = 16; mode <= 64; mode *= 2) {
    int bits = mode == 64 ? 64 : 32;
    Operand r = reg(REG, 1, bits), cr = reg(CTRLREG, 0, bits);
    Operand dr = reg(DBGREG, 0, bits), tr = reg(TESTREG, 3, bits);
    Operand m = {.kind = MEM, .base = mode == 16 ? 3 : 0,
                 .index = mode == 16 ? 6 : -1, .scale = 1};
    CHECK("mov", m, ds, "\x8c\x18");
    CHECK("movw", ds, m, "\x8e\x18");
    CHECK("movw", ds, ax, "\x8e\xd8");
    CHECK("movl", ds, eax, "\x8e\xd8");
    CHECK("push", fs, none, "\x0f\xa0");
    CHECK("pop", gs, none, "\x0f\xa9");
    CHECK("mov", r, cr, "\x0f\x20\xc1");
    CHECK("mov", cr, r, "\x0f\x22\xc1");
    CHECK("mov", r, dr, "\x0f\x21\xc1");
    CHECK("mov", dr, r, "\x0f\x23\xc1");
    BAD("mov", cs, ax);
    BAD("mov", ds, es);
    BAD("mov", ds, reg(REG, 0, 8));
    BAD("mov", reg(SEG, 6, 16), ax);
    BAD("mov", cr, m);
    BAD("mov", m, dr);
    BAD("mov", cr, ax);
    BAD("mov", r, reg(CTRLREG, 1, bits));
    BAD("mov", reg(DBGREG, 8, bits), r);
    BAD("mov", reg(TESTREG, 2, bits), r);
    BAD("movw", r, cr);
    BAD("push", ds, ax);
    BAD("popl", cs, none);
    BAD("pushb", fs, none);
    m.width = 32;
    BAD("mov", m, fs);
    BAD("movl", gs, m);
    if (mode == 16) {
      CHECK("mov", ax, ds, "\x8c\xd8");
      CHECK("mov", eax, cs, "\x66\x8c\xc8");
      CHECK("pushl", es, none, "\x66\x06");
      CHECK("popl", gs, none, "\x66\x0f\xa9");
      CHECK("pop", cs, none, "\x0f");
    } else {
      CHECK("mov", ax, ds, "\x66\x8c\xd8");
      CHECK("mov", eax, cs, "\x8c\xc8");
      CHECK("pushw", fs, none, "\x66\x0f\xa0");
      CHECK("popw", gs, none, "\x66\x0f\xa9");
    }
    if (mode != 64) {
      Operand esi = reg(REG, 6, 32);
      CHECK("movl", esi, tr, "\x0f\x24\xde");
      CHECK("movl", tr, esi, "\x0f\x26\xde");
      CHECK("push", es, none, "\x06");
      CHECK("push", cs, none, "\x0e");
      CHECK("pop", ss, none, "\x17");
      CHECK("pop", ds, none, "\x1f");
      if (mode == 32) {
        CHECK("popw", cs, none, "\x66\x0f");
        BAD("pop", cs, none);
      }
      BAD("pushq", gs, none);
      BAD("mov", r, reg(CTRLREG, 8, bits));
    } else {
      Operand r9 = reg(REG, 9, 64), cr8 = reg(CTRLREG, 8, 64);
      CHECK("pushq", gs, none, "\x0f\xa8");
      CHECK("popq", fs, none, "\x0f\xa1");
      CHECK("movq", r9, cr8, "\x45\x0f\x20\xc1");
      CHECK("mov", cr8, r9, "\x45\x0f\x22\xc1");
      CHECK("mov", reg(DBGREG, 7, 64), reg(REG, 15, 64), "\x41\x0f\x23\xff");
      CHECK("movq", r9, ds, "\x41\x8c\xd9");
      CHECK("movq", ds, r9, "\x41\x8e\xd9");
      BAD("push", es, none);
      BAD("popw", ds, none);
      BAD("pushl", gs, none);
      BAD("mov", r, tr);
      BAD("mov", eax, cr);
    }
  }
  return 0;
}
