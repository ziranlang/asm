/* Linux x86-64 getrandom. Never give the provider a guest address. Check the
 * complete destination before filling it in bounded, interruption-safe chunks. */
#define ASM_RANDOM_C(...) #__VA_ARGS__ "\n"
static int lower_random_prelude(Assembler *a) {
  static const char code[] = "#include <sys/random.h>\n" ASM_RANDOM_C(
    static unsigned long long guest_getrandom(unsigned long long *st,
                                               unsigned long long p,
                                               unsigned long long count,
                                               unsigned flags) {
      unsigned char buf[256];
      unsigned done = 0;
      if ((flags & ~7u) || (flags & 6u) == 6u) return 0ULL - EINVAL;
      if (count > 0x7ffff000u) count = 0x7ffff000u;
      if (count && !io_span(p, (unsigned)count, 1)) return 0ULL - EFAULT;
      while (done < count) {
        unsigned chunk = (unsigned)count - done;
        if (chunk > sizeof buf) chunk = sizeof buf;
        int n = (int)getrandom(buf, chunk, flags);
        if (n < 0) return done ? done : 0ULL - errno;
        for (int i = 0; i < n; ++i) mem_access(st, p + done + i, 1, 1, buf[i]);
        done += (unsigned)n;
        if ((unsigned)n != chunk) break;
      }
      return done;
    }
  );
  return gas_append(&a->portable->code, code, sizeof code - 1) ||
         as_fail(a, "portable getrandom helper exceeds output limit");
}
#undef ASM_RANDOM_C
