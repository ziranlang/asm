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
  int ok =
      ziran_asm_x86_64(source, strlen(source), &object, &size, error, sizeof error);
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

static void rounding(void) {
  /* GNU as 2.44. Check L'L, EVEX.b, masking, high registers and imm8 order. */
  MATCH("vaddps {rn-sae},%zmm3,%zmm2,%zmm1{%k4}{z}", "\x62\xf1\x6c\x9c\x58\xcb");
  MATCH("vcmpps $3,{sae},%zmm3,%zmm2,%k1{%k4}", "\x62\xf1\x6c\x1c\xc2\xcb\x03");
  MATCH("vcvtsi2sdq %rax,{rd-sae},%xmm2,%xmm1", "\x62\xf1\xef\x38\x2a\xc8");
  MATCH("vcvttsd2siq {sae},%xmm2,%rax", "\x62\xf1\xff\x18\x2c\xc2");
  MATCH("vcvtss2sil {rz-sae},%xmm2,%eax", "\x62\xf1\x7e\x78\x2d\xc2");
  INTEL("vcvtsi2sd xmm1,xmm2,rax,{rd-sae}", "\x62\xf1\xef\x38\x2a\xc8");
  INTEL("vcvtsi2sd xmm1,xmm2,{rd-sae},rax", "\x62\xf1\xef\x38\x2a\xc8");
  INTEL("vminpd zmm1,zmm2,zmm3,{sae}", "\x62\xf1\xed\x18\x5d\xcb");
  INTEL("vsubss xmm1,xmm2,xmm3,{rd-sae}", "\x62\xf1\x6e\x38\x5c\xcb");
  INTEL("vfmadd231ph zmm17{k2},zmm18,zmm19,{ru-sae}", "\x62\xa6\x6d\x52\xb8\xcb");
  INTEL("{evex} vsqrtsd xmm1,xmm2,xmm3,{rz-sae}", "\x62\xf1\xef\x78\x51\xcb");
  INTEL("vgetmantps zmm1,zmm2,{sae},3", "\x62\xf3\x7d\x18\x26\xca\x03");
  INTEL("vcvtps2ph ymm1,zmm2,{sae},3", "\x62\xf3\x7d\x18\x1d\xd1\x03");
  INTEL("vcvtpd2ps ymm1,zmm2,{ru-sae}", "\x62\xf1\xfd\x58\x5a\xca");
  INTEL("vcvtph2ps zmm1,ymm2,{sae}", "\x62\xf2\x7d\x18\x13\xca");
  INTEL("vcvttsd2si rax,xmm2,{sae}", "\x62\xf1\xff\x18\x2c\xc2");
  INTEL("vaddps zmm1{k4}{z},zmm2,[rax]{1to16}", "\x62\xf1\x6c\xdc\x58\x08");
  INTEL("vcomish xmm1,xmm2,{sae}", "\x62\xf5\x7c\x18\x2f\xca");

  check("vcvtsi2sdq {rd-sae},%rax,%xmm2,%xmm1", NULL, 0);
  check("vcvttsd2siq {sae},%xmm2,%eax", NULL, 0);
  check("vaddps %zmm3,{rn-sae},%zmm2,%zmm1", NULL, 0);
  check("vcmpps {sae},$3,%zmm3,%zmm2,%k1", NULL, 0);
  check("vminps {sae},(%rax),%zmm2,%zmm1", NULL, 0);
  BAD("vaddps ymm1,ymm2,ymm3,{rn-sae}");
  BAD("vminpd xmm1,xmm2,xmm3,{sae}");
  BAD("vcvtpd2ps xmm1,ymm2,{rd-sae}");
  BAD("vcvtps2ph [rax],zmm2,{sae},3");
  BAD("vcvtsi2sd xmm1,xmm2,eax,{rn-sae}");
  BAD("vcvttsd2si rax,xmm2,{rz-sae}");
  BAD("vcvtdq2pd zmm1,ymm2,{rn-sae}");
  BAD("vaddps zmm1,zmm2,zmm3,{sae}");
  BAD("vminps zmm1,zmm2,zmm3,{rd-sae}");
  BAD("vpaddd zmm1,zmm2,zmm3,{rn-sae}");
  BAD("vmovaps zmm1,zmm2,{sae}");
  BAD("vrcp14ps zmm1,zmm2,{sae}");
  BAD("vaddps zmm1,zmm2,[rax]{1to16},{rn-sae}");
  BAD("vgetmantps zmm1,zmm2,3,{sae}");
  BAD("vaddps zmm1,zmm2,zmm3,{rn-sae},{ru-sae}");
  BAD("vaddps zmm1,zmm2,zmm3,{rn}");
  BAD("vaddps zmm1,zmm2,zmm3{rn-sae}");
  BAD("{mvex} vaddps zmm1,zmm2,zmm3,{rn-sae}");
}

int main(void) {
  rounding();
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
  /* GNU as, legacy and VEX scalar moves with extended registers. */
  INTEL("movsd xmm10,[r12+128]", "\xf2\x45\x0f\x10\x94\x24\x80\x00\x00\x00");
  INTEL("movss [r13-4],xmm9", "\xf3\x45\x0f\x11\x4d\xfc");
  INTEL("vmovsd xmm10,[r12+128]", "\xc4\x41\x7b\x10\x94\x24\x80\x00\x00\x00");
  INTEL("vmovss [r13-4],xmm9", "\xc4\x41\x7a\x11\x4d\xfc");
  BAD("movss xmm1,qword ptr [r12]");
  BAD("vmovsd dword ptr [r13-4],xmm9");
  BAD("vmovss xmm1,xmm2");
  BAD("movsd xmm1,xmm2,xmm3");
  BAD("vmovsd xmm1,xmm2,xmm3,xmm4");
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
