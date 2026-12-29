/* GNU as 2.44 byte fixtures, independently assembled in each syntax.
 * First 103 pairs follow iced 1.21.0 XOP inventory order. */
#include "../ziran_asm.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct {
  const char *intel, *att, *bytes;
  size_t size;
} cases[] = {
    {"vpmacssww xmm9,xmm10,xmmword ptr [r13+4*r14+24],xmm12",
     "vpmacssww %xmm12,24(%r13,%r14,4),%xmm10,%xmm9",
     "\x8f\x08\x28\x85\x4c\xb5\x18\xc0", 8},
    {"vpmacsswd xmm9,xmm10,xmmword ptr [r13+4*r14+24],xmm12",
     "vpmacsswd %xmm12,24(%r13,%r14,4),%xmm10,%xmm9",
     "\x8f\x08\x28\x86\x4c\xb5\x18\xc0", 8},
    {"vpmacssdql xmm9,xmm10,xmmword ptr [r13+4*r14+24],xmm12",
     "vpmacssdql %xmm12,24(%r13,%r14,4),%xmm10,%xmm9",
     "\x8f\x08\x28\x87\x4c\xb5\x18\xc0", 8},
    {"vpmacssdd xmm9,xmm10,xmmword ptr [r13+4*r14+24],xmm12",
     "vpmacssdd %xmm12,24(%r13,%r14,4),%xmm10,%xmm9",
     "\x8f\x08\x28\x8e\x4c\xb5\x18\xc0", 8},
    {"vpmacssdqh xmm9,xmm10,xmmword ptr [r13+4*r14+24],xmm12",
     "vpmacssdqh %xmm12,24(%r13,%r14,4),%xmm10,%xmm9",
     "\x8f\x08\x28\x8f\x4c\xb5\x18\xc0", 8},
    {"vpmacsww xmm9,xmm10,xmmword ptr [r13+4*r14+24],xmm12",
     "vpmacsww %xmm12,24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x08\x28\x95\x4c\xb5\x18\xc0",
     8},
    {"vpmacswd xmm9,xmm10,xmmword ptr [r13+4*r14+24],xmm12",
     "vpmacswd %xmm12,24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x08\x28\x96\x4c\xb5\x18\xc0",
     8},
    {"vpmacsdql xmm9,xmm10,xmmword ptr [r13+4*r14+24],xmm12",
     "vpmacsdql %xmm12,24(%r13,%r14,4),%xmm10,%xmm9",
     "\x8f\x08\x28\x97\x4c\xb5\x18\xc0", 8},
    {"vpmacsdd xmm9,xmm10,xmmword ptr [r13+4*r14+24],xmm12",
     "vpmacsdd %xmm12,24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x08\x28\x9e\x4c\xb5\x18\xc0",
     8},
    {"vpmacsdqh xmm9,xmm10,xmmword ptr [r13+4*r14+24],xmm12",
     "vpmacsdqh %xmm12,24(%r13,%r14,4),%xmm10,%xmm9",
     "\x8f\x08\x28\x9f\x4c\xb5\x18\xc0", 8},
    {"vpcmov xmm9,xmm10,xmmword ptr [r13+4*r14+24],xmm12",
     "vpcmov %xmm12,24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x08\x28\xa2\x4c\xb5\x18\xc0",
     8},
    {"vpcmov ymm9,ymm10,ymmword ptr [r13+4*r14+24],ymm12",
     "vpcmov %ymm12,24(%r13,%r14,4),%ymm10,%ymm9", "\x8f\x08\x2c\xa2\x4c\xb5\x18\xc0",
     8},
    {"vpcmov xmm9,xmm10,xmm3,xmmword ptr [r13+4*r14+24]",
     "vpcmov 24(%r13,%r14,4),%xmm3,%xmm10,%xmm9", "\x8f\x08\xa8\xa2\x4c\xb5\x18\x30",
     8},
    {"vpcmov ymm9,ymm10,ymm3,ymmword ptr [r13+4*r14+24]",
     "vpcmov 24(%r13,%r14,4),%ymm3,%ymm10,%ymm9", "\x8f\x08\xac\xa2\x4c\xb5\x18\x30",
     8},
    {"vpperm xmm9,xmm10,xmmword ptr [r13+4*r14+24],xmm12",
     "vpperm %xmm12,24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x08\x28\xa3\x4c\xb5\x18\xc0",
     8},
    {"vpperm xmm9,xmm10,xmm3,xmmword ptr [r13+4*r14+24]",
     "vpperm 24(%r13,%r14,4),%xmm3,%xmm10,%xmm9", "\x8f\x08\xa8\xa3\x4c\xb5\x18\x30",
     8},
    {"vpmadcsswd xmm9,xmm10,xmmword ptr [r13+4*r14+24],xmm12",
     "vpmadcsswd %xmm12,24(%r13,%r14,4),%xmm10,%xmm9",
     "\x8f\x08\x28\xa6\x4c\xb5\x18\xc0", 8},
    {"vpmadcswd xmm9,xmm10,xmmword ptr [r13+4*r14+24],xmm12",
     "vpmadcswd %xmm12,24(%r13,%r14,4),%xmm10,%xmm9",
     "\x8f\x08\x28\xb6\x4c\xb5\x18\xc0", 8},
    {"vprotb xmm9,xmmword ptr [r13+4*r14+24],0xa7",
     "vprotb $0xa7,24(%r13,%r14,4),%xmm9", "\x8f\x08\x78\xc0\x4c\xb5\x18\xa7", 8},
    {"vprotw xmm9,xmmword ptr [r13+4*r14+24],0xa7",
     "vprotw $0xa7,24(%r13,%r14,4),%xmm9", "\x8f\x08\x78\xc1\x4c\xb5\x18\xa7", 8},
    {"vprotd xmm9,xmmword ptr [r13+4*r14+24],0xa7",
     "vprotd $0xa7,24(%r13,%r14,4),%xmm9", "\x8f\x08\x78\xc2\x4c\xb5\x18\xa7", 8},
    {"vprotq xmm9,xmmword ptr [r13+4*r14+24],0xa7",
     "vprotq $0xa7,24(%r13,%r14,4),%xmm9", "\x8f\x08\x78\xc3\x4c\xb5\x18\xa7", 8},
    {"vpcomb xmm9,xmm10,xmmword ptr [r13+4*r14+24],0xa7",
     "vpcomb $0xa7,24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x08\x28\xcc\x4c\xb5\x18\xa7",
     8},
    {"vpcomw xmm9,xmm10,xmmword ptr [r13+4*r14+24],0xa7",
     "vpcomw $0xa7,24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x08\x28\xcd\x4c\xb5\x18\xa7",
     8},
    {"vpcomd xmm9,xmm10,xmmword ptr [r13+4*r14+24],0xa7",
     "vpcomd $0xa7,24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x08\x28\xce\x4c\xb5\x18\xa7",
     8},
    {"vpcomq xmm9,xmm10,xmmword ptr [r13+4*r14+24],0xa7",
     "vpcomq $0xa7,24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x08\x28\xcf\x4c\xb5\x18\xa7",
     8},
    {"vpcomub xmm9,xmm10,xmmword ptr [r13+4*r14+24],0xa7",
     "vpcomub $0xa7,24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x08\x28\xec\x4c\xb5\x18\xa7",
     8},
    {"vpcomuw xmm9,xmm10,xmmword ptr [r13+4*r14+24],0xa7",
     "vpcomuw $0xa7,24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x08\x28\xed\x4c\xb5\x18\xa7",
     8},
    {"vpcomud xmm9,xmm10,xmmword ptr [r13+4*r14+24],0xa7",
     "vpcomud $0xa7,24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x08\x28\xee\x4c\xb5\x18\xa7",
     8},
    {"vpcomuq xmm9,xmm10,xmmword ptr [r13+4*r14+24],0xa7",
     "vpcomuq $0xa7,24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x08\x28\xef\x4c\xb5\x18\xa7",
     8},
    {"blcfill r9d,dword ptr [r13+4*r14+24]", "blcfill 24(%r13,%r14,4),%r9d",
     "\x8f\x89\x30\x01\x4c\xb5\x18", 7},
    {"blcfill r9,qword ptr [r13+4*r14+24]", "blcfill 24(%r13,%r14,4),%r9",
     "\x8f\x89\xb0\x01\x4c\xb5\x18", 7},
    {"blsfill r9d,dword ptr [r13+4*r14+24]", "blsfill 24(%r13,%r14,4),%r9d",
     "\x8f\x89\x30\x01\x54\xb5\x18", 7},
    {"blsfill r9,qword ptr [r13+4*r14+24]", "blsfill 24(%r13,%r14,4),%r9",
     "\x8f\x89\xb0\x01\x54\xb5\x18", 7},
    {"blcs r9d,dword ptr [r13+4*r14+24]", "blcs 24(%r13,%r14,4),%r9d",
     "\x8f\x89\x30\x01\x5c\xb5\x18", 7},
    {"blcs r9,qword ptr [r13+4*r14+24]", "blcs 24(%r13,%r14,4),%r9",
     "\x8f\x89\xb0\x01\x5c\xb5\x18", 7},
    {"tzmsk r9d,dword ptr [r13+4*r14+24]", "tzmsk 24(%r13,%r14,4),%r9d",
     "\x8f\x89\x30\x01\x64\xb5\x18", 7},
    {"tzmsk r9,qword ptr [r13+4*r14+24]", "tzmsk 24(%r13,%r14,4),%r9",
     "\x8f\x89\xb0\x01\x64\xb5\x18", 7},
    {"blcic r9d,dword ptr [r13+4*r14+24]", "blcic 24(%r13,%r14,4),%r9d",
     "\x8f\x89\x30\x01\x6c\xb5\x18", 7},
    {"blcic r9,qword ptr [r13+4*r14+24]", "blcic 24(%r13,%r14,4),%r9",
     "\x8f\x89\xb0\x01\x6c\xb5\x18", 7},
    {"blsic r9d,dword ptr [r13+4*r14+24]", "blsic 24(%r13,%r14,4),%r9d",
     "\x8f\x89\x30\x01\x74\xb5\x18", 7},
    {"blsic r9,qword ptr [r13+4*r14+24]", "blsic 24(%r13,%r14,4),%r9",
     "\x8f\x89\xb0\x01\x74\xb5\x18", 7},
    {"t1mskc r9d,dword ptr [r13+4*r14+24]", "t1mskc 24(%r13,%r14,4),%r9d",
     "\x8f\x89\x30\x01\x7c\xb5\x18", 7},
    {"t1mskc r9,qword ptr [r13+4*r14+24]", "t1mskc 24(%r13,%r14,4),%r9",
     "\x8f\x89\xb0\x01\x7c\xb5\x18", 7},
    {"blcmsk r9d,dword ptr [r13+4*r14+24]", "blcmsk 24(%r13,%r14,4),%r9d",
     "\x8f\x89\x30\x02\x4c\xb5\x18", 7},
    {"blcmsk r9,qword ptr [r13+4*r14+24]", "blcmsk 24(%r13,%r14,4),%r9",
     "\x8f\x89\xb0\x02\x4c\xb5\x18", 7},
    {"blci r9d,dword ptr [r13+4*r14+24]", "blci 24(%r13,%r14,4),%r9d",
     "\x8f\x89\x30\x02\x74\xb5\x18", 7},
    {"blci r9,qword ptr [r13+4*r14+24]", "blci 24(%r13,%r14,4),%r9",
     "\x8f\x89\xb0\x02\x74\xb5\x18", 7},
    {"llwpcb r9d", "llwpcb %r9d", "\x8f\xc9\x78\x12\xc1", 5},
    {"llwpcb r9", "llwpcb %r9", "\x8f\xc9\xf8\x12\xc1", 5},
    {"slwpcb r9d", "slwpcb %r9d", "\x8f\xc9\x78\x12\xc9", 5},
    {"slwpcb r9", "slwpcb %r9", "\x8f\xc9\xf8\x12\xc9", 5},
    {"vfrczps xmm9,xmmword ptr [r13+4*r14+24]", "vfrczps 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\x80\x4c\xb5\x18", 7},
    {"vfrczps ymm9,ymmword ptr [r13+4*r14+24]", "vfrczps 24(%r13,%r14,4),%ymm9",
     "\x8f\x09\x7c\x80\x4c\xb5\x18", 7},
    {"vfrczpd xmm9,xmmword ptr [r13+4*r14+24]", "vfrczpd 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\x81\x4c\xb5\x18", 7},
    {"vfrczpd ymm9,ymmword ptr [r13+4*r14+24]", "vfrczpd 24(%r13,%r14,4),%ymm9",
     "\x8f\x09\x7c\x81\x4c\xb5\x18", 7},
    {"vfrczss xmm9,dword ptr [r13+4*r14+24]", "vfrczss 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\x82\x4c\xb5\x18", 7},
    {"vfrczsd xmm9,qword ptr [r13+4*r14+24]", "vfrczsd 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\x83\x4c\xb5\x18", 7},
    {"vprotb xmm9,xmmword ptr [r13+4*r14+24],xmm3",
     "vprotb %xmm3,24(%r13,%r14,4),%xmm9", "\x8f\x09\x60\x90\x4c\xb5\x18", 7},
    {"vprotb xmm9,xmm10,xmmword ptr [r13+4*r14+24]",
     "vprotb 24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x09\xa8\x90\x4c\xb5\x18", 7},
    {"vprotw xmm9,xmmword ptr [r13+4*r14+24],xmm3",
     "vprotw %xmm3,24(%r13,%r14,4),%xmm9", "\x8f\x09\x60\x91\x4c\xb5\x18", 7},
    {"vprotw xmm9,xmm10,xmmword ptr [r13+4*r14+24]",
     "vprotw 24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x09\xa8\x91\x4c\xb5\x18", 7},
    {"vprotd xmm9,xmmword ptr [r13+4*r14+24],xmm3",
     "vprotd %xmm3,24(%r13,%r14,4),%xmm9", "\x8f\x09\x60\x92\x4c\xb5\x18", 7},
    {"vprotd xmm9,xmm10,xmmword ptr [r13+4*r14+24]",
     "vprotd 24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x09\xa8\x92\x4c\xb5\x18", 7},
    {"vprotq xmm9,xmmword ptr [r13+4*r14+24],xmm3",
     "vprotq %xmm3,24(%r13,%r14,4),%xmm9", "\x8f\x09\x60\x93\x4c\xb5\x18", 7},
    {"vprotq xmm9,xmm10,xmmword ptr [r13+4*r14+24]",
     "vprotq 24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x09\xa8\x93\x4c\xb5\x18", 7},
    {"vpshlb xmm9,xmmword ptr [r13+4*r14+24],xmm3",
     "vpshlb %xmm3,24(%r13,%r14,4),%xmm9", "\x8f\x09\x60\x94\x4c\xb5\x18", 7},
    {"vpshlb xmm9,xmm10,xmmword ptr [r13+4*r14+24]",
     "vpshlb 24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x09\xa8\x94\x4c\xb5\x18", 7},
    {"vpshlw xmm9,xmmword ptr [r13+4*r14+24],xmm3",
     "vpshlw %xmm3,24(%r13,%r14,4),%xmm9", "\x8f\x09\x60\x95\x4c\xb5\x18", 7},
    {"vpshlw xmm9,xmm10,xmmword ptr [r13+4*r14+24]",
     "vpshlw 24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x09\xa8\x95\x4c\xb5\x18", 7},
    {"vpshld xmm9,xmmword ptr [r13+4*r14+24],xmm3",
     "vpshld %xmm3,24(%r13,%r14,4),%xmm9", "\x8f\x09\x60\x96\x4c\xb5\x18", 7},
    {"vpshld xmm9,xmm10,xmmword ptr [r13+4*r14+24]",
     "vpshld 24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x09\xa8\x96\x4c\xb5\x18", 7},
    {"vpshlq xmm9,xmmword ptr [r13+4*r14+24],xmm3",
     "vpshlq %xmm3,24(%r13,%r14,4),%xmm9", "\x8f\x09\x60\x97\x4c\xb5\x18", 7},
    {"vpshlq xmm9,xmm10,xmmword ptr [r13+4*r14+24]",
     "vpshlq 24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x09\xa8\x97\x4c\xb5\x18", 7},
    {"vpshab xmm9,xmmword ptr [r13+4*r14+24],xmm3",
     "vpshab %xmm3,24(%r13,%r14,4),%xmm9", "\x8f\x09\x60\x98\x4c\xb5\x18", 7},
    {"vpshab xmm9,xmm10,xmmword ptr [r13+4*r14+24]",
     "vpshab 24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x09\xa8\x98\x4c\xb5\x18", 7},
    {"vpshaw xmm9,xmmword ptr [r13+4*r14+24],xmm3",
     "vpshaw %xmm3,24(%r13,%r14,4),%xmm9", "\x8f\x09\x60\x99\x4c\xb5\x18", 7},
    {"vpshaw xmm9,xmm10,xmmword ptr [r13+4*r14+24]",
     "vpshaw 24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x09\xa8\x99\x4c\xb5\x18", 7},
    {"vpshad xmm9,xmmword ptr [r13+4*r14+24],xmm3",
     "vpshad %xmm3,24(%r13,%r14,4),%xmm9", "\x8f\x09\x60\x9a\x4c\xb5\x18", 7},
    {"vpshad xmm9,xmm10,xmmword ptr [r13+4*r14+24]",
     "vpshad 24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x09\xa8\x9a\x4c\xb5\x18", 7},
    {"vpshaq xmm9,xmmword ptr [r13+4*r14+24],xmm3",
     "vpshaq %xmm3,24(%r13,%r14,4),%xmm9", "\x8f\x09\x60\x9b\x4c\xb5\x18", 7},
    {"vpshaq xmm9,xmm10,xmmword ptr [r13+4*r14+24]",
     "vpshaq 24(%r13,%r14,4),%xmm10,%xmm9", "\x8f\x09\xa8\x9b\x4c\xb5\x18", 7},
    {"vphaddbw xmm9,xmmword ptr [r13+4*r14+24]", "vphaddbw 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xc1\x4c\xb5\x18", 7},
    {"vphaddbd xmm9,xmmword ptr [r13+4*r14+24]", "vphaddbd 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xc2\x4c\xb5\x18", 7},
    {"vphaddbq xmm9,xmmword ptr [r13+4*r14+24]", "vphaddbq 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xc3\x4c\xb5\x18", 7},
    {"vphaddwd xmm9,xmmword ptr [r13+4*r14+24]", "vphaddwd 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xc6\x4c\xb5\x18", 7},
    {"vphaddwq xmm9,xmmword ptr [r13+4*r14+24]", "vphaddwq 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xc7\x4c\xb5\x18", 7},
    {"vphadddq xmm9,xmmword ptr [r13+4*r14+24]", "vphadddq 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xcb\x4c\xb5\x18", 7},
    {"vphaddubw xmm9,xmmword ptr [r13+4*r14+24]", "vphaddubw 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xd1\x4c\xb5\x18", 7},
    {"vphaddubd xmm9,xmmword ptr [r13+4*r14+24]", "vphaddubd 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xd2\x4c\xb5\x18", 7},
    {"vphaddubq xmm9,xmmword ptr [r13+4*r14+24]", "vphaddubq 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xd3\x4c\xb5\x18", 7},
    {"vphadduwd xmm9,xmmword ptr [r13+4*r14+24]", "vphadduwd 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xd6\x4c\xb5\x18", 7},
    {"vphadduwq xmm9,xmmword ptr [r13+4*r14+24]", "vphadduwq 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xd7\x4c\xb5\x18", 7},
    {"vphaddudq xmm9,xmmword ptr [r13+4*r14+24]", "vphaddudq 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xdb\x4c\xb5\x18", 7},
    {"vphsubbw xmm9,xmmword ptr [r13+4*r14+24]", "vphsubbw 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xe1\x4c\xb5\x18", 7},
    {"vphsubwd xmm9,xmmword ptr [r13+4*r14+24]", "vphsubwd 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xe2\x4c\xb5\x18", 7},
    {"vphsubdq xmm9,xmmword ptr [r13+4*r14+24]", "vphsubdq 24(%r13,%r14,4),%xmm9",
     "\x8f\x09\x78\xe3\x4c\xb5\x18", 7},
    {"bextr r9d,dword ptr [r13+4*r14+24],0x76543210",
     "bextr $0x76543210,24(%r13,%r14,4),%r9d",
     "\x8f\x0a\x78\x10\x4c\xb5\x18\x10\x32\x54\x76", 11},
    {"bextr r9,qword ptr [r13+4*r14+24],0x76543210",
     "bextr $0x76543210,24(%r13,%r14,4),%r9",
     "\x8f\x0a\xf8\x10\x4c\xb5\x18\x10\x32\x54\x76", 11},
    {"lwpins r9d,dword ptr [r13+4*r14+24],0x76543210",
     "lwpins $0x76543210,24(%r13,%r14,4),%r9d",
     "\x8f\x8a\x30\x12\x44\xb5\x18\x10\x32\x54\x76", 11},
    {"lwpins r9,dword ptr [r13+4*r14+24],0x76543210",
     "lwpins $0x76543210,24(%r13,%r14,4),%r9",
     "\x8f\x8a\xb0\x12\x44\xb5\x18\x10\x32\x54\x76", 11},
    {"lwpval r9d,dword ptr [r13+4*r14+24],0x76543210",
     "lwpval $0x76543210,24(%r13,%r14,4),%r9d",
     "\x8f\x8a\x30\x12\x4c\xb5\x18\x10\x32\x54\x76", 11},
    {"lwpval r9,dword ptr [r13+4*r14+24],0x76543210",
     "lwpval $0x76543210,24(%r13,%r14,4),%r9",
     "\x8f\x8a\xb0\x12\x4c\xb5\x18\x10\x32\x54\x76", 11},
    {"vprotd xmm1,xmm2,xmm3", "vprotd %xmm3,%xmm2,%xmm1", "\x8f\xe9\x60\x92\xca", 5},
    {"vpcmov ymm1,ymm2,ymm3,ymm4", "vpcmov %ymm4,%ymm3,%ymm2,%ymm1",
     "\x8f\xe8\x6c\xa2\xcb\x40", 6},
    {"bextr r8,r11,0x1234", "bextr $0x1234,%r11,%r8",
     "\x8f\x4a\xf8\x10\xc3\x34\x12\x00\x00", 9},
    {"lwpins r9,r10d,42", "lwpins $42,%r10d,%r9",
     "\x8f\xca\xb0\x12\xc2\x2a\x00\x00\x00", 9},
    {"vpmacsww xmm8,xmm2,xmm11,xmm15", "vpmacsww %xmm15,%xmm11,%xmm2,%xmm8",
     "\x8f\x48\x68\x95\xc3\xf0", 6},
    {"vfrczsd xmm2,xmm15", "vfrczsd %xmm15,%xmm2", "\x8f\xc9\x78\x83\xd7", 5},
    {"blci eax,ecx", "blci %ecx,%eax", "\x8f\xe9\x78\x02\xf1", 5},
};

static size_t read64(const unsigned char *p) {
  size_t n = 0;
  for (int i = 7; i >= 0; --i) {
    n = n * 256 + p[i];
  }
  return n;
}

static void check(int intel, const char *line, const char *bytes, size_t size) {
  char source[256], error[256];
  int len = snprintf(source, sizeof source, "%s%s\n",
                     intel ? ".intel_syntax noprefix\n" : "", line);
  assert(len > 0 && (size_t)len < sizeof source);
  unsigned char *obj = NULL;
  size_t n = 0;
  int ok = ziran_asm_x86_64(source, (size_t)len, &obj, &n, error, sizeof error);
  if (ok != (bytes != NULL)) {
    fprintf(stderr, "%s: %s\n", line, ok ? "unexpected success" : error);
    abort();
  }
  if (!ok) {
    assert(!obj && !n && error[0]);
    return;
  }
  /* The assembler creates .text first. Check its ELF64 section header and payload. */
  assert(n >= 128);
  size_t sh = read64(obj + 40);
  assert(sh <= n - 128);
  const unsigned char *text = obj + sh + 64;
  size_t offset = read64(text + 24);
  if (read64(text + 32) != size || offset > n - size ||
      memcmp(obj + offset, bytes, size)) {
    fprintf(stderr, "wrong encoding for %s\n", line);
    abort();
  }
  free(obj);
}

int main(void) {
  assert(sizeof cases / sizeof *cases == 103 + 7);
  for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
    check(1, cases[i].intel, cases[i].bytes, cases[i].size);
    check(0, cases[i].att, cases[i].bytes, cases[i].size);
  }
  check(0, "blcfilll (%rax),%esi", "\x8f\xe9\x48\x01\x08", 5);
  check(0, "blcfillq (%rax),%rsi", "\x8f\xe9\xc8\x01\x08", 5);
  static const char *const bad[][2] = {
      {"blcfilll esi,[rax]", "blcfilll (%rax),%rsi"},
      {"blcfillq rsi,[rax]", "blcfillq (%rax),%esi"},
      {"blcfill si,[rax]", "blcfillw (%rax),%si"},
      {"blcfill sil,[rax]", "blcfillb (%rax),%sil"},
      {"vpcmov xmm1,xmm2,[rax],[rbx]", "vpcmov (%rbx),(%rax),%xmm2,%xmm1"},
      {"vpperm ymm1,ymm2,ymm3,ymm4", "vpperm %ymm4,%ymm3,%ymm2,%ymm1"},
      {"vpmacsww xmm1,xmm2,xmm3,[rax]", "vpmacsww (%rax),%xmm3,%xmm2,%xmm1"},
      {"vprotb xmm1,xmm2,256", "vprotb $256,%xmm2,%xmm1"},
      {"vpshaq xmm1,xmm2,1", "vpshaq $1,%xmm2,%xmm1"},
      {"vpshlw xmm1,[rax],[rbx]", "vpshlw (%rbx),(%rax),%xmm1"},
      {"vpcomud xmm1,xmm2,xmm3", "vpcomud %xmm3,%xmm2,%xmm1"},
      {"vfrczss xmm1,qword ptr [rax]", "vfrczss %ymm2,%xmm1"},
      {"vphaddbw xmm1,xmm16", "vphaddbw %xmm16,%xmm1"},
      {"blci eax,rdx", "blci %rdx,%eax"},
      {"llwpcb [rax]", "llwpcb (%rax)"},
      {"slwpcb ax", "slwpcb %ax"},
      {"bextr rax,rbx,0x100000000", "bextr $0x100000000,%rbx,%rax"},
      {"lwpval rax,rbx,1", "lwpval $1,%rbx,%rax"},
      {"lwpins eax,ecx", "lwpins %ecx,%eax"}};
  for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
    check(1, bad[i][0], NULL, 0);
    check(0, bad[i][1], NULL, 0);
  }
  return 0;
}
