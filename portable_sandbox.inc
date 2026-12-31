/* Linux x86-64 self-restrictions. A ruleset or O_PATH descriptor is a
 * separate guest capability. Neither can be used for file or socket I/O.
 * Never pass a guest address, descriptor number or command to syscall(). */
#define ASM_SANDBOX_C(...) #__VA_ARGS__ "\n"
static int lower_sandbox_prelude(Assembler *a) {
  static const char *const parts[] = {
    "#if defined(__ZIRAN__) || defined(ZIRAN_STDLIB_H)\n",
    ASM_SANDBOX_C(
      static int sandbox_request(zx_value request) {
        zx_value value;
        int error = file_request(request,&value);
        if (error) return error;
        return zxv_is_number(value) ? (int)zxv_as_number(value) : -EIO;
      }
      static int sandbox_create(unsigned access) {
        return sandbox_request(zxv_record("file",zxv_string("sandbox:create"),
                                           "access",zxv_number(access)));
      }
      static int sandbox_path(const char *path) {
        zx_value name;
        int e = file_name(path,&name);
        if (e) return e;
        return sandbox_request(zxv_record("file",zxv_string("sandbox:path"),"path",name));
      }
      static int sandbox_add(int handle, int parent, unsigned access) {
        return sandbox_request(zxv_record("file",zxv_string("sandbox:add"),
                              "handle",zxv_number(handle),"parent",zxv_number(parent),
                              "access",zxv_number(access)));
      }
      static int sandbox_enforce(int handle) {
        return sandbox_request(zxv_record("file",zxv_string("sandbox:restrict"),
                                           "handle",zxv_number(handle)));
      }
      static int sandbox_close(int handle) {
        return sandbox_request(zxv_record("file",zxv_string("sandbox:close"),
                                           "handle",zxv_number(handle)));
      }
      static int sandbox_no_new_privs(void) {
        return sandbox_request(zxv_record("file",zxv_string("sandbox:no-new-privs")));
      }
      static int sandbox_unshare(void) {
        return sandbox_request(zxv_record("file",zxv_string("sandbox:unshare")));
      }
      static int sandbox_filter(unsigned char *data, unsigned count) {
        return sandbox_request(zxv_record("file",zxv_string("sandbox:filter"),
                                           "data",zxv_bytes_from(data,count*8)));
      }
    ),
    "#elif defined(__linux__) && defined(__x86_64__)\n"
    "#include <linux/filter.h>\n#include <linux/landlock.h>\n#include <linux/seccomp.h>\n#include <linux/openat2.h>\n"
    "#include <sys/prctl.h>\n#include <sys/syscall.h>\n",
    ASM_SANDBOX_C(
      extern long syscall(long,...);
      static int sandbox_create(unsigned access) {
        struct landlock_ruleset_attr attr = {0};
        attr.handled_access_fs = access;
        int fd = (int)syscall(SYS_landlock_create_ruleset,&attr,8UL,0U);
        return fd < 0 ? -errno : fd;
      }
      static int sandbox_path(const char *path) {
        struct open_how how = {0};
        how.flags = 0x200000 | O_CLOEXEC;
        how.resolve = RESOLVE_NO_MAGICLINKS;
        int fd = (int)syscall(SYS_openat2,AT_FDCWD,path,&how,sizeof how);
        return fd < 0 ? -errno : fd;
      }
      static int sandbox_add(int handle, int parent, unsigned access) {
        struct landlock_path_beneath_attr attr = {0};
        attr.allowed_access = access;
        attr.parent_fd = parent;
        return syscall(SYS_landlock_add_rule,handle,LANDLOCK_RULE_PATH_BENEATH,&attr,0U) ? -errno : 0;
      }
      static int sandbox_enforce(int handle) {
        return syscall(SYS_landlock_restrict_self,handle,0U) ? -errno : 0;
      }
      static int sandbox_close(int handle) { return close(handle) ? -errno : 0; }
      static int sandbox_no_new_privs(void) {
        return prctl(PR_SET_NO_NEW_PRIVS,1UL,0UL,0UL,0UL) ? -errno : 0;
      }
      static int sandbox_unshare(void) {
        return syscall(SYS_unshare,0x50000000UL) ? -errno : 0;
      }
      static int sandbox_filter(unsigned char *data, unsigned count) {
        struct sock_fprog program = {(unsigned short)count,(struct sock_filter *)data};
        return syscall(SYS_seccomp,SECCOMP_SET_MODE_FILTER,0U,&program) ? -errno : 0;
      }
    ),
    "#else\n",
    ASM_SANDBOX_C(
      static int sandbox_create(unsigned a) { (void)a; return -ENOSYS; }
      static int sandbox_path(const char *p) { (void)p; return -ENOSYS; }
      static int sandbox_add(int h,int p,unsigned a) { (void)h; (void)p; (void)a; return -ENOSYS; }
      static int sandbox_enforce(int h) { (void)h; return -ENOSYS; }
      static int sandbox_close(int h) { (void)h; return -ENOSYS; }
      static int sandbox_no_new_privs(void) { return -ENOSYS; }
      static int sandbox_unshare(void) { return -ENOSYS; }
      static int sandbox_filter(unsigned char *d,unsigned n) { (void)d; (void)n; return -ENOSYS; }
    ),
    "#endif\n",
    ASM_SANDBOX_C(
      static int guest_filter(FileWord *st, FileWord p) {
        if (!io_span(p,16,0)) return -EFAULT;
        unsigned count = (unsigned)mem_access(st,p,2,0,0);
        FileWord program = mem_access(st,p+8,8,0,0);
        if (!count || count > 4096) return -EINVAL;
        if (!io_span(program,8*count,0)) return -EFAULT;
        unsigned char *data = malloc(8*count);
        if (!data) return -ENOMEM;
        for (unsigned i = 0; i < 8*count; ++i)
          data[i] = (unsigned char)mem_access(st,program+i,1,0,0);
        int result = sandbox_filter(data,count);
        free(data);
        return result;
      }
      static int guest_sandbox(FileWord *st, unsigned nr, FileWord a, FileWord b,
                               FileWord c, FileWord d, FileWord e) {
        if (nr == 157) {
          if (a != 38 || b != 1 || c || d || e) return -EINVAL;
          return sandbox_no_new_privs();
        }
        if (nr == 272) return a == 0x50000000 ? sandbox_unshare() : -EINVAL;
        if (nr == 317) return a == 1 && !b ? guest_filter(st,c) : -EINVAL;
        if (nr == 257 || nr == 444) {
          int slot = guest_free_slot();
          if (slot < 0) return -EMFILE;
          int h;
          if (nr == 257) {
            if ((unsigned)a != (unsigned)-100) return -EBADF;
            if ((unsigned)c & ~(0x200000U | FILE_CLOEXEC)) return -EINVAL;
            char path[4096];
            int err = file_path(st,b,path);
            if (err) return err;
            h = sandbox_path(path);
          } else {
            if (b != 8 || c) return -EINVAL;
            if (!io_span(a,8,0)) return -EFAULT;
            FileWord access = mem_access(st,a,8,0,0);
            if (!access || access > 8191) return -EINVAL;
            h = sandbox_create((unsigned)access);
          }
          if (h < 0) return h;
          guest_kind[slot] = nr == 257 ? GUEST_PATH : GUEST_RULESET;
          guest_handle[slot] = h;
          return slot+3;
        }
        int slot = guest_slot(a);
        if (slot < 0) return -EBADF;
        int handle = guest_handle[slot];
        if (nr == 3) {
          guest_kind[slot] = 0;
          return sandbox_close(handle);
        }
        if (guest_kind[slot] != GUEST_RULESET) return -EBADF;
        if (nr == 446) return b ? -EINVAL : sandbox_enforce(handle);
        if (nr != 445 || b != 1 || d) return -EINVAL;
        if (!io_span(c,12,0)) return -EFAULT;
        FileWord access = mem_access(st,c,8,0,0);
        if (!access || access > 8191) return -EINVAL;
        int parent = guest_slot(mem_access(st,c+8,4,0,0));
        if (parent < 0 || guest_kind[parent] != GUEST_PATH) return -EBADF;
        return sandbox_add(handle,guest_handle[parent],(unsigned)access);
      }
    )};
  for (size_t i = 0; i < sizeof parts / sizeof *parts; ++i) {
    if (!gas_append(&a->portable->code, parts[i], strlen(parts[i])))
      return as_fail(a, "portable sandbox helpers exceed output limit");
  }
  return 1;
}
#undef ASM_SANDBOX_C
