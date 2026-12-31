/* Emitted after the file providers. A guest descriptor and each shared page
 * retain the same memory file. Positioned transfers preserve the descriptor
 * cursor and keep aliases coherent without exposing a host address. */
#define ASM_SHARED_C(...) #__VA_ARGS__ "\n"
static int lower_shared_mapping_prelude(Assembler *a) {
  static const char *const parts[] = {
    "#if defined(__ZIRAN__) || defined(ZIRAN_STDLIB_H)\n",
    ASM_SHARED_C(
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
    "#elif defined(__linux__)\n",
    ASM_SHARED_C(
      extern int memfd_create(const char *, unsigned);
      static int file_memory(const char *name, unsigned flags) {
        int fd = memfd_create(name, flags | 1U);
        return fd < 0 ? -errno : fd;
      }
    ),
    "#else\nstatic int file_memory(const char *name,unsigned flags){(void)name;(void)flags;return -ENOSYS;}\n#endif\n",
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
