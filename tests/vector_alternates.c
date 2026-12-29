/* Exercise the public parser with alternate encodings from the x86 inventory. */
#include "../ziran_asm.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(const char *source, const char *bytes, size_t n) {
  unsigned char *object;
  size_t size;
  char error[256];
  int ok = ziran_asm_x86_64(source, strlen(source), &object, &size, error, sizeof error);
  if (!bytes) {
    assert(!ok && !object && !size);
    return;
  }
  if (!ok || size < 64 + n || memcmp(object + 64, bytes, n)) {
    fprintf(stderr, "%s: %s\n", source, ok ? "unexpected bytes" : error);
    abort();
  }
  free(object);
}

/* A trailing INT3 also checks the length of the preceding instruction. */
#define MATCH(src, bytes) check(src "\nint3", bytes "\xcc", sizeof(bytes))
#define INTEL(src, bytes) MATCH(".intel_syntax noprefix\n" src, bytes)
#define BAD(src) check(".intel_syntax noprefix\n" src, NULL, 0)

int main(void) {
  INTEL("vmovss.store xmm5,xmm6,xmm1", "\xc5\xca\x11\xcd");
  INTEL("{evex} vmovss.store xmm3,xmm6,xmm2", "\x62\xf1\x4e\x08\x11\xd3");
  INTEL("vmovsd.store xmm5,xmm6,xmm1", "\xc5\xcb\x11\xcd");
  INTEL("{evex} vmovsd.store xmm3,xmm6,xmm2", "\x62\xf1\xcf\x08\x11\xd3");
  INTEL("movmskps.w1 ecx,xmm5", "\x48\x0f\x50\xcd");
  INTEL("vmovmskps.w1 edx,xmm3", "\xc4\xe1\xf8\x50\xd3");
  INTEL("vmovmskps.w1 edx,ymm3", "\xc4\xe1\xfc\x50\xd3");
  INTEL("movmskpd.w1 ecx,xmm5", "\x66\x48\x0f\x50\xcd");
  INTEL("vmovmskpd.w1 edx,xmm3", "\xc4\xe1\xf9\x50\xd3");
  INTEL("vmovmskpd.w1 edx,ymm3", "\xc4\xe1\xfd\x50\xd3");
  INTEL("pmovmskb.w1 ecx,mm5", "\x48\x0f\xd7\xcd");
  INTEL("pmovmskb.w1 ecx,xmm5", "\x66\x48\x0f\xd7\xcd");
  INTEL("vpmovmskb.w1 ecx,xmm5", "\xc4\xe1\xf9\xd7\xcd");
  INTEL("vpmovmskb.w1 ecx,ymm5", "\xc4\xe1\xfd\xd7\xcd");
  INTEL("movq.rm64 mm1,[rax]", "\x48\x0f\x6e\x08");
  INTEL("movq.rm64 xmm1,[rax]", "\x66\x48\x0f\x6e\x08");
  INTEL("vmovq.rm64 xmm1,[rax]", "\xc4\xe1\xf9\x6e\x08");
  INTEL("{evex} vmovq.rm64 xmm2,[rax+8]", "\x62\xf1\xfd\x08\x6e\x50\x01");
  INTEL("movq.rm64 [rax],mm1", "\x48\x0f\x7e\x08");
  INTEL("movq.rm64 [rax],xmm1", "\x66\x48\x0f\x7e\x08");
  INTEL("vmovq.rm64 [rax],xmm1", "\xc4\xe1\xf9\x7e\x08");
  INTEL("{evex} vmovq.rm64 [rax+8],xmm2", "\x62\xf1\xfd\x08\x7e\x50\x01");
  INTEL("pinsrw.w1 mm1,[rax],0xA5", "\x48\x0f\xc4\x08\xa5");
  INTEL("pinsrw.w1 xmm1,[rax],0xA5", "\x66\x48\x0f\xc4\x08\xa5");
  INTEL("vpinsrw.w1 xmm2,xmm6,[rax],0xA5", "\xc4\xe1\xc9\xc4\x10\xa5");
  INTEL("{evex} vpinsrw.w1 xmm2,xmm6,[rax+2],0xA5", "\x62\xf1\xcd\x08\xc4\x50\x01\xa5");
  INTEL("pextrw.w1 ecx,mm5,0xA5", "\x48\x0f\xc5\xcd\xa5");
  INTEL("pextrw.w1 ecx,xmm5,0xA5", "\x66\x48\x0f\xc5\xcd\xa5");
  INTEL("vpextrw.w1 edx,xmm3,0xA5", "\xc4\xe1\xf9\xc5\xd3\xa5");
  INTEL("{evex} vpextrw.w1 edx,xmm3,0xA5", "\x62\xf1\xfd\x08\xc5\xd3\xa5");
  INTEL("pextrb.w1 [rax+1],xmm1,0xA5", "\x66\x48\x0f\x3a\x14\x48\x01\xa5");
  INTEL("vpextrb.w1 [rax+1],xmm2,0xA5", "\xc4\xe3\xf9\x14\x50\x01\xa5");
  INTEL("{evex} vpextrb.w1 [rax+1],xmm2,0xA5", "\x62\xf3\xfd\x08\x14\x50\x01\xa5");
  INTEL("pextrw.w1 [rax+1],xmm1,0xA5", "\x66\x48\x0f\x3a\x15\x48\x01\xa5");
  INTEL("vpextrw.w1 [rax+1],xmm2,0xA5", "\xc4\xe3\xf9\x15\x50\x01\xa5");
  INTEL("{evex} vpextrw.w1 [rax+2],xmm2,0xA5", "\x62\xf3\xfd\x08\x15\x50\x01\xa5");
  INTEL("extractps.w1 [rax+1],xmm1,0xA5", "\x66\x48\x0f\x3a\x17\x48\x01\xa5");
  INTEL("vextractps.w1 [rax+1],xmm2,0xA5", "\xc4\xe3\xf9\x17\x50\x01\xa5");
  INTEL("{evex} vextractps.w1 [rax+4],xmm2,0xA5", "\x62\xf3\xfd\x08\x17\x50\x01\xa5");
  INTEL("pinsrb.w1 xmm1,[rax],0xA5", "\x66\x48\x0f\x3a\x20\x08\xa5");
  INTEL("vpinsrb.w1 xmm2,xmm6,[rax],0xA5", "\xc4\xe3\xc9\x20\x10\xa5");
  INTEL("{evex} vpinsrb.w1 xmm2,xmm6,[rax+1],0xA5", "\x62\xf3\xcd\x08\x20\x50\x01\xa5");
  INTEL("{evex} vmovsh.store xmm3,xmm6,xmm2", "\x62\xf5\x4e\x08\x11\xd3");
  INTEL("{evex} vmovw.w1 xmm2,[rax+2]", "\x62\xf5\xfd\x08\x6e\x50\x01");
  INTEL("{evex} vmovw.w1 [rax+2],xmm2", "\x62\xf5\xfd\x08\x7e\x50\x01");
  MATCH(".code16\nvmovss.store %xmm1,%xmm6,%xmm5", "\xc5\xca\x11\xcd");
  MATCH(".code32\nvmovsh.store %xmm2,%xmm6,%xmm3", "\x62\xf5\x4e\x08\x11\xd3");
  MATCH("{evex} vmovq.rm64 8(%rax),%xmm2", "\x62\xf1\xfd\x08\x6e\x50\x01");
  MATCH("movq.rm64 %mm1,(%rax)", "\x48\x0f\x7e\x08");
  MATCH("pinsrw.w1 $0xa5,(%rax),%mm1", "\x48\x0f\xc4\x08\xa5");
  INTEL("vmovw.w1 xmm2,eax", "\x62\xf5\xfd\x08\x6e\xd0");
  INTEL("vmovss.load xmm1,xmm2,xmm9", "\xc4\xc1\x6a\x10\xc9");
  INTEL("vmovss.store xmm3{k2}{z},xmm6,xmm2", "\x62\xf1\x4e\x8a\x11\xd3");
  INTEL("movsd.store xmm1,xmm2", "\xf2\x0f\x11\xd1");
  INTEL("movq.store mm1,mm2", "\x0f\x7f\xd1");
  INTEL("vmovq.load xmm1,xmm9", "\xc4\xc1\x7a\x7e\xc9");
  INTEL("{evex} vmovq.store xmm1,xmm2", "\x62\xf1\xfd\x08\xd6\xd1");
  INTEL("pextrw.long ecx,xmm5,1", "\x66\x0f\x3a\x15\xe9\x01");
  INTEL("vpextrw.long.w1 ecx,xmm5,1", "\xc4\xe3\xf9\x15\xe9\x01");
  BAD(".code32\npinsrw.w1 xmm1,[eax],1");
  BAD(".code16\nvmovq.rm64 xmm1,[bx]");
  BAD("vmovq.rm64 xmm1,xmm2");
  BAD("vmovsd.store xmm1,xmm2,[rax]");
  BAD("vpextrd.w1 eax,xmm2,0");
  BAD("pextrw.long eax,mm1,0");
  BAD("vmovw.w1 xmm1,dword ptr [rax]");
  BAD("vaddps.w1 xmm1,xmm2,xmm3");
  return 0;
}
