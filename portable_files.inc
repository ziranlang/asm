#ifndef ZIRAN_PORTABLE_FILES_INC
#define ZIRAN_PORTABLE_FILES_INC

/* Linux x86-64 file operations, emitted after io_span and mem_access.
 * Stringify C99 bodies without expanding the assembler host's libc macros.
 * Only the provider functions differ between SDK and POSIX compilation. */
#define ASM_FILE_C(...) #__VA_ARGS__ "\n"
static int lower_files_prelude(Assembler *a) {
  static const char *const parts[] = {
    "#include <errno.h>\n#include <stdlib.h>\n#include <string.h>\n",
    ASM_FILE_C(
      typedef unsigned long long FileWord;
      typedef struct {
        FileWord dev, ino, links, mode, uid, gid, rdev, size, blocksize, blocks;
        FileWord times[6];
      } FileInfo;
      enum { GUEST_FILE = 1, GUEST_UNIX = 2, GUEST_TCP = 3, GUEST_UDP = 4,
             GUEST_PAIR = 5, GUEST_RULESET = 6, GUEST_PATH = 7 };
      static int guest_kind[64], guest_handle[64];
      static int guest_free_slot(void) {
        for (int i = 0; i < 64; ++i) if (!guest_kind[i]) return i;
        return -1;
      }
      static int guest_slot(FileWord fd) {
        unsigned slot = (unsigned)fd - 3;
        return slot < 64 && guest_kind[slot] ? (int)slot : -1;
      }
      static MapFile *shared_fd[64];
      static FileWord file_pos[64];
      static unsigned file_flags[64];
      enum { FILE_ACCESS = 3, FILE_CREATE = 64, FILE_EXCL = 128, FILE_TRUNC = 512,
             FILE_APPEND = 1024, FILE_DIRECTORY = 65536, FILE_NOFOLLOW = 131072,
             FILE_CLOEXEC = 524288, FILE_NONDIR = 1048576 };
    ),
    /* The SDK also preprocesses standalone C without Linux predefined macros. */
    "#if defined(__ZIRAN__) || defined(ZIRAN_STDLIB_H)\n#include <ziran_value.h>\n#include <math.h>\n",
    ASM_FILE_C(
      static int file_request(zx_value req, zx_value *out) {
        zx_value reply = zxv_call1(zxv_value_service("process"), req);
        zx_value error = zxv_get(reply, zxv_string("error"));
        if (zxv_truth(error)) {
          zx_value n = zxv_get(error, zxv_string("errno"));
          return zxv_is_number(n) ? (int)zxv_as_number(n) : -EIO;
        }
        *out = zxv_get(reply, zxv_string("value"));
        return 0;
      }
      static int file_name(const char *path, zx_value *name) {
        *name = zxv_string(path);
        char *copy = zxv_utf8(*name);
        if (!copy) return -ENOMEM;
        int same = !strcmp(path, copy);
        free(copy);
        return same ? 0 : -EILSEQ;
      }
      static int file_open_guest(const char *path, unsigned flags, unsigned mode) {
        zx_value value, name;
        int status = file_name(path, &name);
        if (status) return status;
        int e = file_request(zxv_record("file", zxv_string("open"), "path", name,
                                        "flags", zxv_number(flags), "mode", zxv_number(mode)), &value);
        if (e) return e;
        return zxv_is_number(value) ? (int)zxv_as_number(value) : -EIO;
      }
      static int file_release(int fd) {
        zx_value value;
        return file_request(zxv_record("file", zxv_string("fd:close"), "fd", zxv_number(fd)), &value);
      }
      static int file_copy_bytes(zx_value data, unsigned char *buf, unsigned count) {
        unsigned len = (unsigned)zxv_length(data);
        if (len > count) return -EIO;
        for (unsigned i = 0; i < len; ++i)
          buf[i] = (unsigned char)zxv_as_number(zxv_get(data, zxv_number(i)));
        return (int)len;
      }
      static int file_fetch(int fd, unsigned char *buf, unsigned count, FileWord pos) {
        zx_value data;
        int e = file_request(zxv_record("file", zxv_string("fd:read"), "fd", zxv_number(fd),
                                       "length", zxv_number(count), "position", zxv_number((double)pos)), &data);
        if (e) return e;
        return file_copy_bytes(data, buf, count);
      }
      static int file_dir_read(int fd, unsigned char *buf, unsigned count) {
        zx_value data;
        int e = file_request(zxv_record("file", zxv_string("fd:getdents64"), "fd", zxv_number(fd),
                                      "length", zxv_number(count)), &data);
        if (e) return e;
        return file_copy_bytes(data, buf, count);
      }
      static FileWord file_dir_seek(int fd, FileWord off, unsigned whence) {
        zx_value words;
        int e = file_request(zxv_record("file", zxv_string("fd:dirseek"), "fd", zxv_number(fd),
                                      "lo", zxv_number((unsigned)off), "hi", zxv_number((unsigned)(off >> 32)),
                                      "whence", zxv_number(whence)), &words);
        if (e) return e;
        if (zxv_length(words) != 2) return 0ULL - EIO;
        unsigned lo = (unsigned)zxv_as_number(zxv_get(words, zxv_number(0)));
        unsigned hi = (unsigned)zxv_as_number(zxv_get(words, zxv_number(1)));
        return ((FileWord)hi << 32) | lo;
      }
    ),
    ASM_FILE_C(
      static int file_store(int fd, const unsigned char *buf, unsigned count, long long pos) {
        zx_value value, data = zxv_new_bytes(zxv_number(count));
        for (unsigned i = 0; i < count; ++i) zxv_set(data, zxv_number(i), zxv_number(buf[i]));
        int e = file_request(zxv_record("file", zxv_string("fd:write"), "fd", zxv_number(fd),
                                       "length", zxv_number(count), "position", zxv_number((double)pos),
                                       "data", data), &value);
        if (e) return e;
        return zxv_is_number(value) ? (int)zxv_as_number(value) : -EIO;
      }
      static int file_resize(int fd, FileWord length) {
        zx_value value;
        return file_request(zxv_record("file", zxv_string("fd:ftruncate"), "fd", zxv_number(fd),
                                       "length", zxv_number((double)length)), &value);
      }
      static FileWord file_tell(int fd) {
        zx_value value;
        int e = file_request(zxv_record("file", zxv_string("fd:tell"), "fd", zxv_number(fd)), &value);
        return e || !zxv_is_number(value) ? 9007199254740992ULL : (FileWord)zxv_as_number(value);
      }
      static int file_sync(int fd) {
        zx_value value;
        return file_request(zxv_record("file", zxv_string("fd:fsync"), "fd", zxv_number(fd)), &value);
      }
      static int file_change(unsigned nr, const char *path, const char *dest, unsigned mode) {
        zx_value value, name, to;
        int e = file_name(path, &name);
        if (e) return e;
        if (nr == 258) return file_request(zxv_record("file", zxv_string("mkdir"), "path", name,
                                                      "mode", zxv_number(mode)), &value);
        if (nr == 263) return file_request(zxv_record("file", zxv_string(mode ? "rmdir" : "unlink"),
                                                      "path", name), &value);
        e = file_name(dest, &to);
        if (e) return e;
        return file_request(zxv_record("file", zxv_string("rename"), "path", name, "to", to), &value);
      }
    ),
    ASM_FILE_C(
      static double file_field(zx_value info, const char *key) {
        return zxv_as_number(zxv_get(info, zxv_string(key)));
      }
      static int file_info(int fd, const char *path, FileInfo *out) {
        zx_value info;
        int e;
        if (path) {
          zx_value name;
          e = file_name(path, &name);
          if (e) return e;
          e = file_request(zxv_record("file", zxv_string("stat"), "path", name), &info);
        } else {
          e = file_request(zxv_record("file", zxv_string("fd:fstat"), "fd", zxv_number(fd)), &info);
        }
        if (e) return e;
        out->dev = (FileWord)file_field(info, "dev");
        out->ino = (FileWord)file_field(info, "ino");
        out->links = (FileWord)file_field(info, "nlink");
        out->mode = (FileWord)file_field(info, "mode");
        out->uid = (FileWord)file_field(info, "uid");
        out->gid = (FileWord)file_field(info, "gid");
        out->rdev = (FileWord)file_field(info, "rdev");
        out->size = (FileWord)file_field(info, "size");
        out->blocksize = (FileWord)file_field(info, "blksize");
        out->blocks = (FileWord)file_field(info, "blocks");
        out->times[0] = (FileWord)(long long)file_field(info, "atimeSec");
        out->times[1] = (FileWord)file_field(info, "atimeNs");
        out->times[2] = (FileWord)(long long)file_field(info, "mtimeSec");
        out->times[3] = (FileWord)file_field(info, "mtimeNs");
        out->times[4] = (FileWord)(long long)file_field(info, "ctimeSec");
        out->times[5] = (FileWord)file_field(info, "ctimeNs");
        return 0;
      }
    ),
    "#else\n#include <fcntl.h>\n#include <sys/stat.h>\n#include <unistd.h>\n",
    "#if defined(__linux__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__\n#include <sys/syscall.h>\n",
    ASM_FILE_C(
      extern long syscall(long,...);
      static int file_dir_read(int fd, unsigned char *buf, unsigned count) {
        memset(buf, 0, count);
        long n = syscall(SYS_getdents64, fd, buf, count);
        return n < 0 ? -errno : (int)n;
      }
      static FileWord file_dir_seek(int fd, FileWord off, unsigned whence) {
        if ((long long)(off_t)off != (long long)off) return 0ULL - EOVERFLOW;
        off_t pos = lseek(fd, (off_t)off, (int)whence);
        return pos == (off_t)-1 ? 0ULL - errno : (FileWord)pos;
      }
    ),
    "#else\n",
    ASM_FILE_C(
      static int file_dir_read(int fd, unsigned char *buf, unsigned count) {
        (void)fd; (void)buf; (void)count; return -ENOSYS;
      }
      static FileWord file_dir_seek(int fd, FileWord off, unsigned whence) {
        (void)fd; (void)off; (void)whence; return 0ULL - ENOSYS;
      }
    ),
    "#endif\n",
    ASM_FILE_C(
      static int file_open_guest(const char *path, unsigned flags, unsigned mode) {
        int fd = open(path, flags | O_CLOEXEC, mode);
        return fd < 0 ? -errno : fd;
      }
      static int file_store(int fd, const unsigned char *buf, unsigned count, long long pos) {
        ssize_t n;
        do {
          n = pos < 0 ? write(fd, buf, count) : pwrite(fd, buf, count, (off_t)pos);
        } while (n < 0 && errno == EINTR);
        return n < 0 ? -errno : (int)n;
      }
      static int file_resize(int fd, FileWord length) {
        if (sizeof(off_t) == 4 && length > 2147483647ULL) return -EOVERFLOW;
        int status;
        do { status = ftruncate(fd, (off_t)length); } while (status < 0 && errno == EINTR);
        return status ? -errno : 0;
      }
      static FileWord file_tell(int fd) {
        off_t pos = lseek(fd, 0, SEEK_CUR);
        return pos < 0 ? 9007199254740992ULL : (FileWord)pos;
      }
      static int file_sync(int fd) { return fsync(fd) ? -errno : 0; }
      static int file_change(unsigned nr, const char *path, const char *dest, unsigned mode) {
        if (nr == 258) return mkdirat(AT_FDCWD, path, mode) ? -errno : 0;
        if (nr == 263) return unlinkat(AT_FDCWD, path, mode ? AT_REMOVEDIR : 0) ? -errno : 0;
        return renameat(AT_FDCWD, path, AT_FDCWD, dest) ? -errno : 0;
      }
      static int file_release(int fd) { return close(fd) ? -errno : 0; }
      static int file_fetch(int fd, unsigned char *buf, unsigned count, FileWord pos) {
        ssize_t n;
        do { n = pread(fd, buf, count, (off_t)pos); } while (n < 0 && errno == EINTR);
        return n < 0 ? -errno : (int)n;
      }
      static int file_info(int fd, const char *path, FileInfo *out) {
        struct stat s;
    ),
    "#if defined(__linux__) && defined(__x86_64__) && defined(__LP64__) && defined(SYS_stat) && defined(SYS_fstat)\n",
    ASM_FILE_C(
        if (path ? syscall(SYS_stat, path, &s) : syscall(SYS_fstat, fd, &s)) return -errno;
    ),
    "#else\n",
    ASM_FILE_C(
        if (path ? stat(path, &s) : fstat(fd, &s)) return -errno;
    ),
    "#endif\n",
    ASM_FILE_C(
        out->dev = s.st_dev; out->ino = s.st_ino; out->links = s.st_nlink;
        out->mode = s.st_mode; out->uid = s.st_uid; out->gid = s.st_gid;
        out->rdev = s.st_rdev; out->size = s.st_size; out->blocksize = s.st_blksize;
        out->blocks = s.st_blocks;
        out->times[0] = s.st_atim.tv_sec; out->times[1] = s.st_atim.tv_nsec;
        out->times[2] = s.st_mtim.tv_sec; out->times[3] = s.st_mtim.tv_nsec;
        out->times[4] = s.st_ctim.tv_sec; out->times[5] = s.st_ctim.tv_nsec;
        return 0;
      }
    ),
    "#endif\n",
    /* Keep the entire path, including its NUL, within one guest region. */
    ASM_FILE_C(
      static int file_path(FileWord *st, FileWord p, char *path) {
        for (unsigned i = 0; i < 4096; ++i) {
          if (!io_span(p, i + 1, 0)) return -EFAULT;
          path[i] = (char)mem_access(st, p + i, 1, 0, 0);
          if (!path[i]) return i ? 0 : -ENOENT;
        }
        return -ENAMETOOLONG;
      }
      static int file_stat_out(FileWord *st, FileWord p, int fd, const char *path) {
        FileInfo s;
        if (!io_span(p, 144, 1)) return -EFAULT;
        int e = file_info(fd, path, &s);
        if (e) return e;
        mem_access(st, p, 8, 1, s.dev);
        mem_access(st, p + 8, 8, 1, s.ino);
        mem_access(st, p + 16, 8, 1, s.links);
        mem_access(st, p + 24, 4, 1, s.mode);
        mem_access(st, p + 28, 4, 1, s.uid);
        mem_access(st, p + 32, 4, 1, s.gid);
        mem_access(st, p + 36, 4, 1, 0);
        mem_access(st, p + 40, 8, 1, s.rdev);
        mem_access(st, p + 48, 8, 1, s.size);
        mem_access(st, p + 56, 8, 1, s.blocksize);
        mem_access(st, p + 64, 8, 1, s.blocks);
        for (unsigned i = 0; i < 6; ++i) mem_access(st, p + 72 + 8*i, 8, 1, s.times[i]);
        for (unsigned i = 120; i < 144; i += 8) mem_access(st, p + i, 8, 1, 0);
        return 0;
      }
    ),
    /* The process service takes exact integer positions through 2^53-1.
     * Test the magnitude of negative offsets without negating INT64_MIN. */
    ASM_FILE_C(
      static FileWord file_position(unsigned slot) {
        return shared_fd[slot] ? shared_fd[slot]->cursor : file_pos[slot];
      }
      static void file_set_position(unsigned slot, FileWord pos) {
        if (shared_fd[slot]) shared_fd[slot]->cursor = pos;
        else file_pos[slot] = pos;
      }
      static FileWord file_seek(unsigned slot, FileWord off, unsigned whence) {
        /* A directory can be opened without O_DIRECTORY. Identify it before
         * the first seek, even if no getdents64 call has run on this fd. */
        if (!(file_flags[slot] & (FILE_DIRECTORY | FILE_NONDIR))) {
          FileInfo info;
          int e = file_info(guest_handle[slot], NULL, &info);
          if (e) return e;
          file_flags[slot] |= (info.mode & 0170000) == 0040000 ? FILE_DIRECTORY : FILE_NONDIR;
        }
        if (file_flags[slot] & FILE_DIRECTORY)
          return file_dir_seek(guest_handle[slot], off, whence);
        FileWord base = 0;
        if (whence == 1) base = file_position(slot);
        else if (whence == 2) {
          FileInfo s;
          int e = file_info(guest_handle[slot], NULL, &s);
          if (e) return e;
          base = s.size;
        } else if (whence) return 0ULL - EINVAL;
        if ((off >> 63) && 0ULL - off > base) return 0ULL - EINVAL;
        if (base + off > 9007199254740991ULL) return 0ULL - EOVERFLOW;
        file_set_position(slot, base + off);
        return base + off;
      }
    ),
    /* Preflight even the portion beyond this bounded short transfer. Append
     * uses the host's atomic O_APPEND write, never a seek followed by write. */
    ASM_FILE_C(
      static int file_transfer(FileWord *st, unsigned slot, FileWord p, FileWord n,
                               unsigned nr, FileWord offset) {
        unsigned flags = file_flags[slot], access = flags & FILE_ACCESS;
        int writing = nr == 1 || nr == 18, positioned = nr >= 17;
        int append = writing && (flags & FILE_APPEND);
        int fd = guest_handle[slot];
        FileWord pos = positioned ? offset : file_position(slot);
        if (writing ? !access : access == 1) return -EBADF;
        if (pos >> 63) return -EINVAL;
        if (pos > 9007199254740991ULL) return -EOVERFLOW;
        if (!n) return 0;
        if (n > 4294967295ULL || !io_span(p, (unsigned)n, !writing)) return -EFAULT;
        unsigned char buf[16384];
        unsigned count = n > sizeof buf ? sizeof buf : (unsigned)n;
        int len;
        if (writing) {
          for (unsigned i = 0; i < count; ++i) buf[i] = (unsigned char)mem_access(st, p+i, 1, 0, 0);
          len = file_store(fd, buf, count, append ? -1LL : (long long)pos);
        } else {
          len = file_fetch(fd, buf, count, pos);
          for (int i = 0; i < len; ++i) mem_access(st, p+i, 1, 1, buf[i]);
        }
        if (writing && len > 0 && shared_fd[slot] && pos + len > shared_fd[slot]->size) {
          shared_fd[slot]->size = pos + len;
          memset(shared_fd[slot]->tail, 0, 4096);
        }
        if (len > 0 && !positioned) {
          file_set_position(slot, append ? file_tell(fd) : pos + len);
        }
        return len;
      }
    ),
    ASM_FILE_C(
      static int map_file_close(unsigned slot);
      static FileWord guest_files(FileWord *st, unsigned nr, FileWord arg, FileWord p,
                                  FileWord n, FileWord mode) {
        char path[4096];
        int slot;
        int e;
        if (nr == 257 || nr == 258 || nr == 263 || nr == 264) {
          char dest[4096];
          unsigned flags = (unsigned)n;
          if ((unsigned)arg != (unsigned)-100) return 0ULL - EBADF;
          e = file_path(st, p, path);
          if (e) return e;
          if (nr == 264) {
            if ((unsigned)n != (unsigned)-100) return 0ULL - EBADF;
            e = file_path(st, mode, dest);
            if (e) return e;
          }
          if (nr == 263 && flags && flags != 512) return 0ULL - EINVAL;
          if (nr != 257) return file_change(nr, path, dest, nr == 263 ? flags : flags & 511);
          if (flags & ~(FILE_ACCESS | FILE_CREATE | FILE_EXCL | FILE_TRUNC | FILE_APPEND |
                        FILE_DIRECTORY | FILE_NOFOLLOW | FILE_CLOEXEC)) return 0ULL - EINVAL;
          if ((flags & FILE_ACCESS) == 3) return 0ULL - EINVAL;
          if ((flags & FILE_TRUNC) && !(flags & FILE_ACCESS)) return 0ULL - EACCES;
          slot = guest_free_slot();
          if (slot < 0) return 0ULL - EMFILE;
          int fd = file_open_guest(path, flags, (unsigned)mode & 511);
          if (fd < 0) return fd;
          guest_handle[slot] = fd;
          file_flags[slot] = flags;
          file_pos[slot] = 0;
          guest_kind[slot] = GUEST_FILE;
          return slot + 3;
        }
        if (nr == 4) {
          e = file_path(st, arg, path);
          if (e) return e;
          return file_stat_out(st, p, -1, path);
        }
        slot = guest_slot(arg);
        if (slot < 0 || guest_kind[slot] != GUEST_FILE) return 0ULL - EBADF;
        if (nr <= 1 || nr == 17 || nr == 18) return file_transfer(st, slot, p, n, nr, mode);
        if (nr == 217) {
          if (n > 4294967295ULL || (n && !io_span(p, (unsigned)n, 1))) return 0ULL - EFAULT;
          unsigned char buf[16384];
          unsigned count = n > sizeof buf ? sizeof buf : (unsigned)n;
          int len = file_dir_read(guest_handle[slot], buf, count);
          if (len >= 0) file_flags[slot] |= FILE_DIRECTORY;
          for (int i = 0; i < len; ++i) mem_access(st, p+i, 1, 1, buf[i]);
          return len;
        }
        if (nr == 77) {
          if (!(file_flags[slot] & FILE_ACCESS) || (p >> 63)) return 0ULL - EINVAL;
          if (p > 9007199254740991ULL) return 0ULL - EOVERFLOW;
          e = file_resize(guest_handle[slot], p);
          if (!e && shared_fd[slot] && shared_fd[slot]->size != p) {
            shared_fd[slot]->size = p;
            memset(shared_fd[slot]->tail, 0, 4096);
          }
          return e;
        }
        if (nr == 74) return file_sync(guest_handle[slot]);
        if (nr == 8) return file_seek(slot, p, (unsigned)n);
        if (nr == 5) return file_stat_out(st, p, guest_handle[slot], NULL);
        if (nr == 3) {
          guest_kind[slot] = 0;
          shared_fd[slot] = NULL;
          return map_file_close(slot);
        }
        return 0ULL - ENOSYS;
      }
    )};
  for (size_t i = 0; i < sizeof parts / sizeof *parts; ++i) {
    if (!gas_append(&a->portable->code, parts[i], strlen(parts[i]))) {
      return as_fail(a, "portable file helpers exceed output limit");
    }
  }
  return 1;
}
#undef ASM_FILE_C
#endif
