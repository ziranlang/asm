/* Linux x86-64 _start only. Include after lower_emit, before lower_finish.
 * The guest uses byte offsets into 4096 little-endian words. Measure both
 * vectors before writing. Reserve 24 bytes for argc and both terminators,
 * and 16 at the bottom to keep the aligned entry frame off address zero. */
static int lower_start_prelude(Assembler *a) {
  return lower_emit(a,
                    "#include <stdlib.h>\n#include <errno.h>\n#include <unistd.h>\n"
                    "#ifndef environ\nextern char **environ;\n#endif\n"
                    "static unsigned start_size(char *s,unsigned room){\n"
                    "unsigned n=0;if(!s)abort();\n"
                    "while(n<room){if(!s[n++])return n;}abort();return 0;}\n") &&
         lower_emit(a,
                    "static unsigned start_copy(unsigned long long *st,unsigned p,char *s){\n"
                    "unsigned b,c;do{if(p>=32768)abort();b=(p&7)*8;"
                    "c=(unsigned char)*s++;"
                    "st[p>>3]=(st[p>>3]&~(255ULL<<b))|((unsigned long long)c<<b);"
                    "++p;}while(c);return p;}\n") &&
         lower_emit(a,
                    "static unsigned start_stack(unsigned long long *st,int argc,char **argv){\n"
                    "unsigned i,n=0,room=32768-16-24,sp,k,p;char **env;\n"
                    "if(argc<0||(unsigned)argc>room/8||!argv||argv[argc])abort();\n"
                    "errno=0;env=environ;if(errno==ENOMEM)abort();\n"
                    "room-=8*(unsigned)argc;"
                    "for(i=0;i<(unsigned)argc;++i)room-=start_size(argv[i],room);\n") &&
         lower_emit(a,
                    "while(env&&env[n]){if(room<8)abort();room-=8;"
                    "room-=start_size(env[n],room);++n;}\n"
                    "sp=(room+16)&~15U;k=sp>>3;"
                    "p=sp+8*((unsigned)argc+n+3);st[k++]=(unsigned)argc;\n"
                    "for(i=0;i<(unsigned)argc;++i){st[k++]=p;p=start_copy(st,p,argv[i]);}"
                    "st[k++]=0;\n"
                    "for(i=0;i<n;++i){st[k++]=p;p=start_copy(st,p,env[i]);}"
                    "st[k]=0;return sp;}\n");
}

static int lower_start_init(Assembler *a) {
  return lower_emit(a, "unsigned entry_depth=0;"
                       "unsigned long long entry_sp=start_stack(stack,argc,argv);"
                       "r4=entry_sp;\n");
}

/* The dispatcher increments entry_depth for each direct or indirect call.
 * RSP alone cannot distinguish a return address from argc or a pushed word.
 * A caller may pop argc before calling, so RSP may exceed the initial RSP. */
static int lower_start_return(Assembler *a) {
  return lower_emit(a, "if(!entry_depth||r4>=32768||(r4&7)){abort();}--entry_depth;\n");
}
