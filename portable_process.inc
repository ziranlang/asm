/* Linux x86-64 process calls. Translate only explicit ABI fields. The C99
 * headers use the process service on ZX, with no host pointers in the image.
 * Keep the same child ownership boundary in standalone C and in saved images. */
#define ASM_PROCESS_C(...) #__VA_ARGS__ "\n"
static int lower_process_prelude(Assembler *a) {
  static const char *const parts[] = {
    "#include <unistd.h>\n#include <signal.h>\n#include <sys/resource.h>\n#include <sys/wait.h>\n",
    "#if defined(__linux__) && !defined(__ZIRAN__) && !defined(ZIRAN_STDLIB_H)\n"
    "extern pid_t wait4(pid_t,int *,int,struct rusage *);\n#endif\n",
    ASM_PROCESS_C(
      static int guest_children[64];
      static int guest_child_slot(int pid) {
        for (int i = 0; i < 64; ++i) if (guest_children[i] == pid) return i;
        return -1;
      }
      static int guest_fork(void) {
        int slot = guest_child_slot(0);
        if (slot < 0) return -EAGAIN;
        for (int i = 0; i < 64; ++i) if (ipc_right[i].file) return -EOPNOTSUPP;
        int pid = fork();
        if (pid < 0) return -errno;
        for (int i = 0; i < 64; ++i) {
          if (!pid) guest_children[i] = 0;
          if (guest_kind[i] == GUEST_PAIR) ipc_end[i].peer = IPC_SHARED;
        }
        if (pid) guest_children[slot] = pid;
        return pid;
      }
      static int guest_signal(int pid, int number) {
        if (number < 0 || number > 64) return -EINVAL;
        if (pid <= 0 || guest_child_slot(pid) < 0) return -ESRCH;
        return kill(pid, number) ? -errno : 0;
      }
    ),
    ASM_PROCESS_C(
      static int guest_wait(FileWord *st, int pid, FileWord status, int options, FileWord usage) {
        if (options & ~(WNOHANG | WUNTRACED | WCONTINUED)) return -EINVAL;
        if (pid == -2147483647-1) return -ESRCH;
        if (pid > 0 && guest_child_slot(pid) < 0) return -ECHILD;
        if ((status && !io_span(status,4,1)) || (usage && !io_span(usage,144,1))) return -EFAULT;
        int result = 0;
        struct rusage u;
        int child = 0;
        if (pid > 0) child = wait4(pid, &result, options, usage ? &u : NULL);
        else {
          int group = pid == 0 ? getpgrp() : -pid;
          for (;;) {
            int matched = 0;
            for (int i = 0; i < 64; ++i) {
              int owned = guest_children[i];
              if (!owned || (pid != -1 && getpgid(owned) != group)) continue;
              child = wait4(owned, &result, options | WNOHANG, usage ? &u : NULL);
              if (child < 0 && errno == ECHILD) { guest_children[i] = 0; child = 0; continue; }
              if (child) break;
              matched = 1;
            }
            if (child) break;
            if (!matched) return -ECHILD;
            if (options & WNOHANG) return 0;
            struct timespec delay = {0, 1000000};
            if (nanosleep(&delay, NULL)) return -errno;
          }
        }
        if (child < 0) return -errno;
        if (!child) return 0;
        int slot = guest_child_slot(child);
        if (slot < 0) return -ECHILD;
        if (WIFEXITED(result) || WIFSIGNALED(result)) guest_children[slot] = 0;
        if (status) mem_access(st,status,4,1,(unsigned)result);
        if (usage) {
          FileWord fields[18] = {
            u.ru_utime.tv_sec, u.ru_utime.tv_usec, u.ru_stime.tv_sec, u.ru_stime.tv_usec,
            u.ru_maxrss, u.ru_ixrss, u.ru_idrss, u.ru_isrss, u.ru_minflt, u.ru_majflt,
            u.ru_nswap, u.ru_inblock, u.ru_oublock, u.ru_msgsnd, u.ru_msgrcv, u.ru_nsignals,
            u.ru_nvcsw, u.ru_nivcsw
          };
          for (int i = 0; i < 18; ++i) mem_access(st,usage+8*i,8,1,fields[i]);
        }
        return child;
      }
    ),
    ASM_PROCESS_C(
      static int guest_nanosleep(FileWord *st, FileWord request, FileWord remaining) {
        if (!io_span(request,16,0)) return -EFAULT;
        FileWord sec = mem_access(st,request,8,0,0), nsec = mem_access(st,request+8,8,0,0);
        if (sec >> 63 || nsec >= 1000000000) return -EINVAL;
        struct timespec t = {(time_t)sec, (long)nsec}, left;
        if ((FileWord)t.tv_sec != sec) return -EOVERFLOW;
        if (!nanosleep(&t,&left)) return 0;
        int e = errno;
        if (e == EINTR && remaining) {
          if (!io_span(remaining,16,1)) return -EFAULT;
          mem_access(st,remaining,8,1,left.tv_sec);
          mem_access(st,remaining+8,8,1,left.tv_nsec);
        }
        return -e;
      }
    )};
  for (size_t i = 0; i < sizeof parts / sizeof *parts; ++i) {
    if (!gas_append(&a->portable->code, parts[i], strlen(parts[i])))
      return as_fail(a, "portable process helpers exceed output limit");
  }
  return 1;
}
#undef ASM_PROCESS_C
