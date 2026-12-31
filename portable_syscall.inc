#include "portable_clock.inc"
#include "portable_random.inc"
#include "portable_files.inc"
#include "portable_file_mapping.inc"
#include "portable_shared_mapping.inc"
#include "portable_stream.inc"
#include "portable_tcp.inc"
#include "portable_ipc.inc"
#include "portable_process.inc"
#include "portable_sandbox.inc"

/* Linux x86-64 console, file, clock and anonymous memory calls over C99. Guest
 * addresses stay numeric. Validate the whole span before consuming a byte
 * of input or exposing a byte of output, then use checked guest accesses. */
static int lower_syscall_prelude(Assembler *a) {
  if (!lower_emit(a, "#include <stdio.h>\n#include <errno.h>\n"
                     "static int io_span(unsigned long long p,unsigned n,int store){"
                     "if(p&&p<32768&&n<=32768-p)return 1;\n")) {
    return 0;
  }
  for (unsigned i = 1; i <= a->sections.count; ++i) {
    const ziran_elf_section *s = &a->sections.items[i - 1];
    if (a->sections.info[i].base && s->size &&
        !lower_emit(a, "if(p>=%uULL&&p<%uULL&&n<=%uULL-p)return %s;\n",
                    (unsigned)a->sections.info[i].base,
                    (unsigned)(a->sections.info[i].base + s->size),
                    (unsigned)(a->sections.info[i].base + s->size),
                    (s->flags & 1) ? "1" : "!store")) {
      return 0;
    }
  }
  return lower_emit(a, "return map_span(p,n,store);}\n") && lower_clock_prelude(a) && lower_random_prelude(a) &&
         lower_files_prelude(a) && lower_file_mapping_prelude(a) && lower_shared_mapping_prelude(a) &&
         lower_stream_prelude(a) && lower_tcp_prelude(a) && lower_ipc_prelude(a) &&
         lower_process_prelude(a) && lower_sandbox_prelude(a) &&
         lower_emit(
             a,
             "static unsigned long long console_io(unsigned long long *st,"
             "unsigned nr,unsigned fd,unsigned long long p,unsigned long long n){"
             "unsigned i;int c;"
             "if(nr==60||nr==231)_Exit((int)(fd&255));"
             "if(nr>1)return 0ULL-ENOSYS;"
             "if(nr?(fd!=1&&fd!=2):fd!=0)return 0ULL-EBADF;"
             "if(!n)return p>4294967295ULL?0ULL-EFAULT:0;if(n>65536)return 0ULL-EINVAL;"
             "if(!io_span(p,(unsigned)n,!nr))return 0ULL-EFAULT;\n") &&
         lower_emit(
             a, "if(!nr){for(i=0;i<n;i++){c=getchar();"
                "if(c==EOF)return !i&&ferror(stdin)?0ULL-EIO:i;"
                "mem_access(st,p+i,1,1,c);}return i;}\n"
                "for(i=0;i<n;i++){c=(int)mem_access(st,p+i,1,0,0);"
                "if(fputc(c,fd==1?stdout:stderr)==EOF)break;}"
                "if(fflush(fd==1?stdout:stderr)||!i)return 0ULL-EIO;return i;}\n") &&
         lower_emit(a, "static FileWord guest_syscall(FileWord *st,unsigned "
                       "nr,FileWord a,FileWord b,"
                       "FileWord c,FileWord d,FileWord e,FileWord f){"
                       "if(nr==318)return guest_getrandom(st,a,b,(unsigned)c);"
                       "if(nr==319)return guest_memfd(st,a,b);"
                       "if(nr==9&&d==1)return guest_shared_map(a,b,c,d,e,f);") &&
         lower_emit(a, "if(nr==9&&d==2)return guest_file_map(a,b,c,e,f);"
                       "if(nr==9)return guest_mmap(a,b,c,d,e,f);"
                       "if(nr==11)return guest_munmap(a,b);"
                       "if(nr==228)return guest_clock_gettime(st,(unsigned)a,b);"
                       "int slot=guest_slot(a);"
                       "if(nr==7)return guest_poll(st,a,b,(int)c);\n") &&
         lower_emit(a, "if(nr<=1&&slot>=0&&(guest_kind[slot]==GUEST_PATH||"
                       "guest_kind[slot]==GUEST_RULESET))return 0ULL-EBADF;"
                       "if(nr==157||nr==272||nr==317||(nr>=444&&nr<=446)||"
                       "(nr==257&&(c&0x200000))||(nr==3&&slot>=0&&"
                       "(guest_kind[slot]==GUEST_PATH||guest_kind[slot]==GUEST_RULESET)))"
                       "return guest_sandbox(st,nr,a,b,c,d,e);\n") &&
         lower_emit(a, "if(nr==35)return guest_nanosleep(st,a,b);"
                       "if(nr==39)return getpid();"
                       "if(nr==57)return guest_fork();"
                       "if(nr==61)return guest_wait(st,(int)a,b,(int)c,d);"
                       "if(nr==62)return guest_signal((int)a,(int)b);\n") &&
         lower_emit(a, "if(nr==53)return guest_pair(st,a,b,c,d);"
                       "if(nr==46||nr==47||((nr<=1||nr==3)&&slot>=0&&guest_kind[slot]==GUEST_PAIR))"
                       "return guest_message(st,nr,slot,b,c);\n") &&
         lower_emit(a, "if(nr==72&&(b==1033||b==1034))return guest_seals(a,b,c);\n") &&
         lower_emit(a, "if((nr==41&&a==2)||nr==44||nr==45||nr==54||nr==72||"
                       "(nr==42&&slot>=0&&guest_kind[slot]==GUEST_TCP))"
                       "return guest_tcp(st,nr,a,b,c,d,e,f);"
                       "if(nr==41)return guest_unix_socket(a,b,c);"
                       "if(nr==42||((nr<=1||nr==3)&&slot>=0&&guest_kind[slot]!=GUEST_FILE))"
                       "return guest_stream(st,nr,slot,b,c);\n") &&
         lower_emit(a, "if(nr==217||nr==257||nr==258||nr==263||nr==264||nr==3||nr==4||nr==5||nr==8||"
                       "nr==17||nr==18||nr==74||nr==77||(nr<=1&&(unsigned)a>=3))"
                       "return guest_files(st,nr,a,b,c,d);"
                       "return console_io(st,nr,(unsigned)a,b,c);}\n");
}

static int lower_syscall(Assembler *a) {
  Portable *p = a->portable;
  p->syscalls = p->memory = p->stack = 1;
  /* A final exit is valid. A returning call at the end must still trap. */
  p->terminal = 2;
  return lower_emit(
      a,
      "r1=%lluULL;r11=514ULL|cf|(pf<<2)|(zf<<6)|(sf<<7)|(df<<10)|(of<<11);"
      "r0=guest_syscall(stack,(unsigned)r0,r7,r6,r2,r10,r8,r9);\n",
      (unsigned long long)lower_text_address(as_here(a) + 2));
}
