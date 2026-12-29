/* VEX_KNC vectors from the x86-64 inventory, decoded with the KNC option. */
#include "../encoding.inc"
#include "../knc.inc"
#include <assert.h>
#include <stdio.h>

static Operand reg(int id, int bits) {
  return (Operand){.kind = REG, .reg = id, .width = bits};
}

static void check(int mode, int intel, const char *op, Operand d, Operand s, Operand t,
                  const char *hex, int disp) {
  unsigned char bytes[16];
  X86Output out = {bytes, 0, -1, -1, mode, mode, intel};
  int ok = x86_knc(&out, op, d, s, t);
  char actual[33] = {0};
  for (int i = 0; i < out.n; ++i) {
    sprintf(actual + 2 * i, "%02x", bytes[i]);
  }
  if (strcmp(actual, hex)) {
    fprintf(stderr, "%s expected %s, got %s\n", op, hex, actual);
  }
  assert(ok == !!*hex && !strcmp(actual, hex) && out.disp == disp && out.imm == -1);
}

#define MATCH(op, d, s, hex) check(64, 1, op, d, s, none, hex, -1)
#define ATT(op, d, s, hex) check(64, 0, op, d, s, none, hex, -1)

int main(void) {
  Operand none = {0}, mem = {.kind = MEM, .base = 0, .index = -1, .scale = 1};
  Operand ebx = reg(3, 32), rbx = reg(3, 64), ecx = reg(1, 32), rcx = reg(1, 64);
  Operand esi = reg(6, 32), rsi = reg(6, 64);
  MATCH("vprefetchnta", mem, none, "c5f81800");
  MATCH("vprefetch0", mem, none, "c5f81808");
  MATCH("vprefetch1", mem, none, "c5f81810");
  MATCH("vprefetch2", mem, none, "c5f81818");
  MATCH("vprefetchenta", mem, none, "c5f81820");
  MATCH("vprefetche0", mem, none, "c5f81828");
  MATCH("vprefetche1", mem, none, "c5f81830");
  MATCH("vprefetche2", mem, none, "c5f81838");
  MATCH("clevict1.knc", mem, none, "c5faae38");
  MATCH("clevict0.knc", mem, none, "c5fbae38");
  MATCH("delay", ebx, none, "c5faaef3");
  MATCH("delay", rbx, none, "c4e1faaef3");
  MATCH("spflt", ebx, none, "c5fbaef3");
  MATCH("spflt", rbx, none, "c4e1fbaef3");
  MATCH("popcnt.knc", ecx, esi, "c5fab8ce");
  MATCH("popcnt.knc", rcx, rsi, "c4e1fab8ce");
  MATCH("tzcnt.knc", ecx, esi, "c5fabcce");
  MATCH("tzcnt.knc", rcx, rsi, "c4e1fabcce");
  MATCH("tzcnti", ecx, esi, "c5fbbcce");
  MATCH("tzcnti", rcx, rsi, "c4e1fbbcce");
  MATCH("lzcnt.knc", ecx, esi, "c5fabdce");
  MATCH("lzcnt.knc", rcx, rsi, "c4e1fabdce");
  MATCH("undoc.f3.f0", ebx, mem, "c4e27af018");
  MATCH("undoc.f3.f0", rbx, mem, "c4e2faf018");
  MATCH("undoc.f2.f0", ebx, mem, "c4e27bf018");
  MATCH("undoc.f2.f0", rbx, mem, "c4e2fbf018");
  MATCH("undoc.f2.f1", ebx, mem, "c4e27bf118");
  MATCH("undoc.f2.f1", rbx, mem, "c4e2fbf118");
  ATT("delayl", ebx, none, "c5faaef3");
  ATT("delayq", rbx, none, "c4e1faaef3");
  ATT("spfltl", ebx, none, "c5fbaef3");
  ATT("spfltq", rbx, none, "c4e1fbaef3");
  ATT("tzcntil", ecx, esi, "c5fbbcce");
  ATT("tzcntiq", rcx, rsi, "c4e1fbbcce");
  MATCH("undoc.f2.f1", reg(9, 64), reg(10, 64), "c442fbf1ca");
  Operand sib = {
      .kind = MEM, .width = 8, .base = 12, .index = 9, .scale = 4, .value = -8};
  check(64, 1, "vprefetche2", sib, none, none, "c48178187c8cf8", 6);
  check(32, 1, "vprefetch0", mem, none, none, "", -1);
  check(16, 1, "delay", ebx, none, none, "", -1);
  check(64, 1, "tzcnti", ecx, esi, ebx, "", -1);
  MATCH("delayq", rbx, none, "");
  ATT("spfltl", rbx, none, "");
  MATCH("delay", mem, none, "");
  MATCH("spflt", reg(1, 16), none, "");
  MATCH("vprefetch0", ebx, none, "");
  MATCH("vprefetch2", mem, ebx, "");
  MATCH("clevict0", mem, none, "");
  MATCH("popcnt", ecx, esi, "");
  MATCH("popcnt.knc", ecx, mem, "");
  MATCH("tzcnti", ecx, rsi, "");
  MATCH("undoc", ecx, mem, "");
  MATCH("undoc.f3.f1", ecx, mem, "");
  mem.width = 32;
  MATCH("undoc.f3.f0", rbx, mem, "");
  MATCH("clevict1.knc", mem, none, "");
  return 0;
}
