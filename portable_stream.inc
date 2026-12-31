/* Emit after the shared guest descriptor table. The process service accepts
 * bounded byte strings and private handles. No guest pointer crosses it. */
#define ASM_STREAM_C(...) #__VA_ARGS__ "\n"
static int lower_stream_prelude(Assembler *a) {
  static const char *const parts[] = {
    "#if defined(__ZIRAN__) || defined(ZIRAN_STDLIB_H)\n",
    ASM_STREAM_C(
      static int stream_open(int family, int nonblock, int udp) {
        zx_value value;
        int e = file_request(zxv_record("file", zxv_string(udp ? "stream:udp:open" : "stream:open"),
                      "family", zxv_number(family), "nonblock", zxv_number(nonblock)), &value);
        if (e) return e;
        if (!zxv_is_number(value)) return -EIO;
        int handle = (int)zxv_as_number(value);
        return handle >= 0 && handle < 64 ? handle : -EIO;
      }
      static int stream_call(int handle, const char *op, const unsigned char *data,
                             unsigned n, unsigned char *out, unsigned cap, int timeout) {
        zx_value value;
        int e = file_request(zxv_record("file", zxv_string(op), "handle", zxv_number(handle),
                      "data", zxv_bytes_from(data, n), "length", zxv_number(cap),
                      "timeout", zxv_number(timeout)), &value);
        if (e) return e;
        if (!out) return zxv_is_number(value) ? (int)zxv_as_number(value) : -EIO;
        if (!zxv_is_bytes(value) || zxv_length(value) > cap) return -EIO;
        unsigned len = (unsigned)zxv_length(value);
        char *copy = zxv_utf8(value);
        if (!copy) return -ENOMEM;
        memcpy(out, copy, len);
        free(copy);
        return (int)len;
      }
      static int stream_connect(int h, unsigned char *name, unsigned n) {
        return stream_call(h, "stream:connect", name, n, NULL, 0, 0);
      }
      static int stream_close(int h) {
        unsigned char unused = 0;
        return stream_call(h, "stream:close", &unused, 0, NULL, 0, 0);
      }
      static int stream_io(int h, unsigned char *buf, unsigned n, int writing) {
        if (writing) return stream_call(h, "stream:write", buf, n, NULL, 0, 0);
        return stream_call(h, "stream:read", buf, 0, buf, n, 0);
      }
      static int stream_wait(int *handles, unsigned *events, unsigned count, int timeout) {
        unsigned char packed[256], ready[128];
        for (unsigned i = 0; i < count; ++i) {
          packed[4*i] = (unsigned char)(handles[i]+1);
          packed[4*i+1] = 0;
          packed[4*i+2] = (unsigned char)events[i];
          packed[4*i+3] = (unsigned char)(events[i] >> 8);
        }
        int n = stream_call(0, "stream:poll", packed, count*4, ready, count*2, timeout);
        if (n < 0) return n;
        if ((unsigned)n != count*2) return -EIO;
        for (unsigned i = 0; i < count; ++i) events[i] = ready[2*i] | (ready[2*i+1]<<8);
        return 0;
      }
    ),
    "#else\n#include <poll.h>\n#include <sys/socket.h>\n#include <sys/un.h>\n#include <stddef.h>\n",
    ASM_STREAM_C(
      static int stream_open(int family, int nonblock, int udp) {
        int fd = socket(family == 1 ? AF_UNIX : AF_INET,
                        (udp ? SOCK_DGRAM : SOCK_STREAM) | SOCK_CLOEXEC | (nonblock ? SOCK_NONBLOCK : 0), 0);
        return fd < 0 ? -errno : fd;
      }
      static int stream_connect(int fd, unsigned char *name, unsigned n) {
        struct sockaddr_un peer = {0};
        peer.sun_family = AF_UNIX;
        memcpy(peer.sun_path, name, n);
        return connect(fd, (struct sockaddr *)&peer, offsetof(struct sockaddr_un, sun_path)+n) ? -errno : 0;
      }
      static int stream_close(int fd) { return close(fd) ? -errno : 0; }
      static int stream_io(int fd, unsigned char *buf, unsigned n, int writing) {
        ssize_t k = writing ? send(fd, buf, n, MSG_NOSIGNAL) : recv(fd, buf, n, 0);
        return k < 0 ? -errno : (int)k;
      }
      static int stream_wait(int *handles, unsigned *events, unsigned count, int timeout) {
        struct pollfd pollset[64];
        for (unsigned i = 0; i < count; ++i) {
          pollset[i].fd = handles[i];
          pollset[i].events = (short)events[i];
        }
        if (poll(pollset, count, timeout) < 0) return -errno;
        for (unsigned i = 0; i < count; ++i) events[i] = (unsigned short)pollset[i].revents;
        return 0;
      }
    ),
    "#endif\n",
    ASM_STREAM_C(
      static FileWord guest_poll(FileWord *st, FileWord p, FileWord count, int timeout) {
        int handles[64];
        unsigned events[64], local[64];
        if (count > 64) return -EINVAL;
        if (count && (!io_span(p, (unsigned)count*8, 0) || !io_span(p, (unsigned)count*8, 1)))
          return -EFAULT;
        for (unsigned i = 0; i < count; ++i) {
          FileWord at = p + 8*i;
          int fd = (int)mem_access(st, at, 4, 0, 0);
          int slot = guest_slot(fd);
          events[i] = (unsigned)mem_access(st, at+4, 2, 0, 0);
          handles[i] = -1;
          local[i] = 0;
          if (fd < 0) continue;
          if (slot < 0 || guest_kind[slot] == GUEST_PATH || guest_kind[slot] == GUEST_RULESET)
            local[i] = 32;
          else if (guest_kind[slot] == GUEST_FILE) local[i] = events[i] & 0x145;
          else handles[i] = guest_handle[slot];
          if (local[i]) timeout = 0;
        }
        int e = stream_wait(handles, events, (unsigned)count, timeout);
        if (e) return e;
        int ready = 0;
        for (unsigned i = 0; i < count; ++i) {
          unsigned result = local[i] | events[i];
          mem_access(st, p+8*i+6, 2, 1, result);
          if (result) ++ready;
        }
        return ready;
      }
      static FileWord guest_unix_socket(FileWord family, FileWord type, FileWord protocol) {
        if (family != 1) return -EAFNOSUPPORT;
        if ((type & ~526336ULL) != 1) return -EINVAL;
        if (protocol) return -EPROTONOSUPPORT;
        int slot = guest_free_slot();
        if (slot < 0) return -EMFILE;
        int h = stream_open(1, !!(type & 2048), 0);
        if (h < 0) return h;
        guest_handle[slot] = h;
        guest_kind[slot] = GUEST_UNIX;
        return slot + 3;
      }
    ),
    ASM_STREAM_C(
      static FileWord guest_stream(FileWord *st, unsigned nr, int slot, FileWord p, FileWord n) {
        if (slot < 0) return -EBADF;
        if (guest_kind[slot] != GUEST_UNIX && guest_kind[slot] != GUEST_TCP &&
            guest_kind[slot] != GUEST_UDP) return -ENOTSOCK;
        int h = guest_handle[slot];
        if (nr == 3) {
          guest_kind[slot] = 0;
          return stream_close(h);
        }
        if (guest_kind[slot] == GUEST_UDP) return -ENOSYS;
        if (nr == 42) {
          unsigned char path[108];
          if (n < 3 || n > 110) return -EINVAL;
          if (!io_span(p, (unsigned)n, 0)) return -EFAULT;
          if (mem_access(st, p, 2, 0, 0) != 1) return -EAFNOSUPPORT;
          for (unsigned i = 0; i < n-2; ++i)
            path[i] = (unsigned char)mem_access(st, p+2+i, 1, 0, 0);
          return stream_connect(h, path, (unsigned)n-2);
        }
        if (nr > 1) return -ENOSYS;
        if (!n) return 0;
        if (n > 4294967295ULL || !io_span(p, (unsigned)n, nr == 0)) return -EFAULT;
        unsigned char buf[16384];
        unsigned count = n > sizeof buf ? sizeof buf : (unsigned)n;
        if (nr) for (unsigned i = 0; i < count; ++i)
          buf[i] = (unsigned char)mem_access(st, p+i, 1, 0, 0);
        int len = stream_io(h, buf, count, nr == 1);
        if (len < 0) return len;
        if ((unsigned)len > count) return -EIO;
        if (!nr) for (int i = 0; i < len; ++i) mem_access(st, p+i, 1, 1, buf[i]);
        return len;
      }
    )};
  for (size_t i = 0; i < sizeof parts / sizeof *parts; ++i) {
    if (!gas_append(&a->portable->code, parts[i], strlen(parts[i]))) {
      return as_fail(a, "portable stream helpers exceed output limit");
    }
  }
  return 1;
}
#undef ASM_STREAM_C
