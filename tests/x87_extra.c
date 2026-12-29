/* Byte references from the Iced x86-16/32/64 coverage cases. */
#include "../encoding.inc"
#include <assert.h>

static void check(int mode, int intel, const char *op, Operand d, Operand s,
                  unsigned expected) {
  unsigned char bytes[16];
  int n;
  if (d.kind == NONE) {
    X86Output out = {bytes, 0, -1, -1, mode, mode, intel};
    n = x86_x87(&out, op, d, s) ? out.n : 0;
  } else {
    int disp, imm;
    n = encode_x86(mode, intel, op, d, s, (Operand){0}, (Operand){0}, bytes,
                   &disp, &imm);
  }
  while (n > 0) {
    --n;
    assert(expected && bytes[n] == (expected & 255));
    expected >>= 8;
  }
  assert(!expected);
}

int main(void) {
  Operand none = {0}, top = {.kind = ST, .width = 80}, st = top;
  st.reg = 3;
  for (int mode = 16; mode <= 64; mode *= 2) {
    for (int intel = 0; intel <= 1; ++intel) {
#define CHECK(op, d, s, code) check(mode, intel, op, d, s, code)
      CHECK("fneni", none, none, 0xdbe0);
      CHECK("feni", none, none, 0x9bdbe0);
      CHECK("fndisi", none, none, 0xdbe1);
      CHECK("fdisi", none, none, 0x9bdbe1);
      CHECK("fnsetpm", none, none, 0xdbe4);
      CHECK("fsetpm", none, none, 0x9bdbe4);
      CHECK("femms", none, none, 0x0f0e);
      CHECK("frstpm", none, none, mode == 64 ? 0 : 0xdbe5);
      CHECK("ftstp", none, none, mode == 64 ? 0 : 0xd9e6);
      CHECK("frint2", none, none, mode == 64 ? 0 : 0xdbfc);
      CHECK("frichop", none, none, mode == 64 ? 0 : 0xddfc);
      CHECK("frinear", none, none, mode == 64 ? 0 : 0xdffc);
      CHECK("fninit", none, none, 0xdbe3);
      CHECK("feni", st, none, 0);
      CHECK("fcom.dcd0", intel ? top : st, intel ? st : none, 0xdcd3);
      CHECK("fcomp.dcd8", intel ? top : st, intel ? st : none, 0xdcdb);
      CHECK("fcomp.ded0", intel ? top : st, intel ? st : none, 0xded3);
      CHECK("fxch.ddc8", intel ? top : st, intel ? st : none, 0xddcb);
      CHECK("fxch.dfc8", intel ? top : st, intel ? st : none, 0xdfcb);
      CHECK("fstp.d9d8", st, intel ? top : none, 0xd9db);
      CHECK("fstp.dfd0", st, intel ? top : none, 0xdfd3);
      CHECK("fstp.dfd8", st, intel ? top : none, 0xdfdb);
      CHECK("fadd.d8", top, top, 0xd8c0);
      CHECK("fadd.dc", top, top, 0xdcc0);
      CHECK("fdiv.dc", st, top, intel ? 0xdcfb : 0xdcf3);
      CHECK("fadd.dc", top, st, 0);
      CHECK("fadd.d8", st, top, 0);
      CHECK("fstp.dfd0", top, st, 0);

      Operand mem = {.kind = MEM, .base = mode == 16 ? 3 : 0, .index = -1, .scale = 1};
      CHECK("fstenvs", mem, none, mode == 16 ? 0x9bd937 : 0x9b66d930);
      CHECK("fstenvl", mem, none, mode == 16 ? 0x9b66d937 : 0x9bd930);
      CHECK("fsaves", mem, none, mode == 16 ? 0x9bdd37 : 0x9b66dd30);
      CHECK("fsavel", mem, none, mode == 16 ? 0x9b66dd37 : 0x9bdd30);
      CHECK("fldenvs", mem, none, mode == 16 ? 0xd927 : 0x66d920);
      CHECK("frstorl", mem, none, mode == 16 ? 0x66dd27 : 0xdd20);
      mem.width = mode == 16 ? 224 : 112;
      CHECK("fstenv", mem, none, mode == 16 ? 0x9b66d937 : 0x9b66d930);
      CHECK(mode == 16 ? "fstenvs" : "fstenvl", mem, none, 0);
      mem.width = mode == 16 ? 864 : 752;
      CHECK("fsave", mem, none, mode == 16 ? 0x9b66dd37 : 0x9b66dd30);
      CHECK(mode == 16 ? "fsaves" : "fsavel", mem, none, 0);
#undef CHECK
    }
  }
  return 0;
}
