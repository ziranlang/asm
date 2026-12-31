#ifndef ZIRAN_PORTABLE_FILES_INC
#define ZIRAN_PORTABLE_FILES_INC

/* Linux x86-64 read-only files, emitted after io_span and mem_access.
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
      enum { GUEST_FILE = 1, GUEST_UNIX = 2, GUEST_TCP = 3 };
      static int guest_kind[64], guest_handle[64];
      static int guest_free_slot(void) {
        for (int i = 0; i < 64; ++i) if (!guest_kind[i]) return i;
        return -1;
      }
      static int guest_slot(FileWord fd) {
        unsigned slot = (unsigned)fd - 3;
        return slot < 64 && guest_kind[slot] ? (int)slot : -1;
      }
      static FileWord file_pos[64];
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
      static int file_open_read(const char *path) {
        zx_value value, name;
        int status = file_name(path, &name);
        if (status) return status;
        int e = file_request(zxv_record("file", zxv_string("open"), "path", name,
                                        "flags", zxv_string("r")), &value);
        if (e) return e;
        return zxv_is_number(value) ? (int)zxv_as_number(value) : -EIO;
      }
      static int file_release(int fd) {
        zx_value value;
        return file_request(zxv_record("file", zxv_string("fd:close"), "fd", zxv_number(fd)), &value);
      }
      static int file_fetch(int fd, unsigned char *buf, unsigned count, FileWord pos) {
        zx_value data;
        int e = file_request(zxv_record("file", zxv_string("fd:read"), "fd", zxv_number(fd),
                                       "length", zxv_number(count), "position", zxv_number((double)pos)), &data);
        if (e) return e;
        unsigned len = (unsigned)zxv_length(data);
        if (len > count) return -EIO;
        for (unsigned i = 0; i < len; ++i)
          buf[i] = (unsigned char)zxv_as_number(zxv_get(data, zxv_number(i)));
        return (int)len;
      }
    ),
    ASM_FILE_C(
      static double file_field(zx_value info, const char *key) {
        return zxv_as_number(zxv_get(info, zxv_string(key)));
      }
      static void file_timestamp(FileWord *out, double ms) {
        double s = floor(ms / 1000.0);
        out[0] = (FileWord)(long long)s;
        out[1] = (FileWord)((ms - s * 1000.0) * 1000000.0);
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
        out->rdev = 0;
        out->size = (FileWord)file_field(info, "size");
        out->blocksize = (FileWord)file_field(info, "blksize");
        out->blocks = (FileWord)file_field(info, "blocks");
        file_timestamp(out->times, file_field(info, "atimeMs"));
        file_timestamp(out->times + 2, file_field(info, "mtimeMs"));
        file_timestamp(out->times + 4, file_field(info, "ctimeMs"));
        return 0;
      }
    ),
    "#else\n#include <fcntl.h>\n#include <sys/stat.h>\n#include <unistd.h>\n",
    ASM_FILE_C(
      static int file_open_read(const char *path) {
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        return fd < 0 ? -errno : fd;
      }
      static int file_release(int fd) { return close(fd) ? -errno : 0; }
      static int file_fetch(int fd, unsigned char *buf, unsigned count, FileWord pos) {
        ssize_t n;
        do { n = pread(fd, buf, count, (off_t)pos); } while (n < 0 && errno == EINTR);
        return n < 0 ? -errno : (int)n;
      }
      static int file_info(int fd, const char *path, FileInfo *out) {
        struct stat s;
        if (path ? stat(path, &s) : fstat(fd, &s)) return -errno;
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
      static FileWord file_seek(unsigned slot, FileWord off, unsigned whence) {
        FileWord base = 0;
        if (whence == 1) base = file_pos[slot];
        else if (whence == 2) {
          FileInfo s;
          int e = file_info(guest_handle[slot], NULL, &s);
          if (e) return e;
          base = s.size;
        } else if (whence) return 0ULL - EINVAL;
        if ((off >> 63) && 0ULL - off > base) return 0ULL - EINVAL;
        if (base + off > 9007199254740991ULL) return 0ULL - EOVERFLOW;
        file_pos[slot] = base + off;
        return file_pos[slot];
      }
      static int file_read_guest(FileWord *st, unsigned slot, FileWord p, FileWord n) {
        if (!n) return 0;
        if (n > 4294967295ULL || !io_span(p, (unsigned)n, 1)) return -EFAULT;
        if (file_pos[slot] > 9007199254740991ULL) return -EOVERFLOW;
        unsigned char buf[16384];
        unsigned count = n > sizeof buf ? sizeof buf : (unsigned)n;
        int len = file_fetch(guest_handle[slot], buf, count, file_pos[slot]);
        if (len < 0) return len;
        for (int i = 0; i < len; ++i) mem_access(st, p + i, 1, 1, buf[i]);
        file_pos[slot] += len;
        return len;
      }
    ),
    ASM_FILE_C(
      static FileWord guest_files(FileWord *st, unsigned nr, FileWord arg, FileWord p,
                                  FileWord n, FileWord mode) {
        char path[4096];
        int slot;
        int e;
        (void)mode;
        if (nr == 257) {
          if ((unsigned)arg != (unsigned)-100) return 0ULL - EBADF;
          if ((unsigned)n & ~524288U) return 0ULL - EACCES;
          e = file_path(st, p, path);
          if (e) return e;
          slot = guest_free_slot();
          if (slot < 0) return 0ULL - EMFILE;
          int fd = file_open_read(path);
          if (fd < 0) return fd;
          guest_handle[slot] = fd;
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
        if (nr == 0) return file_read_guest(st, slot, p, n);
        if (nr == 8) return file_seek(slot, p, (unsigned)n);
        if (nr == 5) return file_stat_out(st, p, guest_handle[slot], NULL);
        if (nr == 3) {
          guest_kind[slot] = 0;
          return file_release(guest_handle[slot]);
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
