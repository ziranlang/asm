/* The architectural estimates use midpoint samples, not host division or
 * sqrt. Find the nearest 9-bit root estimate by comparing squared half-step
 * boundaries. All products fit in 30 bits. */
#define A64_RECIP_CODE(...) #__VA_ARGS__ "\n"
// clang-format off
static const char a64_estimate_code[] = A64_RECIP_CODE(
static unsigned a64_sample(unsigned bin,int root){
  unsigned mid=2*bin+1,lo=256,hi=512;
  if(!root)return (262144+bin)/mid;
  if(bin>=256)mid=2*((bin&~1U)+1);
  while(hi-lo>1){
    unsigned guess=(lo+hi)/2,edge=2*guess-1;
    if(edge*edge*mid<(1U<<28))lo=guess;else hi=guess;
  }
  return lo;
}
static Word a64_estimate(Word a,unsigned w,int root,int integer){
  unsigned f=a64_frac(w),mode=a64_mode(),bin;
  Word unit=1ULL<<f,inf=a64_inf(w),sign=1ULL<<(w-1),mag,sig;
  int bias=(int)(inf>>f)/2,e;
  if(integer){
    bin=(unsigned)(a>>23);
    if(bin<(root?128:256))return 0xffffffffU;
    return (Word)a64_sample(bin,root)<<23;
  }
  a=a64_input(a,w);mag=a&(sign-1);sign&=a;
  if(mag>inf){
    if(a64_nan(a,w)==2)a64_fpsr|=1;
    return ((a64_fpcr&0x2000000U)?inf:a)|(unit>>1);
  }
  if(!mag){a64_fpsr|=2;return sign|inf;}
  if(root&&sign){a64_fpsr|=1;return inf|(unit>>1);}
  if(mag==inf)return sign;
  if(!root&&mag<(unit>>2)){
    a64_fpsr|=20;
    return sign|(mode&&mode!=(sign?2:1)?inf-1:inf);
  }
  e=(int)(mag>>f);
  sig=a64_sig(a,w);
  if(!e){e=1;while(sig<unit){sig<<=1;e--;}}
  bin=(unsigned)(sig>>(f-8));
  if(root&&(e&1))bin>>=1;
  e=root?(3*bias-1-e)/2:2*bias-1-e;
  sig=(Word)a64_sample(bin,root)<<(f-8);
  if(e<=0){
    if(a64_flush(w)){a64_fpsr|=8;return sign;}
    return sign|(sig>>(1-e));
  }
  return sign|(((Word)(e-1)<<f)+sig);
}
);
// clang-format on
#undef A64_RECIP_CODE

static int a64_recip(a64_unit *u, const char *op, char **v, int n) {
  size_t len = strcspn(op, ".");
  char name[8];
  if (len != 6 && len != 7) {
    return -1;
  }
  for (size_t i = 0; i < len; i++) {
    name[i] = (char)tolower((unsigned char)op[i]);
  }
  name[len] = 0;
  if (!a64_is(name, "frecpe frsqrte urecpe ursqrte")) {
    return -1;
  }
  const char *shape = op + len;
  int integer = name[0] == 'u', root = name[2] == 's';
  a64_vec d = *shape ? a64_list_register(v[0], shape, "") : a64_shape(v[0]);
  a64_vec x = *shape ? a64_list_register(v[1], shape, "") : a64_shape(v[1]);
  if (n != 2 || !a64_same(d, x) || (*shape && d.count == 1) ||
      (integer ? d.bits != 32 || d.count == 1 : d.bits < 16 || d.bits > 64)) {
    return 0;
  }
  a64_read_vec(u, x, "A");
  a64_emit(u, "for(i=0;i<%d;i++)R[i]=a64_estimate(A[i],%d,%d,%d);", d.count, d.bits,
           root, integer);
  return a64_write_vec(u, d);
}
