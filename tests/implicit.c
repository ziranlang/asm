/* Compare iced 1.21 OpCodeInfos bytes as data only. */
#include "../encoding.inc"
#include "../implicit.inc"
#include <assert.h>
#include <stdio.h>

static void check(int mode, int address, const char *op, const char *expected,
                  int len) {
  unsigned char bytes[16] = {0};
  X86Output o = {bytes, 0, -1, -1, mode, address, 1};
  if (address != mode) {
    bytes[o.n++] = 0x67;
  }
  int start = o.n;
  assert(x86_implicit(&o, op) == (len != 0));
  assert(o.n == start + len && !memcmp(bytes + start, expected, len));
  assert(!start || bytes[0] == 0x67);
  assert(o.disp == -1 && o.imm == -1);
}

int main(void) {
  static const struct {
    const char *name, *bytes;
  } via[] = {
      {"montmul", "\xf3\x0f\xa6\xc0"},      {"xsha1", "\xf3\x0f\xa6\xc8"},
      {"xsha256", "\xf3\x0f\xa6\xd0"},      {"xsha512", "\xf3\x0f\xa6\xe0"},
      {"xstore", "\x0f\xa7\xc0"},           {"xcryptecb", "\xf3\x0f\xa7\xc8"},
      {"xcryptcbc", "\xf3\x0f\xa7\xd0"},    {"xcryptctr", "\xf3\x0f\xa7\xd8"},
      {"xcryptcfb", "\xf3\x0f\xa7\xe0"},    {"xcryptofb", "\xf3\x0f\xa7\xe8"},
      {"ccs_hash", "\xf3\x0f\xa6\xe8"},     {"ccs_encrypt", "\xf3\x0f\xa7\xf0"},
      {"via_f30fa6f0", "\xf3\x0f\xa6\xf0"}, {"via_f30fa6f8", "\xf3\x0f\xa6\xf8"},
      {"xstore_alt", "\xf3\x0f\xa7\xf8"},   {"xsha512_alt", "\xf3\x0f\xa6\xd8"},
  };

  static const unsigned cyrix[] = {0xd9d7, 0xd9e2, 0xd9e7, 0xded8,
                                   0xdeda, 0xdedc, 0xdedd, 0xdede};
  char op[32];
  for (int mode = 16; mode <= 64; mode *= 2) {
    for (int address = 16; address <= 64; address *= 2) {
      int valid = address == mode || address == (mode == 16 ? 32 : mode / 2);
      for (size_t i = 0; i < sizeof via / sizeof *via; ++i) {
        int len = strlen(via[i].bytes);
        check(mode, address, via[i].name, via[i].bytes, valid ? len : 0);
        snprintf(op, sizeof op, "rep %s", via[i].name);
        check(mode, address, op, via[i].bytes, valid && len == 4 ? len : 0);
      }
      for (size_t i = 0; i < sizeof cyrix / sizeof *cyrix; ++i) {
        snprintf(op, sizeof op, "cyrix_%04x", cyrix[i]);
        char bytes[] = {(char)(cyrix[i] >> 8), (char)cyrix[i]};
        check(mode, address, op, bytes, mode != 64 && address == mode ? 2 : 0);
      }
    }
    check(mode, mode, "rep cyrix_d9d7", "", 0);
    check(mode, mode, "cyrix_ded9", "", 0);
    check(mode, mode, "via_f30fa6e8", "", 0);
    check(mode, mode, "rep rep montmul", "", 0);
    check(mode, mode, "repne xsha1", "", 0);
  }
  return 0;
}
