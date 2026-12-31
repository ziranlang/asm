/* Legacy XMM instruction semantics. Operate on bytes in register order, with
 * each AES state column occupying four consecutive lanes (FIPS 197). */
static const char vector_aes_helpers[] =
    "static unsigned aes_double(unsigned x){return ((x<<1)&255)^(27u&(0u-(x>>7)));}\n"
    "static unsigned aes_product(unsigned x,unsigned y){unsigned r=0,k;"
    "for(k=0;k<8;++k){r^=x&(0u-(y&1));x=aes_double(x);y>>=1;}return r;}\n"
    /* SubBytes uses the field inverse x^254 (zero maps to zero), then the
     * affine map. Fixed loops avoid indexing a table with input bytes. */
    "static unsigned aes_sub(unsigned x){unsigned k,r=1;"
    "for(k=0;k<7;++k){x=aes_product(x,x);r=aes_product(r,x);}"
    "r|=r<<8;return (99^r^(r>>4)^(r>>5)^(r>>6)^(r>>7))&255;}\n"
    "static void aes_round(unsigned last){unsigned k,j,t;"
    "for(k=0;k<16;++k)D[k]=aes_sub(A[(k+4*(k&3))&15]);"
    "for(k=0;k<16;k+=4){t=D[k]^D[k+1]^D[k+2]^D[k+3];"
    "for(j=0;j<4;++j){R[k+j]=D[k+j]^B[k+j];"
    "if(!last)R[k+j]^=t^aes_double(D[k+j]^D[k+((j+1)&3)]);}}}\n"
    /* AESKEYGENASSIST selects dwords 1 and 3. Each result pair is
     * SubWord followed by RotWord(SubWord) XOR the immediate byte. */
    "static void aes_assist(unsigned rc){unsigned k,j;for(k=0;k<16;k+=8){"
    "for(j=0;j<4;++j)R[k+j]=aes_sub(B[k+4+j]);"
    "for(j=0;j<4;++j)R[k+4+j]=R[k+((j+1)&3)];R[k+4]^=rc;}}\n";

static int vector_crypto(Assembler *a, const char *op, Operand *v, int n, int vex) {
  int assist = !strcmp(op, "aeskeygenassist"), product = !strcmp(op, "pclmulqdq");
  int last = !strcmp(op, "aesenclast");
  if (vex || (!assist && !product && !last && strcmp(op, "aesenc"))) {
    return -1;
  }
  Operand d = v[0], s = v[1];
  int control = assist || product;
  if (n != 2 + control || d.kind != XMM || d.width != 128 ||
      (s.kind == MEM ? s.width && s.width != 128 : s.kind != XMM || s.width != 128) ||
      (control && (v[2].kind != IMM || v[2].symbol))) {
    return as_fail(a,
                   "expected XMM operands and a constant control byte when required");
  }
  int bits = product ? 64 : 8;
  if (s.kind == MEM) {
    if (!vector_memory(a, s, 128, 1, "D", 0, 0) ||
        !lower_emit(a, product ? "B[0]=D[0];B[1]=D[1];"
                               : "for(i=0;i<16;++i)B[i]=(D[i/8]>>(8*(i&7)))&255;")) {
      return 0;
    }
  } else if (!vector_read(a, "B", s, bits)) {
    return 0;
  }
  if (!assist && !vector_read(a, "A", d, bits)) {
    return 0;
  }
  unsigned imm = control ? (unsigned char)v[2].value : 0;
  if (product) {
    /* Only control bits 0 and 4 select inputs. Shift the 128-bit partial
     * product one bit at a time, never by the width of a C word. */
    return lower_emit(a,
                      "x=A[%u];y=B[%u];t=R[0]=R[1]=0;for(i=0;i<64;++i){"
                      "m=0ULL-(y&1);R[0]^=x&m;R[1]^=t&m;"
                      "t=(t<<1)|(x>>63);x<<=1;y>>=1;}",
                      imm & 1, (imm >> 4) & 1) &&
           vector_result(a, d, 0, 64, 128);
  }
  a->portable->aes = 1;
  return (assist ? lower_emit(a, "aes_assist(%u);", imm)
                 : lower_emit(a, "aes_round(%d);", last)) &&
         vector_result(a, d, 0, 8, 128);
}
