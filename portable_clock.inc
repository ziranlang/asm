/* Emit after io_span and mem_access. Linux x86-64 syscall 228 takes the
 * low 32 bits of RDI as clockid_t and the full RSI as a guest address.
 * Validate both fields before writing either. Host timespec layout can differ. */
static int lower_clock_prelude(Assembler *a) {
  return lower_emit(a,
                    "#ifndef _POSIX_C_SOURCE\n#define _POSIX_C_SOURCE 200809L\n#endif\n"
                    "#include <time.h>\n#include <errno.h>\n"
                    "static unsigned long long guest_clock_gettime(unsigned long long *st,"
                    "unsigned id,unsigned long long p){\n"
                    "struct timespec ts;"
                    "if(id>1)return 0ULL-EINVAL;"
                    "if(!io_span(p,16,1))return 0ULL-EFAULT;\n") &&
         lower_emit(a,
                    "if(clock_gettime(id?CLOCK_MONOTONIC:CLOCK_REALTIME,&ts))"
                    "return 0ULL-errno;\n"
                    "mem_access(st,p,8,1,(unsigned long long)ts.tv_sec);"
                    "mem_access(st,p+8,8,1,(unsigned long long)ts.tv_nsec);return 0;}\n");
}
