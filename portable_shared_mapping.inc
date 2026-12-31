/* Emitted after the file providers. A guest descriptor and each shared page
 * retain the same memory file. Only map fixed-size sealed files directly.
 * Resizable files require positioned I/O to avoid host faults on shrink. */
#define ASM_SHARED_C(...) #__VA_ARGS__ "\n"
static int lower_shared_mapping_prelude(Assembler *a) {
  static const char *const parts[] = {
    "#if defined(__ZIRAN__) || defined(ZIRAN_STDLIB_H)\n",
    ASM_SHARED_C(
      static zx_value shared_views[64];
      static int file_seals(int fd, int add) {
        zx_value value;
        int e = file_request(zxv_record("file", zxv_string("fd:seals"), "fd", zxv_number(fd),
                                    "add", zxv_number(add)), &value);
        if (e) return e;
        return zxv_is_number(value) ? (int)zxv_as_number(value) : -EIO;
      }
      static int shared_open(MapFile *file, unsigned i) {
        zx_value value;
        int e = file_request(zxv_record("file", zxv_string("fd:map"),
                                    "fd", zxv_number(file->fd)), &value);
        if (e) return e;
        if (zxv_value_type(value) != ZXV_FUNCTION) return -EIO;
        shared_views[i] = value;
        return 0;
      }
      static void shared_close(unsigned i, MapAddr size) {
        (void)size;
        zxv_call0(shared_views[i]);
        shared_views[i] = zxv_undefined();
      }
      static unsigned shared_word(unsigned i, FileWord pos, unsigned width, int store, unsigned val) {
        zx_value view = shared_views[i], at = zxv_number((double)pos), n = zxv_number(width);
        zx_value result = store ? zxv_call3(view, at, n, zxv_number((double)val)) : zxv_call2(view, at, n);
        if (!zxv_is_number(result) || zxv_as_number(result) < 0) abort();
        return (unsigned)zxv_as_number(result);
      }
      static int file_memory(const char *name, unsigned flags) {
        zx_value text, value;
        int e = file_name(name, &text);
        if (e) return e;
        e = file_request(zxv_record("file", zxv_string("stream:memory"), "name", text,
                                    "flags", zxv_number(flags)), &value);
        if (e) return e;
        return zxv_is_number(value) ? (int)zxv_as_number(value) : -EIO;
      }
    ),
    "#elif defined(__linux__)\n#include <sys/mman.h>\n",
    ASM_SHARED_C(
      static unsigned char *shared_views[64];
      static int file_seals(int fd, int add) {
        int result = fcntl(fd, add < 0 ? 1034 : 1033, add);
        return result < 0 ? -errno : result;
      }
      static int shared_open(MapFile *file, unsigned i) {
        void *p = mmap(NULL, file->size, PROT_READ | PROT_WRITE, MAP_SHARED, file->fd, 0);
        if (p == MAP_FAILED) return -errno;
        shared_views[i] = p;
        return 0;
      }
      static void shared_close(unsigned i, MapAddr size) {
        munmap(shared_views[i], size);
        shared_views[i] = NULL;
      }
      static unsigned shared_word(unsigned i, FileWord pos, unsigned width, int store, unsigned val) {
        unsigned char *p = shared_views[i] + pos;
        unsigned out = 0;
        for (unsigned j = 0; j < width; ++j) {
          if (store) p[j] = (unsigned char)(val >> (8*j));
          else out |= (unsigned)p[j] << (8*j);
        }
        return out;
      }
      extern int memfd_create(const char *, unsigned);
      static int file_memory(const char *name, unsigned flags) {
        int fd = memfd_create(name, flags | 1U);
        return fd < 0 ? -errno : fd;
      }
    ),
    "#else\n",
    ASM_SHARED_C(
      static int file_memory(const char *name, unsigned flags) { (void)name; (void)flags; return -ENOSYS; }
      static int file_seals(int fd, int add) { (void)fd; (void)add; return -ENOSYS; }
      static int shared_open(MapFile *file, unsigned i) { (void)file; (void)i; return -ENOSYS; }
      static void shared_close(unsigned i, MapAddr size) { (void)i; (void)size; }
      static unsigned shared_word(unsigned i, FileWord pos, unsigned width, int store, unsigned val) {
        (void)i; (void)pos; (void)width; (void)store; (void)val; abort();
      }
    ),
    "#endif\n",
    ASM_SHARED_C(
      static unsigned char shared_used[64];
      static void shared_release(MapFile *file) {
        unsigned i = file->view - 1;
        shared_close(i, file->size);
        shared_used[i] = 0;
        file->view = 0;
      }
      static FileWord guest_seals(FileWord fd, FileWord op, FileWord flags) {
        int slot = guest_slot(fd);
        if (slot < 0) return 0ULL - EBADF;
        if (!shared_fd[slot] || (op == 1033 && flags > 7)) return 0ULL - EINVAL;
        return file_seals(shared_fd[slot]->fd, op == 1034 ? -1 : (int)flags);
      }
      static int shared_attach(MapFile *file) {
        if (file->view) return 0;
        int seals = file_seals(file->fd, -1);
        if (seals < 0) return seals;
        if ((seals & 6) != 6) return 0;
        FileInfo info;
        int e = file_info(file->fd, NULL, &info);
        if (e) return e;
        if (!info.size || info.size > 67108864) return -EINVAL;
        file->size = info.size;
        unsigned i = 0;
        while (i < 64 && shared_used[i]) ++i;
        if (i == 64) return -ENOMEM;
        e = shared_open(file, i);
        if (e) return e;
        shared_used[i] = 1;
        file->view = i + 1;
        return 0;
      }
    ),
    ASM_SHARED_C(
      static FileWord guest_memfd(FileWord *st, FileWord p, FileWord flags) {
        char name[250];
        if ((unsigned)flags & ~3U) return 0ULL - EINVAL;
        unsigned i;
        for (i = 0; i < sizeof name; ++i) {
          if (!io_span(p, i+1, 0)) return 0ULL - EFAULT;
          name[i] = (char)mem_access(st, p+i, 1, 0, 0);
          if (!name[i]) break;
        }
        if (i == sizeof name) return 0ULL - EINVAL;
        int slot = guest_free_slot();
        if (slot < 0) return 0ULL - EMFILE;
        MapFile *file = calloc(1, sizeof(MapFile));
        if (!file) return 0ULL - ENOMEM;
        int fd = file_memory(name, (unsigned)flags);
        if (fd < 0) { free(file); return fd; }
        file->fd = fd;
        file->refs = 1;
        mapped_file[slot] = file;
        shared_fd[slot] = file;
        guest_handle[slot] = fd;
        guest_kind[slot] = GUEST_FILE;
        file_flags[slot] = 2;
        file_pos[slot] = 0;
        return slot + 3;
      }
    ),
    ASM_SHARED_C(
      static FileWord guest_shared_map(FileWord hint, FileWord n, FileWord prot,
                                       FileWord flags, FileWord fd, FileWord offset) {
        int slot = guest_slot(fd);
        if (slot < 0) return 0ULL - EBADF;
        if (flags != 1 || !shared_fd[slot]) return 0ULL - ENODEV;
        FileWord p = guest_file_map(hint, n, prot, fd, offset);
        if (p >= 8589934592ULL) return p;
        int e = shared_attach(shared_fd[slot]);
        if (e) { guest_munmap(p, n); return e; }
        for (FileWord i = 0; i < n; i += 4096) {
          unsigned page = (unsigned)(p+i) >> 12;
          map_dir[page >> 10]->tag[page & 1023] |= 8;
        }
        return p;
      }
      static FileWord shared_access(unsigned k, unsigned n, int store, FileWord val) {
        MapLeaf *leaf = map_dir[k >> 22];
        unsigned j = (k >> 12) & 1023, index = k & 4095;
        MapFile *file = leaf->file[j];
        FileWord pos = leaf->offset[j] + index, out = 0;
        unsigned char buf[8];
        unsigned len = pos >= file->size ? 0 : file->size-pos < n ? (unsigned)(file->size-pos) : n;
        if (file->view) {
          for (unsigned i = 0; i < len; i += 4) {
            unsigned width = len - i < 4 ? len - i : 4;
            unsigned word = shared_word(file->view - 1, pos + i, width, store, (unsigned)(val >> (8*i)));
            out |= (FileWord)word << (8*i);
          }
          for (unsigned i = len; i < n; ++i) {
            if (store) file->tail[index+i] = (unsigned char)(val >> (8*i));
            else out |= (FileWord)file->tail[index+i] << (8*i);
          }
          return out;
        }
        if (store) {
          for (unsigned i = 0; i < n; ++i) buf[i] = (unsigned char)(val >> (8*i));
          if (len && file_store(file->fd,buf,len,(long long)pos) != (int)len) abort();
          for (unsigned i = len; i < n; ++i) file->tail[index+i] = buf[i];
        } else {
          if (len && file_fetch(file->fd,buf,len,pos) != (int)len) abort();
          for (unsigned i = len; i < n; ++i) buf[i] = file->tail[index+i];
          for (unsigned i = 0; i < n; ++i) out |= (FileWord)buf[i] << (8*i);
        }
        return out;
      }
    )};
  for (size_t i = 0; i < sizeof parts / sizeof *parts; ++i) {
    if (!gas_append(&a->portable->code, parts[i], strlen(parts[i]))) {
      return as_fail(a, "portable shared mapping helpers exceed output limit");
    }
  }
  return 1;
}
#undef ASM_SHARED_C
