/* A MAP_PRIVATE page keeps the file alive after the guest closes or reuses
 * its descriptor. Read only pages touched by the guest, using pread so the
 * original cursor never moves. The guest never sees the backing handle. */
#define ASM_FILE_MAP_C(...) #__VA_ARGS__ "\n"
static int lower_file_mapping_prelude(Assembler *a) {
  static const char code[] = ASM_FILE_MAP_C(
    static MapFile *mapped_file[64];
    static void shared_release(MapFile *file);
    static int map_file_drop(MapFile *file) {
      if (--file->refs) return 0;
      if (file->view) shared_release(file);
      int result = file_release(file->fd);
      free(file);
      return result;
    }
    static int map_file_close(unsigned slot) {
      MapFile *file = mapped_file[slot];
      mapped_file[slot] = NULL;
      return file ? map_file_drop(file) : file_release(guest_handle[slot]);
    }
    static unsigned char *map_file_load(MapLeaf *leaf, unsigned j) {
      unsigned char *page = calloc(4096, 1);
      if (!page) abort();
      unsigned done = 0;
      while (done < 4096) {
        int len = file_fetch(leaf->file[j]->fd, page + done, 4096 - done,
                             leaf->offset[j] + done);
        if (len < 0 || (!len && !done)) abort();
        if (!len) break;
        done += (unsigned)len;
      }
      leaf->page[j] = page;
      return page;
    }
    static MapAddr guest_file_map(MapAddr hint, MapAddr n, MapAddr prot,
                                  MapAddr fd, MapAddr offset) {
      if (!n || prot > 3 || (offset & 4095)) return 0ULL - EINVAL;
      if (n > 4294967296ULL) return 0ULL - ENOMEM;
      MapAddr rounded = (n + 4095) & ~4095ULL;
      if (offset > 9007199254740992ULL - rounded) return 0ULL - EOVERFLOW;
      int slot = guest_slot(fd);
      if (slot < 0) return 0ULL - EBADF;
      if (guest_kind[slot] != GUEST_FILE) return 0ULL - ENODEV;
      if ((file_flags[slot] & FILE_ACCESS) == 1) return 0ULL - EACCES;
      FileInfo info;
      int err = file_info(guest_handle[slot], NULL, &info);
      if (err) return err;
      if ((info.mode & 0170000) != 0100000) return 0ULL - ENODEV;
      MapAddr addr = guest_mmap(hint, n, prot, 34, 0, 0);
      if (addr >= 8589934592ULL) return addr;
      MapFile *file = mapped_file[slot];
      if (!file) {
        file = calloc(1, sizeof(MapFile));
        if (!file) { guest_munmap(addr, n); return 0ULL - ENOMEM; }
        file->refs = 1;
        file->fd = guest_handle[slot];
        mapped_file[slot] = file;
      }
      for (MapAddr pos = 0; pos < rounded; pos += 4096) {
        unsigned k = (unsigned)(addr + pos), j = (k >> 12) & 1023;
        MapLeaf *leaf = map_dir[k >> 22];
        leaf->file[j] = file;
        leaf->offset[j] = offset + pos;
        ++file->refs;
      }
      return addr;
    }
  );
  return gas_append(&a->portable->code, code, sizeof code - 1) ||
         as_fail(a, "portable file mapping helpers exceed output limit");
}
#undef ASM_FILE_MAP_C
