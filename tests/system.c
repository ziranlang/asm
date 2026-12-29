/* Byte checks only. No generated instruction is executed. Reference bytes
 * from GNU as 2.44, NASM (explicit REX.W on LSL) and iced-x86 decoder cases. */
#include "../encoding.inc"
#ifdef ZIRAN_ASM_SYSTEM_INC
#define CHECK_DISPATCH
#else
#include "../system.inc"
#endif
#include <assert.h>
#include <stdio.h>

static Operand reg(int id, int bits) {
  return (Operand){.kind = REG, .reg = id, .width = bits};
}

static void check(int mode, const char *op, Operand d, Operand s, const char *expected,
                  size_t n) {
  unsigned char bytes[16] = {0};
  X86Output o = {bytes, 0, -1, -1, mode, mode, 1};
  int ok = x86_valid(d, mode) && x86_valid(s, mode) && x86_system(&o, op, d, s);
  if (ok != (n != 0) || o.n != (int)n || memcmp(bytes, expected, n)) {
    fprintf(stderr, "%d-bit %s failed\n", mode, op);
    assert(0);
  }
#ifdef CHECK_DISPATCH
  unsigned char encoded[16];
  int disp, imm;
  Operand none = {0};
  assert(encode_x86(mode, 1, op, d, s, none, none, encoded, &disp, &imm) == (int)n);
  assert(!memcmp(encoded, expected, n) && disp == o.disp && imm == o.imm);
#endif
  if (!ok) {
    assert(!bytes[0] && o.imm == -1 && o.disp == -1);
  }
  if (ok && d.kind == IMM) {
    assert(o.imm == o.n - 1);
  }
}

#define CHECK(op, d, s, b) check(mode, op, d, s, b, sizeof(b) - 1)
#define BAD(op, d, s) CHECK(op, d, s, "")

int main(void) {
  Operand no = {0}, ax = reg(0, 16), eax = reg(0, 32), ecx = reg(1, 32),
          ebx = reg(3, 32);
  Operand imm = {.kind = IMM, .value = 165};
  for (int mode = 16; mode <= 64; mode *= 2) {
    /* [bx+si], [eax], [rax] */
    Operand m = {.kind = MEM,
                 .base = mode == 16 ? 3 : 0,
                 .index = mode == 16 ? 6 : -1,
                 .scale = 1};
    Operand b = reg(3, mode == 64 ? 64 : 32), r = reg(2, b.width);
    CHECK("hlt", no, no, "\xf4");
    CHECK("rdmsr", no, no, "\x0f\x32");
    CHECK("vmcall", no, no, "\x0f\x01\xc1");
    CHECK("vmgexit", no, no, "\xf3\x0f\x01\xd9");
    CHECK("serialize", no, no, "\x0f\x01\xe8");
    CHECK("vmgexit.f2", no, no, "\xf2\x0f\x01\xd9");
    BAD("vmgexit.f2", eax, no);
    CHECK("getsec", no, no, "\x0f\x37");
    CHECK("tpause", eax, no, "\x66\x0f\xae\xf0");
    CHECK("umwait", ecx, no, "\xf2\x0f\xae\xf1");
    BAD("tpause.w1", m, no);
    BAD("umwait.w1", ax, no);
    BAD("tpause.w1", eax, ecx);
    CHECK("xabort", imm, no, "\xc6\xf8\xa5");
    CHECK("hreset", imm, no, "\xf3\x0f\x3a\xf0\xc0\xa5");
    CHECK("sldt", m, no, "\x0f\x00\x00");
    /* The SDK prints identical word memory operands for these variants. */
    CHECK(mode == 16 ? "sldt.o16" : "sldt.o32", m, no, "\x0f\x00\x00");
    CHECK(mode == 16 ? "sldt.o32" : "sldt.o16", m, no, "\x66\x0f\x00\x00");
    CHECK(mode == 16 ? "str.o32" : "str.o16", m, no, "\x66\x0f\x00\x08");
    CHECK(mode == 16 ? "lldt.o32" : "lldt.o16", m, no, "\x66\x0f\x00\x10");
    CHECK(mode == 16 ? "ltr.o32" : "ltr.o16", m, no, "\x66\x0f\x00\x18");
    CHECK(mode == 16 ? "verr.o32" : "verr.o16", m, no, "\x66\x0f\x00\x20");
    CHECK(mode == 16 ? "verw.o32" : "verw.o16", m, no, "\x66\x0f\x00\x28");
    CHECK(mode == 16 ? "smsw.o32" : "smsw.o16", m, no, "\x66\x0f\x01\x20");
    CHECK(mode == 16 ? "lmsw.o32" : "lmsw.o16", m, no, "\x66\x0f\x01\x30");
    BAD("sldt.o32", ax, no);
    BAD("str.o16", eax, no);
    BAD("lldt.o8", m, no);
    BAD("verr.o16x", m, no);
    BAD("ltr.o32", no, no);
    BAD("verw.o16", m, ax);
    CHECK("ltr", ax, no, "\x0f\x00\xd8");
    CHECK("verww", m, no, "\x0f\x00\x28");
    CHECK("lgdt", m, no, "\x0f\x01\x10");
    CHECK("invlpg", m, no, "\x0f\x01\x38");
    CHECK("vmclear", m, no, "\x66\x0f\xc7\x30");
    CHECK("vmxon", m, no, "\xf3\x0f\xc7\x30");
    CHECK("vmread", m, b, "\x0f\x78\x18");
    CHECK("vmwrite", b, m, "\x0f\x79\x18");
    CHECK("invvpid", r, m, "\x66\x0f\x38\x81\x10");
    CHECK("rdpid", r, no, "\xf3\x0f\xc7\xfa");
    CHECK("wrssd", m, ebx, "\x0f\x38\xf6\x18");
    CHECK("xrstors", m, no, "\x0f\xc7\x18");
    BAD("unknown", m, b);
    BAD("unknown", no, no);
    BAD("vmcall", ax, no);
    BAD("vmread", m, m);
    BAD("vmwrite", m, b);
    BAD("vmxon", eax, no);
    BAD("invept", ax, m);
    BAD("lgdt", ax, no);
    BAD("ltr", eax, no);
    BAD("invlpga", eax, ebx);
    BAD("vmrun", ecx, no);
    BAD("xsave64", b, no);
    BAD("umonitor", reg(0, 8), no);
    BAD("hreset", ((Operand){.kind = IMM, .value = 256}), no);
    Operand wrong = m;
    wrong.width = 32;
    BAD("sldt", wrong, no);
    BAD("sldt.o32", wrong, no);
    BAD("lmsw.o16", wrong, no);
    BAD("lgdt", wrong, no);
    BAD("vmclear", wrong, no);
    BAD("invpcid", r, wrong);
    BAD("wrssq", wrong, b);
    if (mode == 64) {
      Operand r9 = reg(9, 64), r10 = reg(10, 64), mem = m;
      mem.base = 12;
      CHECK("getsecq", no, no, "\x48\x0f\x37");
      CHECK("tpause.w1", reg(5, 32), no, "\x66\x48\x0f\xae\xf5");
      CHECK("umwait.w1", reg(5, 32), no, "\xf2\x48\x0f\xae\xf5");
      CHECK("umwait.w1", r9, no, "\xf2\x49\x0f\xae\xf1");
      CHECK("sldt.o64", m, no, "\x48\x0f\x00\x00");
      CHECK("str.o64", r9, no, "\x49\x0f\x00\xc9");
      CHECK("lldt.o64", mem, no, "\x49\x0f\x00\x14\x24");
      CHECK("lkgs.o16", m, no, "\x66\xf2\x0f\x00\x30");
      CHECK("lkgs.o16", reg(9, 16), no, "\x66\xf2\x41\x0f\x00\xf1");
      CHECK("lkgs.o32", m, no, "\xf2\x0f\x00\x30");
      CHECK("lkgs.o64", m, no, "\xf2\x48\x0f\x00\x30");
      BAD("tpause", r9, no);
      BAD("lgdt.o32", m, no);
      BAD("arpl.o16", m, ax);
      BAD("smint.0f7e", no, no);
      CHECK("sysretq", no, no, "\x48\x0f\x07");
      CHECK("seamcall", no, no, "\x66\x0f\x01\xcf");
      CHECK("rdgsbase", r9, no, "\xf3\x49\x0f\xae\xc9");
      CHECK("umonitor", reg(9, 32), no, "\x67\xf3\x41\x0f\xae\xf1");
      CHECK("invlpga", eax, ecx, "\x67\x0f\x01\xdf");
      CHECK("lslq", r9, mem, "\x4d\x0f\x03\x0c\x24");
      CHECK("invept", r9, mem, "\x66\x45\x0f\x38\x80\x0c\x24");
      CHECK("vmread", r9, r10, "\x45\x0f\x78\xd1");
      CHECK("vmwrite", r10, r9, "\x45\x0f\x79\xd1");
      mem.value = 8;
      CHECK("vmxon", mem, no, "\xf3\x41\x0f\xc7\x74\x24\x08");
      CHECK("xsavec64", m, no, "\x48\x0f\xc7\x20");
      CHECK("wrussq", m, b, "\x66\x48\x0f\x38\xf5\x18");
      BAD("vmrun", ax, no);
      BAD("vmread", m, eax);
      BAD("lgdtl", m, no);
      BAD("lds", eax, m);
      BAD("arpl", m, ax);
      BAD("loadall286", no, no);
    } else {
      CHECK("smint.0f7e", no, no, "\x0f\x7e");
      CHECK(mode == 16 ? "arpl.o32" : "arpl.o16", m, reg(3, 16), "\x66\x63\x18");
      CHECK(mode == 16 ? "sgdt.o32" : "sgdt.o16", m, no, "\x66\x0f\x01\x00");
      CHECK(mode == 16 ? "sidt.o32" : "sidt.o16", m, no, "\x66\x0f\x01\x08");
      CHECK(mode == 16 ? "lgdt.o32" : "lgdt.o16", m, no, "\x66\x0f\x01\x10");
      CHECK(mode == 16 ? "lidt.o32" : "lidt.o16", m, no, "\x66\x0f\x01\x18");
      BAD("getsecq", no, no);
      BAD("lkgs.o16", m, no);
      BAD("str.o64", m, no);
      BAD("smsw.o64", m, no);
      BAD("arpl.o64", m, ax);
      BAD("tpause.w1", eax, no);
      BAD("umwait.w1", ecx, no);
      CHECK("arpl", m, ax, "\x63\x00");
      BAD("lgdtq", m, no);
      CHECK("vmload", mode == 16 ? eax : ax, no, "\x67\x0f\x01\xda");
      CHECK(mode == 16 ? "lgdtl" : "lgdtw", m, no, "\x66\x0f\x01\x10");
      if (mode == 16) {
        CHECK("larl", ebx, m, "\x66\x0f\x02\x18");
      }
      BAD("swapgs", no, no);
      BAD("rdfsbase", eax, no);
      BAD("xsave64", m, no);
      BAD("sysretq", no, no);
      BAD("lkgs", ax, no);
      BAD("seamcall", no, no);
    }
  }
  /* Unrelated mnemonics must remain available to the next encoder. */
  unsigned char bytes[16];
  int disp, offset;
  assert(encode_x86(64, 1, "nop", no, no, no, no, bytes, &disp, &offset) == 1 &&
         bytes[0] == 0x90);
  return 0;
}
